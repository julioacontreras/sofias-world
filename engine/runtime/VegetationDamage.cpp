#include "runtime/VegetationDamage.h"

#include <algorithm>
#include <cmath>
#include <string>

#include <glm/gtc/matrix_transform.hpp>

#include "core/Log.h"
#include "physics/PhysicsWorld.h"

namespace engine {

namespace {

std::uint64_t cell_key(int x, int z) {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) | static_cast<std::uint32_t>(z);
}

int cell_of(float v) { return static_cast<int>(std::floor(v / VegetationDamage::kCell)); }

constexpr float kWoodDensity = 600.0f;   // kg/m^3: the trunk
constexpr float kCrownDensity = 30.0f;   // kg/m^3: leaves and branches, mostly air

float capsule_volume(float r, float h) {
    const float cyl = std::max(h - 2.0f * r, 0.0f);
    return 3.14159265f * r * r * cyl + 4.18879f * r * r * r;
}

}  // namespace

void VegetationDamage::start(const SceneVegetation::Build& build, const vegetation::FallenDesc& fallen,
                             std::vector<LayerModel> models, PhysicsWorld* world, std::uint64_t owner, float friction,
                             std::vector<BodyId> tile_bodies) {
    stop();
    build_ = &build;
    desc_ = fallen;
    models_ = std::move(models);
    world_ = world;
    owner_ = owner;
    friction_ = friction;
    first_.assign(build.instances.size(), 0u);
    std::uint32_t total = 0;
    for (std::size_t i = 0; i < build.instances.size(); ++i) {
        first_[i] = total;
        total += static_cast<std::uint32_t>(build.instances[i] ? build.instances[i]->size() : 0u);
    }
    mask_.resize(total);
    tile_bodies_ = std::move(tile_bodies);
    tile_dirty_.assign(build.colliders.size(), 0);
    for (std::uint32_t t = 0; t < build.colliders.size(); ++t) {
        for (std::uint32_t inst : build.colliders[t].instances) tile_of_[inst] = t;
    }
    // The trees the wind can fell.
    min_wind_ = 0.0f;
    for (std::uint32_t slot = 0; slot < build.instances.size(); ++slot) {
        const vegetation::ModelLayer& l = layer_desc(slot);
        if (!l.fall.enabled || !(l.fall.wind > 0.0f) || !build.instances[slot]) continue;
        min_wind_ = min_wind_ > 0.0f ? std::min(min_wind_, l.fall.wind) : l.fall.wind;
        const auto& list = *build.instances[slot];
        for (std::uint32_t k = 0; k < list.size(); ++k) {
            wind_grid_[cell_key(cell_of(list[k].position.x), cell_of(list[k].position.z))].push_back(first_[slot] + k);
        }
    }
}

void VegetationDamage::stop() {
    if (world_ != nullptr) {
        for (const Tree& t : trees_) {
            if (world_->valid(t.body)) world_->destroy_body(t.body);
        }
    }
    trees_.clear();
    ghosts_.clear();
    blasts_.clear();
    events_.clear();
    grid_.clear();
    grid_built_ = false;
    wind_grid_.clear();
    tile_of_.clear();
    tile_bodies_.clear();
    tile_dirty_.clear();
    shapes_.clear();
    shape_info_.clear();
    mask_.resize(0);
    first_.clear();
    models_.clear();
    build_ = nullptr;
    world_ = nullptr;
    fallen_total_ = 0;
    wind_timer_ = wind_tokens_ = 0.0f;
    trunks_changed_ = false;
}

std::uint32_t VegetationDamage::layer_of(std::uint32_t instance) const {
    const auto it = std::upper_bound(first_.begin(), first_.end(), instance);
    // Empty layers share a first index with the next: take the last layer starting at or before it
    // that has instances.
    std::uint32_t slot = static_cast<std::uint32_t>(std::distance(first_.begin(), it)) - 1u;
    return slot;
}

const vegetation::ModelLayer& VegetationDamage::layer_desc(std::uint32_t slot) const {
    const SceneVegetation::Build& b = *build_;
    if (slot < b.layers.size()) return b.layers[slot];
    slot -= static_cast<std::uint32_t>(b.layers.size());
    if (slot < b.statics.size()) return b.statics[slot].layer;
    slot -= static_cast<std::uint32_t>(b.statics.size());
    return b.foliage[slot].layer;
}

const vegetation::Instance& VegetationDamage::instance_at(std::uint32_t slot, std::uint32_t instance) const {
    return (*build_->instances[slot])[instance - first_[slot]];
}

void VegetationDamage::ensure_grid() {
    if (grid_built_ || build_ == nullptr) return;
    grid_built_ = true;
    for (std::uint32_t slot = 0; slot < build_->instances.size(); ++slot) {
        if (!build_->instances[slot]) continue;
        const vegetation::ModelLayer& l = layer_desc(slot);
        const bool touchable = l.blast_mode() != vegetation::BlastMode::None || l.fall.enabled || l.collider.radius > 0.0f;
        if (!touchable) continue;
        const auto& list = *build_->instances[slot];
        for (std::uint32_t k = 0; k < list.size(); ++k) {
            grid_[cell_key(cell_of(list[k].position.x), cell_of(list[k].position.z))].push_back(first_[slot] + k);
        }
    }
}

template <typename F>
void VegetationDamage::for_each_near(const glm::vec3& p, float radius, F&& f) const {
    const int x0 = cell_of(p.x - radius), x1 = cell_of(p.x + radius);
    const int z0 = cell_of(p.z - radius), z1 = cell_of(p.z + radius);
    for (int z = z0; z <= z1; ++z) {
        for (int x = x0; x <= x1; ++x) {
            const auto it = grid_.find(cell_key(x, z));
            if (it == grid_.end()) continue;
            for (std::uint32_t inst : it->second) f(inst);
        }
    }
}

bool VegetationDamage::remove(std::uint32_t instance) {
    if (!mask_.set(instance)) return false;
    if (const auto it = tile_of_.find(instance); it != tile_of_.end()) tile_dirty_[it->second] = 1;
    if (build_->trunks.enabled) trunks_changed_ = true;
    return true;
}

void VegetationDamage::rebuild_dirty_tiles() {
    if (world_ == nullptr) return;
    for (std::uint32_t t = 0; t < tile_dirty_.size(); ++t) {
        if (tile_dirty_[t] != 1 || t >= tile_bodies_.size() || !tile_bodies_[t].valid()) continue;
        tile_dirty_[t] = 2;  // changed since the start (restore puts it back)
        const SceneVegetation::Build::ColliderTile& tile = build_->colliders[t];
        std::vector<CapsulePlacement> left;
        left.reserve(tile.capsules.size());
        for (std::size_t i = 0; i < tile.capsules.size(); ++i) {
            if (!mask_.test(tile.instances[i])) left.push_back(tile.capsules[i]);
        }
        if (left.empty()) {
            world_->set_body_in_world(tile_bodies_[t], false);
            continue;
        }
        std::string error;
        CookedShapeRef shape = cook_capsule_compound(left, error);
        if (!shape) {
            ENGINE_LOG_ERROR("Vegetation: trunk tile: {}", error);
            continue;
        }
        world_->set_body_shape(tile_bodies_[t], shape, 0.0f);
    }
}

const CookedShapeRef& VegetationDamage::tree_shape(std::uint32_t layer, float scale, float& mass, float& height,
                                                   float& lift) {
    const auto q = static_cast<std::uint32_t>(std::lround(scale * 20.0f));  // 5% steps
    const std::uint64_t key = (std::uint64_t{layer} << 32) | q;
    const float s = static_cast<float>(q) / 20.0f;
    auto it = shapes_.find(key);
    if (it != shapes_.end()) {
        const glm::vec3 info = shape_info_[key];
        mass = info.x;
        height = info.y;
        lift = info.z;
        return it->second;
    }
    const vegetation::ModelLayer& l = layer_desc(layer);
    const LayerModel* m = layer < models_.size() ? &models_[layer] : nullptr;
    // Height: the model's, else the collider's, else 8 m.
    float h = m != nullptr && m->has_bounds ? (m->bounds_max.y - std::max(m->bounds_min.y, 0.0f)) : 0.0f;
    if (!(h > 0.1f)) h = l.collider.height > 0.0f ? l.collider.height : (l.collider.radius > 0.0f ? 8.0f * l.collider.radius : 8.0f);
    h *= s;
    float trunk_r = l.collider.radius > 0.0f ? l.collider.radius * s : 0.03f * h;
    trunk_r = std::clamp(trunk_r, 0.03f, 0.25f * h);
    float crown_r = 0.0f;
    if (m != nullptr && m->has_bounds) {
        const glm::vec3 e = (m->bounds_max - m->bounds_min) * s;
        crown_r = 0.12f * std::max(e.x, e.z);  // a quarter of the half-width: branches give way
    }
    crown_r = std::clamp(crown_r, trunk_r, 0.15f * h);
    std::vector<CapsulePlacement> caps;
    caps.push_back({glm::vec3(0.0f), trunk_r, std::max(h * 0.95f, 2.0f * trunk_r + 0.01f)});
    if (crown_r > trunk_r * 1.5f && h > 1.0f) {
        const float crown_base = 0.4f * h;
        caps.push_back({glm::vec3(0.0f, crown_base, 0.0f), crown_r, std::max(h - crown_base, 2.0f * crown_r + 0.01f)});
    }
    std::string error;
    CookedShapeRef shape = cook_capsule_compound(caps, error);
    if (!shape) ENGINE_LOG_ERROR("Vegetation: fallen tree shape: {}", error);
    mass = kWoodDensity * capsule_volume(caps[0].radius, caps[0].height);
    if (caps.size() > 1) mass += kCrownDensity * capsule_volume(caps[1].radius, caps[1].height);
    mass = std::max(mass, 5.0f);
    height = h;
    lift = 0.05f + 0.3f * trunk_r;
    shape_info_[key] = glm::vec3(mass, height, lift);
    return shapes_.emplace(key, std::move(shape)).first->second;
}

void VegetationDamage::to_ghost(const Tree& t) {
    Ghost g;
    g.layer = t.layer;
    g.scale = t.scale;
    g.position = t.position;
    g.rotation = t.rotation;
    g.depth = 0.5f + 0.15f * t.scale * 8.0f;
    ghosts_.push_back(g);
}

void VegetationDamage::topple(std::uint32_t instance, const glm::vec3& direction, float speed, Cause cause) {
    const std::uint32_t layer = layer_of(instance);
    const vegetation::Instance& in = instance_at(layer, instance);
    if (!remove(instance)) return;
    ++fallen_total_;
    events_.push_back({layer, in.position, cause, true});
    if (world_ == nullptr) return;
    rebuild_dirty_tiles();  // its own trunk out of the way before its body appears
    float mass = 0.0f, height = 0.0f, lift = 0.0f;
    const CookedShapeRef& shape = tree_shape(layer, in.scale, mass, height, lift);
    if (!shape) return;
    // The oldest body goes when the budget is used up (it sinks into the ground).
    if (trees_.size() >= std::max<std::uint32_t>(desc_.budget, 1u)) {
        auto oldest = std::min_element(trees_.begin(), trees_.end(),
                                       [](const Tree& a, const Tree& b) { return a.order < b.order; });
        to_ghost(*oldest);
        world_->destroy_body(oldest->body);
        trees_.erase(oldest);
    }
    const glm::quat rot = vegetation::instance_rotation(in);
    const glm::vec3 up = rot * glm::vec3(0.0f, 1.0f, 0.0f);
    BodyDesc d;
    d.type = RigidBodyType::Dynamic;
    d.shape.type = ShapeType::Cooked;
    d.shape.cooked = shape;
    d.position = in.position + glm::vec3(0.0f, lift, 0.0f);
    d.rotation = rot;
    d.mass = mass;
    d.linear_damping = 0.1f;
    d.angular_damping = 0.3f;
    d.material = {friction_, 0.0f};
    d.layer = kLayerDefault;
    d.user_data = owner_;
    std::string error;
    const BodyId id = world_->create_body(d, error);
    if (!id.valid()) {
        ENGINE_LOG_ERROR("Vegetation: fallen tree: {}", error);
        return;
    }
    // Pushed at the crown: it tips over around its base.
    glm::vec3 dir(direction.x, 0.0f, direction.z);
    if (glm::dot(dir, dir) < 1e-6f) dir = glm::vec3(1.0f, 0.0f, 0.0f);
    dir = glm::normalize(dir);
    const glm::vec3 crown = d.position + up * (0.7f * height);
    world_->add_impulse(id, dir * (mass * speed), crown);
    Tree t;
    t.body = id;
    t.instance = instance;
    t.layer = layer;
    t.scale = in.scale;
    t.position = t.previous_position = d.position;
    t.rotation = t.previous_rotation = rot;
    t.order = next_order_++;
    trees_.push_back(t);
}

VegetationDamage::BlastResult VegetationDamage::blast(const glm::vec3& center, float radius, float strength,
                                                      const glm::vec3& eye) {
    BlastResult r;
    if (build_ == nullptr || !(radius > 0.0f) || !(strength > 0.0f)) return r;
    ensure_grid();
    scratch_.clear();
    for_each_near(center, radius, [&](std::uint32_t inst) {
        if (mask_.test(inst)) return;
        const std::uint32_t layer = layer_of(inst);
        const vegetation::Instance& in = instance_at(layer, inst);
        const float d = glm::length(in.position - center);
        const vegetation::BlastEffect e = vegetation::blast_effect(layer_desc(layer), in.seed, d, radius, strength);
        if (e == vegetation::BlastEffect::Remove) {
            if (remove(inst)) {
                ++r.removed;
                events_.push_back({layer, in.position, Cause::Blast, false});
            }
        } else if (e == vegetation::BlastEffect::Fall) {
            scratch_.push_back({d, inst});
        }
    });
    // The nearest fall as bodies; beyond the cap or far from the camera they are removed.
    std::sort(scratch_.begin(), scratch_.end());
    std::uint32_t bodies = 0;
    for (const auto& [d, inst] : scratch_) {
        const std::uint32_t layer = layer_of(inst);
        const vegetation::Instance& in = instance_at(layer, inst);
        const bool body = bodies < kMaxFallsPerBlast && glm::length(in.position - eye) < kBodyReach;
        if (body) {
            const float push = vegetation::blast_push(d, radius, strength);
            topple(inst, in.position - center, 2.0f + 2.5f * std::min(push, 3.0f), Cause::Blast);
            ++bodies;
        } else if (remove(inst)) {
            ++fallen_total_;
            events_.push_back({layer, in.position, Cause::Blast, true});
        }
        ++r.felled;
    }
    rebuild_dirty_tiles();
    // The wave (newest first; the oldest drops out beyond kMaxRenderBlasts).
    Blast b;
    b.wave = {center, 0.0f, radius, strength};
    blasts_.insert(blasts_.begin(), b);
    if (blasts_.size() > kMaxRenderBlasts) blasts_.resize(kMaxRenderBlasts);
    return r;
}

std::uint32_t VegetationDamage::fell(const glm::vec3& point, float radius, const glm::vec3& direction,
                                     const glm::vec3& eye) {
    if (build_ == nullptr || !(radius > 0.0f)) return 0;
    ensure_grid();
    scratch_.clear();
    for_each_near(point, radius, [&](std::uint32_t inst) {
        if (mask_.test(inst)) return;
        const std::uint32_t layer = layer_of(inst);
        const vegetation::ModelLayer& l = layer_desc(layer);
        if (!l.fall.enabled && !(l.collider.radius > 0.0f)) return;
        const vegetation::Instance& in = instance_at(layer, inst);
        const glm::vec2 off(in.position.x - point.x, in.position.z - point.z);
        const float d = glm::length(off);
        if (d <= radius) scratch_.push_back({d, inst});
    });
    std::sort(scratch_.begin(), scratch_.end());
    std::uint32_t n = 0;
    for (const auto& [d, inst] : scratch_) {
        const std::uint32_t layer = layer_of(inst);
        const vegetation::Instance& in = instance_at(layer, inst);
        glm::vec3 dir = direction;
        if (glm::dot(glm::vec2(dir.x, dir.z), glm::vec2(dir.x, dir.z)) < 1e-6f) dir = in.position - point;
        if (n < kMaxFallsPerBlast && glm::length(in.position - eye) < kBodyReach) {
            topple(inst, dir, 1.5f, Cause::Felled);
        } else if (remove(inst)) {
            ++fallen_total_;
            events_.push_back({layer, in.position, Cause::Felled, true});
        }
        ++n;
    }
    rebuild_dirty_tiles();
    return n;
}

void VegetationDamage::restore() {
    if (build_ == nullptr) return;
    for (const Tree& t : trees_) {
        if (world_ != nullptr && world_->valid(t.body)) world_->destroy_body(t.body);
    }
    trees_.clear();
    ghosts_.clear();
    mask_.clear();
    if (world_ != nullptr) {
        for (std::uint32_t t = 0; t < tile_dirty_.size(); ++t) {
            if (tile_dirty_[t] == 0 || t >= tile_bodies_.size() || !tile_bodies_[t].valid()) continue;
            world_->set_body_shape(tile_bodies_[t], build_->colliders[t].shape, 0.0f);
            world_->set_body_in_world(tile_bodies_[t], true);
        }
    }
    std::fill(tile_dirty_.begin(), tile_dirty_.end(), std::uint8_t{0});
    if (build_->trunks.enabled) trunks_changed_ = true;
    fallen_total_ = 0;
}

void VegetationDamage::fixed_step(float dt) {
    if (world_ == nullptr) return;
    for (Tree& t : trees_) {
        t.previous_position = t.position;
        t.previous_rotation = t.rotation;
        world_->transform(t.body, t.position, t.rotation);
        t.resting = world_->is_active(t.body) ? 0.0f : t.resting + dt;
    }
}

void VegetationDamage::update(float dt, const wind::WindDesc& wind, const wind::WindPhase& phase, const glm::vec3& eye) {
    if (build_ == nullptr) return;
    for (Blast& b : blasts_) b.wave.age += dt;
    std::erase_if(blasts_, [](const Blast& b) { return b.wave.age > kBlastWaveSeconds; });
    for (Ghost& g : ghosts_) g.age += dt;
    std::erase_if(ghosts_, [](const Ghost& g) { return g.age > kSinkSeconds; });
    // Trees at rest for `linger` seconds sink.
    if (desc_.linger > 0.0f && world_ != nullptr) {
        for (auto it = trees_.begin(); it != trees_.end();) {
            if (it->resting >= desc_.linger) {
                to_ghost(*it);
                world_->destroy_body(it->body);
                it = trees_.erase(it);
            } else {
                ++it;
            }
        }
    }
    // The wind (README "Falling trees"): a few falls a second at most.
    if (wind_grid_.empty() || !(min_wind_ > 0.0f)) return;
    wind_tokens_ = std::min(wind_tokens_ + dt * kWindFallsPerSecond, kWindFallsPerSecond);
    wind_timer_ += dt;
    if (wind_timer_ < kWindInterval) return;
    wind_timer_ = 0.0f;
    // No gust can reach the weakest tree: nothing to test.
    const float peak = wind.speed * (1.0f + std::max(wind.gusts, 0.0f) * 1.5f) * (1.0f + 0.4f * wind.turbulence);
    if (peak < min_wind_ * 0.8f || wind_tokens_ < 1.0f) return;
    scratch_.clear();
    const float reach2 = kWindReach * kWindReach;
    const int x0 = cell_of(eye.x - kWindReach), x1 = cell_of(eye.x + kWindReach);
    const int z0 = cell_of(eye.z - kWindReach), z1 = cell_of(eye.z + kWindReach);
    for (int z = z0; z <= z1; ++z) {
        for (int x = x0; x <= x1; ++x) {
            const auto it = wind_grid_.find(cell_key(x, z));
            if (it == wind_grid_.end()) continue;
            for (std::uint32_t inst : it->second) {
                if (mask_.test(inst)) continue;
                const std::uint32_t layer = layer_of(inst);
                const vegetation::Instance& in = instance_at(layer, inst);
                const glm::vec2 off(in.position.x - eye.x, in.position.z - eye.z);
                if (glm::dot(off, off) > reach2) continue;
                const vegetation::ModelLayer& l = layer_desc(layer);
                const glm::vec3 v = wind::wind_at(wind, phase, in.position + glm::vec3(0.0f, 4.0f * in.scale, 0.0f));
                const float speed = glm::length(glm::vec2(v.x, v.z));
                if (!vegetation::wind_fells(l.fall, in.seed, speed)) continue;
                // The most overpowered first (a strong gust takes the weakest trees).
                const float excess = speed / (l.fall.wind * vegetation::fall_resistance(in.seed));
                scratch_.push_back({-excess, inst});
            }
        }
    }
    if (scratch_.empty()) return;
    std::sort(scratch_.begin(), scratch_.end());
    const std::size_t n = std::min<std::size_t>(scratch_.size(), static_cast<std::size_t>(wind_tokens_));
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t inst = scratch_[i].second;
        const std::uint32_t layer = layer_of(inst);
        const vegetation::Instance& in = instance_at(layer, inst);
        const glm::vec3 v = wind::wind_at(wind, phase, in.position + glm::vec3(0.0f, 4.0f * in.scale, 0.0f));
        topple(inst, v, 1.0f + 0.05f * glm::length(v), Cause::Wind);
        wind_tokens_ -= 1.0f;
    }
    rebuild_dirty_tiles();
}

void VegetationDamage::append_render(RenderWorld& out, float alpha) const {
    if (build_ == nullptr) return;
    if (mask_.removed() > 0) {
        out.vegetation_removed = mask_.words();
        out.vegetation_removed_version = mask_.version();
    }
    for (const Blast& b : blasts_) out.vegetation_blasts.push_back(b.wave);
    auto model_of = [&](std::uint32_t layer) {
        return layer < models_.size() ? models_[layer].model : kInvalidRenderModel;
    };
    const float a = std::clamp(alpha, 0.0f, 1.0f);
    for (const Tree& t : trees_) {
        const RenderModelId m = model_of(t.layer);
        if (m == kInvalidRenderModel) continue;
        const glm::vec3 p = glm::mix(t.previous_position, t.position, a);
        const glm::quat q = glm::slerp(t.previous_rotation, t.rotation, a);
        RenderMeshInstance& mi = out.meshes.emplace_back();
        mi.model = m;
        const glm::mat4 s = glm::scale(glm::mat4(1.0f), glm::vec3(t.scale));
        mi.world = glm::translate(glm::mat4(1.0f), p) * glm::mat4_cast(q) * s;
        mi.previous_world = glm::translate(glm::mat4(1.0f), t.previous_position) * glm::mat4_cast(t.previous_rotation) * s;
        mi.casts_shadows = layer_desc(t.layer).casts_shadows;
        mi.virtual_geometry = false;
    }
    for (const Ghost& g : ghosts_) {
        const RenderModelId m = model_of(g.layer);
        if (m == kInvalidRenderModel) continue;
        const float k = std::clamp(g.age / kSinkSeconds, 0.0f, 1.0f);
        const glm::vec3 p = g.position - glm::vec3(0.0f, g.depth * k * k, 0.0f);
        RenderMeshInstance& mi = out.meshes.emplace_back();
        mi.model = m;
        mi.world = glm::translate(glm::mat4(1.0f), p) * glm::mat4_cast(g.rotation) * glm::scale(glm::mat4(1.0f), glm::vec3(g.scale));
        mi.previous_world = mi.world;
        mi.casts_shadows = false;
        mi.virtual_geometry = false;
    }
}

}  // namespace engine
