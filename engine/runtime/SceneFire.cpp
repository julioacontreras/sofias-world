#include "runtime/SceneFire.h"

#include <algorithm>
#include <cmath>

#include <entt/entity/registry.hpp>

#include "ecs/Components.h"
#include "scene/Scene.h"

namespace engine {

namespace {

// A light id that does not collide with entity lights (entity + 1) or effect lights.
constexpr std::uint32_t kLightIdBit = 0x40000000u;

firevol::Obstacle to_obstacle(const fx::ColliderShape& c, const glm::vec3& volume_position) {
    firevol::Obstacle o;
    o.position = c.position - volume_position;
    o.rotation = c.rotation;
    o.velocity = c.velocity;
    switch (c.type) {
        case fx::ColliderType::Sphere:
            o.type = firevol::ObstacleType::Sphere;
            o.size = glm::vec3(c.size.x);
            break;
        case fx::ColliderType::Box:
            o.type = firevol::ObstacleType::Box;
            o.size = c.size;
            break;
        case fx::ColliderType::Capsule:  // its bounding box: radius across, segment + caps along Y
            o.type = firevol::ObstacleType::Box;
            o.size = glm::vec3(c.size.x, c.size.y + c.size.x, c.size.x);
            break;
    }
    return o;
}

}  // namespace

float SceneFire::light_estimate(const FireVolume& fv) {
    if (!fv.desc || !fv.playing) return 0.0f;
    const firevol::FireVolumeDesc& d = *fv.desc;
    float burst = 0.0f, continuous = 0.0f;
    bool has_burst = false;
    for (std::uint32_t i = 0; i < std::min(d.source_count, firevol::kMaxSources); ++i) {
        const firevol::SourceDesc& s = d.sources[i];
        if (s.burst_fuel > 0.0f) {
            has_burst = true;
            burst = std::max(burst, std::exp(-fv.age / 1.6f));  // the fireball burns out in a few seconds
        }
        const bool runs = fv.burning && (s.duration <= 0.0f || fv.age < s.duration);
        if (runs && s.fuel > 0.0f) continuous = 1.0f;
    }
    // After a burst the fire left on the ground is a fraction of the fireball's light.
    float a = has_burst ? std::max(burst, 0.25f * continuous) : continuous;
    if (!fv.burning) a *= std::exp(-3.0f * fv.out_time);  // embers dim fast once the fuel is gone
    return std::clamp(a, 0.0f, 1.0f);
}

void SceneFire::fixed_step(float dt, Scene& scene) {
    auto& reg = scene.registry();
    for (auto [e, fv] : reg.view<FireVolume>().each()) {
        if (!fv.playing || !fv.desc) continue;
        const firevol::FireVolumeDesc& d = *fv.desc;
        fv.steps_pending = std::min(fv.steps_pending + 1u, kMaxStepsPerFrame);
        fv.age += dt;
        if (fv.burning && d.lifetime > 0.0f && fv.age >= d.lifetime) fv.burning = false;
        if (!fv.burning) {
            fv.out_time += dt;
            if (fv.out_time >= d.fade_time) {
                fv.playing = false;  // the smoke is gone: the renderer frees the slot
                fv.steps_pending = 0;
                if (fv.auto_destroy) scene.destroy(e);
            }
        }
    }
}

void SceneFire::blast(const glm::vec3& center, float speed, float radius) {
    if (blast_count_ == blasts_.size() || !(radius > 0.0f) || speed == 0.0f) return;
    blasts_[blast_count_++] = firevol::Blast{center, speed, radius};
}

void SceneFire::fill(RenderWorld& out, Scene& scene, const glm::vec3& eye, std::span<const fx::ColliderShape> colliders,
                     WindFn wind, const void* wind_user) {
    volumes_.clear();
    candidates_.clear();
    auto& reg = scene.registry();
    for (auto [e, fv, t] : reg.view<FireVolume, const Transform>().each()) {
        if (!fv.playing || !fv.desc) continue;
        const glm::vec3 p = t.world_position();
        const glm::vec3 centre = p + glm::vec3(0.0f, 0.5f * fv.desc->size.y, 0.0f);
        candidates_.push_back({glm::length(centre - eye) - 0.5f * glm::length(fv.desc->size),
                               static_cast<std::uint32_t>(entt::to_integral(e))});
    }
    const std::size_t n = std::min(candidates_.size(), kMaxVolumes);
    std::partial_sort(candidates_.begin(), candidates_.begin() + static_cast<std::ptrdiff_t>(n), candidates_.end(),
                      [](const Candidate& a, const Candidate& b) { return a.distance < b.distance; });

    for (std::size_t i = 0; i < n; ++i) {
        const entt::entity e = static_cast<entt::entity>(candidates_[i].entity);
        FireVolume& fv = reg.get<FireVolume>(e);
        const firevol::FireVolumeDesc& d = *fv.desc;
        const glm::vec3 p = reg.get<const Transform>(e).world_position();
        const glm::vec3 lo = p + firevol::grid_origin(d);
        const glm::vec3 hi = lo + d.size;

        RenderFireVolume& r = volumes_.emplace_back();
        r.id = reg.get<const EntityId>(e).order + 1;
        r.desc = fv.desc;
        r.position = p;
        r.steps = fv.steps_pending;
        r.ignite = fv.ignite_generation != fv.applied_generation;
        r.burning = fv.burning;
        r.time = std::max(fv.age - static_cast<float>(fv.steps_pending) * firevol::kFixedStep, 0.0f);
        r.wind = wind != nullptr ? wind(wind_user, 0.5f * (lo + hi)) : glm::vec3(0.0f);
        r.intensity = fv.intensity;
        if (r.steps > 0) {
            fv.applied_generation = fv.ignite_generation;
            fv.steps_pending = 0;
        }

        // Obstacles: the collision shapes whose bounds reach into the box.
        std::size_t no = 0;
        for (const fx::ColliderShape& c : colliders) {
            if (no == firevol::kMaxObstacles) break;
            const glm::vec3 q = glm::clamp(c.position, lo, hi);
            if (glm::length(q - c.position) > c.bound) continue;
            obstacles_[i][no++] = to_obstacle(c, p);
        }
        r.obstacles = {obstacles_[i].data(), no};
        // Blasts that reach the box (only on a frame that steps: they act on the first step).
        std::size_t nb = 0;
        if (r.steps > 0) {
            for (std::size_t b = 0; b < blast_count_ && nb < kMaxBlasts; ++b) {
                const firevol::Blast& bl = blasts_[b];
                const glm::vec3 q = glm::clamp(bl.center, lo, hi);
                if (glm::length(q - bl.center) > bl.radius) continue;
                volume_blasts_[i][nb++] = firevol::Blast{bl.center - p, bl.speed, bl.radius};
            }
        }
        r.blasts = {volume_blasts_[i].data(), nb};

        // The fire's light, at the hot core (low in the box).
        const float a = light_estimate(fv) * fv.intensity * d.light_intensity;
        if (a > 0.0f && d.light_radius > 0.0f) {
            RenderLight& l = out.lights.emplace_back();
            l.type = RenderLightType::Point;
            l.position = p + glm::vec3(0.0f, std::min(0.2f * d.size.y, 2.0f), 0.0f);
            l.color = glm::vec3(1.0f, 0.52f, 0.22f);
            const float flicker = 1.0f + 0.07f * std::sin(fv.age * 17.0f) + 0.05f * std::sin(fv.age * 29.3f + 1.3f);
            l.intensity = a * flicker;
            l.range = d.light_radius;
            l.casts_shadows = false;
            l.id = kLightIdBit | candidates_[i].entity;
        }
    }
    // A frame that stepped no volume keeps the blasts for the next one.
    bool stepped = false;
    for (const RenderFireVolume& r : volumes_) stepped = stepped || r.steps > 0;
    if (stepped || volumes_.empty()) blast_count_ = 0;
    out.fire_volumes = volumes_;
}

}  // namespace engine
