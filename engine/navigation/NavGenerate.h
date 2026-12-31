#pragma once

// Generated nodes (engine/navigation/README.md "Generation"): positions on the walkable surfaces of
// a region, made from the collision geometry through a SurfaceSource.
//
//   1. The region's X/Z square is cut into columns `spacing` metres apart. Each column is moved by
//      a deterministic offset (a hash of the column and the seed, up to `jitter` x spacing), so the
//      nodes do not line up in rows.
//   2. Every upward-facing surface the column's vertical line crosses inside the region is a
//      candidate: one (x, z) can give several nodes (a bridge and the river under it).
//   3. A candidate is dropped when its slope is above max_slope, its surface is filtered out, a
//      capsule of the agent standing there overlaps something (inside obstacles, under low
//      ceilings), or another node is closer than min_distance (3D).
//   4. Water deeper than wade_depth above it marks the node kNodeWater.
//
// Nodes are added column by column (rows of columns along +x, then +z) and, inside a column, from
// the top down: the same scene gives the same nodes with the same ids. The generator can run a
// fixed number of columns at a time (a build spread over frames) and only over the columns whose
// centre lies in a disc (a regional rebuild).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "navigation/NavDesc.h"
#include "navigation/NavGraph.h"
#include "navigation/NavSpatialIndex.h"
#include "navigation/NavSurface.h"

namespace engine::nav {

// Capsule placement shared by the generators: the capsule's bottom is this far above the feet, so
// the ground under a step it may climb, or a slope it may walk (the sphere at the bottom must clear
// a plane at max_slope: r x (1 / cos(slope) - 1)), does not count as an obstacle.
inline float agent_lift(const NavigationDesc& d) {
    const float slope = glm::radians(std::min(d.max_slope, 80.0f));
    const float lift = std::max(d.max_step, d.agent_radius * (1.0f / std::cos(slope) - 1.0f)) + 0.02f;
    return std::min(lift, 0.5f * d.agent_height);
}

class NodeGenerator {
public:
    // Starts over the whole region, or only the columns whose centre is within `radius` of `center`
    // horizontally (radius > 0).
    void begin(const NavigationDesc& desc, const glm::vec3& center = glm::vec3(0.0f), float radius = 0.0f);
    // Processes up to `columns` columns (0 = all that are left); returns true when done.
    bool run(const SurfaceSource& source, NavGraph& graph, NavSpatialIndex& index, std::uint32_t columns);
    bool done() const { return next_ >= total_; }
    bool truncated() const { return truncated_; }
    std::size_t added() const { return added_; }

    // The position of column (i, j) (before the surfaces give its heights): exposed for the tests.
    glm::vec2 column_xz(std::uint32_t i, std::uint32_t j) const;

private:
    NavigationDesc desc_;
    glm::vec3 min_{0.0f}, max_{0.0f};
    std::uint32_t nx_ = 0, nz_ = 0;
    std::uint64_t next_ = 0, total_ = 0;
    glm::vec2 region_center_{0.0f};
    float region_radius_ = 0.0f;
    bool truncated_ = false;
    std::size_t added_ = 0;
};

}  // namespace engine::nav
