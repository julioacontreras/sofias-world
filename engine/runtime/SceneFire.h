#pragma once

// The running scene's fire volumes (README "Fire volumes"): the bridge between the scene's
// `fire_volume` components and the renderer, which simulates and draws them on the GPU
// (rendering/FireVolumeRenderer.h). GameSession owns one.
//
//   fixed_step()   once per fixed step: counts the steps each playing volume owes the GPU (at
//                  most kMaxStepsPerFrame a frame), ages it, ends its burn after `lifetime`, and
//                  after `fade_time` without fire stops it (and destroys a spawned one)
//   blast()        a push on every volume it reaches (fire.blast), applied on the next frame
//   fill()         once per frame: the volumes nearest to the camera (at most kMaxVolumes) with
//                  their steps, wind, nearby collision shapes as obstacles and blasts, and a point
//                  light per volume whose intensity follows a CPU estimate of the burning fuel
//
// No allocation per frame once the arrays have grown to kMaxVolumes.

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "rendering/ParticleEffect.h"
#include "rendering/RenderWorld.h"
#include "simulation/FireSolver.h"

namespace engine {

class Scene;
struct FireVolume;

class SceneFire {
public:
    static constexpr std::size_t kMaxVolumes = 4;          // drawn at once (the nearest)
    static constexpr std::uint32_t kMaxStepsPerFrame = 4;  // steps owed beyond this are dropped
    static constexpr std::size_t kMaxBlasts = 16;          // queued between frames

    void fixed_step(float dt, Scene& scene);
    // `speed` m/s outward at `center` (world), falling to 0 at `radius` m.
    void blast(const glm::vec3& center, float speed, float radius);

    // Wind at a point (world, m/s).
    using WindFn = glm::vec3 (*)(const void* user, const glm::vec3& p);
    void fill(RenderWorld& out, Scene& scene, const glm::vec3& eye, std::span<const fx::ColliderShape> colliders,
              WindFn wind, const void* wind_user);

    std::size_t live() const { return volumes_.size(); }

    // The light a volume gives off now (0..1 of desc.light_intensity), from its sources and age:
    // the bursts' fireball fading over a second or two, the continuous sources while they run.
    static float light_estimate(const FireVolume& fv);

private:
    std::vector<RenderFireVolume> volumes_;
    std::array<std::array<firevol::Obstacle, firevol::kMaxObstacles>, kMaxVolumes> obstacles_{};
    std::array<std::array<firevol::Blast, kMaxBlasts>, kMaxVolumes> volume_blasts_{};
    std::array<firevol::Blast, kMaxBlasts> blasts_{};  // world space, queued
    std::size_t blast_count_ = 0;
    struct Candidate {
        float distance = 0.0f;
        std::uint32_t entity = 0;
    };
    std::vector<Candidate> candidates_;
};

}  // namespace engine
