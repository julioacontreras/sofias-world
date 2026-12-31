#include "runtime/GameSession.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <format>

#include "animation/AnimationData.h"
#include "assets/EffectFile.h"
#include "core/Log.h"
#include "core/Profiler.h"
#include "core/Time.h"
#include "physics/ScenePhysics.h"
#include "platform/Input.h"
#include "scene/SceneSerializer.h"
#include "simulation/MeshScatter.h"

namespace engine {
namespace {

// The weather's rain and snow (Phase 9c): built-in effects preloaded with a scene that has a
// `weather` component, drawn with these instance ids (above any entity's id + 1).
constexpr std::string_view kWeatherRain = "builtin:rain";
constexpr std::string_view kWeatherSnow = "builtin:snow";
constexpr std::uint64_t kWeatherEffectId = 0xFFFF'FFFF'0000'0000ull;

// The terrain water's bed where there is no terrain: far above any terrain, so no water stands
// or flows there (an edge of the grid past the terrain behaves as a wall). Small enough for the
// renderer's half floats (max 65504).
constexpr float kDryBed = 30000.0f;

}  // namespace

GameSession::GameSession() : scene_(std::make_unique<Scene>()) {
    // Development override: ENGINE_PHYSICS_VIEW=1 starts with the physics debug view (U) on.
    if (const char* v = std::getenv("ENGINE_PHYSICS_VIEW"); v != nullptr && v[0] == '1') physics_debug_view_ = true;
    // ENGINE_NAV_VIEW=1 starts with the navigation view (N) on.
    if (const char* v = std::getenv("ENGINE_NAV_VIEW"); v != nullptr && v[0] == '1') navigation_debug_view_ = true;
}
GameSession::~GameSession() { shutdown(); }

bool GameSession::init(const GameSessionDesc& desc) {
    desc_ = desc;
    assets_.set_game_folder(desc.game_folder);
    assets_.set_job_system(desc.jobs);
    assets_.set_transcode_target(desc.transcode_target);
    // With a renderer, run-time fracture models must be on the GPU before an entity shows them.
    destruction_.set_wait_for_upload(desc.swap_after_upload);
    overlay_text_.reserve(8192);
    {
        std::vector<std::string> fonts = {"default", "bold"};
        for (const std::string& f : desc.ui_fonts) {
            if (f != "default" && f != "bold") fonts.push_back(f);
        }
        ui_.set_fonts(std::move(fonts));
    }
    changed_files_.reserve(16);
    // The physics view (U) fills this list every frame; reserving it here keeps the first
    // press from growing it inside the frame loop.
    physics_debug_lines_.lines.reserve(physics_debug_lines_.max_lines);
    time_.fixed_delta = desc.fixed_step_seconds;
    // Foot IK: the ground under an animated entity, from the physics world (static and dynamic
    // bodies; not characters, triggers or debris), ignoring the entity's own body or character.
    animation_.set_ground_query([this](entt::entity e, const glm::vec3& origin, float max_distance, glm::vec3& hit,
                                       glm::vec3& normal) {
        if (!physics_) return false;
        constexpr std::uint8_t kGroundLayers = static_cast<std::uint8_t>(
            kPhysicsAllLayers & ~((1u << kLayerCharacter) | (1u << kLayerTrigger) | (1u << 4u /* debris */)));
        SceneRayHit h;
        if (!physics_->raycast(origin, glm::vec3(0.0f, -1.0f, 0.0f), max_distance, kGroundLayers, physics_owner(e), h)) {
            return false;
        }
        hit = h.point;
        normal = h.normal;
        return true;
    });
    {
        audio::AudioEngineDesc ad;
        ad.device = desc.audio_device;
        ad.settings = desc.audio;
        ad.jobs = desc.jobs;
        ad.game_folder = desc.game_folder;
        audio_.init(ad);
        scene_audio_.set_engine(audio_.initialized() ? &audio_ : nullptr);
    }

    if (desc.start_scene.empty()) {
        ENGINE_LOG_INFO("No start_scene in main.json; running an empty scene");
        start_physics();
        animation_.start(*scene_, assets_);
        scene_audio_.start(*scene_, {});
        start_scripts();
        started_ = true;
    } else if (!begin_load(desc.start_scene, {})) {
        ENGINE_LOG_ERROR("The start scene {} did not load; running an empty scene. Fix the file and it reloads.",
                         desc.start_scene);
        scene_path_ = normalize_game_path(desc.start_scene);  // so a fixed file hot-reloads
        start_physics();
        animation_.start(*scene_, assets_);
        scene_audio_.start(*scene_, {});
        start_scripts();
        started_ = true;
    } else {
        assets_.update();
        const std::vector<EffectHandle> effects = effects_of(*pending_->scene, pending_->preload_effects);
        const bool meshes = collision_meshes_.prepare(*pending_->scene, assets_, desc_.jobs);
        const bool terrain = terrain_.prepare(*pending_->scene, desc_.game_folder, desc_.jobs);
        const bool plants = terrain && prepare_vegetation();
        const bool baked = lightmaps_.prepare(*pending_->scene, pending_->path, desc_.game_folder, desc_.jobs);
        if (assets_.settled(pending_models(), std::span(&pending_->environment, 1), effects, pending_graphs()) &&
            pending_sounds_settled() && meshes && terrain && plants && baked) {
            activate_pending();
        }
    }

    if (desc.hot_reload && !desc.game_folder.empty()) {
        FileWatcher::Config wc;
        wc.folders = {desc.game_folder / "scenes", desc.game_folder / "scripts", desc.game_folder / "effects",
                      desc.game_folder / "animations"};
        wc.extensions = {".json", ".lua", ".png", ".ktx2"};  // images: effects' custom flipbooks
        wc.interval_ms = 250;
        watcher_.start(std::move(wc));
        FileWatcher::Config ac;
        ac.folders = {desc.game_folder / "assets"};
        ac.extensions = {".gltf", ".glb", ".bin", ".png", ".jpg", ".jpeg", ".ktx2", ".hdr", ".wav", ".ogg", ".mp3", ".flac"};
        ac.interval_ms = 500;
        asset_watcher_.start(std::move(ac));
        ENGINE_LOG_INFO("Hot reload: watching scenes/, scripts/, effects/, animations/ and assets/");
    }
    return true;
}

void GameSession::shutdown() {
    watcher_.stop();
    asset_watcher_.stop();
    drop_pending();
    scripts_.shutdown();
    destruction_.shutdown(assets_);
    vegetation_damage_.stop();  // before the world goes
    trunk_pool_.stop(nullptr);  // the bodies go with the world
    navigation_.stop();         // it queries the world while it builds
    physics_.reset();
    if (scene_) {
        scene_audio_.stop(*scene_);
        release_assets(*scene_);
        release_effects(*scene_, preload_effects_);
    }
    assets_.release_environment(environment_);
    environment_ = {};
    assets_.collect_unused();
    scene_audio_.set_engine(nullptr);
    audio_.shutdown();
}

void GameSession::start_scripts() {
    ui_.reset();  // a new scene: no focus or element state carries over
    ScriptContext ctx;
    ctx.game_folder = desc_.game_folder;
    ctx.saves_folder = desc_.saves_folder;
    ctx.input = desc_.input;
    ctx.body = desc_.body;
    ctx.voice = desc_.voice;
    ctx.time = &time_;
    ctx.assets = &assets_;
    ctx.request_scene_load = [this](const std::string& path, PropertyValue data) {
        request_scene(path, std::move(data));
    };
    ctx.scene_data = &scene_data_;
    ctx.scene_loading = [this] { return loading(); };
    ctx.scene_load_progress = [this] { return load_progress(); };
    if (desc_.set_mouse_captured) {
        ctx.set_mouse_captured = [this](bool on) {
            const bool ok = desc_.set_mouse_captured(on);
            if (ok) mouse_captured_ = on;
            return ok;
        };
    }
    ctx.overlay_text = &overlay_text_;
    ctx.ui = &ui_;
    ctx.request_quit = desc_.request_quit;
    ctx.on_spawned = [this](entt::entity e) {
        acquire_assets(*scene_, e, "scene.spawn");
        scene_audio_.add_entity(*scene_, e);
        if (physics_) physics_->add_entity(e);
        navigation_.add_entity(e);  // a spawned waypoint (after its body: nothing depends on it)
        animation_.add_entity(*scene_, assets_, e);
    };
    ctx.physics = physics_.get();
    ctx.navigation = &navigation_;
    {
        // Every terrain (several terrains): the first is also ctx.terrain.
        const SceneTerrain::BuildList all = terrain_.active_all();
        std::size_t k = 0;
        terrain_index_.fill(~std::size_t{0});
        terrain_live_ = {};
        terrain_grids_ = {};
        terrain_grids_render_ = {};
        terrain_grids_published_.fill(~std::uint64_t{0});
        for (std::size_t slot = 0; slot < all.size(); ++slot) {
            const SceneTerrain::Build* t = all[slot];
            if (t == nullptr) continue;
            const entt::entity e = scene_->find(t->entity);
            if (e == entt::null || !scene_->registry().all_of<Terrain>(e)) continue;
            terrain_index_[slot] = k;
            ScriptContext::TerrainRef& ref = ctx.terrains[k++];
            ref.heights = t->heights.get();
            ref.origin = SceneTerrain::origin_of(*scene_, e, t->heights->size);
            ref.id = t->entity;
            terrain::HexGridState& grid = terrain_grids_[k - 1];
            grid.desc = scene_->registry().get<const Terrain>(e).hex_grid;
            ref.grid = &grid;
        }
        ctx.terrain = ctx.terrains[0].heights;
        ctx.terrain_origin = ctx.terrains[0].origin;
        terrain_erosion_.clear();
        ctx.terrain_erode = [this](const ScriptContext::TerrainErode& r, std::string& error) -> std::uint64_t {
            const SceneTerrain::BuildList builds = terrain_.active_all();
            for (std::size_t slot = 0; slot < builds.size(); ++slot) {
                if (terrain_index_[slot] != r.index || builds[slot] == nullptr) continue;
                const SceneTerrain::Build& b = *builds[slot];
                const entt::entity e = scene_->find(b.entity);
                if (e == entt::null) break;
                const glm::vec3 origin = SceneTerrain::origin_of(*scene_, e, b.heights->size);
                TerrainErosionRunner::Request q;
                q.slot = slot;
                q.x = (r.center.x - origin.x) / b.heights->spacing;
                q.z = (r.center.y - origin.z) / b.heights->spacing;
                q.radius = r.radius / b.heights->spacing;
                q.droplets = r.droplets;
                q.params = r.params;
                q.seed = r.seed;
                return terrain_erosion_.request(q, error);
            }
            error = "the terrain is not running";
            return 0;
        };
        ctx.terrain_erosion_pending = [this] { return terrain_erosion_.pending(); };
        ctx.terrain_set_heights = [this](std::size_t index, std::uint32_t width, std::uint32_t depth,
                                         const std::vector<float>& values, std::string& error) {
            const SceneTerrain::BuildList builds = terrain_.active_all();
            for (std::size_t slot = 0; slot < builds.size(); ++slot) {
                if (terrain_index_[slot] == index && builds[slot] != nullptr) {
                    return set_terrain_heights(slot, width, depth, values, error);
                }
            }
            error = "the terrain is not running";
            return false;
        };
    }
    read_scene_wind();
    read_scene_weather();
    ctx.weather = has_weather_ ? &weather_ : nullptr;
    fog_cover_ = fogcover::FogCover{};
    ctx.fog_cover = &fog_cover_;
    read_scene_probes();
    ctx.probe_control = &probe_control_;
    read_scene_exposure();
    ctx.exposure_control = &exposure_control_;
    ctx.exposure_feedback = &exposure_feedback_;
    ctx.scene_auto_exposure = scene_auto_exposure_;
    ctx.lightmap_control = &lightmap_control_;
    ctx.lightmaps_baked = lightmaps_.bundle() != nullptr && lightmaps_.settings().enabled;
    ctx.light_probe_volume = has_light_probes_;
    ctx.reflection_probes = reflection_probe_entities_;
    ctx.wind = &wind_;
    ctx.wind_phase = &wind_phase_;
    ctx.ocean = has_ocean_ ? &ocean_ : nullptr;
    ctx.ocean_look = has_ocean_ ? &ocean_desc_.look : nullptr;
    ctx.water = &water_control_;
    ctx.fluid = fluid_.controller();
    ctx.fire = &fire_;
    ctx.destruction = &destruction_;
    ctx.audio = scene_audio_.engine() != nullptr ? &scene_audio_ : nullptr;
    for (auto [e, v] : scene_->registry().view<const Vegetation>().each()) {
        (void)e;
        ctx.vegetation_distribution = v.desc.distribution == vegetation::Distribution::Poisson ? "poisson" : "grid";
        break;
    }
    ctx.vegetation_blast = [this](const glm::vec3& center, float radius, float strength) {
        ScriptContext::VegetationBlastResult out;
        glm::vec3 eye = center;
        active_eye(eye);
        if (vegetation_damage_.active()) {
            const VegetationDamage::BlastResult r = vegetation_damage_.blast(center, radius, strength, eye);
            out.felled = r.felled;
            out.removed = r.removed;
            if (vegetation_damage_.take_trunks_changed()) trunk_pool_.invalidate();
        }
        // Dynamic bodies in the radius are thrown outward (and up).
        if (physics_) {
            PhysicsWorld& w = physics_->world();
            for (auto [e, pb, t] : scene_->registry().view<const PhysicsBody, const Transform>().each()) {
                (void)e;
                if (!pb.body.valid() || pb.type != RigidBodyType::Dynamic || !w.body_in_world(pb.body)) continue;
                const glm::vec3 off = t.world_position() - center;
                const float push = vegetation::blast_push(glm::length(off), radius, strength);
                if (!(push > 0.0f)) continue;
                const glm::vec3 dir = glm::length(off) > 1e-3f ? glm::normalize(off) : glm::vec3(0.0f, 1.0f, 0.0f);
                w.set_linear_velocity(pb.body, w.linear_velocity(pb.body) + (dir + glm::vec3(0.0f, 0.5f, 0.0f)) *
                                                                                (4.0f * std::min(push, 4.0f)));
            }
        }
        return out;
    };
    ctx.vegetation_fell = [this](const glm::vec3& point, float radius, const glm::vec3& direction) {
        glm::vec3 eye = point;
        active_eye(eye);
        const std::uint32_t n = vegetation_damage_.active() ? vegetation_damage_.fell(point, radius, direction, eye) : 0u;
        if (vegetation_damage_.take_trunks_changed()) trunk_pool_.invalidate();
        return n;
    };
    ctx.vegetation_restore = [this] {
        vegetation_damage_.restore();
        if (vegetation_damage_.take_trunks_changed()) trunk_pool_.invalidate();
    };
    ctx.vegetation_fallen = [this] { return vegetation_damage_.fallen(); };
    ctx.vegetation_set_mask = [this](const std::string& layer, std::shared_ptr<const vegetation::PlacementMask> mask,
                                     std::string& error) { return set_vegetation_mask(layer, std::move(mask), error); };
    ctx.vegetation_scattering = [this] { return vegetation_scattering(); };
    ctx.vegetation_layers = [this] {
        std::vector<ScriptContext::VegetationLayerInfo> out;
        const SceneVegetation::Build* b = vegetation_.active();
        if (b == nullptr) return out;
        auto count = [b](std::size_t slot) -> std::uint64_t {
            return slot < b->instances.size() && b->instances[slot] ? b->instances[slot]->size() : 0u;
        };
        const bool poisson = b->distribution == vegetation::Distribution::Poisson;
        for (std::size_t i = 0; i < b->layers.size(); ++i) {
            out.push_back({b->layers[i].name, "terrain", count(i), poisson ? vegetation::poisson_radius(b->layers[i]) : 0.0f,
                           b->layers[i].clearance});
        }
        for (std::size_t k = 0; k < b->statics.size(); ++k) {
            out.push_back({b->statics[k].layer.name, "static", count(b->layers.size() + k), 0.0f, 0.0f});
        }
        for (std::size_t k = 0; k < b->foliage.size(); ++k) {
            const vegetation::ModelLayer& l = b->foliage[k].layer;
            out.push_back({l.name, "foliage", count(b->layers.size() + b->statics.size() + k), vegetation::mesh_poisson_radius(l),
                           l.clearance});
        }
        return out;
    };
    ctx.effect_available = [this](const std::string& reference, std::string& error) {
        if (assets_.find_effect(reference).valid()) return true;
        error = std::format("the effect \"{}\" is not loaded by this scene; effects load with the scene, so list it in "
                            "the scene file's \"preload_effects\" (for example \"preload_effects\": [\"{}\"]) or give an "
                            "entity a \"particles\" component that uses it",
                            reference, reference);
        return false;
    };
    scripts_.init(*scene_, std::move(ctx));
    // Build the instances and run on_start now, while the scene is being activated, not in
    // the first update: compiling a dozen scripts takes milliseconds, and an on_start that
    // captures the mouse waits on the window server (measured up to 120 ms). For the start
    // scene this runs before the window is shown and the first frame is timed.
    scripts_.start_pending();
}

void GameSession::start_ocean() {
    has_ocean_ = false;
    physics_time_ = 0.0;
    std::uint64_t first = ~0ull;
    for (auto [e, oc, id] : scene_->registry().view<const Ocean, const EntityId>().each()) {
        if (id.order >= first) continue;
        first = id.order;
        // World height of the entity (parents included); its x, z and rotation do not matter.
        glm::mat4 world(1.0f);
        for (entt::entity x = e; x != entt::null; x = scene_->parent(x)) {
            world = scene_->registry().get<Transform>(x).local_matrix() * world;
        }
        ocean_desc_ = oc.desc;
        ocean_.configure(oc.desc.waves, world[3].y);
        ocean_.set_time(0.0);
        has_ocean_ = true;
        ++ocean_generation_;
    }
    if (has_ocean_) {
        const ocean::SpectrumParams p = ocean::make_spectrum_params(ocean_.waves());
        ENGINE_LOG_INFO("Ocean: sea level {:.2f} m, wind {:.1f} m/s, significant wave height {:.2f} m (CPU waves for "
                        "buoyancy and Lua)",
                        ocean_.sea_level(), ocean_.waves().wind_speed, ocean::significant_wave_height(p));
    }
}

float GameSession::water_bed(float x, float z) const {
    bool found = false;
    float best = kDryBed;
    for (const WaterBedTerrain& t : water_beds_) {
        if (!t.heights) continue;
        const float lx = x - t.origin.x, lz = z - t.origin.z;
        if (!t.heights->contains(lx, lz) || t.heights->hole_at(lx, lz)) continue;
        const float h = t.origin.y + t.heights->height_at(lx, lz);
        if (!found || h > best) {
            best = h;
            found = true;
        }
    }
    return best;
}

void GameSession::start_water() {
    has_water_ = false;
    water_ = water::ShallowWater{};
    water_control_ = water::WaterControl{};
    water_beds_ = {};
    std::uint64_t first = ~0ull;
    entt::entity owner = entt::null;
    for (auto [e, wc, id] : scene_->registry().view<const Water, const EntityId>().each()) {
        if (id.order >= first) continue;
        first = id.order;
        owner = e;
    }
    if (owner == entt::null) return;
    const water::WaterDesc& d = scene_->registry().get<const Water>(owner).desc;
    // World x, z of the entity (parents included): the rectangle's centre. y, rotation and scale
    // do not matter.
    glm::mat4 world(1.0f);
    for (entt::entity x = owner; x != entt::null; x = scene_->parent(x)) {
        world = scene_->registry().get<Transform>(x).local_matrix() * world;
    }
    const glm::vec2 center(world[3].x, world[3].z);
    // The bed: every terrain of the scene (the same heights as terrain.height and physics).
    const SceneTerrain::BuildList builds = terrain_.active_all();
    bool any_terrain = false;
    for (std::size_t slot = 0; slot < builds.size(); ++slot) {
        const SceneTerrain::Build* b = builds[slot];
        if (b == nullptr || !b->heights) continue;
        const entt::entity te = scene_->find(b->entity);
        if (te == entt::null) continue;
        water_beds_[slot] = {b->heights, SceneTerrain::origin_of(*scene_, te, b->heights->size)};
        any_terrain = true;
    }
    water::ShallowWaterDesc sd;
    sd.cell_size = d.cell_size;
    sd.cells_x = std::max(2u, static_cast<std::uint32_t>(std::lround(d.size.x / d.cell_size)));
    sd.cells_z = std::max(2u, static_cast<std::uint32_t>(std::lround(d.size.y / d.cell_size)));
    sd.origin = center - 0.5f * glm::vec2(static_cast<float>(sd.cells_x), static_cast<float>(sd.cells_z)) * d.cell_size;
    sd.damping = d.damping;
    sd.bed_drag = d.bed_drag;
    sd.max_speed = d.max_speed;
    sd.wet_decay = d.wet_decay;
    std::copy(std::begin(d.border), std::end(d.border), std::begin(sd.border));
    sd.initial_fill = d.has_level;
    sd.initial_level = d.level;
    sd.has_fill_seed = d.has_fill_from;
    sd.fill_seed = center + d.fill_from;
    sd.sources = d.sources;
    for (water::WaterSource& s : sd.sources) s.center += center;
    sd.drains = d.drains;
    for (water::WaterDrain& s : sd.drains) s.center += center;
    const auto t0 = std::chrono::steady_clock::now();
    if (!water_.init(sd, [this](float x, float z) { return water_bed(x, z); }, desc_.jobs)) {
        ENGINE_LOG_ERROR("Water on entity \"{}\": {}; the scene runs without it", scene_->id_of(owner), water_.error());
        water_beds_ = {};
        return;
    }
    if (!any_terrain) {
        ENGINE_LOG_WARN("Water on entity \"{}\": the scene has no terrain, so it has no ground to stand on and stays "
                        "dry; give the scene a terrain under the water's rectangle",
                        scene_->id_of(owner));
    }
    has_water_ = true;
    water_desc_ = d;
    ++water_generation_;
    water_control_.sim = &water_;
    water_control_.look = d.look;
    water_control_.waves = d.waves;
    water_control_.wind_from_scene = d.wind_from_scene;
    ENGINE_LOG_INFO("Water: {} x {} cells of {} m at ({:.0f}, {:.0f}), {:.0f} m3 at the start, {} sources, {} drains "
                    "({:.1f} ms to build)",
                    sd.cells_x, sd.cells_z, sd.cell_size, center.x, center.y, water_.volume(), sd.sources.size(),
                    sd.drains.size(),
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}

void GameSession::start_physics() {
    start_ocean();
    start_water();
    vegetation_damage_.stop();
    physics_ = std::make_unique<ScenePhysics>();
    physics_->init(*scene_, &collision_meshes_, &assets_, desc_.jobs);
    fluid_.start(*scene_);
    if (has_ocean_ || fluid_.active() || has_water_) {
        // Bodies float on the terrain water where it is wet (lakes, rivers: its current carries
        // them), else on the particle fluid where it is (its surface, a few frames old), else on
        // the ocean; light bodies float without a Buoyancy component next to a fluid.
        // With Buoyancy::Volume the fluid itself lifts every dynamic body it holds (SceneFluid).
        physics_->set_implicit_buoyancy(fluid_.active() && !fluid_.volume_buoyancy());
        physics_->set_water([this](float x, float z) {
            if (has_water_) {
                const water::WaterSample w = water_.sample(x, z);
                if (w.wet) return WaterSample{w.height, glm::vec3(w.velocity.x, 0.0f, w.velocity.y)};
            }
            if (fluid_.active()) {
                const fluid::WaterSurface::Sample w = fluid_.water(x, z);
                if (w.wet) return WaterSample{w.height, w.velocity};
            }
            if (has_ocean_) {
                const ocean::OceanWaves::Sample s = ocean_.sample(x, z);
                return WaterSample{s.height, s.velocity};
            }
            return WaterSample{-1.0e6f, glm::vec3(0.0f)};  // no water here
        });
    }
    // The terrain's height field (cooked on a worker while the scene loaded).
    // Several terrains: one static height field body each (the first owns the vegetation trunks).
    for (const SceneTerrain::Build* extra : terrain_.active_all()) {
        if (extra == nullptr || !extra->shape_ref || extra == terrain_.active()) continue;
        const entt::entity e = scene_->find(extra->entity);
        if (e == entt::null || !scene_->registry().all_of<Terrain>(e)) continue;
        physics_->add_terrain(e, extra->shape_ref, SceneTerrain::origin_of(*scene_, e, extra->heights->size),
                              scene_->registry().get<const Terrain>(e).friction);
    }
    std::vector<BodyId> tile_bodies;
    entt::entity vegetation_owner = entt::null;
    float vegetation_friction = 0.8f;
    if (const SceneTerrain::Build* t = terrain_.active(); t != nullptr && t->shape_ref) {
        entt::entity owner = scene_->find(t->entity);
        if (owner != entt::null && !scene_->registry().all_of<Terrain>(owner)) owner = entt::null;
        if (owner != entt::null) {
            const Terrain& tc = scene_->registry().get<const Terrain>(owner);
            physics_->add_terrain(owner, t->shape_ref, SceneTerrain::origin_of(*scene_, owner, t->heights->size),
                                  tc.friction);
            vegetation_owner = owner;
            vegetation_friction = tc.friction;
            tile_bodies = add_vegetation_bodies(owner, tc.friction);
        }
    }
    start_vegetation_damage(std::move(tile_bodies), vegetation_owner, vegetation_friction);
    // Destruction (Phase 11): the pooled pieces' bodies, out of the world until a fracture.
    destruction_.start(*scene_, *physics_);
    destruction_.set_probe_control(&probe_control_);
    collision_meshes_.collect_unused();  // shapes only the previous scene used
    start_navigation();                  // generated from the world just built
}

std::uint64_t GameSession::navigation_world_signature() const {
    // 64-bit words mixed FNV-style (terrains can be tens of MB: bytes one at a time would be slow).
    std::uint64_t h = 0xCBF29CE484222325ull;
    const auto mix = [&h](std::uint64_t v) {
        h ^= v;
        h *= 0x100000001B3ull;
        h ^= h >> 29;
    };
    const auto mix_bytes = [&mix](const void* data, std::size_t n) {
        const auto* b = static_cast<const unsigned char*>(data);
        std::size_t i = 0;
        for (; i + 8 <= n; i += 8) {
            std::uint64_t w = 0;
            std::memcpy(&w, b + i, 8);
            mix(w);
        }
        std::uint64_t tail = n;
        for (; i < n; ++i) tail = (tail << 8) | b[i];
        mix(tail);
    };
    for (const SceneTerrain::Build* t : terrain_.active_all()) {
        if (t == nullptr || !t->heights) {
            mix(0);
            continue;
        }
        const terrain::TerrainHeightfield& f = *t->heights;
        mix(f.samples);
        mix_bytes(&f.spacing, sizeof(float));
        mix_bytes(f.heights.data(), f.heights.size() * sizeof(float));
        mix_bytes(f.holes.data(), f.holes.size());
        mix(t->collider ? 1 : 0);
    }
    // The model files colliders take their shape from: their size and time (not their bytes).
    for (auto [e, c, m] : scene_->registry().view<const Collider, const MeshRenderer>().each()) {
        (void)e;
        if (!c.from_model) continue;
        std::filesystem::path file;
        std::string error;
        if (!resolve_game_path(desc_.game_folder, m.model, file, error)) continue;
        std::error_code ec;
        const std::uintmax_t size = std::filesystem::file_size(file, ec);
        const auto time = std::filesystem::last_write_time(file, ec);
        mix_bytes(m.model.data(), m.model.size());
        mix(static_cast<std::uint64_t>(size));
        mix(static_cast<std::uint64_t>(time.time_since_epoch().count()));
    }
    return h;
}

void GameSession::start_navigation() {
    std::filesystem::path cache;
    if (!desc_.game_folder.empty() && !scene_path_.empty()) {
        cache = desc_.game_folder / "baked" / std::filesystem::path(scene_path_).stem() / "navigation.bin";
    }
    navigation_.start(*scene_, physics_.get(), cache, [this] { return navigation_world_signature(); });
}

void GameSession::dispatch_physics_events() {
    for (const SceneContactEvent& ev : physics_->events()) {
        switch (ev.type) {
            case PhysicsEventType::CollisionBegin:
                scripts_.on_collision(ev.a, ev.b, {ev.point, ev.normal, ev.speed});
                scripts_.on_collision(ev.b, ev.a, {ev.point, -ev.normal, ev.speed});
                break;
            case PhysicsEventType::CollisionEnd:
                scripts_.on_collision_end(ev.a, ev.b);
                scripts_.on_collision_end(ev.b, ev.a);
                break;
            case PhysicsEventType::TriggerEnter:
            case PhysicsEventType::TriggerExit: {
                const bool enter = ev.type == PhysicsEventType::TriggerEnter;
                scripts_.on_trigger(ev.a, ev.b, enter);
                scripts_.on_trigger(ev.b, ev.a, enter);
                break;
            }
        }
    }
}

void GameSession::update_physics_debug_lines() {
    physics_debug_lines_.clear();
    const bool physics_view = physics_debug_view_ && physics_;
    const bool navigation_view = navigation_debug_view_ && navigation_.active();
    if (!physics_view && !navigation_view) return;
    ENGINE_PROFILE_SCOPE("Physics view lines");
    // Seen from the active camera (the lowest creation order), else from the origin.
    DebugViewParams params;
    std::uint64_t best = ~0ull;
    for (auto [e, c, t, id] : scene_->registry().view<const Camera, const Transform, const EntityId>().each()) {
        (void)e;
        if (c.active && id.order < best) {
            best = id.order;
            const glm::mat4& w = t.world();
            params.eye = glm::vec3(w[3]);
            params.forward = -glm::vec3(w[2]);  // cameras look along -Z
            params.fov_y_radians = glm::radians(c.fov_y_degrees);
        }
    }
    // With both views on, the physics view leaves room for the navigation's lines (a dense level
    // mesh alone can fill the list): about what the graph within 60 m of the eye draws.
    if (navigation_view) params.reserve_lines += 40'000;
    if (physics_view) physics_->collect_debug_lines(physics_debug_lines_, params);
    // The navigation view after the physics lines, in what is left of the same budget.
    if (navigation_view) navigation_.collect_debug_lines(physics_debug_lines_, params.eye);
}

void GameSession::read_scene_wind() {
    // The `wind` component (the first in file order), else environment.wind as the mean wind.
    wind_ = wind::WindDesc{};
    wind_phase_ = wind::WindPhase{};
    std::uint64_t first = ~0ull;
    bool found = false;
    for (auto [e, w, id] : scene_->registry().view<const Wind, const EntityId>().each()) {
        (void)e;
        if (id.order >= first) continue;
        first = id.order;
        wind_ = w.desc;
        found = true;
    }
    if (!found) {
        // A steady wind, as before the wind component (scripts may add gusts with wind.set).
        wind_.gusts = 0.0f;
        wind_.turbulence = 0.0f;
        if (const auto env = scene_->registry().view<const EnvironmentSettings>(); !env.empty()) {
            wind::set_from_velocity(wind_, scene_->registry().get<const EnvironmentSettings>(env.front()).wind);
        }
    }
    scene_wind_found_ = found;
    ocean_follows_wind_ = false;
    if (has_ocean_ && found) {
        for (auto [e, oc] : scene_->registry().view<const Ocean>().each()) {
            (void)e;
            ocean_follows_wind_ = oc.wind_from_scene;
            break;
        }
    }
    apply_wind_to_ocean();
    apply_wind_to_water();
}

void GameSession::read_scene_weather() {
    // The first `clouds` and `weather` components in file order. A weather without a cloud
    // layer gets the default one (its states are mostly about clouds).
    has_clouds_ = has_weather_ = false;
    clouds_desc_ = clouds::CloudsDesc{};
    cloud_drift_ = glm::dvec2(0.0);
    std::uint64_t first = ~0ull;
    for (auto [e, c, id] : scene_->registry().view<const Clouds, const EntityId>().each()) {
        (void)e;
        if (id.order >= first) continue;
        first = id.order;
        clouds_desc_ = c.desc;
        has_clouds_ = true;
    }
    first = ~0ull;
    for (auto [e, w, id] : scene_->registry().view<const Weather, const EntityId>().each()) {
        if (id.order >= first) continue;
        first = id.order;
        weather_.reset(w.desc);
        has_weather_ = true;
        thunder_clip_ = scene_->registry().get<const Weather>(e).thunder;
        thunder_volume_ = scene_->registry().get<const Weather>(e).thunder_volume;
    }
    if (!has_weather_) thunder_clip_.clear();
    thunder_.clear();
    thunder_flashes_ = has_weather_ ? weather_.flash_count() : 0;
    has_clouds_ = has_clouds_ || has_weather_;
    if (has_weather_) update_weather(0.0);  // the starting wind
}

namespace {

// World matrix of an entity from its local transforms (also for a scene that has not updated
// its world matrices yet: a pending scene).
glm::mat4 world_matrix(const Scene& scene, entt::entity e) {
    glm::mat4 world(1.0f);
    for (entt::entity x = e; x != entt::null; x = scene.parent(x)) {
        world = scene.registry().get<const Transform>(x).local_matrix() * world;
    }
    return world;
}

// Reflection probes in the order the renderer gets them (file order), at most the renderer's cap.
std::vector<entt::entity> reflection_probes_of(const Scene& scene) {
    std::vector<std::pair<std::uint64_t, entt::entity>> found;
    for (auto [e, rp, id] : scene.registry().view<const ReflectionProbe, const EntityId>().each()) {
        (void)rp;
        found.emplace_back(id.order, e);
    }
    std::sort(found.begin(), found.end());
    std::vector<entt::entity> out;
    for (const auto& [order, e] : found) {
        if (out.size() >= probes::kMaxReflectionProbes) break;
        out.push_back(e);
    }
    return out;
}

// A mesh that does not move by itself: no dynamic or kinematic body, character or animator on
// it or its parents (light probes trace rays against these).
bool static_geometry(const Scene& scene, entt::entity e) {
    const auto& reg = scene.registry();
    if (reg.all_of<Animator>(e) || reg.all_of<BoneAttachment>(e)) return false;
    for (entt::entity x = e; x != entt::null; x = scene.parent(x)) {
        if (const RigidBody* rb = reg.try_get<RigidBody>(x); rb != nullptr && rb->type != RigidBodyType::Static) return false;
        if (reg.all_of<CharacterController>(x)) return false;
    }
    return true;
}

// mesh_renderer entities with an impostor (README "Impostors", "mesh_renderer entities"): a
// static, visible whole model becomes an instance of a static vegetation layer. The vegetation
// instance is yaw about +Y, a tilt of +Y toward the up axis and a uniform scale
// (vegetation_common.slang vegRotate): the entity's rotation is decomposed that way (an up axis
// tilted more than ~78 degrees cannot be; such an entity stays a regular mesh).
bool impostor_instance(const Scene& scene, entt::entity e, const MeshRenderer& m, vegetation::Instance& out) {
    if (!m.impostor.enabled || !m.visible || m.mesh_index != MeshRenderer::kWholeModel || !m.mesh_name.empty() ||
        !static_geometry(scene, e)) {
        return false;
    }
    const glm::mat4 w = world_matrix(scene, e);
    const glm::vec3 ax(w[0]), ay(w[1]), az(w[2]);
    const float sx = glm::length(ax), sy = glm::length(ay), sz = glm::length(az);
    if (!(sx > 1e-6f && sy > 1e-6f && sz > 1e-6f)) return false;
    const glm::vec3 u = ay / sy;
    if (u.y < 0.2f) return false;
    // Undo the tilt (vegRotateInverse with yaw 0) on the model's +X axis: (cos yaw, 0, -sin yaw).
    const glm::vec3 v = ax / sx;
    const glm::vec3 k(-u.z, 0.0f, u.x);
    const glm::vec3 r = v * u.y + glm::cross(k, v) + k * (glm::dot(k, v) / (1.0f + u.y));
    out.position = glm::vec3(w[3]);
    out.scale = (sx + sy + sz) / 3.0f;
    out.yaw = std::atan2(-r.z, r.x);
    out.tilt_x = u.x / u.y;
    out.tilt_z = u.z / u.y;
    std::uint32_t h = static_cast<std::uint32_t>(entt::to_integral(e)) * 0x9E3779B9u;
    h ^= h >> 15;
    out.seed = h * 0x2C1B3C6Du;
    return true;
}

// The mesh instance (index into `meshes`) an effect's "mesh" emitters sample: the entity named
// by emit_from, else the effect's entity or its nearest ancestor with a mesh_renderer. The
// first instance of that entity; the emitter's "mesh" key picks a glTF mesh of its model.
std::uint32_t effect_emit_mesh(const Scene& scene, const fx::EffectDesc& effect, const Particles& pc, entt::entity e,
                               std::span<const RenderMeshInstance> meshes) {
    const bool uses_mesh = std::any_of(effect.emitters.begin(), effect.emitters.end(), [](const fx::EmitterDesc& d) {
        return d.shape.type == fx::EmitterShape::Mesh;
    });
    if (!uses_mesh) return ~0u;
    const auto& reg = scene.registry();
    entt::entity source = pc.emit_from.empty() ? e : scene.find(pc.emit_from);
    if (pc.emit_from.empty()) {
        while (source != entt::null && !reg.all_of<MeshRenderer>(source)) source = scene.parent(source);
    }
    if (source == entt::null) return ~0u;
    const auto id = static_cast<std::uint32_t>(entt::to_integral(source));
    for (std::size_t i = 0; i < meshes.size(); ++i) {
        if (meshes[i].entity == id) return static_cast<std::uint32_t>(i);
    }
    return ~0u;
}

}  // namespace

std::vector<GameSession::LightmapInstance> GameSession::lightmap_instances() const {
    std::vector<LightmapInstance> out;
    const auto& reg = scene_->registry();
    for (auto [e, m, t, id] : reg.view<const MeshRenderer, const Transform, const EntityId>().each()) {
        if (!m.visible) continue;
        if (!static_geometry(*scene_, e)) continue;
        out.push_back({id.value, normalize_game_path(m.model), t.world(),
                       m.mesh_index == MeshRenderer::kWholeModel ? -1 : m.mesh_index, m.mesh_name});
    }
    // File order, so a bake packs the same way every time.
    std::sort(out.begin(), out.end(), [&](const LightmapInstance& a, const LightmapInstance& b) {
        const entt::entity ea = scene_->find(a.entity), eb = scene_->find(b.entity);
        return reg.get<const EntityId>(ea).order < reg.get<const EntityId>(eb).order;
    });
    return out;
}

GameSession::LightmapTerrain GameSession::lightmap_terrain() const {
    LightmapTerrain out;
    const SceneTerrain::Build* t = terrain_.active();
    if (t == nullptr || !t->heights) return out;
    const entt::entity e = scene_->find(t->entity);
    if (e == entt::null || !scene_->registry().all_of<Terrain>(e)) return out;
    out.entity = t->entity;
    out.heights = t->heights;
    out.origin = SceneTerrain::origin_of(*scene_, e, t->heights->size);
    return out;
}

const lightmap::LightmapSettings* GameSession::lightmap_settings() const {
    for (auto [e, l, id] : scene_->registry().view<const Lightmaps, const EntityId>().each()) {
        (void)e;
        (void)id;
        return &l.settings;
    }
    return nullptr;
}

std::string GameSession::lightmap_folder() const {
    const lightmap::LightmapSettings* s = lightmap_settings();
    if (s != nullptr && !s->path.empty()) return normalize_game_path(s->path);
    return "baked/" + std::filesystem::path(scene_path_).stem().string();
}

void GameSession::read_scene_exposure() {
    exposure_control_ = exposure::ExposureControl{};
    exposure_feedback_ = exposure::ExposureFeedback{};
    scene_auto_exposure_ = true;
    if (const auto env = scene_->registry().view<const EnvironmentSettings>(); !env.empty()) {
        scene_auto_exposure_ = scene_->registry().get<const EnvironmentSettings>(env.front()).auto_exposure.enabled;
    }
}

void GameSession::read_scene_probes() {
    probe_control_ = probes::ProbeControl{};
    has_light_probes_ = !scene_->registry().view<const LightProbes>().empty();
    reflection_probe_entities_ = reflection_probes_of(*scene_);
}

void GameSession::update_weather(double dt) {
    fog_cover_.update(static_cast<float>(dt));
    if (has_weather_) {
        weather_.update(dt);
        if (weather_.drive_wind()) {
            wind_.speed = weather_.value(weather::Param::WindSpeed);
            wind_.gusts = weather_.value(weather::Param::Gusts);
            wind_.turbulence = weather_.value(weather::Param::Turbulence);
        }
    }
    if (has_clouds_) {
        // The field drifts with the mean wind (faster aloft), wrapped where the noise repeats.
        const glm::vec3 v = wind::mean_velocity(wind_) * clouds_desc_.speed;
        const double period = clouds::kTilePeriod * std::clamp(static_cast<double>(clouds_desc_.size), 0.25, 4.0);
        cloud_drift_ += glm::dvec2(v.x, v.z) * dt;
        cloud_drift_ = cloud_drift_ - glm::round(cloud_drift_ / period) * period;  // within +-period / 2
    }
}

void GameSession::apply_wind_to_ocean() {
    if (!ocean_follows_wind_ || !has_ocean_) return;
    ocean::WaveDesc w = ocean_.waves();
    w.wind_speed = std::clamp(wind_.speed, 0.0f, 40.0f);
    w.wind_direction = wind_.direction;
    if (w != ocean_.waves()) ocean_.configure(w, ocean_.sea_level());
}

void GameSession::apply_wind_to_water() {
    // Like the ocean: only a scene `wind` component is followed (environment.wind alone keeps the
    // water's own detail-wave wind). water.set_wind stops following.
    if (!has_water_ || !water_control_.wind_from_scene || !scene_wind_found_) return;
    water_control_.waves.wind_speed = std::clamp(wind_.speed, 0.0f, 40.0f);
    water_control_.waves.wind_direction = wind_.direction;
}

bool GameSession::prepare_vegetation() {
    const Scene& scene = *pending_->scene;
    const SceneTerrain::Build* t = terrain_.prepared();
    vegetation::WaterLine water;
    glm::vec3 origin(0.0f);
    terrain::TerrainMaterial material;
    std::uint64_t first = ~0ull;
    for (auto [e, tc, id] : scene.registry().view<const Terrain, const EntityId>().each()) {
        if (id.order >= first || t == nullptr) continue;
        first = id.order;
        origin = SceneTerrain::origin_of(scene, e, t->heights->size);
        material = tc.desc.material;
        water.beach_height = tc.desc.material.beach_height;
    }
    first = ~0ull;
    for (auto [e, oc, id] : scene.registry().view<const Ocean, const EntityId>().each()) {
        (void)oc;
        if (id.order >= first) continue;
        first = id.order;
        glm::mat4 world(1.0f);
        for (entt::entity x = e; x != entt::null; x = scene.parent(x)) {
            world = scene.registry().get<Transform>(x).local_matrix() * world;
        }
        water.has_sea = true;
        water.sea_level = world[3].y;
    }
    // The other terrains (several terrains): the layers are scattered on each of them too.
    std::vector<SceneVegetation::Ground> more;
    for (const SceneTerrain::Build* extra : terrain_.prepared_all()) {
        if (extra == nullptr || extra == t) continue;
        const entt::entity e = scene.find(extra->entity);
        if (e == entt::null || !scene.registry().all_of<Terrain>(e)) continue;
        const Terrain& tc = scene.registry().get<const Terrain>(e);
        SceneVegetation::Ground& g = more.emplace_back();
        g.heights = extra->heights;
        g.version = extra->version;
        g.material = tc.desc.material;
        g.origin = SceneTerrain::origin_of(scene, e, extra->heights->size);
        g.beach_height = tc.desc.material.beach_height;
    }
    // mesh_renderer entities with an impostor: static layers, one per model and settings (file order).
    std::vector<SceneVegetation::StaticLayer> statics;
    {
        std::vector<std::pair<std::uint64_t, entt::entity>> found;
        for (auto [e, m, id] : scene.registry().view<const MeshRenderer, const EntityId>().each()) {
            if (m.impostor.enabled) found.emplace_back(id.order, e);
        }
        std::sort(found.begin(), found.end());
        for (const auto& [order, e] : found) {
            (void)order;
            const MeshRenderer& m = scene.registry().get<const MeshRenderer>(e);
            vegetation::Instance in;
            if (!impostor_instance(scene, e, m, in)) {
                ENGINE_LOG_WARN("Entity \"{}\": mesh_renderer.impostor needs a visible, static, whole model standing "
                                "within ~78 degrees of upright; it is drawn as a regular mesh",
                                scene.id_of(e));
                continue;
            }
            const std::string model = normalize_game_path(m.model);
            auto it = std::find_if(statics.begin(), statics.end(), [&](const SceneVegetation::StaticLayer& l) {
                return l.layer.model == model && l.layer.impostor == m.impostor && l.layer.casts_shadows == m.casts_shadows;
            });
            if (it == statics.end()) {
                SceneVegetation::StaticLayer& l = statics.emplace_back();
                l.layer.name = "mesh_renderer " + model;
                l.layer.model = model;
                l.layer.impostor = m.impostor;
                l.layer.casts_shadows = m.casts_shadows;
                l.layer.sway = 0.0f;  // buildings, rocks, props: no wind
                l.layer.sink = 0.0f;
                it = statics.end() - 1;
            }
            it->instances.push_back(in);
            it->entities.push_back(static_cast<std::uint32_t>(entt::to_integral(e)));
        }
    }
    // mesh_renderer entities with foliage (README "Vegetation", "Foliage on meshes"): their model's
    // triangles, once the model has loaded (file order).
    std::vector<SceneVegetation::MeshHost> hosts;
    {
        std::vector<std::pair<std::uint64_t, entt::entity>> found;
        for (auto [e, f, id] : scene.registry().view<const Foliage, const EntityId>().each()) {
            if (!f.desc.layers.empty()) found.emplace_back(id.order, e);
        }
        std::sort(found.begin(), found.end());
        for (const auto& [order, e] : found) {
            (void)order;
            const MeshRenderer* m = scene.registry().try_get<MeshRenderer>(e);
            const AssetSlot* slot = m != nullptr ? assets_.model(m->handle) : nullptr;
            if (m == nullptr || !m->handle.valid()) {
                ENGINE_LOG_WARN("Entity \"{}\": foliage needs a mesh_renderer with a model on the same entity; no foliage",
                                scene.id_of(e));
                continue;
            }
            if (slot == nullptr || !slot->settled()) return false;  // the model is still loading
            if (slot->version == 0) continue;                         // failed: the mesh_renderer reports it
            SceneVegetation::MeshHost& h = hosts.emplace_back();
            h.entity = static_cast<std::uint32_t>(entt::to_integral(e));
            h.model = slot->path;
            h.model_version = slot->version;
            h.file = slot->absolute;
            h.data = slot->model;
            h.mesh_index = m->mesh_index;
            h.mesh_name = m->mesh_name;
            h.world = world_matrix(scene, e);
            h.desc = scene.registry().get<const Foliage>(e).desc;
        }
    }
    return vegetation_.prepare(scene, t != nullptr ? t->heights : nullptr, t != nullptr ? t->version : 0, material, origin,
                               water, desc_.jobs, std::move(more), std::move(statics), std::move(hosts));
}

void GameSession::acquire_effects(Scene& scene, std::string_view file, std::vector<EffectHandle>& preload) {
    std::string error;
    for (auto [e, pc] : scene.registry().view<Particles>().each()) {
        if (pc.handle.valid()) continue;
        pc.handle = assets_.acquire_effect(pc.effect, error);
        if (!pc.handle.valid()) {
            ENGINE_LOG_ERROR("{}: entity \"{}\": particles.effect: {}; the effect is not drawn", file, scene.id_of(e),
                             error);
        }
    }
    for (const std::string& ref : scene.preload_effects) {
        const EffectHandle h = assets_.acquire_effect(ref, error);
        if (h.valid()) {
            preload.push_back(h);
        } else {
            ENGINE_LOG_ERROR("{}: preload_effects: \"{}\": {}", file, ref, error);
        }
    }
    // A scene with weather rains and snows with the built-in effects: loaded with it.
    if (!scene.registry().view<const Weather>().empty()) {
        for (std::string_view ref : {kWeatherRain, kWeatherSnow}) {
            const EffectHandle h = assets_.acquire_effect(ref, error);
            if (h.valid()) {
                preload.push_back(h);
            } else {
                ENGINE_LOG_ERROR("{}: weather: \"{}\": {}", file, ref, error);
            }
        }
    }
}

void GameSession::release_effects(Scene& scene, std::vector<EffectHandle>& preload) {
    for (auto [e, pc] : scene.registry().view<Particles>().each()) {
        (void)e;
        assets_.release_effect(pc.handle);
        pc.handle = {};
    }
    for (EffectHandle h : preload) assets_.release_effect(h);
    preload.clear();
}

std::vector<EffectHandle> GameSession::effects_of(const Scene& scene, const std::vector<EffectHandle>& preload) const {
    std::vector<EffectHandle> out = preload;
    for (auto [e, pc] : scene.registry().view<const Particles>().each()) {
        (void)e;
        if (pc.handle.valid() && std::find(out.begin(), out.end(), pc.handle) == out.end()) out.push_back(pc.handle);
    }
    return out;
}

std::shared_ptr<const fx::EffectDesc> GameSession::effect_desc(EffectHandle h, Particles::LoopOverride loop) const {
    const AssetSlot* slot = assets_.effect(h);
    if (slot == nullptr || !slot->effect) return nullptr;
    if (loop == Particles::LoopOverride::Effect) return slot->effect;
    for (const EffectVariant& v : effect_variants_) {
        if (v.slot == h.index && v.version == slot->version && v.loop == loop) return v.desc;
    }
    if (effect_variants_.size() >= 64) effect_variants_.erase(effect_variants_.begin());  // old versions
    effect_variants_.push_back({h.index, slot->version, loop,
                                std::make_shared<const fx::EffectDesc>(
                                    fx::with_loop_override(*slot->effect, loop == Particles::LoopOverride::On))});
    return effect_variants_.back().desc;
}

namespace {

// Ids of an effect in SceneRenderAssets::effects: the asset slot, plus the loop override in the
// top byte (0 = the effect's own looping, 1 = forced on, 2 = forced off).
fx::EffectId render_effect_id(std::uint32_t slot, Particles::LoopOverride loop) {
    return slot | (static_cast<std::uint32_t>(loop) << 24);
}

struct LoopKinds {
    bool loops = false;     // some emitter loops
    bool one_shot = false;  // some emitter does not
};

LoopKinds loop_kinds(const fx::EffectDesc& d) {
    LoopKinds k;
    for (const fx::EmitterDesc& e : d.emitters) (e.spawn.loop ? k.loops : k.one_shot) = true;
    return k;
}

// The override that changes something; the others use the effect's own entry.
Particles::LoopOverride effective_loop(const fx::EffectDesc& d, Particles::LoopOverride requested) {
    const LoopKinds k = loop_kinds(d);
    if (requested == Particles::LoopOverride::On && !k.one_shot) return Particles::LoopOverride::Effect;
    if (requested == Particles::LoopOverride::Off && !k.loops) return Particles::LoopOverride::Effect;
    return requested;
}

float longest_particle_life(const fx::EffectDesc& d) {
    float t = 0.0f;
    for (const fx::EmitterDesc& e : d.emitters) {
        t = std::max(t, e.render.mode == fx::RenderMode::Ribbon ? e.ribbon.lifetime : e.motion.lifetime_max);
    }
    return t;
}

}  // namespace

void GameSession::update_effects(double dt) {
    auto& reg = scene_->registry();
    for (auto [e, pc] : reg.view<Particles>().each()) {
        if (pc.playing) {
            pc.age += static_cast<float>(dt);
        } else {
            pc.idle_time += static_cast<float>(dt);
        }
        if (!pc.auto_destroy || !scene_->alive(e)) continue;
        const std::shared_ptr<const fx::EffectDesc> desc = effect_desc(pc.handle, pc.loop);
        if (!desc) {  // the effect failed to load: nothing to wait for
            scene_->destroy(e);
            continue;
        }
        // A one-shot is done after its last spawn and the longest particle life; a stopped
        // effect when the particles it already made have died.
        if (pc.playing ? pc.age > fx::effect_total_duration(*desc) + 0.1f
                       : pc.idle_time > longest_particle_life(*desc) + 0.1f) {
            scene_->destroy(e);
        }
    }
}

void GameSession::acquire_assets(Scene& scene, entt::entity e, std::string_view file) {
    if (Particles* pc = scene.registry().try_get<Particles>(e); pc != nullptr && !pc->handle.valid() && file == "scene.spawn") {
        // During play: only effects the scene loaded (no loading mid-frame).
        pc->handle = assets_.find_effect(pc->effect);
        if (pc->handle.valid()) {
            assets_.add_reference(pc->handle);
        } else {
            ENGINE_LOG_ERROR("scene.spawn: entity \"{}\": particles.effect \"{}\" is not loaded by the scene; list it "
                             "in the scene file's \"preload_effects\"",
                             scene.id_of(e), pc->effect);
        }
    }
    if (Animator* a = scene.registry().try_get<Animator>(e); a != nullptr && !a->state_machine.empty() &&
                                                             !a->graph_handle.valid()) {
        std::string error;
        if (file == "scene.spawn") {
            // During play: only state machines the scene loaded (no loading mid-frame).
            a->graph_handle = assets_.find_animation_graph(a->state_machine);
            if (a->graph_handle.valid()) {
                assets_.add_reference(a->graph_handle);
            } else {
                ENGINE_LOG_ERROR("scene.spawn: entity \"{}\": animator.state_machine \"{}\" is not used by the scene "
                                 "file; state machines load with the scene, so give a scene entity an animator that "
                                 "uses it",
                                 scene.id_of(e), a->state_machine);
            }
        } else {
            a->graph_handle = assets_.acquire_animation_graph(a->state_machine, error);
            if (!a->graph_handle.valid()) {
                ENGINE_LOG_ERROR("{}: entity \"{}\": animator.state_machine: {}", file, scene.id_of(e), error);
            }
        }
    }
    MeshRenderer* m = scene.registry().try_get<MeshRenderer>(e);
    if (m == nullptr || m->handle.valid()) return;
    std::string error;
    if (file == "scene.spawn") {
        // During play: only models the scene already uses (no loading mid-frame).
        m->handle = assets_.find_model(m->model);
        if (m->handle.valid()) {
            assets_.add_reference(m->handle);
        } else {
            ENGINE_LOG_ERROR("scene.spawn: entity \"{}\": mesh_renderer.model \"{}\" is not used by the scene file; "
                             "models load with the scene, so add an entity that uses it to the scene (it may be "
                             "hidden with \"visible\": false)",
                             scene.id_of(e), m->model);
        }
        return;
    }
    m->handle = assets_.acquire_model(m->model, error);
    if (!m->handle.valid()) {
        ENGINE_LOG_ERROR("{}: entity \"{}\": mesh_renderer.model: {}; the entity is not drawn", file, scene.id_of(e),
                         error);
    }
}

void GameSession::acquire_assets(Scene& scene, std::string_view file) {
    for (auto e : scene.registry().view<MeshRenderer>()) acquire_assets(scene, e, file);
    // Vegetation layers' models load with the scene like mesh_renderer models.
    for (auto [e, v] : scene.registry().view<Vegetation>().each()) {
        v.models.resize(v.desc.layers.size());
        for (std::size_t i = 0; i < v.desc.layers.size(); ++i) {
            if (v.models[i].valid()) continue;
            std::string error;
            v.models[i] = assets_.acquire_model(v.desc.layers[i].model, error);
            if (!v.models[i].valid()) {
                ENGINE_LOG_ERROR("{}: entity \"{}\": vegetation layer \"{}\": model: {}; the layer is not drawn", file,
                                 scene.id_of(e), v.desc.layers[i].name, error);
            }
        }
    }
    for (auto [e, f] : scene.registry().view<Foliage>().each()) {
        f.models.resize(f.desc.layers.size());
        for (std::size_t i = 0; i < f.desc.layers.size(); ++i) {
            if (f.models[i].valid()) continue;
            std::string error;
            f.models[i] = assets_.acquire_model(f.desc.layers[i].model, error);
            if (!f.models[i].valid()) {
                ENGINE_LOG_ERROR("{}: entity \"{}\": foliage layer \"{}\": model: {}; the layer is not drawn", file,
                                 scene.id_of(e), f.desc.layers[i].name, error);
            }
        }
    }
}

void GameSession::release_assets(Scene& scene) {
    for (auto [e, m] : scene.registry().view<MeshRenderer>().each()) {
        (void)e;
        assets_.release_model(m.handle);
        m.handle = {};
    }
    for (auto [e, v] : scene.registry().view<Vegetation>().each()) {
        (void)e;
        for (ModelHandle& h : v.models) {
            assets_.release_model(h);
            h = {};
        }
    }
    for (auto [e, f] : scene.registry().view<Foliage>().each()) {
        (void)e;
        for (ModelHandle& h : f.models) {
            assets_.release_model(h);
            h = {};
        }
    }
    for (auto [e, a] : scene.registry().view<Animator>().each()) {
        (void)e;
        assets_.release_animation_graph(a.graph_handle);
        a.graph_handle = {};
    }
}

EnvironmentHandle GameSession::acquire_environment(const Scene& scene, std::string_view file) {
    std::string hdri;
    float rotation = 0.0f;
    if (const auto env = scene.registry().view<const EnvironmentSettings>(); !env.empty()) {
        const EnvironmentSettings& e = scene.registry().get<const EnvironmentSettings>(env.front());
        hdri = e.hdri;
        rotation = e.rotation_degrees;
    }
    std::string error;
    EnvironmentHandle h = assets_.acquire_environment(hdri, rotation, error);
    if (!h.valid()) {
        ENGINE_LOG_WARN("{}: environment.hdri: {}; using the built-in sky", file, error);
        h = assets_.acquire_environment({}, rotation, error);
    }
    return h;
}

std::vector<AnimationGraphHandle> GameSession::pending_graphs() const {
    std::vector<AnimationGraphHandle> out;
    if (!pending_) return out;
    for (auto [e, a] : pending_->scene->registry().view<const Animator>().each()) {
        (void)e;
        if (a.graph_handle.valid()) out.push_back(a.graph_handle);
    }
    return out;
}

bool GameSession::pending_sounds_settled() const {
    if (!pending_) return true;
    std::vector<audio::ClipHandle> clips;
    audio::SceneAudio::clips_of(*pending_->scene, pending_->preload_sounds, clips);
    return audio_.settled(clips);
}

std::vector<ModelHandle> GameSession::pending_models() const {
    std::vector<ModelHandle> out;
    if (!pending_) return out;
    for (auto [e, m] : pending_->scene->registry().view<const MeshRenderer>().each()) {
        (void)e;
        if (m.handle.valid()) out.push_back(m.handle);
    }
    for (auto [e, v] : pending_->scene->registry().view<const Vegetation>().each()) {
        (void)e;
        for (ModelHandle h : v.models) {
            if (h.valid()) out.push_back(h);
        }
    }
    for (auto [e, f] : pending_->scene->registry().view<const Foliage>().each()) {
        (void)e;
        for (ModelHandle h : f.models) {
            if (h.valid()) out.push_back(h);
        }
    }
    return out;
}

bool GameSession::begin_load(const std::string& path, PropertyValue data) {
    ENGINE_PROFILE_FUNCTION();
    const std::int64_t start = Clock::now_ns();
    const std::string rel = normalize_game_path(path);
    std::filesystem::path file;
    std::string error;
    if (!resolve_game_path(desc_.game_folder, rel, file, error)) {
        ENGINE_LOG_ERROR("Scene {}: {}", rel, error);
        return false;
    }
    SceneLoadResult result = load_scene_file(file, rel);
    for (const auto& w : result.warnings) ENGINE_LOG_WARN("{}", w);
    for (const auto& e : result.errors) ENGINE_LOG_ERROR("{}", e);
    if (!result.ok()) {
        ENGINE_LOG_ERROR("Scene {} was not loaded", rel);
        return false;
    }
    // A newer request replaces a pending one. New references first, so assets both
    // requests use are not cancelled.
    auto next = std::make_unique<Pending>();
    next->path = rel;
    next->scene = std::move(result.scene);
    next->data = std::move(data);
    next->start_ns = start;
    next->error_count = result.errors.size();
    acquire_assets(*next->scene, rel);
    acquire_effects(*next->scene, rel, next->preload_effects);
    next->environment = acquire_environment(*next->scene, rel);
    next->preload_sounds = scene_audio_.acquire(*next->scene, rel);
    if (audio_.initialized()) {
        // The weather's thunder loads with the scene (released with its other preloaded sounds).
        for (auto [e, w] : next->scene->registry().view<const Weather>().each()) {
            (void)e;
            if (w.thunder.empty()) continue;
            std::string error;
            const audio::ClipHandle h = audio_.acquire_clip(w.thunder, false, error);
            if (h.valid()) {
                next->preload_sounds.push_back(h);
            } else {
                ENGINE_LOG_ERROR("{}: weather.thunder: \"{}\": {}; no thunder", rel, w.thunder, error);
            }
        }
    }
    drop_pending();
    pending_ = std::move(next);
    ENGINE_LOG_INFO("Scene {} parsed in {:.2f} ms; loading {} assets in the background", rel,
                    ns_to_ms(Clock::now_ns() - start), assets_.loads_in_flight());
    return true;
}

void GameSession::drop_pending() {
    if (!pending_) return;
    if (pending_->uploading) ++serial_;  // the renderer's upload of it is stale
    release_assets(*pending_->scene);
    release_effects(*pending_->scene, pending_->preload_effects);
    scene_audio_.release(*pending_->scene, pending_->preload_sounds);
    assets_.release_environment(pending_->environment);
    terrain_.clear();
    vegetation_.clear();
    lightmaps_.clear();
    destruction_.clear_prepared(assets_);
    pending_.reset();
    assets_.collect_unused();  // cancels loads nobody needs any more
}

void GameSession::activate_pending() {
    ENGINE_PROFILE_FUNCTION();
    std::unique_ptr<Pending> p = std::move(pending_);
    const bool uploaded = p->uploading;
    scripts_.shutdown();  // on_destroy for the old scene's instances
    scene_audio_.stop(*scene_);  // the old scene's sounds (clips the new scene uses stay loaded)
    vegetation_damage_.stop();   // before the world goes
    trunk_pool_.stop(nullptr);   // the bodies go with the world
    navigation_.stop();          // it queries the world while it builds
    physics_.reset();
    terrain_.activate();  // the pending scene's terrain (nothing uses the old one any more)
    vegetation_.activate();
    vegetation_masks_.clear();  // the old scene's script masks
    vegetation_dirty_ = false;
    impostor_entities_.clear();  // drawn by the vegetation's static layers, not as meshes
    if (const SceneVegetation::Build* v = vegetation_.active()) {
        for (const SceneVegetation::StaticLayer& l : v->statics) {
            impostor_entities_.insert(impostor_entities_.end(), l.entities.begin(), l.entities.end());
        }
        std::sort(impostor_entities_.begin(), impostor_entities_.end());
    }
    destruction_.activate(assets_);
    release_assets(*scene_);
    release_effects(*scene_, preload_effects_);
    assets_.release_environment(environment_);
    assets_.collect_unused();

    scene_ = std::move(p->scene);
    preload_effects_ = std::move(p->preload_effects);
    environment_ = p->environment;
    scene_path_ = p->path;
    scene_data_ = std::move(p->data);
    lightmaps_.activate(*scene_);
    lightmap_control_ = lightmap::LightmapControl{};
    time_.elapsed = 0.0;
    time_.frame = 0;
    start_physics();
    animation_.start(*scene_, assets_);
    scene_audio_.start(*scene_, std::move(p->preload_sounds));
    start_scripts();
    started_ = true;
    requested_versions_ = uploaded ? std::move(p->versions) : asset_versions(*scene_, environment_, preload_effects_);
    ENGINE_LOG_INFO("Scene {} active {:.1f} ms after the request: {} entities, {} models ({} assets alive, {:.1f} MB "
                    "decoded data waiting for upload), {} scripts{}",
                    scene_path_, ns_to_ms(Clock::now_ns() - p->start_ns), scene_->entity_count(),
                    assets_.live_model_count(), assets_.live_count(),
                    static_cast<double>(assets_.cpu_bytes()) / (1024.0 * 1024.0),
                    scene_->registry().view<const Script>().size(),
                    p->error_count == 0 ? "" : std::format(" ({} errors above)", p->error_count));
}

bool GameSession::load_scene(const std::string& path, PropertyValue data) {
    if (!begin_load(path, std::move(data))) return false;
    assets_.wait_all();
    while (!collision_meshes_.prepare(*pending_->scene, assets_, desc_.jobs)) collision_meshes_.wait();
    while (!terrain_.prepare(*pending_->scene, desc_.game_folder, desc_.jobs)) terrain_.wait();
    while (!prepare_vegetation()) vegetation_.wait();
    while (!lightmaps_.prepare(*pending_->scene, pending_->path, desc_.game_folder, desc_.jobs)) lightmaps_.wait();
    while (!destruction_.prepare(*pending_->scene, assets_, desc_.jobs)) destruction_.wait();
    assets_.wait_all();  // effects the destructible entities use
    audio_.wait_for_loads();
    activate_pending();
    return true;
}

void GameSession::request_scene(const std::string& path, PropertyValue data) {
    requested_scene_ = path;
    requested_data_ = std::move(data);
}

float GameSession::load_progress() const {
    if (!pending_) return requested_scene_.empty() ? 1.0f : 0.0f;
    // Parsing counts as done; the rest is the assets' own progress.
    return assets_.progress(pending_models(), std::span(&pending_->environment, 1),
                            effects_of(*pending_->scene, pending_->preload_effects), pending_graphs());
}

const std::string& GameSession::loading_path() const {
    static const std::string kNone;
    if (!requested_scene_.empty()) return requested_scene_;
    return pending_ ? pending_->path : kNone;
}

void GameSession::handle_file_changes() {
    changed_files_.clear();
    if (watcher_.poll(changed_files_)) {
        for (const auto& abs : changed_files_) {
            const std::string rel = abs.lexically_relative(desc_.game_folder).generic_string();
            if (rel.starts_with("animations/") && rel.ends_with(".json")) {
                // Animators bind the new version once it has loaded (SceneAnimation::update).
                const std::size_t n = assets_.reload_animation_graphs();
                ENGINE_LOG_INFO("Hot reload: {} changed; reloading {} animation state machine{} in the background", rel, n,
                                n == 1 ? "" : "s");
            } else if (rel.starts_with("effects/") &&
                       (rel.ends_with(".json") || rel.ends_with(".png") || rel.ends_with(".ktx2"))) {
                // An effect file may extend another one, or use a flipbook image: reload every
                // effect in use (the images are decoded again with them).
                const std::size_t n = assets_.reload_effects();
                ENGINE_LOG_INFO("Hot reload: {} changed; reloading {} effect{} in the background", rel, n, n == 1 ? "" : "s");
            } else if (rel.ends_with(".lua")) {
                const std::size_t n = scripts_.reload_script(rel);
                ENGINE_LOG_INFO("Hot reload: {} changed; {} script instance{} reloaded", rel, n, n == 1 ? "" : "s");
            } else if (rel == scene_path_) {
                reload_scene_ = true;
            } else {
                ENGINE_LOG_DEBUG("Hot reload: {} changed (not the current scene)", rel);
            }
        }
    }
    changed_files_.clear();
    if (asset_watcher_.poll(changed_files_)) {
        std::vector<std::string> targets;
        for (const auto& abs : changed_files_) {
            const std::string rel = abs.lexically_relative(desc_.game_folder).generic_string();
            if (audio_.reload(rel)) {
                ENGINE_LOG_INFO("Hot reload: {} changed; reloading the sound in the background", rel);
                continue;
            }
            if (assets_.reload(rel)) {
                ENGINE_LOG_INFO("Hot reload: {} changed; reloading it in the background", rel);
                continue;
            }
            if (effects_use_image(rel)) {
                // A custom flipbook of an effect: the effects decode their images again.
                const std::size_t n = assets_.reload_effects();
                ENGINE_LOG_INFO("Hot reload: {} changed; reloading {} effect{} in the background", rel, n, n == 1 ? "" : "s");
                continue;
            }
            // A texture or .bin next to a glTF file: reload the models of that folder.
            targets.clear();
            assets_.find_in_folder(std::filesystem::path(rel).parent_path().generic_string(), targets);
            for (const std::string& t : targets) {
                if (assets_.reload(t)) ENGINE_LOG_INFO("Hot reload: {} changed; reloading {} in the background", rel, t);
            }
        }
    }
}

std::span<const RenderOceanWake> GameSession::ocean_wake_sources(const glm::vec3& eye) const {
    // Floating bodies and characters at the waterline near the camera push the ocean's local
    // wave simulation (the renderer keeps those within its 64 m grid).
    std::size_t n = 0;
    const auto& reg = scene_->registry();
    const ScenePhysics* physics = physics_.get();
    auto add = [&](const glm::vec3& p, float radius, const glm::vec3& v) {
        if (n == ocean_wakes_.size()) return;
        const glm::vec2 d(p.x - eye.x, p.z - eye.z);
        if (glm::dot(d, d) > 40.0f * 40.0f) return;
        const float surface = ocean_.height(p.x, p.z);
        if (std::abs(p.y - surface) > radius + 0.3f) return;  // not touching the water
        ocean_wakes_[n++] = RenderOceanWake{glm::vec3(p.x, surface, p.z), radius, v, 1.0f};
    };
    for (auto [e, b, c, pb, t] : reg.view<const Buoyancy, const Collider, const PhysicsBody, const Transform>().each()) {
        (void)e;
        (void)b;
        const glm::mat4 w = t.world();
        const float scale = std::max({glm::length(glm::vec3(w[0])), glm::length(glm::vec3(w[1])), glm::length(glm::vec3(w[2]))});
        const float radius = c.shape == ColliderShape::Box ? 0.5f * std::max(c.size.x, c.size.z) * scale : c.radius * scale;
        glm::vec3 v(0.0f);
        if (physics != nullptr && physics->world().valid(pb.body)) v = physics->world().linear_velocity(pb.body);
        add(glm::vec3(w[3]), std::max(radius, 0.2f), v);
    }
    for (auto [e, cc, pb, t] : reg.view<const CharacterController, const PhysicsBody, const Transform>().each()) {
        (void)e;
        glm::vec3 v(0.0f);
        if (physics != nullptr && pb.character.valid()) v = physics->world().character_velocity(pb.character);
        const glm::vec3 feet = t.world_position();
        const float surface = ocean_.height(feet.x, feet.z);
        if (feet.y > surface || feet.y + cc.height < surface) continue;  // wading: the waterline crosses the body
        add(glm::vec3(feet.x, surface, feet.z), cc.radius * 1.3f, v);
    }
    return {ocean_wakes_.data(), n};
}

std::span<const RenderOceanWake> GameSession::water_wake_sources(const glm::vec3& eye) const {
    if (!has_water_) return {};
    // Script ripples first (they are few and asked for), then floating bodies and wading
    // characters within 40 m of the camera. With more than fit (a thousand paper boats) the
    // nearest are kept: a new one replaces the farthest kept body.
    constexpr float kReach = 40.0f;
    std::size_t n = 0;
    const double now = time_.elapsed;
    for (const water::WaterRipple& r : water_control_.ripples) {
        const double age = now - r.time;
        if (age < 0.0 || age >= water::kRippleSeconds) continue;
        const water::WaterSample s = water_.sample(r.position.x, r.position.y);
        if (!s.wet) continue;
        const float fade = static_cast<float>(1.0 - age / water::kRippleSeconds);
        water_wakes_[n++] = RenderOceanWake{glm::vec3(r.position.x, s.height, r.position.y), r.radius, glm::vec3(0.0f),
                                           r.strength * fade};
    }
    const std::size_t first_body = n;
    std::array<float, std::tuple_size_v<decltype(water_wakes_)>> distance2{};
    auto add = [&](const glm::vec3& p, float radius, const glm::vec3& v, bool character) {
        const glm::vec2 d(p.x - eye.x, p.z - eye.z);
        const float d2 = glm::dot(d, d);
        if (d2 > kReach * kReach) return;
        const water::WaterSample s = water_.sample(p.x, p.z);
        if (!s.wet) return;
        if (!character && std::abs(p.y - s.height) > radius + 0.3f) return;  // not touching the water
        std::size_t slot = n;
        if (n == water_wakes_.size()) {
            slot = first_body;
            for (std::size_t k = first_body + 1; k < n; ++k) {
                if (distance2[k] > distance2[slot]) slot = k;
            }
            if (distance2[slot] <= d2) return;
        } else {
            ++n;
        }
        // Relative to the water: a body drifting with the current makes no wake (and no foam).
        const glm::vec3 through = v - glm::vec3(s.velocity.x, 0.0f, s.velocity.y);
        water_wakes_[slot] = RenderOceanWake{glm::vec3(p.x, s.height, p.z), radius, through, 1.0f};
        distance2[slot] = d2;
    };
    const auto& reg = scene_->registry();
    const ScenePhysics* physics = physics_.get();
    for (auto [e, b, c, pb, t] : reg.view<const Buoyancy, const Collider, const PhysicsBody, const Transform>().each()) {
        (void)e;
        (void)b;
        const glm::mat4 w = t.world();
        const float scale = std::max({glm::length(glm::vec3(w[0])), glm::length(glm::vec3(w[1])), glm::length(glm::vec3(w[2]))});
        const float radius = c.shape == ColliderShape::Box ? 0.5f * std::max(c.size.x, c.size.z) * scale : c.radius * scale;
        glm::vec3 v(0.0f);
        if (physics != nullptr && physics->world().valid(pb.body)) v = physics->world().linear_velocity(pb.body);
        add(glm::vec3(w[3]), std::max(radius, 0.2f), v, false);
    }
    for (auto [e, cc, pb, t] : reg.view<const CharacterController, const PhysicsBody, const Transform>().each()) {
        (void)e;
        const glm::vec3 feet = t.world_position();
        const water::WaterSample s = water_.sample(feet.x, feet.z);
        if (!s.wet || feet.y > s.height || feet.y + cc.height < s.height) continue;  // wading: the waterline crosses the body
        glm::vec3 v(0.0f);
        if (physics != nullptr && pb.character.valid()) v = physics->world().character_velocity(pb.character);
        add(glm::vec3(feet.x, s.height, feet.z), cc.radius * 1.3f, v, true);
    }
    return {water_wakes_.data(), n};
}

bool GameSession::effects_use_image(std::string_view rel) const {
    if (!rel.ends_with(".png") && !rel.ends_with(".ktx2")) return false;
    for (auto [e, pc] : scene_->registry().view<const Particles>().each()) {
        (void)e;
        const AssetSlot* slot = assets_.effect(pc.handle);
        if (slot == nullptr || !slot->effect) continue;
        for (const fx::EmitterDesc& d : slot->effect->emitters) {
            const auto& img = d.render.custom_texture;
            if (img && std::filesystem::path(img->path).lexically_normal().generic_string() == rel) return true;
        }
    }
    return false;
}

std::vector<std::pair<std::uint32_t, std::uint64_t>> GameSession::asset_versions(
    const Scene& scene, EnvironmentHandle environment, const std::vector<EffectHandle>& preload) const {
    std::vector<std::pair<std::uint32_t, std::uint64_t>> out;
    for (auto [e, m] : scene.registry().view<const MeshRenderer>().each()) {
        (void)e;
        const AssetSlot* s = assets_.model(m.handle);
        if (s == nullptr) continue;
        const bool listed = std::any_of(out.begin(), out.end(), [&](const auto& v) { return v.first == m.handle.index; });
        if (!listed) out.emplace_back(m.handle.index, s->version);
    }
    for (auto [e, v] : scene.registry().view<const Vegetation>().each()) {
        (void)e;
        for (ModelHandle h : v.models) {
            const AssetSlot* s = assets_.model(h);
            if (s == nullptr) continue;
            const bool listed = std::any_of(out.begin(), out.end(), [&](const auto& x) { return x.first == h.index; });
            if (!listed) out.emplace_back(h.index, s->version);
        }
    }
    for (auto [e, f] : scene.registry().view<const Foliage>().each()) {
        (void)e;
        for (ModelHandle h : f.models) {
            const AssetSlot* s = assets_.model(h);
            if (s == nullptr) continue;
            const bool listed = std::any_of(out.begin(), out.end(), [&](const auto& x) { return x.first == h.index; });
            if (!listed) out.emplace_back(h.index, s->version);
        }
    }
    if (const AssetSlot* s = assets_.environment(environment)) out.emplace_back(environment.index, s->version);
    for (EffectHandle h : effects_of(scene, preload)) {
        if (const AssetSlot* s = assets_.effect(h)) out.emplace_back(h.index, s->version);
    }
    return out;
}

bool GameSession::current_assets_changed(bool& models_only) {
    // An asset hot reload finished for a model or the environment of the current scene, or a
    // generated model (destruction's run-time pieces) finished on the job system.
    bool changed = false;
    models_only = true;
    for (const auto& [index, version] : requested_versions_) {
        if (index >= assets_.slots().size() || assets_.slots()[index].version == version) continue;
        changed = true;
        const AssetSlot& s = assets_.slots()[index];
        if (s.kind != AssetKind::Model || !s.generated) models_only = false;
    }
    return changed;
}

bool GameSession::apply_pending() {
    assets_.update();
    handle_file_changes();
    if (!requested_scene_.empty()) {
        const std::string next = std::move(requested_scene_);
        requested_scene_.clear();
        ENGINE_LOG_INFO("Switching to scene {} (loading in the background)", next);
        begin_load(next, std::move(requested_data_));
        requested_data_ = {};
        reload_scene_ = false;
    } else if (reload_scene_) {
        reload_scene_ = false;
        ENGINE_LOG_INFO("Hot reload: {} changed; reloading the scene", scene_path_);
        begin_load(scene_path_, scene_data_);  // the data the scene started with
    }
    if (pending_ && pending_->uploading) return false;  // waiting for the renderer's upload
    if (pending_) {
        assets_.update();  // inline loads (no job system) finished in begin_load
        // Assets decoded and physics collision meshes cooked (both on workers).
        const bool meshes = collision_meshes_.prepare(*pending_->scene, assets_, desc_.jobs);
        const bool terrain = terrain_.prepare(*pending_->scene, desc_.game_folder, desc_.jobs);
        const bool plants = terrain && prepare_vegetation();
        const bool baked = lightmaps_.prepare(*pending_->scene, pending_->path, desc_.game_folder, desc_.jobs);
        // Fracture pieces (workers), then their generated models and pools in the pending scene.
        const bool broken = destruction_.prepare(*pending_->scene, assets_, desc_.jobs);
        if (broken && assets_.settled(pending_models(), std::span(&pending_->environment, 1),
                                      effects_of(*pending_->scene, pending_->preload_effects), pending_graphs()) &&
            pending_sounds_settled() && meshes && terrain && plants && baked) {
            ++serial_;
            models_only_request_ = false;
            if (!desc_.swap_after_upload) {
                activate_pending();
                return true;
            }
            // Loaded: the renderer uploads it while the current scene keeps running; the
            // swap happens in render_assets_uploaded().
            pending_->uploading = true;
            pending_->versions = asset_versions(*pending_->scene, pending_->environment, pending_->preload_effects);
            ENGINE_LOG_INFO("Scene {} loaded {:.1f} ms after the request; uploading to the GPU", pending_->path,
                            ns_to_ms(Clock::now_ns() - pending_->start_ns));
            return true;
        }
    }
    // A new scatter of the vegetation (Lua terrain.set_heights / vegetation.set_mask) became
    // active: a full request, as a hot reload, so the renderer takes the new instances.
    if (update_vegetation_rescatter()) {
        requested_versions_ = asset_versions(*scene_, environment_, preload_effects_);
        models_only_request_ = false;
        ++serial_;
        return true;
    }
    // Destruction's run-time models (impact fracture) added or released mid-scene: a models-only
    // request, so the renderer keeps its histories (README "Models added while a scene runs").
    bool models_only = true;
    const bool changed = started_ && current_assets_changed(models_only);
    const bool runtime_models = destruction_.take_upload_request();
    if (started_ && (changed || runtime_models)) {
        requested_versions_ = asset_versions(*scene_, environment_, preload_effects_);
        models_only_request_ = models_only;
        ++serial_;
        return true;
    }
    return false;
}

void GameSession::set_paused(bool paused) {
    if (paused == paused_) return;
    paused_ = paused;
    if (paused) {
        audio_.pause_all();
    } else {
        audio_.resume_all();
    }
}

void GameSession::fixed_update(double step_seconds) {
    if (paused_) return;
    time_.fixed_delta = step_seconds;
    // The waves at the start of this step. Lua and the renderer's underwater test also read
    // these (at most one step old), so the CPU evaluates the waves at most once per step.
    if (has_ocean_) ocean_.set_time(physics_time_);
    scripts_.fixed_update(step_seconds);
    // The terrain water, after the scripts (a drain they open takes water in this step) and before
    // physics (bodies float on the surface and current of this step).
    if (has_water_) {
        ENGINE_PROFILE_SCOPE("Water simulation");
        float rain = water_desc_.rain_mm_h + water_control_.script_rain_mm_h;
        if (water_desc_.rain_from_weather && has_weather_) {
            rain += weather_.value(weather::Param::Rain) * water_desc_.weather_rain_mm_h;
        }
        water_.set_rain(rain * water::kMillimetresPerHour);
        water_.step(static_cast<float>(step_seconds));
    }
    // The fluid's emitters for this step, and the push the water gave light bodies (before they step).
    fluid_.fixed_step(static_cast<float>(step_seconds), physics_.get());
    fire_.fixed_step(static_cast<float>(step_seconds), *scene_);
    if (physics_) {
        physics_->fixed_step(static_cast<float>(step_seconds));
        vegetation_damage_.fixed_step(static_cast<float>(step_seconds));  // fallen trees' poses
        dispatch_physics_events();
        destruction_.fixed_step(static_cast<float>(step_seconds));  // contacts that break things, debris lifetime
    }
    physics_time_ += step_seconds;
}

void GameSession::flush_destroyed_entities() {
    if (!scene_->has_pending_destroy()) return;
    scene_->flush_destroyed([this](entt::entity e) {
        scripts_.on_entity_destroyed(e);
        scene_audio_.remove_entity(*scene_, e);
        if (physics_) physics_->remove_entity(e);
        navigation_.remove_entity(e);
        if (MeshRenderer* m = scene_->registry().try_get<MeshRenderer>(e)) {
            assets_.release_model(m->handle);
            m->handle = {};
        }
        if (Particles* pc = scene_->registry().try_get<Particles>(e)) {
            assets_.release_effect(pc->handle);
            pc->handle = {};
        }
        if (Animator* a = scene_->registry().try_get<Animator>(e)) {
            assets_.release_animation_graph(a->graph_handle);
            a->graph_handle = {};
        }
    });
}

void GameSession::update(double dt, double alpha) {
    ENGINE_PROFILE_SCOPE("Game update");
    if (paused_) {
        flush_destroyed_entities();
        scene_->update_transforms();
        update_physics_debug_lines();
        return;
    }
    if (desc_.input != nullptr && desc_.input->key_pressed(Key::U)) {
        physics_debug_view_ = !physics_debug_view_;
        ENGINE_LOG_INFO("Physics debug view {}", physics_debug_view_ ? "on (U)" : "off (U)");
    }
    if (desc_.input != nullptr && desc_.input->key_pressed(Key::N)) {
        navigation_debug_view_ = !navigation_debug_view_;
        ENGINE_LOG_INFO("Navigation view {}{}", navigation_debug_view_ ? "on (N)" : "off (N)",
                        navigation_.active() ? "" : " (this scene has no navigation component)");
    }
    if (physics_) physics_->interpolate(static_cast<float>(alpha));
    alpha_ = static_cast<float>(alpha);
    time_.delta = dt;
    time_.elapsed += dt;
    ++time_.frame;
    overlay_text_.clear();  // keeps capacity
    navigation_.update();  // a build spread over frames: a fixed amount per frame, before scripts ask
    ui_.begin_frame(desc_.input, mouse_captured_, ui_view_w_, ui_view_h_, static_cast<float>(dt));
    scripts_.update(dt);
    ui_.end_frame();
    update_weather(dt);  // after scripts: what they asked for this frame applies now
    wind::advance(wind_phase_, wind_, dt);  // after scripts: a new speed moves the gusts from now on
    apply_wind_to_ocean();
    apply_wind_to_water();
    update_effects(dt);
    flush_destroyed_entities();
    destruction_.update(static_cast<float>(dt));  // shrinking debris, pooled pieces follow their entity
    animation_.update(*scene_, assets_, static_cast<float>(dt), desc_.jobs);
    apply_root_motion(static_cast<float>(dt));
    dispatch_animation_events();
    scene_->update_transforms();
    scene_audio_.update(*scene_, dt);  // after the transforms: sources and the listener where they are drawn
    update_thunder(dt);                 // heard from where the listener is now
    update_rain_occlusion();
    update_vegetation_damage(static_cast<float>(dt));  // wind falls; before the trunk pool looks
    update_trunk_pool();
    update_terrain_erosion();
    publish_terrain_grids();
    audio_.update(dt);
    update_physics_debug_lines();
}

void GameSession::update_trunk_pool() {
    if (!trunk_pool_.active() || !physics_) return;
    // The active camera and every character (the player and the others walking about).
    std::array<glm::vec3, 9> points{};
    std::size_t n = 0;
    std::uint64_t best = ~0ull;
    glm::vec3 eye(0.0f);
    bool have_eye = false;
    const auto& reg = scene_->registry();
    for (auto [e, c, t, id] : reg.view<const Camera, const Transform, const EntityId>().each()) {
        (void)e;
        if (!c.active || id.order >= best) continue;
        best = id.order;
        eye = t.world_position();
        have_eye = true;
    }
    if (have_eye) points[n++] = eye;
    for (auto [e, ch, t] : reg.view<const CharacterController, const Transform>().each()) {
        (void)e;
        (void)ch;
        if (n == points.size()) break;
        points[n++] = t.world_position();
    }
    trunk_pool_.update(physics_->world(), std::span<const glm::vec3>(points.data(), n));
}

bool GameSession::active_eye(glm::vec3& eye) const {
    std::uint64_t best = ~0ull;
    bool found = false;
    for (auto [e, c, t, id] : scene_->registry().view<const Camera, const Transform, const EntityId>().each()) {
        (void)e;
        if (!c.active || id.order >= best) continue;
        best = id.order;
        eye = t.world_position();
        found = true;
    }
    return found;
}

void GameSession::start_vegetation_damage(std::vector<BodyId> tile_bodies, entt::entity owner, float friction) {
    const SceneVegetation::Build* b = vegetation_.active();
    if (b == nullptr || b->instances.empty()) return;
    vegetation::FallenDesc fallen;
    const Vegetation* vc = nullptr;
    for (auto [e, v] : scene_->registry().view<const Vegetation>().each()) {
        (void)e;
        vc = &v;
        fallen = v.desc.fallen;
        break;
    }
    // Each drawn layer's model (as render_assets() picks it) and its bounds.
    std::vector<VegetationDamage::LayerModel> models(b->instances.size());
    auto fill = [&](std::size_t slot, ModelHandle h) {
        if (!h.valid() || slot >= models.size()) return;
        const AssetSlot* a = assets_.model(h);
        if (a == nullptr) return;
        VegetationDamage::LayerModel& m = models[slot];
        m.model = h.index;
        if (a->model) {
            m.bounds_min = a->model->bounds_min;
            m.bounds_max = a->model->bounds_max;
            m.has_bounds = true;
        } else if (const auto it = model_bounds_.find(h.index); it != model_bounds_.end()) {
            m.bounds_min = it->second.first;
            m.bounds_max = it->second.second;
            m.has_bounds = true;
        }
    };
    for (std::size_t i = 0; i < b->layers.size() && vc != nullptr; ++i) {
        if (i < vc->models.size()) fill(i, vc->models[i]);
    }
    for (std::size_t k = 0; k < b->statics.size(); ++k) {
        const entt::entity e = static_cast<entt::entity>(b->statics[k].entities.front());
        if (const MeshRenderer* m = scene_->registry().try_get<MeshRenderer>(e)) fill(b->layers.size() + k, m->handle);
    }
    for (std::size_t k = 0; k < b->foliage.size(); ++k) {
        const SceneVegetation::FoliageLayer& fl = b->foliage[k];
        const Foliage* f = scene_->registry().try_get<Foliage>(static_cast<entt::entity>(fl.entity));
        if (f != nullptr && fl.layer_index < f->models.size()) {
            fill(b->layers.size() + b->statics.size() + k, f->models[fl.layer_index]);
        }
    }
    const std::uint64_t user = owner != entt::null ? static_cast<std::uint64_t>(entt::to_integral(owner)) : 0u;
    vegetation_damage_.start(*b, fallen, std::move(models), physics_ ? &physics_->world() : nullptr, user, friction,
                             std::move(tile_bodies));
    trunk_pool_.set_removed(&vegetation_damage_.removed());
}

void GameSession::update_vegetation_damage(float dt) {
    if (!vegetation_damage_.active()) return;
    glm::vec3 eye(0.0f);
    active_eye(eye);
    vegetation_damage_.update(dt, wind_, wind_phase_, eye);
    if (vegetation_damage_.take_trunks_changed()) trunk_pool_.invalidate();
    // "tree_fallen" messages to every script (README "Falling trees").
    std::vector<VegetationDamage::Event>& events = vegetation_damage_.events();
    if (events.empty()) return;
    const SceneVegetation::Build* b = vegetation_.active();
    std::array<ScriptHost::MessageField, 4> fields;
    fields[0].key = "layer";
    fields[0].kind = ScriptHost::MessageField::Kind::Text;
    fields[1].key = "position";
    fields[1].kind = ScriptHost::MessageField::Kind::Vector;
    fields[2].key = "cause";
    fields[2].kind = ScriptHost::MessageField::Kind::Text;
    fields[3].key = "fell";
    fields[3].kind = ScriptHost::MessageField::Kind::Boolean;
    // At most 32 messages a frame (a big blast tears away hundreds of ferns).
    std::size_t sent = 0;
    for (const VegetationDamage::Event& ev : events) {
        if (sent == 32) break;
        std::string name;
        if (b != nullptr) {
            if (ev.layer < b->layers.size()) {
                name = b->layers[ev.layer].name;
            } else if (ev.layer < b->layers.size() + b->statics.size()) {
                name = b->statics[ev.layer - b->layers.size()].layer.name;
            } else if (ev.layer - b->layers.size() - b->statics.size() < b->foliage.size()) {
                name = b->foliage[ev.layer - b->layers.size() - b->statics.size()].layer.name;
            }
        }
        fields[0].text = std::move(name);
        fields[1].vector = ev.position;
        fields[2].text = ev.cause == VegetationDamage::Cause::Blast  ? "blast"
                         : ev.cause == VegetationDamage::Cause::Wind ? "wind"
                                                                     : "felled";
        fields[3].boolean = ev.fell;
        scripts_.broadcast("tree_fallen", fields);
        ++sent;
    }
    events.clear();
}

void GameSession::update_rain_occlusion() {
    const bool wet = has_weather_ && (weather_.wetness() > 0.0f || weather_.snow_cover() > 0.0f ||
                                      weather_.value(weather::Param::Rain) > 0.0f ||
                                      weather_.value(weather::Param::Snow) > 0.0f);
    glm::vec3 eye(0.0f);
    bool have_eye = false;
    std::uint64_t best = ~0ull;
    for (auto [e, c, t, id] : scene_->registry().view<const Camera, const Transform, const EntityId>().each()) {
        (void)e;
        if (!c.active || id.order >= best) continue;
        best = id.order;
        eye = t.world_position();
        have_eye = true;
    }
    rain_occlusion_.update(*scene_, physics_.get(), eye, wet && have_eye);
}

void GameSession::publish_terrain_grids() {
    for (std::size_t k = 0; k < terrain_grids_.size(); ++k) {
        const terrain::HexGridState& g = terrain_grids_[k];
        if (terrain_grids_published_[k] == g.version) continue;
        terrain_grids_published_[k] = g.version;
        RenderTerrainGrid& r = terrain_grids_render_[k];
        r.desc = g.desc;
        r.cells = g.cells.empty() ? nullptr
                                  : std::make_shared<const terrain::HexCellTable>(terrain::build_hex_cell_table(g.cells));
    }
}

void GameSession::update_terrain_erosion() {
    TerrainErosionRunner::Published p;
    const bool published = terrain_erosion_.update(desc_.jobs, [this](std::size_t slot) {
        const SceneTerrain::Build* b = terrain_.active_all()[slot];
        return b != nullptr ? b->heights : nullptr;
    }, p);
    if (!published) return;
    const auto t0 = std::chrono::steady_clock::now();
    const SceneTerrain::Build* before = terrain_.active_all()[p.slot];
    if (before == nullptr) return;
    const std::uint64_t previous = before->version;
    if (!terrain_.replace_heights(p.slot, p.heights)) return;
    publish_heights(p.slot, p.rect, previous);
    ENGINE_LOG_DEBUG("Terrain erosion: request {} batch published ({} samples square{}): {:.2f} ms on the job system, "
                     "{:.2f} ms to publish",
                     p.request, p.rect.size, p.last ? ", last" : "", p.job_ms,
                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}

void GameSession::publish_heights(std::size_t slot, const terrain::ErosionRect& rect, std::uint64_t previous) {
    const SceneTerrain::Build& b = *terrain_.active_all()[slot];
    const terrain::TerrainHeightfield& h = *b.heights;
    const entt::entity e = scene_->find(b.entity);
    const glm::vec3 origin = e != entt::null ? SceneTerrain::origin_of(*scene_, e, h.size) : glm::vec3(0.0f);
    // Physics: the height field body's samples in that square (bodies above it wake up).
    if (physics_ && b.shape_ref) {
        physics_->world().set_heightfield_heights(b.shape_ref, origin, h.spacing, h.samples, rect.x0, rect.y0, rect.size,
                                                  rect.size, h.heights, h.holes);
    }
    // The terrain water: its bed under the edited square (the surface stays; the bed displaces it).
    if (has_water_ && slot < water_beds_.size() && water_beds_[slot].heights) {
        water_beds_[slot] = {b.heights, origin};
        const float x0 = origin.x + static_cast<float>(rect.x0) * h.spacing;
        const float z0 = origin.z + static_cast<float>(rect.y0) * h.spacing;
        const float extent = static_cast<float>(rect.size) * h.spacing;
        water_.refresh_bed(x0, z0, x0 + extent, z0 + extent);
    }
    const std::size_t index = terrain_index_[slot];
    if (index < terrain_live_.size()) {
        scripts_.set_terrain_heights(index, b.heights.get());
        RenderTerrainLive& live = terrain_live_[index];
        if (live.edit_count == live.edits.size()) {
            std::move(live.edits.begin() + 1, live.edits.end(), live.edits.begin());
            --live.edit_count;
        }
        live.edits[live.edit_count++] =
            RenderTerrainEdit{previous, b.version, glm::uvec4(rect.x0, rect.y0, rect.x0 + rect.size, rect.y0 + rect.size)};
        live.version = b.version;
        live.data = b.heights;
    }
}

bool GameSession::set_terrain_heights(std::size_t slot, std::uint32_t width, std::uint32_t depth,
                                      const std::vector<float>& values, std::string& error) {
    const SceneTerrain::Build* before = terrain_.active_all()[slot];
    if (before == nullptr) {
        error = "the terrain is not running";
        return false;
    }
    const terrain::TerrainHeightfield& current = *before->heights;
    if (width > current.samples || depth > current.samples) {
        error = std::format("the grid ({} x {}) is finer than the terrain's {} x {} samples", width, depth, current.samples,
                            current.samples);
        return false;
    }
    std::vector<float> resampled = terrain::resample_heights(width, depth, values, current.samples);
    if (resampled.empty()) {
        error = std::format("expected width and depth of at least 2 and width x depth = {} values, got {}",
                            std::size_t{width} * depth, values.size());
        return false;
    }
    const auto t0 = std::chrono::steady_clock::now();
    terrain_erosion_.cancel(slot);  // a late batch would overwrite the new heights
    auto heights = std::make_shared<terrain::TerrainHeightfield>(current);
    heights->edited = true;
    heights->heights = std::move(resampled);
    terrain::refresh_bounds(*heights, 0, 0, heights->samples - 1, heights->samples - 1);
    // Jolt quantizes a height field within the range it was cooked with: cook it again, as the
    // new heights may leave that range, and give the terrain body the new shape.
    CookedShapeRef shape;
    if (before->shape_ref) {
        std::string cook_error;
        shape = cook_heightfield(heights->heights, heights->samples, heights->spacing, 0.01f, cook_error, heights->holes);
        if (!shape) {
            error = "the physics height field: " + cook_error;
            return false;
        }
    }
    const std::uint64_t previous = before->version;
    if (!terrain_.replace_heights(slot, heights, shape)) {
        error = "the terrain's grid changed";
        return false;
    }
    if (physics_ && shape) {
        const entt::entity e = scene_->find(before->entity);
        if (const PhysicsBody* pb = e != entt::null ? scene_->registry().try_get<PhysicsBody>(e) : nullptr;
            pb != nullptr && pb->body.valid()) {
            physics_->world().set_body_shape(pb->body, shape, 0.0f);
        }
    }
    publish_heights(slot, terrain::ErosionRect{0, 0, heights->samples}, previous);
    if (slot == 0 && vegetation_.active() != nullptr) vegetation_dirty_ = true;  // the main terrain carries the plants
    ENGINE_LOG_INFO("Terrain heights set from a script: {} x {} grid onto {} x {} samples in {:.1f} ms", width, depth,
                    heights->samples, heights->samples,
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    return true;
}

bool GameSession::set_vegetation_mask(const std::string& layer, std::shared_ptr<const vegetation::PlacementMask> mask,
                                      std::string& error) {
    const SceneVegetation::Build* b = vegetation_.active();
    if (b == nullptr || b->layers.empty()) {
        error = "the scene has no scattered vegetation layers";
        return false;
    }
    const auto it = std::find_if(b->layers.begin(), b->layers.end(),
                                 [&](const vegetation::ModelLayer& l) { return l.name == layer; });
    if (it == b->layers.end()) {
        std::string names;
        for (const vegetation::ModelLayer& l : b->layers) names += (names.empty() ? "\"" : ", \"") + l.name + "\"";
        error = std::format("no vegetation layer \"{}\" (the scene's layers: {})", layer, names);
        return false;
    }
    if (mask) {
        vegetation_masks_[layer] = std::move(mask);
    } else {
        vegetation_masks_.erase(layer);
    }
    vegetation_dirty_ = true;
    return true;
}

bool GameSession::update_vegetation_rescatter() {
    if (!started_ || pending_) return false;
    if (!vegetation_.rescattering() && vegetation_dirty_) {
        vegetation_dirty_ = false;
        const SceneVegetation::Build* a = vegetation_.active();
        if (a == nullptr) return false;
        std::vector<std::shared_ptr<const vegetation::PlacementMask>> masks(a->layers.size());
        for (std::size_t i = 0; i < a->layers.size(); ++i) {
            if (const auto it = vegetation_masks_.find(a->layers[i].name); it != vegetation_masks_.end()) masks[i] = it->second;
        }
        const SceneTerrain::Build* t = terrain_.active();
        vegetation_.rescatter(t != nullptr ? t->heights : nullptr, t != nullptr ? t->version : 0, std::move(masks),
                              desc_.jobs);
    }
    if (vegetation_.take_rescattered() == nullptr) return false;
    restart_vegetation_physics();
    return true;
}

std::vector<BodyId> GameSession::add_vegetation_bodies(entt::entity owner, float friction) {
    std::vector<BodyId> tile_bodies;
    const SceneVegetation::Build* v = vegetation_.active();
    if (!physics_ || v == nullptr || owner == entt::null) return tile_bodies;
    // Vegetation trunks (cooked with the scatter): owned by the terrain entity.
    if (!v->colliders.empty()) {
        for (const SceneVegetation::Build::ColliderTile& tile : v->colliders) {
            tile_bodies.push_back(physics_->add_static_shape(owner, tile.shape, tile.origin, friction));
        }
        physics_->optimize();
    }
    // Or pooled near the player (vegetation.trunks.pool).
    if (v->trunks.enabled) {
        trunk_pool_.start(physics_->world(), *v, static_cast<std::uint64_t>(entt::to_integral(owner)), friction);
        update_trunk_pool();
    }
    return tile_bodies;
}

void GameSession::restart_vegetation_physics() {
    const std::vector<BodyId> old = vegetation_damage_.tile_bodies();
    vegetation_damage_.stop();  // its fallen trees' bodies go
    trunk_pool_.stop(physics_ ? &physics_->world() : nullptr);
    if (physics_) {
        for (const BodyId id : old) {
            if (id.valid() && physics_->world().valid(id)) physics_->world().destroy_body(id);
        }
    }
    entt::entity owner = entt::null;
    float friction = 0.8f;
    if (const SceneTerrain::Build* t = terrain_.active(); t != nullptr && t->shape_ref) {
        const entt::entity e = scene_->find(t->entity);
        if (e != entt::null && scene_->registry().all_of<Terrain>(e)) {
            owner = e;
            friction = scene_->registry().get<const Terrain>(e).friction;
        }
    }
    start_vegetation_damage(add_vegetation_bodies(owner, friction), owner, friction);
}

void GameSession::update_thunder(double dt) {
    if (!has_weather_) return;
    const std::uint64_t flashes = weather_.flash_count();
    const bool audible = !thunder_clip_.empty() && scene_audio_.engine() != nullptr;
    if (flashes != thunder_flashes_ && audible) {
        // The flash in the cloud layer, at the offset the renderer draws it at from the camera
        // (the listener follows the camera or a character near it).
        const glm::vec3 listener = audio_.listener_position();
        const glm::vec2 xz = glm::vec2(listener.x, listener.z) + weather_.flash_offset();
        const glm::vec3 at(xz.x, std::max(clouds_desc_.bottom, listener.y + 300.0f), xz.y);
        thunder_.flash(listener, at, thunder_volume_);
    }
    thunder_flashes_ = flashes;
    std::array<weather::ThunderEvent, weather::ThunderScheduler::kMaxPending> due{};
    const std::size_t n = thunder_.update(static_cast<float>(dt), due);
    for (std::size_t i = 0; i < n && audible; ++i) {
        audio::PlayParams p;
        p.bus = audio::Bus::Ambient;
        p.volume = std::min(due[i].volume, 4.0f);
        p.pitch = due[i].pitch;
        // Panned toward the flash; the distance is in the volume, not the attenuation.
        p.spatial = true;
        p.position = audio_.listener_position() + due[i].direction * 10.0f;
        p.attenuation.min_distance = 100.0f;
        p.attenuation.max_distance = 200.0f;
        std::string error;
        scene_audio_.play(thunder_clip_, false, p, error);
        if (!error.empty()) ENGINE_LOG_WARN("weather.thunder: {}", error);
    }
}

entt::entity GameSession::physics_owner(entt::entity e) const {
    if (!physics_) return entt::null;
    for (entt::entity x = e; x != entt::null; x = scene_->parent(x)) {
        if (physics_->find(x) != nullptr) return x;
    }
    return entt::null;
}

void GameSession::apply_root_motion(float dt) {
    auto& reg = scene_->registry();
    for (auto [e, a] : reg.view<Animator>().each()) {
        a.root_motion_moved = glm::vec3(0.0f);
        a.root_motion_turned = 0.0f;
    }
    for (const SceneAnimation::RootMotionOutput& rm : animation_.root_motions()) {
        Animator* a = reg.try_get<Animator>(rm.entity);
        const Transform* t = reg.try_get<Transform>(rm.entity);
        if (a == nullptr || t == nullptr) continue;
        // The model's frame to the world: the entity's world matrix (its scale turns model units
        // into metres). The turn is about world +Y.
        const glm::vec3 moved = glm::vec3(t->world() * glm::vec4(rm.delta.translation, 0.0f));
        const float turned = rm.delta.yaw;
        a->root_motion_moved = moved;
        a->root_motion_turned = turned;

        // The character controller of the entity or an ancestor walks (with collisions);
        // otherwise the entity itself moves.
        entt::entity target = rm.entity;
        const PhysicsBody* pb = nullptr;
        if (physics_) {
            for (entt::entity x = rm.entity; x != entt::null; x = scene_->parent(x)) {
                const PhysicsBody* b = physics_->find(x);
                if (b != nullptr && physics_->world().valid(b->character)) {
                    target = x;
                    pb = b;
                    break;
                }
            }
        }
        Transform& tt = reg.get<Transform>(target);
        const entt::entity parent = scene_->parent(target);
        const glm::mat4 parent_world = parent != entt::null ? reg.get<Transform>(parent).world() : glm::mat4(1.0f);
        if (turned != 0.0f) {
            // World turn about +Y, expressed in the target's parent space.
            glm::mat3 pr(parent_world);
            for (int c = 0; c < 3; ++c) pr[c] = glm::length(pr[c]) > 0.0f ? glm::normalize(pr[c]) : pr[c];
            const glm::quat parent_rotation = glm::quat_cast(pr);
            const glm::quat turn = glm::angleAxis(turned, glm::vec3(0.0f, 1.0f, 0.0f));
            tt.set_rotation(glm::inverse(parent_rotation) * turn * parent_rotation * tt.rotation());
        }
        if (pb != nullptr) {
            // Walk at the velocity that covers this frame's motion; gravity keeps the vertical.
            const glm::vec3 v = dt > 0.0f ? glm::vec3(moved.x, 0.0f, moved.z) / dt : glm::vec3(0.0f);
            physics_->world().set_character_walk_velocity(pb->character, v);
        } else {
            tt.set_position(tt.position() + glm::vec3(glm::inverse(parent_world) * glm::vec4(moved, 0.0f)));
        }
    }
}

void GameSession::dispatch_animation_events() {
    for (entt::entity e : animation_.entities_with_events()) {
        Animator* a = scene_->registry().try_get<Animator>(e);
        if (a == nullptr) continue;
        // Copied out first: a callback may spawn entities, which can move the components.
        std::array<anim::AnimationEvent, anim::kMaxEventsPerUpdate> events;
        const std::span<const anim::AnimationEvent> recorded = a->instance.events();
        const std::size_t count = std::min(recorded.size(), events.size());
        std::copy_n(recorded.begin(), count, events.begin());
        a->instance.clear_events();
        // The clip data is shared and immutable: names stay valid during the callbacks.
        const std::shared_ptr<const anim::AnimationSet> keep = a->instance.set_ptr();
        for (std::size_t i = 0; i < count; ++i) {
            const anim::AnimationEvent& ev = events[i];
            const std::string_view clip = keep && ev.clip < keep->clips.size() ? std::string_view(keep->clips[ev.clip].name)
                                                                                 : std::string_view();
            scripts_.on_animation_event(e, ev.type == anim::AnimationEventType::End ? "end" : "loop", clip);
        }
    }
}

void GameSession::build_render_world(RenderWorld& out) const {
    out.clear();
    skinning_.clear();
    const auto& reg = scene_->registry();
    for (auto [e, m, t] : reg.view<const MeshRenderer, const Transform>().each()) {
        if (!m.visible || !m.handle.valid()) continue;
        if (m.impostor.enabled && std::binary_search(impostor_entities_.begin(), impostor_entities_.end(),
                                                     static_cast<std::uint32_t>(entt::to_integral(e)))) {
            continue;  // a static vegetation instance (README "Impostors", "mesh_renderer entities")
        }
        SceneAnimation::append_skin(reg.try_get<Animator>(e), skinning_);
        RenderMeshInstance& r = out.meshes.emplace_back();
        r.model = m.handle.index;
        r.mesh_index = m.mesh_index;
        r.mesh_name = m.mesh_name;
        r.world = t.world();
        r.previous_world = t.previous_world();
        r.entity = static_cast<std::uint32_t>(entt::to_integral(e));
        r.casts_shadows = m.casts_shadows;
        r.virtual_geometry = m.virtual_geometry;
        r.static_geometry = static_geometry(*scene_, e);
        r.lightmap = r.static_geometry ? lightmaps_.record_of(e, r.world) : -1;
    }
    for (auto [e, l, t] : reg.view<const Light, const Transform>().each()) {
        if (!l.enabled) continue;
        RenderLight& r = out.lights.emplace_back();
        r.type = l.type == LightType::Directional ? RenderLightType::Directional
                 : l.type == LightType::Spot      ? RenderLightType::Spot
                                                  : RenderLightType::Point;
        r.position = t.world_position();
        r.direction = glm::normalize(-glm::vec3(t.world()[2]));
        r.color = l.color;
        r.intensity = l.intensity;
        r.range = l.range;
        r.inner_cone_radians = glm::radians(l.inner_cone_degrees);
        r.outer_cone_radians = glm::radians(l.outer_cone_degrees);
        r.casts_shadows = l.casts_shadows;
        r.id = static_cast<std::uint32_t>(e) + 1u;
    }
    // Active camera: the lowest creation order wins.
    std::uint64_t best = ~0ull;
    for (auto [e, c, t, id] : reg.view<const Camera, const Transform, const EntityId>().each()) {
        (void)e;
        if (!c.active || id.order >= best) continue;
        best = id.order;
        out.has_camera = true;
        glm::mat4 w = t.world();
        for (int i = 0; i < 3; ++i) w[i] = glm::vec4(glm::normalize(glm::vec3(w[i])), 0.0f);  // remove scale
        out.camera.world = w;
        out.camera.fov_y_radians = glm::radians(c.fov_y_degrees);
        out.camera.near_plane = c.near_plane;
        out.camera.far_plane = c.far_plane;
    }
    // Particle effects. The emit counts of e:emit are consumed here (the scene's registry is
    // reachable through the pointer even in this const function).
    for (auto [e, pc, t, id] : scene_->registry().view<Particles, const Transform, const EntityId>().each()) {
        (void)e;
        const std::uint32_t emit = std::exchange(pc.emit_pending, 0u);
        if (!pc.handle.valid()) continue;
        const AssetSlot* slot = assets_.effect(pc.handle);
        if (slot == nullptr || !slot->effect) continue;  // not loaded (reported when it failed)
        RenderEffectInstance& r = out.effects.emplace_back();
        r.id = id.order + 1;
        r.effect = render_effect_id(pc.handle.index, effective_loop(*slot->effect, pc.loop));
        r.world = glm::scale(glm::translate(t.world(), pc.offset), glm::vec3(pc.scale));
        r.playing = pc.playing;
        r.play_generation = pc.play_generation;
        r.rate_scale = pc.rate_scale;
        r.tint = pc.tint;
        r.intensity = pc.intensity;
        r.emit = emit;
        r.emit_mesh = effect_emit_mesh(*scene_, *slot->effect, pc, e, out.meshes);
    }
    // Fallen trees, the removed instances and the blast waves (README "Falling trees").
    vegetation_damage_.append_render(out, alpha_);
    // Grass interaction (README "Grass interaction"): characters and dynamic bodies on the ground
    // within the grass texture's reach of the camera push the blades over.
    if (out.has_camera && vegetation_.active() != nullptr) {
        const glm::vec3 eye(out.camera.world[3]);
        constexpr float kReach = 40.0f;
        constexpr std::size_t kMaxBenders = 64;
        // A fresh blast flattens the grass around it (the trail keeps the mark a few seconds).
        for (const RenderBlast& bl : out.vegetation_blasts) {
            if (bl.age < 0.35f) out.grass_benders.emplace_back(bl.center.x, bl.center.y, bl.center.z, 0.6f * bl.radius);
        }
        const SceneTerrain::BuildList grounds = terrain_.active_all();
        auto ground_at = [&](float x, float z, float& h) {
            bool found = false;
            for (const SceneTerrain::Build* b : grounds) {
                if (b == nullptr || !b->heights) continue;
                const entt::entity te = scene_->find(b->entity);
                if (te == entt::null) continue;
                const glm::vec3 o = SceneTerrain::origin_of(*scene_, te, b->heights->size);
                const float lx = x - o.x, lz = z - o.z;
                if (lx < 0.0f || lz < 0.0f || lx > b->heights->size || lz > b->heights->size) continue;
                const float g = o.y + b->heights->height_at(lx, lz);
                if (!found || g > h) h = g;
                found = true;
            }
            return found;
        };
        for (auto [e, cc, t] : reg.view<const CharacterController, const Transform>().each()) {
            (void)e;
            const glm::vec3 p = t.world_position();
            if (out.grass_benders.size() == kMaxBenders || glm::length(glm::vec2(p.x - eye.x, p.z - eye.z)) > kReach) continue;
            float g = p.y;
            if (ground_at(p.x, p.z, g) && p.y - g > 0.5f) continue;  // jumping: above the blades
            out.grass_benders.emplace_back(p.x, p.y, p.z, std::max(2.0f * cc.radius, 0.45f));  // legs and body
        }
        for (auto [e, rb, col, t] : reg.view<const RigidBody, const Collider, const Transform>().each()) {
            (void)e;
            if (rb.type != RigidBodyType::Dynamic || out.grass_benders.size() == kMaxBenders) continue;
            const glm::vec3 p = t.world_position();
            if (glm::length(glm::vec2(p.x - eye.x, p.z - eye.z)) > kReach) continue;
            const glm::mat4 wm = t.world();
            const glm::vec3 s(glm::length(glm::vec3(wm[0])), glm::length(glm::vec3(wm[1])), glm::length(glm::vec3(wm[2])));
            float r = 0.0f, half_y = 0.0f;
            switch (col.shape) {
                case ColliderShape::Box:
                    r = 0.5f * std::max(col.size.x * s.x, col.size.z * s.z);
                    half_y = 0.5f * col.size.y * s.y;
                    break;
                case ColliderShape::Sphere:
                    r = half_y = col.radius * std::max({s.x, s.y, s.z});
                    break;
                case ColliderShape::Capsule:
                    r = col.radius * std::max(s.x, s.z);
                    half_y = 0.5f * col.height * s.y;
                    break;
                default:
                    r = half_y = 0.5f * std::max({s.x, s.y, s.z});
                    break;
            }
            float g = p.y - half_y;
            if (!ground_at(p.x, p.z, g) || p.y - half_y - g > 0.6f) continue;  // in the air
            out.grass_benders.emplace_back(p.x, g, p.z, std::max(r, 0.15f));
        }
    }
    // Collision "shapes": the physics shapes nearest to the camera (fixed budget, no allocation).
    if (!out.effects.empty()) {
        const glm::vec3 eye = out.has_camera ? glm::vec3(out.camera.world[3]) : glm::vec3(0.0f);
        out.effect_colliders = effect_colliders_.fill(*scene_, physics_.get(), eye);
    }
    if (has_ocean_) {
        RenderOcean& o = out.ocean;
        o.enabled = true;
        o.desc = ocean_desc_;
        o.desc.waves = ocean_.waves();  // the wind scripts set
        o.sea_level = ocean_.sea_level();
        o.time = time_.elapsed;
        o.generation = ocean_generation_;
        if (out.has_camera) {
            const glm::vec3 eye(out.camera.world[3]);
            o.camera_underwater = eye.y < ocean_.height(eye.x, eye.z);
        }
        o.wakes = ocean_wake_sources(out.has_camera ? glm::vec3(out.camera.world[3]) : glm::vec3(0.0f));
    }
    // The terrain water: spans into the simulation's grids (no copy), the live look and wind.
    out.water.enabled = has_water_;
    out.water.camera_underwater = false;
    out.water.vortex_count = 0;
    out.water.wakes = {};
    if (has_water_) {
        RenderWater& w = out.water;
        // Field by field: the description's source and drain lists would allocate every frame
        // (the renderer gets the open drains as vortices).
        water::WaterDesc& d = w.desc;
        d.size = water_desc_.size;
        d.cell_size = water_desc_.cell_size;
        d.damping = water_desc_.damping;
        d.bed_drag = water_desc_.bed_drag;
        d.max_speed = water_desc_.max_speed;
        d.wet_decay = water_desc_.wet_decay;
        std::copy(std::begin(water_desc_.border), std::end(water_desc_.border), std::begin(d.border));
        d.has_level = water_desc_.has_level;
        d.level = water_desc_.level;
        d.has_fill_from = water_desc_.has_fill_from;
        d.fill_from = water_desc_.fill_from;
        d.rain_mm_h = water_desc_.rain_mm_h + water_control_.script_rain_mm_h;
        d.rain_from_weather = water_desc_.rain_from_weather;
        d.weather_rain_mm_h = water_desc_.weather_rain_mm_h;
        d.waves = water_control_.waves;  // the wind scripts or the scene's wind set
        d.wind_from_scene = water_control_.wind_from_scene;
        d.look = water_control_.look;    // water.set_look
        d.quality = water_desc_.quality;
        w.origin = water_.origin();
        w.cell_size = water_.cell_size();
        w.cells_x = water_.cells_x();
        w.cells_z = water_.cells_z();
        w.min_depth = water_.desc().min_depth;
        w.depth = water_.depths();
        w.bed = water_.beds();
        w.velocity = water_.velocities();
        w.wetness = water_.wetness();
        w.revision = water_.revision();
        w.time = time_.elapsed;
        w.generation = water_generation_;
        if (out.has_camera) {
            const glm::vec3 eye(out.camera.world[3]);
            const water::WaterSample s = water_.sample(eye.x, eye.z);
            w.camera_underwater = s.wet && eye.y < s.height;
        }
        for (std::size_t i = 0; i < water_.drain_count() && w.vortex_count < w.vortices.size(); ++i) {
            const water::WaterDrain& dr = water_.drain(i);
            const float outflow = water_.drain_outflow(i);
            if (outflow <= 0.0f || dr.swirl == 0.0f || dr.rate <= 0.0f) continue;
            RenderWaterVortex& v = w.vortices[w.vortex_count++];
            v.center = dr.center;
            v.circulation = dr.swirl * std::min(outflow / dr.rate, 1.0f);
            v.core_radius = dr.core_radius;
            v.max_funnel = dr.max_funnel;
        }
        w.wakes = water_wake_sources(out.has_camera ? glm::vec3(out.camera.world[3]) : glm::vec3(0.0f));
    }
    // Fire volumes (README "Fire volumes"): the nearest to the camera, with the shapes they meet.
    if (!reg.view<const FireVolume>().empty()) {
        const glm::vec3 eye = out.has_camera ? glm::vec3(out.camera.world[3]) : glm::vec3(0.0f);
        if (out.effects.empty()) out.effect_colliders = effect_colliders_.fill(*scene_, physics_.get(), eye);
        fire_.fill(out, *scene_, eye, out.effect_colliders,
                   [](const void* user, const glm::vec3& p) {
                       const auto* self = static_cast<const GameSession*>(user);
                       return wind::wind_at(self->wind_, self->wind_phase_, p);
                   },
                   this);
    }
    // The particle fluid (Phase 9d): the controller's work, the bodies the water meets.
    fluid_.fill(out.fluid, *scene_, physics_.get(), alpha_);
    // Clouds and weather (Phase 9c).
    if (has_clouds_) {
        RenderClouds& c = out.clouds;
        c.enabled = true;
        c.desc = clouds_desc_;
        c.offset = glm::vec2(cloud_drift_);
        if (has_weather_) {
            c.desc.coverage = weather_.value(weather::Param::CloudCoverage);
            c.desc.density = clouds_desc_.density * weather_.value(weather::Param::CloudDensity);
            c.desc.darkness = std::max(clouds_desc_.darkness, weather_.value(weather::Param::CloudDarkness));
        }
    }
    out.terrain_live = terrain_live_;  // run-time erosion (README "Run-time erosion")
    out.terrain_grids = terrain_grids_render_;  // README "Hex grid overlay"
    if (fog_cover_.active()) {  // README "Fog cover"
        out.fog_cover.enabled = true;
        out.fog_cover.desc = fog_cover_.desc();
        out.fog_cover.words = fog_cover_.words();
    }
    if (has_weather_) {
        RenderWeather& w = out.weather;
        w.active = true;
        w.sun = weather_.value(weather::Param::Sun);
        w.sky = weather_.value(weather::Param::Sky);
        w.exposure_ev = weather_.value(weather::Param::Exposure);
        w.fog_density = weather_.value(weather::Param::Fog);
        w.wetness = weather_.wetness();
        w.snow_cover = weather_.snow_cover();
        w.lightning = weather_.flash();
        rain_occlusion_.fill(w.rain_occlusion);
        const glm::vec3 eye = out.has_camera ? glm::vec3(out.camera.world[3]) : glm::vec3(0.0f);
        w.lightning_position = glm::vec2(eye.x, eye.z) + weather_.flash_offset();
        // Rain and snow: the built-in effects around the camera (preloaded with the scene).
        const std::array<std::pair<weather::Param, std::string_view>, 2> falls = {
            std::pair{weather::Param::Rain, std::string_view(kWeatherRain)},
            std::pair{weather::Param::Snow, std::string_view(kWeatherSnow)}};
        for (std::size_t i = 0; i < falls.size(); ++i) {
            const float amount = weather_.value(falls[i].first);
            const EffectHandle h = assets_.find_effect(falls[i].second);
            if (!h.valid() || amount <= 0.005f) continue;
            RenderEffectInstance& r = out.effects.emplace_back();
            r.id = kWeatherEffectId + i;
            r.effect = render_effect_id(h.index, Particles::LoopOverride::Effect);
            r.world = glm::translate(glm::mat4(1.0f), eye);
            r.rate_scale = amount;
            r.tint = glm::vec4(1.0f, 1.0f, 1.0f, std::clamp(0.55f + 0.45f * amount, 0.0f, 1.0f));
        }
    }
    // Particles feel the wind field at the camera (gusts included); vegetation gets the field.
    out.wind = wind::wind_at(wind_, wind_phase_, out.has_camera ? glm::vec3(out.camera.world[3]) : glm::vec3(0.0f));
    out.wind_field.desc = wind_;
    out.wind_field.phase = wind_phase_;
    out.probe_control = probe_control_;
    // Probe volumes that follow an entity (light_probes.follow): its position this frame, by the
    // volume's place in file order (the renderer's volume order, build_scene_assets).
    for (auto [e, lp, id] : reg.view<const LightProbes, const EntityId>().each()) {
        (void)e;
        if (lp.desc.follow.empty() || probes::follows_camera(lp.desc)) continue;
        std::size_t place = 0;
        for (auto [o, olp, oid] : reg.view<const LightProbes, const EntityId>().each()) {
            (void)o;
            (void)olp;
            if (oid.order < id.order) ++place;
        }
        const entt::entity target = scene_->find_by_name(lp.desc.follow);
        const Transform* t = target != entt::null ? reg.try_get<const Transform>(target) : nullptr;
        if (place >= probes::kMaxProbeVolumes || t == nullptr) continue;
        out.probe_control.follow_target[place] = glm::vec4(glm::vec3(t->world()[3]), 1.0f);
    }
    out.exposure = exposure_control_;
    out.lightmaps = lightmap_control_;
    out.exposure.feedback = &exposure_feedback_;
    out.overlay_text = overlay_text_;
    out.ui = ui_.frame().empty() ? nullptr : &ui_.frame();
    out.physics_debug_view = physics_debug_view_;
    out.debug_lines = physics_debug_lines_.lines;
    out.debug_lines_truncated = physics_debug_lines_.truncated;
    out.debug_lines_legend = physics_debug_lines_.legend;
    out.debug_line_stats = physics_debug_lines_.stats;
    out.navigation_debug_view = navigation_debug_view_ && navigation_.active();
    out.navigation_label = out.navigation_debug_view ? navigation_.label() : std::string_view{};
    out.navigation_legend = out.navigation_debug_view ? kNavDebugLegend : std::string_view{};
}

SceneRenderAssets GameSession::render_assets() const {
    const bool pending = pending_ && pending_->uploading;
    const Scene& scene = pending ? *pending_->scene : *scene_;
    const EnvironmentHandle environment = pending ? pending_->environment : environment_;
    const std::vector<EffectHandle>& preload = pending ? pending_->preload_effects : preload_effects_;
    SceneRenderAssets a;
    // Only the current scene's model list changed (a run-time model added or released).
    a.models_only = !pending && models_only_request_;
    destruction_.render_reserve(pending, a.reserve_batches, a.reserve_objects);
    // Models in the order the scene's entities first use them, so "the first model" is
    // the first mesh_renderer in the file.
    std::vector<std::pair<std::uint64_t, std::uint32_t>> first_use;
    for (auto [e, m, id] : scene.registry().view<const MeshRenderer, const EntityId>().each()) {
        (void)e;
        if (!m.handle.valid()) continue;
        bool found = false;
        for (auto& [order, index] : first_use) {
            if (index == m.handle.index) {
                order = std::min(order, id.order);
                found = true;
            }
        }
        if (!found) first_use.emplace_back(id.order, m.handle.index);
    }
    // Destruction's load-time piece models, also while every piece shows a run-time model (impact
    // fracture): the renderer must keep them for the restore.
    {
        std::vector<ModelHandle> pieces;
        destruction_.load_time_models(pending, pieces);
        for (ModelHandle h : pieces) {
            const bool found = std::any_of(first_use.begin(), first_use.end(), [&](const auto& u) { return u.second == h.index; });
            if (!found) first_use.emplace_back(~0ull - 1, h.index);
        }
    }
    // Vegetation models after every mesh_renderer model.
    for (auto [e, v] : scene.registry().view<const Vegetation>().each()) {
        (void)e;
        for (ModelHandle h : v.models) {
            if (!h.valid()) continue;
            const bool found = std::any_of(first_use.begin(), first_use.end(), [&](const auto& u) { return u.second == h.index; });
            if (!found) first_use.emplace_back(~0ull, h.index);
        }
    }
    for (auto [e, f] : scene.registry().view<const Foliage>().each()) {
        (void)e;
        for (ModelHandle h : f.models) {
            if (!h.valid()) continue;
            const bool found = std::any_of(first_use.begin(), first_use.end(), [&](const auto& u) { return u.second == h.index; });
            if (!found) first_use.emplace_back(~0ull, h.index);
        }
    }
    std::sort(first_use.begin(), first_use.end());
    for (const auto& [order, index] : first_use) {
        const AssetSlot* m = assets_.model(ModelHandle{index});
        if (m == nullptr) continue;  // version 0 = failed to load (reported): the renderer skips it
        a.models.push_back({index, m->absolute, m->version, m->model});
    }
    for (EffectHandle h : effects_of(scene, preload)) {
        const AssetSlot* s = assets_.effect(h);
        if (s == nullptr || !s->effect) continue;  // failed to load (reported): its instances are skipped
        a.effects.push_back({render_effect_id(h.index, Particles::LoopOverride::Effect), s->path, s->version, s->effect});
        // The loop overrides that change the effect get their own entries (scripts may use them).
        const LoopKinds k = loop_kinds(*s->effect);
        for (const auto& [wanted, applies, label] :
             {std::tuple{Particles::LoopOverride::Off, k.loops, " (loop off)"},
              std::tuple{Particles::LoopOverride::On, k.one_shot, " (loop on)"}}) {
            if (!applies) continue;
            a.effects.push_back({render_effect_id(h.index, wanted), s->path + label, s->version, effect_desc(h, wanted)});
        }
    }
    if (const AssetSlot* env = assets_.environment(environment)) {
        a.environment.hdri = env->absolute;
        a.environment.rotation_degrees = env->rotation_degrees;
        a.environment.version = env->version;
        a.environment.data = env->environment;
    }
    if (const auto env = scene.registry().view<const EnvironmentSettings>(); !env.empty()) {
        const EnvironmentSettings& e = scene.registry().get<const EnvironmentSettings>(env.front());
        a.environment.exposure_ev = e.exposure_ev;
        a.environment.auto_exposure = e.auto_exposure;
        a.environment.sky = e.atmosphere ? RenderSky::Atmosphere : RenderSky::Hdri;
        a.environment.hdri_blend = e.hdri_blend;
        a.environment.fog = {e.fog_density, e.fog_anisotropy, e.fog_height, e.fog_height_falloff,
                             e.fog_albedo,  e.fog_ambient,    e.fog_range};
    }
    // Baked lightmaps (Phase 10b): the bake the scene's `lightmaps` component names.
    a.lightmaps.settings = pending ? lightmaps_.prepared_settings() : lightmaps_.settings();
    a.lightmaps.bundle = pending ? lightmaps_.prepared_bundle() : lightmaps_.bundle();
    a.lightmaps.version = pending ? lightmaps_.prepared_version() : lightmaps_.version();
    a.lightmaps.enabled = a.lightmaps.bundle != nullptr && a.lightmaps.settings.enabled;
    // The terrain (Phase 9a): its CPU heights; the renderer builds the GPU heights itself.
    // Several terrains: the first is a.terrain, the others a.more_terrains (file order).
    for (const SceneTerrain::Build* t : pending ? terrain_.prepared_all() : terrain_.active_all()) {
        if (t == nullptr) continue;
        const entt::entity e = scene.find(t->entity);
        if (e == entt::null || !scene.registry().all_of<Terrain>(e)) continue;
        RenderTerrain& rt = a.terrain.enabled ? a.more_terrains.emplace_back() : a.terrain;
        rt.enabled = true;
        rt.desc = scene.registry().get<const Terrain>(e).desc;
        rt.origin = SceneTerrain::origin_of(scene, e, t->heights->size);
        rt.version = t->version;
        rt.data = t->heights;
    }
    // The particle fluid (Phase 9d): its pool is created with the scene; the ground under it
    // comes from the terrain's heights.
    {
        const SceneTerrain::Build* t = pending ? terrain_.prepared() : terrain_.active();
        a.fluid = SceneFluid::asset(scene, a.terrain.enabled && t != nullptr ? t->heights.get() : nullptr,
                                    a.terrain.origin);
    }
    // Vegetation (Phase 9c): grass settings and the scattered layers, then the static layers
    // (mesh_renderer entities with an impostor).
    const SceneVegetation::Build* vb = pending ? vegetation_.prepared() : vegetation_.active();
    for (auto [e, v, id] : scene.registry().view<const Vegetation, const EntityId>().each()) {
        (void)e;
        (void)id;
        RenderVegetation& rv = a.vegetation;
        rv.enabled = a.terrain.enabled;
        rv.grass = v.desc.grass;
        const SceneVegetation::Build* b = pending ? vegetation_.prepared() : vegetation_.active();
        rv.version = b != nullptr ? b->version : 0;
        for (std::size_t i = 0; i < v.desc.layers.size(); ++i) {
            RenderVegetationLayer& l = rv.layers.emplace_back();
            l.desc = v.desc.layers[i];
            if (i < v.models.size() && assets_.model(v.models[i]) != nullptr) l.model = v.models[i].index;
            if (b != nullptr && i < b->instances.size()) l.instances = b->instances[i];
        }
        for (auto [oe, oc, ot] : scene.registry().view<const Ocean, const Transform>().each()) {
            (void)oe;
            (void)oc;
            rv.has_sea = true;
            rv.sea_level = ot.world_position().y;
            break;
        }
        if (!a.terrain.enabled) rv.layers.clear();  // scattered layers need a terrain
        break;
    }
    if (vb != nullptr && !vb->statics.empty()) {
        RenderVegetation& rv = a.vegetation;
        rv.enabled = true;
        rv.version = vb->version;
        if (!a.terrain.enabled) rv.grass.enabled = false;
        for (std::size_t k = 0; k < vb->statics.size(); ++k) {
            const SceneVegetation::StaticLayer& sl = vb->statics[k];
            RenderVegetationLayer& l = rv.layers.emplace_back();
            l.desc = sl.layer;
            const entt::entity e = static_cast<entt::entity>(sl.entities.front());
            if (const MeshRenderer* m = scene.registry().try_get<MeshRenderer>(e);
                m != nullptr && m->handle.valid() && assets_.model(m->handle) != nullptr) {
                l.model = m->handle.index;
            }
            const std::size_t slot = vb->layers.size() + k;
            if (slot < vb->instances.size()) l.instances = vb->instances[slot];
        }
    }
    // Foliage on meshes: one drawn layer per merged foliage layer, after the static layers.
    if (vb != nullptr && !vb->foliage.empty()) {
        RenderVegetation& rv = a.vegetation;
        rv.enabled = true;
        rv.version = vb->version;
        if (!a.terrain.enabled) rv.grass.enabled = false;
        for (std::size_t k = 0; k < vb->foliage.size(); ++k) {
            const SceneVegetation::FoliageLayer& fl = vb->foliage[k];
            RenderVegetationLayer& l = rv.layers.emplace_back();
            l.desc = fl.layer;
            const entt::entity e = static_cast<entt::entity>(fl.entity);
            if (const Foliage* f = scene.registry().try_get<Foliage>(e);
                f != nullptr && fl.layer_index < f->models.size() && assets_.model(f->models[fl.layer_index]) != nullptr) {
                l.model = f->models[fl.layer_index].index;
            }
            const std::size_t slot = vb->layers.size() + vb->statics.size() + k;
            if (slot < vb->instances.size()) l.instances = vb->instances[slot];
        }
    }
    // Clouds and weather (Phase 9c): the cloud passes join the scene's frame graph.
    a.weather = !scene.registry().view<const Weather>().empty();
    a.clouds = a.weather || !scene.registry().view<const Clouds>().empty();
    for (auto [e, c] : scene.registry().view<const Clouds>().each()) {
        (void)e;
        a.cloud_quality = c.desc.quality;
        break;
    }
    // Light probes (Phase 10a): the volumes in file order (the first, then the others), the
    // reflection probes.
    {
        std::vector<std::pair<std::uint64_t, RenderProbeVolume>> volumes;
        for (auto [e, lp, id] : scene.registry().view<const LightProbes, const EntityId>().each()) {
            volumes.push_back({id.order, RenderProbeVolume{lp.desc, glm::vec3(world_matrix(scene, e)[3])}});
        }
        std::sort(volumes.begin(), volumes.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
        for (std::size_t i = 0; i < volumes.size() && i < probes::kMaxProbeVolumes; ++i) {
            if (i == 0) {
                a.probes.volume = true;
                a.probes.desc = volumes[i].second.desc;
                a.probes.center = volumes[i].second.center;
            } else {
                a.probes.more_volumes.push_back(volumes[i].second);
            }
        }
        for (entt::entity e : reflection_probes_of(scene)) {
            RenderReflectionProbe& r = a.probes.reflection_probes.emplace_back();
            r.desc = scene.registry().get<const ReflectionProbe>(e).desc;
            r.position = glm::vec3(world_matrix(scene, e)[3]);
        }
    }
    // The first enabled directional light (file order): the procedural sky's first lighting.
    std::uint64_t first = ~0ull;
    for (auto [e, l, t, id] : scene.registry().view<const Light, const Transform, const EntityId>().each()) {
        (void)e;
        if (l.type != LightType::Directional || !l.enabled || id.order >= first) continue;
        first = id.order;
        a.environment.has_sun_direction = true;
        a.environment.sun_direction = glm::normalize(-glm::vec3(t.world()[2]));
    }
    return a;
}

void GameSession::render_assets_uploaded(const std::function<bool(std::uint32_t, std::uint64_t)>& resident) {
    if (pending_ && pending_->uploading) activate_pending();  // the swap waited for the upload
    for (const auto& [index, version] : requested_versions_) {
        if (index >= assets_.slots().size() || assets_.slots()[index].version != version) continue;
        // GPU residency of the models (destruction points an entity at a run-time model only
        // once it is resident, so no frame draws nothing).
        if (assets_.slots()[index].kind == AssetKind::Model && (!resident || resident(index, version))) {
            assets_.mark_uploaded(index, version);
        }
        // Bounds outlive the CPU copy (fallen trees: README "Falling trees").
        if (const AssetSlot& slot = assets_.slots()[index]; slot.kind == AssetKind::Model && slot.model) {
            model_bounds_[index] = {slot.model->bounds_min, slot.model->bounds_max};
        }
        // CPU copies of what the renderer now holds (a newer version still needs its data).
        assets_.release_cpu_data(index);
    }
}

}  // namespace engine
