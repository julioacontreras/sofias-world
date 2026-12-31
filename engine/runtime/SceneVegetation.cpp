#include "runtime/SceneVegetation.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <thread>

#include "assets/GltfLoader.h"
#include "core/JobSystem.h"
#include "core/Log.h"
#include "core/Profiler.h"
#include "scene/Scene.h"
#include "simulation/MeshScatter.h"
#include "simulation/TerrainHeightfield.h"

namespace engine {

SceneVegetation::~SceneVegetation() { wait(); }

namespace {

// Placement order of layers: the largest clearance first (the trees, then what grows around
// them), file order among equals.
std::vector<std::size_t> clearance_order(const std::vector<vegetation::ModelLayer>& layers) {
    std::vector<std::size_t> order(layers.size());
    for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t a, std::size_t b) { return layers[a].clearance > layers[b].clearance; });
    return order;
}

// Group ids of the exclusion grid: terrain layer i is i, foliage layer k is kFoliageGroup + k.
constexpr std::uint32_t kFoliageGroup = 1u << 16;

// A model's triangles in its own space (one mesh at the entity's origin, as the renderer and the
// physics draw it), unskinned primitives only.
struct LocalMesh {
    std::vector<glm::vec3> positions;
    std::vector<std::uint32_t> indices;
    std::string error;
};

LocalMesh extract_mesh(const SceneVegetation::MeshHost& host) {
    LocalMesh out;
    std::shared_ptr<const ModelData> model = host.data;
    if (!model) {
        auto loaded = std::make_shared<ModelData>();
        GltfLoadOptions options;
        options.load_textures = false;
        options.generate_lods = false;
        options.load_animations = false;
        if (!load_gltf_model(host.file, options, *loaded, out.error)) return out;
        model = std::move(loaded);
    }
    std::int32_t mesh = host.mesh_index;
    if (!host.mesh_name.empty()) {
        mesh = -2;
        for (std::size_t i = 0; i < model->meshes.size(); ++i) {
            if (model->meshes[i].name == host.mesh_name) mesh = static_cast<std::int32_t>(i);
        }
    }
    if (mesh == -2 || (mesh >= 0 && static_cast<std::size_t>(mesh) >= model->meshes.size())) {
        out.error = "the model has no such mesh";
        return out;
    }
    const glm::mat4 to_local =
        mesh >= 0 ? glm::inverse(model->meshes[static_cast<std::size_t>(mesh)].node_world) : glm::mat4(1.0f);
    std::vector<std::uint32_t> remap(model->vertices.size(), ~0u);
    for (const ModelPrimitive& p : model->primitives) {
        if (p.skinned()) continue;
        if (mesh >= 0 && p.mesh != static_cast<std::uint32_t>(mesh)) continue;
        if (mesh >= 0 && p.node != model->meshes[static_cast<std::size_t>(mesh)].first_node) continue;
        for (std::uint32_t i = p.first_index; i + 2 < p.first_index + p.index_count && i + 2 < model->indices.size(); i += 3) {
            for (std::uint32_t k = 0; k < 3; ++k) {
                const std::uint32_t v = model->indices[i + k];
                if (v >= model->vertices.size()) {
                    out.error = "the model has an index out of range";
                    return out;
                }
                if (remap[v] == ~0u) {
                    remap[v] = static_cast<std::uint32_t>(out.positions.size());
                    out.positions.push_back(glm::vec3(to_local * glm::vec4(model->vertices[v].position, 1.0f)));
                }
                out.indices.push_back(remap[v]);
            }
        }
    }
    return out;
}

}  // namespace

void SceneVegetation::scatter_foliage(Build& b, vegetation::ExclusionGrid* exclusion) {
    if (b.hosts.empty()) return;
    const auto start = std::chrono::steady_clock::now();
    // The drawn layers: every host's layers, merged when the model and settings are the same.
    std::vector<std::vector<std::size_t>> group_of(b.hosts.size());  // per host and layer: its drawn layer
    for (std::size_t h = 0; h < b.hosts.size(); ++h) {
        const MeshHost& host = b.hosts[h];
        for (std::size_t li = 0; li < host.desc.layers.size(); ++li) {
            const vegetation::ModelLayer& l = host.desc.layers[li];
            auto it = std::find_if(b.foliage.begin(), b.foliage.end(), [&](const FoliageLayer& f) { return f.layer == l; });
            if (it == b.foliage.end()) {
                b.foliage.push_back({l, host.entity, static_cast<std::uint32_t>(li), 0});
                it = b.foliage.end() - 1;
            }
            ++it->hosts;
            group_of[h].push_back(static_cast<std::size_t>(it - b.foliage.begin()));
        }
    }
    // Each model's triangles once (copies of a scan share them), then in world space per host.
    std::vector<LocalMesh> local;
    std::vector<std::size_t> local_of(b.hosts.size());
    for (std::size_t h = 0; h < b.hosts.size(); ++h) {
        const MeshHost& host = b.hosts[h];
        std::size_t found = local.size();
        for (std::size_t k = 0; k < h; ++k) {
            const MeshHost& o = b.hosts[k];
            if (o.model == host.model && o.model_version == host.model_version && o.mesh_index == host.mesh_index &&
                o.mesh_name == host.mesh_name) {
                found = local_of[k];
                break;
            }
        }
        if (found == local.size()) {
            local.push_back(extract_mesh(host));
            if (!local.back().error.empty()) {
                ENGINE_LOG_ERROR("Foliage on \"{}\": reading the model's triangles failed: {}; no foliage on it", host.model,
                                 local.back().error);
            }
        }
        local_of[h] = found;
    }
    // Under a terrain (a half-buried rock): no plant.
    auto buried = [&b](const glm::vec3& p) {
        auto under = [&p](const terrain::TerrainHeightfield* t, const glm::vec3& origin) {
            if (t == nullptr) return false;
            const float x = p.x - origin.x, z = p.z - origin.z;
            if (x < 0.0f || z < 0.0f || x > t->size || z > t->size || t->hole_at(x, z)) return false;
            return p.y < origin.y + t->height_at(x, z) - 0.05f;
        };
        if (under(b.heights.get(), b.origin)) return true;
        for (const Ground& g : b.more) {
            if (under(g.heights.get(), g.origin)) return true;
        }
        return false;
    };
    // Each host on its own (in parallel on the job system): its world-space triangles (a scan has
    // over a million), its layers largest clearance first, kept apart from each other by the host's
    // own grid and from the terrain's layers by the shared grid (read-only here).
    float max_clearance = 0.0f;
    for (const MeshHost& host : b.hosts) {
        for (const vegetation::ModelLayer& l : host.desc.layers) max_clearance = std::max(max_clearance, l.clearance);
    }
    max_clearance = std::min(max_clearance, 100.0f);
    struct HostResult {
        std::vector<std::vector<vegetation::Instance>> layers;  // per host layer
        std::vector<bool> truncated;
        std::uint64_t triangles = 0;
    };
    std::vector<HostResult> results(b.hosts.size());
    auto scatter_host = [&](std::uint32_t hi) {
        const std::size_t h = hi;
        const MeshHost& host = b.hosts[h];
        const LocalMesh& m = local[local_of[h]];
        HostResult& res = results[h];
        res.layers.resize(host.desc.layers.size());
        res.truncated.assign(host.desc.layers.size(), false);
        if (!m.error.empty() || m.indices.empty()) return;
        std::vector<glm::vec3> world;
        world.reserve(m.positions.size());
        for (const glm::vec3& p : m.positions) world.push_back(glm::vec3(host.world * glm::vec4(p, 1.0f)));
        std::vector<std::uint32_t> flipped;
        std::span<const std::uint32_t> indices(m.indices);
        if (glm::determinant(glm::mat3(host.world)) < 0.0f) {  // mirrored: reversed winding keeps normals outward
            flipped = m.indices;
            for (std::size_t i = 0; i + 2 < flipped.size(); i += 3) std::swap(flipped[i + 1], flipped[i + 2]);
            indices = flipped;
        }
        res.triangles = m.indices.size() / 3;
        const vegetation::MeshTriangles triangles = vegetation::prepare_triangles(world, indices);
        vegetation::ExclusionGrid own(max_clearance);
        for (std::size_t li : clearance_order(host.desc.layers)) {
            vegetation::MeshScatterInput in;
            in.positions = world;
            in.indices = indices;
            in.triangles = &triangles;
            in.water = b.water;
            in.seed = vegetation::scatter_hash3(host.desc.seed, static_cast<std::uint32_t>(h), b.seed);
            in.buried = buried;
            in.exclusion = own.active() ? &own : nullptr;
            in.exclusion_group = kFoliageGroup + static_cast<std::uint32_t>(group_of[h][li]);
            in.blocked_by = exclusion;
            vegetation::MeshScatterResult r =
                vegetation::scatter_on_mesh(in, host.desc.layers[li], static_cast<std::uint32_t>(li));
            res.layers[li] = std::move(r.instances);
            res.truncated[li] = r.truncated;
        }
    };
    if (b.jobs != nullptr && b.jobs->worker_count() > 0 && b.hosts.size() > 1) {
        b.jobs->parallel_for(static_cast<std::uint32_t>(b.hosts.size()), scatter_host, JobPriority::Background);
    } else {
        for (std::uint32_t h = 0; h < b.hosts.size(); ++h) scatter_host(h);
    }
    // Then in file order: the clearance between the hosts' instances (where scans overlap), the
    // drawn layers' lists and the instance limit. Deterministic whatever the threads did.
    std::vector<std::vector<vegetation::Instance>> out(b.foliage.size());
    std::vector<bool> truncated(b.foliage.size(), false);
    for (std::size_t h = 0; h < b.hosts.size(); ++h) {
        const MeshHost& host = b.hosts[h];
        b.foliage_triangles += results[h].triangles;
        for (std::size_t li : clearance_order(host.desc.layers)) {
            const vegetation::ModelLayer& l = host.desc.layers[li];
            const std::size_t k = group_of[h][li];
            const auto group = kFoliageGroup + static_cast<std::uint32_t>(k);
            truncated[k] = truncated[k] || results[h].truncated[li];
            for (const vegetation::Instance& inst : results[h].layers[li]) {
                const glm::vec3 ground = inst.position + glm::vec3(0.0f, l.sink * inst.scale, 0.0f);
                if (exclusion != nullptr && h > 0 && exclusion->blocked(ground, l.clearance, group)) continue;
                if (out[k].size() >= vegetation::kMaxInstancesPerLayer) {
                    truncated[k] = true;
                    break;
                }
                out[k].push_back(inst);
                if (exclusion != nullptr) exclusion->add(ground, l.clearance, group);
            }
        }
    }
    for (std::size_t k = 0; k < b.foliage.size(); ++k) {
        if (truncated[k]) {
            ENGINE_LOG_WARN("Foliage layer \"{}\": more than {} instances; the rest are dropped (lower the density)",
                            b.foliage[k].layer.name, vegetation::kMaxInstancesPerLayer);
        }
        b.total += out[k].size();
        b.instances.push_back(std::make_shared<const std::vector<vegetation::Instance>>(std::move(out[k])));
    }
    b.foliage_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

void SceneVegetation::run(Build& b) {
    ENGINE_PROFILE_SCOPE("Vegetation scatter");
    const auto start = std::chrono::steady_clock::now();
    // The clearance between layers (Poisson terrain layers and every foliage layer).
    float max_clearance = 0.0f;
    if (b.distribution == vegetation::Distribution::Poisson) {
        for (const vegetation::ModelLayer& l : b.layers) max_clearance = std::max(max_clearance, l.clearance);
    }
    for (const MeshHost& h : b.hosts) {
        for (const vegetation::ModelLayer& l : h.desc.layers) max_clearance = std::max(max_clearance, l.clearance);
    }
    vegetation::ExclusionGrid exclusion(std::min(max_clearance, 100.0f));
    vegetation::ScatterInput in;
    in.heights = b.heights.get();
    in.material = b.material;
    in.origin = b.origin;
    in.water = b.water;
    in.seed = b.seed;
    in.distribution = b.distribution;
    in.exclusion = b.distribution == vegetation::Distribution::Poisson && exclusion.active() ? &exclusion : nullptr;
    b.instances.resize(b.layers.size());
    for (std::size_t i : clearance_order(b.layers)) {
        in.exclusion_group = static_cast<std::uint32_t>(i);
        in.mask = i < b.masks.size() ? b.masks[i].get() : nullptr;  // on the main terrain's square only
        vegetation::LayerResult r = vegetation::scatter_layer(in, b.layers[i], static_cast<std::uint32_t>(i));
        // The other terrains: same rules, another seed per terrain, appended to the list.
        for (std::size_t k = 0; k < b.more.size(); ++k) {
            const Ground& g = b.more[k];
            vegetation::ScatterInput gi = in;
            gi.heights = g.heights.get();
            gi.material = g.material;
            gi.origin = g.origin;
            gi.water.beach_height = g.beach_height;
            gi.seed = in.seed * 0x9E3779B9u + static_cast<std::uint32_t>(k + 1) * 0x85EBCA6Bu;
            gi.mask = nullptr;
            vegetation::LayerResult more = vegetation::scatter_layer(gi, b.layers[i], static_cast<std::uint32_t>(i));
            const std::size_t room = vegetation::kMaxInstancesPerLayer - std::min<std::size_t>(r.instances.size(),
                                                                                                vegetation::kMaxInstancesPerLayer);
            r.truncated = r.truncated || more.truncated || more.instances.size() > room;
            r.instances.insert(r.instances.end(), more.instances.begin(),
                               more.instances.begin() + static_cast<std::ptrdiff_t>(std::min(room, more.instances.size())));
        }
        if (r.truncated) {
            ENGINE_LOG_WARN("Vegetation layer \"{}\": more than {} instances pass the rules; the rest are dropped (lower "
                            "the density or narrow the rules)",
                            b.layers[i].name, vegetation::kMaxInstancesPerLayer);
        }
        b.total += r.instances.size();
        b.instances[i] = std::make_shared<const std::vector<vegetation::Instance>>(std::move(r.instances));
    }
    for (const StaticLayer& sl : b.statics) {  // mesh_renderer entities with an impostor
        b.total += sl.instances.size();
        b.instances.push_back(std::make_shared<const std::vector<vegetation::Instance>>(sl.instances));
    }
    scatter_foliage(b, exclusion.active() ? &exclusion : nullptr);  // after the statics in `instances`
    build_colliders(b);
    b.build_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    b.done.store(true, std::memory_order_release);
}

void SceneVegetation::build_colliders(Build& b) {
    // Every layer's first instance in the concatenated order (layers, statics, foliage).
    std::vector<std::uint32_t> first(b.instances.size(), 0u);
    for (std::size_t i = 1; i < b.instances.size(); ++i) {
        first[i] = first[i - 1] + static_cast<std::uint32_t>(b.instances[i - 1] ? b.instances[i - 1]->size() : 0u);
    }
    if (b.trunks.enabled) {
        // Pooled near the player: the trunks bucketed by cell for the nearest-trunk queries.
        Build::TrunkCells& tc = b.trunk_cells;
        struct Trunk {
            glm::ivec2 cell;
            CapsulePlacement capsule;
            std::uint32_t instance;
        };
        std::vector<Trunk> all;
        glm::ivec2 lo(std::numeric_limits<int>::max()), hi(std::numeric_limits<int>::min());
        for (std::size_t i = 0; i < b.layers.size(); ++i) {
            const vegetation::TrunkCollider& c = b.layers[i].collider;
            if (!(c.radius > 0.0f) || !b.instances[i]) continue;
            const float height = c.height > 0.0f ? c.height : 8.0f * c.radius;
            for (std::size_t k = 0; k < b.instances[i]->size(); ++k) {
                const vegetation::Instance& in = (*b.instances[i])[k];
                const glm::ivec2 cell(static_cast<int>(std::floor(in.position.x / kPoolCell)),
                                      static_cast<int>(std::floor(in.position.z / kPoolCell)));
                lo = glm::min(lo, cell);
                hi = glm::max(hi, cell);
                all.push_back({cell, {in.position, c.radius * in.scale, height * in.scale},
                               first[i] + static_cast<std::uint32_t>(k)});
            }
        }
        if (all.empty()) return;
        tc.first = lo;
        tc.count = hi - lo + 1;
        const std::size_t cells = static_cast<std::size_t>(tc.count.x) * static_cast<std::size_t>(tc.count.y);
        tc.starts.assign(cells + 1, 0u);
        auto index = [&](const glm::ivec2& c) {
            return static_cast<std::size_t>(c.y - lo.y) * static_cast<std::size_t>(tc.count.x) +
                   static_cast<std::size_t>(c.x - lo.x);
        };
        for (const Trunk& t : all) ++tc.starts[index(t.cell) + 1];
        for (std::size_t i = 0; i < cells; ++i) tc.starts[i + 1] += tc.starts[i];
        tc.trunks.resize(all.size());
        tc.instances.resize(all.size());
        std::vector<std::uint32_t> fill(tc.starts.begin(), tc.starts.end() - 1);
        for (const Trunk& t : all) {
            const std::uint32_t slot = fill[index(t.cell)]++;
            tc.trunks[slot] = t.capsule;
            tc.instances[slot] = t.instance;
        }
        b.collider_capsules = all.size();
        return;
    }
    // Bucket every trunk by tile, then cook one compound per tile (Jolt keeps a bounding
    // volume tree per compound, so a tile far from everything costs the broad phase one box).
    struct TileTrunks {
        std::vector<CapsulePlacement> capsules;
        std::vector<std::uint32_t> instances;
    };
    std::unordered_map<std::uint64_t, TileTrunks> tiles;
    for (std::size_t i = 0; i < b.layers.size(); ++i) {
        const vegetation::TrunkCollider& c = b.layers[i].collider;
        if (!(c.radius > 0.0f) || !b.instances[i]) continue;
        const float height = c.height > 0.0f ? c.height : 8.0f * c.radius;
        for (std::size_t k = 0; k < b.instances[i]->size(); ++k) {
            const vegetation::Instance& in = (*b.instances[i])[k];
            const auto tx = static_cast<std::int32_t>(std::floor(in.position.x / kColliderTile));
            const auto tz = static_cast<std::int32_t>(std::floor(in.position.z / kColliderTile));
            const std::uint64_t key = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(tx)) << 32) |
                                      static_cast<std::uint32_t>(tz);
            TileTrunks& t = tiles[key];
            t.capsules.push_back({in.position, c.radius * in.scale, height * in.scale});
            t.instances.push_back(first[i] + static_cast<std::uint32_t>(k));
        }
    }
    b.colliders.reserve(tiles.size());
    for (auto& [key, tile] : tiles) {
        (void)key;
        std::vector<CapsulePlacement>& capsules = tile.capsules;
        // Local coordinates around the tile's lowest trunk base keep the floats small.
        glm::vec3 origin = capsules.front().base;
        for (const CapsulePlacement& c : capsules) origin = glm::min(origin, c.base);
        for (CapsulePlacement& c : capsules) c.base -= origin;
        std::string error;
        CookedShapeRef shape = cook_capsule_compound(capsules, error);
        if (!shape) {
            ENGINE_LOG_ERROR("Vegetation colliders: {}", error);
            continue;
        }
        b.collider_capsules += capsules.size();
        b.colliders.push_back({origin, std::move(shape), std::move(capsules), std::move(tile.instances)});
    }
    // Same order every run (the map's order is not): physics results depend on body order.
    std::sort(b.colliders.begin(), b.colliders.end(), [](const Build::ColliderTile& x, const Build::ColliderTile& y) {
        return x.origin.x != y.origin.x ? x.origin.x < y.origin.x : x.origin.z < y.origin.z;
    });
}

bool SceneVegetation::prepare(const Scene& scene, std::shared_ptr<const terrain::TerrainHeightfield> heights,
                              std::uint64_t terrain_version, const terrain::TerrainMaterial& material,
                              const glm::vec3& origin, const vegetation::WaterLine& water, JobSystem* jobs,
                              std::vector<Ground> more, std::vector<StaticLayer> statics, std::vector<MeshHost> hosts) {
    const Vegetation* found = nullptr;
    std::uint64_t first = ~0ull;
    for (auto [e, v, id] : scene.registry().view<const Vegetation, const EntityId>().each()) {
        (void)e;
        if (id.order < first) {
            first = id.order;
            found = &v;
        }
    }
    // Scattered layers need a terrain; static layers (mesh_renderer impostors) do not.
    static const std::vector<vegetation::ModelLayer> kNoLayers;
    const std::vector<vegetation::ModelLayer>& layers = found != nullptr && heights ? found->desc.layers : kNoLayers;
    if (layers.empty() && statics.empty() && hosts.empty()) {
        prepared_.reset();
        return true;
    }
    const std::uint32_t seed = found != nullptr ? found->desc.seed : 1u;
    const vegetation::TrunkPool trunks = found != nullptr ? found->desc.trunks : vegetation::TrunkPool{};
    const vegetation::Distribution distribution = found != nullptr ? found->desc.distribution : vegetation::Distribution::Grid;
    auto matches = [&](const std::shared_ptr<Build>& b) {
        return b && b->layers == layers && b->seed == seed && b->terrain_version == terrain_version && b->statics == statics &&
               b->heights == heights && b->material == material && b->origin == origin &&
               b->water.has_sea == water.has_sea && b->water.sea_level == water.sea_level &&
               b->water.beach_height == water.beach_height && b->more == more && b->trunks == trunks &&
               b->distribution == distribution && b->hosts == hosts && b->masks.empty();
    };
    auto settle = [&](const std::shared_ptr<Build>& b) {
        if (!b->done.load(std::memory_order_acquire)) return false;
        if (!b->logged) {
            b->logged = true;
            ENGINE_LOG_INFO("Vegetation: {} layers ({}), {} instances scattered in {:.0f} ms; {} trunk colliders in {} tiles",
                            b->layers.size(), b->distribution == vegetation::Distribution::Poisson ? "Poisson" : "grid",
                            b->total, b->build_ms, b->collider_capsules, b->colliders.size());
            if (!b->hosts.empty()) {
                ENGINE_LOG_INFO("  foliage: {} meshes, {} triangles, scattered in {:.0f} ms", b->hosts.size(),
                                b->foliage_triangles, b->foliage_ms);
            }
            for (std::size_t k = 0; k < b->foliage.size(); ++k) {
                const std::size_t slot = b->layers.size() + b->statics.size() + k;
                ENGINE_LOG_INFO("  foliage layer \"{}\" ({}): {} instances on {} meshes",
                                b->foliage[k].layer.name, b->foliage[k].layer.model,
                                slot < b->instances.size() && b->instances[slot] ? b->instances[slot]->size() : 0u,
                                b->foliage[k].hosts);
            }
            for (const StaticLayer& sl : b->statics) {
                ENGINE_LOG_INFO("  static layer \"{}\" ({}): {} mesh_renderer entities with an impostor", sl.layer.name,
                                sl.layer.model, sl.instances.size());
            }
            for (std::size_t i = 0; i < b->layers.size(); ++i) {
                ENGINE_LOG_INFO("  layer \"{}\" ({}): {} instances", b->layers[i].name, b->layers[i].model,
                                b->instances[i] ? b->instances[i]->size() : 0u);
            }
        }
        return true;
    };
    if (matches(active_)) {
        prepared_ = active_;
        return true;
    }
    if (matches(prepared_)) return settle(prepared_);
    if (matches(building_)) {
        prepared_ = building_;
        return settle(prepared_);
    }
    auto b = std::make_shared<Build>();
    b->layers = layers;
    b->seed = seed;
    b->statics = std::move(statics);
    b->terrain_version = terrain_version;
    b->material = material;
    b->origin = origin;
    b->water = water;
    b->heights = std::move(heights);
    b->more = std::move(more);
    b->trunks = trunks;
    b->distribution = distribution;
    b->hosts = std::move(hosts);
    b->jobs = jobs;
    b->version = next_version_++;
    building_ = prepared_ = b;
    if (jobs != nullptr && jobs->worker_count() > 0) {
        jobs->submit([b] { run(*b); }, JobPriority::Background);
    } else {
        run(*b);
    }
    return settle(b);
}

void SceneVegetation::wait() {
    for (const std::shared_ptr<Build>& b : {building_, rescatter_}) {
        if (!b) continue;
        while (!b->done.load(std::memory_order_acquire)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

bool SceneVegetation::rescatter(std::shared_ptr<const terrain::TerrainHeightfield> heights, std::uint64_t terrain_version,
                                std::vector<std::shared_ptr<const vegetation::PlacementMask>> masks, JobSystem* jobs) {
    if (!active_ || !active_->done.load(std::memory_order_acquire)) return false;
    if (rescatter_) {  // one at a time: the newer request replaces the one in flight once it ends
        while (!rescatter_->done.load(std::memory_order_acquire)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const Build& a = *active_;
    auto b = std::make_shared<Build>();
    b->layers = a.layers;
    b->seed = a.seed;
    b->statics = a.statics;
    b->terrain_version = heights ? terrain_version : a.terrain_version;
    b->material = a.material;
    b->origin = a.origin;
    b->water = a.water;
    b->heights = heights ? std::move(heights) : a.heights;
    b->more = a.more;
    b->trunks = a.trunks;
    b->distribution = a.distribution;
    b->hosts = a.hosts;
    b->masks = std::move(masks);
    b->jobs = jobs;
    b->version = next_version_++;
    rescatter_ = b;
    if (jobs != nullptr && jobs->worker_count() > 0) {
        jobs->submit([b] { run(*b); }, JobPriority::Background);
    } else {
        run(*b);
    }
    return true;
}

const SceneVegetation::Build* SceneVegetation::take_rescattered() {
    if (!rescatter_ || !rescatter_->done.load(std::memory_order_acquire)) return nullptr;
    const bool was_prepared = prepared_ == active_;
    active_ = std::move(rescatter_);
    rescatter_.reset();
    if (was_prepared) prepared_ = active_;  // no pending scene: the prepared one follows
    active_->logged = true;
    ENGINE_LOG_INFO("Vegetation scattered again: {} instances in {:.0f} ms ({} layers with a mask)", active_->total,
                    active_->build_ms,
                    std::count_if(active_->masks.begin(), active_->masks.end(), [](const auto& m) { return m != nullptr; }));
    return active_.get();
}

void SceneVegetation::activate() {
    if (rescatter_) {  // a run-time scatter of the scene that goes: dropped
        while (!rescatter_->done.load(std::memory_order_acquire)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        rescatter_.reset();
    }
    active_ = prepared_;
}

void SceneVegetation::clear() { prepared_.reset(); }

}  // namespace engine
