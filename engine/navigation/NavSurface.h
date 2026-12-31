#pragma once

// What the generators know about the world (engine/navigation/README.md "Geometry"): a small
// interface, so the graph's core never calls the physics library. SceneNavigation implements it
// over the scene's collision world (rays and capsule sweeps through PhysicsWorld); tests implement
// it with analytic surfaces (planes, ramps, slabs).

#include <cstdint>
#include <span>

#include <glm/glm.hpp>

namespace engine::nav {

struct SurfaceHit {
    glm::vec3 point{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};  // unit, pointing up out of the surface
    std::uint64_t surface = 0;           // who owns the surface (the scene: the entity), for the filter
};

class SurfaceSource {
public:
    virtual ~SurfaceSource() = default;

    // The upward-facing surfaces the vertical line at (x, z) crosses between y_top and y_bottom
    // (y_top > y_bottom), highest first: a point may be above another (a bridge over a river, a
    // cave under a slope). Returns how many were written to `out` (at most out.size()).
    virtual std::uint32_t surfaces(float x, float z, float y_top, float y_bottom, std::span<SurfaceHit> out) const = 0;

    // Whether an upright capsule of `radius` and total `height`, its bottom `lift` metres above the
    // feet, hits something when it moves in a straight line from feet `a` to feet `b`. a == b:
    // whether it overlaps something standing there (clearance).
    virtual bool blocked(const glm::vec3& a, const glm::vec3& b, float radius, float height, float lift) const = 0;

    // The water surface's height at (x, z), if there is water there.
    virtual bool water_height(float x, float z, float& height) const {
        (void)x;
        (void)z;
        (void)height;
        return false;
    }

    // Whether the surface may be walked on (the `no_walk_tags` filter of the scene).
    virtual bool walkable(std::uint64_t surface) const {
        (void)surface;
        return true;
    }
};

}  // namespace engine::nav
