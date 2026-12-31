#pragma once

// Connections between nodes (engine/navigation/README.md "Connections"). For each node, the nodes
// within connect_radius are candidates; each pair goes through a list of independent rules, and
// only a movement every rule accepts becomes an edge. Proximity alone never connects two nodes.
//
// Rules, in order (the first that rejects names the reason):
//   Distance   within the radius, and not straight above one another
//   Ground     the ground is followed from one node to the other in short pieces (the surface
//              nearest to the previous piece's height at each sample): no gap, no surface the
//              filter rejects; it measures the steepest walkable piece (slope), the highest rise
//              and drop of the runs steeper than max_slope (steps), the length along the ground,
//              and whether it crosses deep water
//   Limits     each direction separately: the rise within max_step and the drop within max_drop
//              (a ledge one may jump down but not climb gives one edge)
//   Obstacles  the agent's capsule, lifted by the step height, swept along the ground's profile
//
// Costs, per direction: length x (1 + uphill_cost x rise/run, or downhill_cost going down)
// x (1 + water_cost when swimming). Edges get kind Swim when the movement crosses deep water.
//
// Adding a restriction is adding a rule (README "Adding a rule"): the graph and the searches do
// not change. Like NodeGenerator, it can run a fixed number of nodes at a time, and only for the
// nodes of a region.

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "navigation/NavDesc.h"
#include "navigation/NavGraph.h"
#include "navigation/NavSpatialIndex.h"
#include "navigation/NavSurface.h"

namespace engine::nav {

enum class RejectReason : std::uint8_t { Distance, Ground, Surface, Limits, Obstacle };
inline constexpr std::uint32_t kRejectReasonCount = 5;
inline constexpr std::string_view reject_reason_name(RejectReason r) {
    switch (r) {
        case RejectReason::Distance: return "distance";
        case RejectReason::Ground: return "ground";
        case RejectReason::Surface: return "surface";
        case RejectReason::Limits: return "limits";
        case RejectReason::Obstacle: return "obstacle";
    }
    return "distance";
}

struct RejectedPair {
    NodeId a, b;
    RejectReason reason = RejectReason::Distance;
};

// What the Ground rule measured along a movement from a to b.
struct GroundProfile {
    bool ok = false;
    RejectReason reason = RejectReason::Ground;
    float length = 0.0f;      // along the ground
    float slope = 0.0f;       // radians, steepest piece within max_slope
    float rise = 0.0f;        // metres: highest step up from a to b
    float drop = 0.0f;        // metres: highest step down from a to b
    float climbed = 0.0f;     // metres gained over walkable pieces (uphill cost)
    float descended = 0.0f;   // metres lost over walkable pieces
    bool water = false;       // crosses water deeper than wade_depth
    std::vector<glm::vec3> points;  // the ground profile, a to b (feet), for the obstacle sweep
};

// The Ground rule on its own (exposed for the tests and the debug view).
void follow_ground(const SurfaceSource& source, const NavigationDesc& desc, const glm::vec3& a, const glm::vec3& b,
                   GroundProfile& out);

class ConnectionGenerator {
public:
    static constexpr std::size_t kMaxRejectedKept = 8192;  // for the debug view

    // Starts over every node, or only those within `radius` of `center` horizontally (radius > 0).
    void begin(const NavigationDesc& desc, const glm::vec3& center = glm::vec3(0.0f), float radius = 0.0f);
    // Processes up to `nodes` nodes (0 = all that are left); returns true when done. Each pair is
    // validated once (from its lower id), unless one end is outside the region.
    bool run(const SurfaceSource& source, NavGraph& graph, const NavSpatialIndex& index, std::uint32_t nodes);
    bool done() const { return done_; }

    // Validates one pair and adds the edges it allows. Returns the reason when no edge was added.
    bool connect_pair(const SurfaceSource& source, NavGraph& graph, NodeId a, NodeId b, RejectReason* reason = nullptr);

    std::span<const RejectedPair> rejected() const { return rejected_; }
    std::size_t rejected_total() const { return rejected_total_; }
    void clear_rejected() {
        rejected_.clear();
        rejected_total_ = 0;
    }

private:
    bool in_region(const glm::vec3& p) const;

    NavigationDesc desc_;
    glm::vec2 region_center_{0.0f};
    float region_radius_ = 0.0f;
    std::uint32_t next_ = 0;
    bool done_ = true;
    std::vector<NodeId> candidates_;
    GroundProfile profile_;
    std::vector<RejectedPair> rejected_;
    std::size_t rejected_total_ = 0;
};

}  // namespace engine::nav
