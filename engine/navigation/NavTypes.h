#pragma once

// Value types of the navigation graph (engine/navigation/README.md). No ECS, physics, Lua or JSON
// types: any module may include this header.
//
// A graph is nodes (positions where a unit can stand: its feet on a surface) and directed edges
// (a movement from one node to another that is physically possible). A two-way connection is two
// edges, each with its own cost (going up a slope may cost more than going down). Edges keep what
// they measured (slope, step, kind) so that one graph serves every movement profile: a search
// filters the edges with the profile (NavProfile) instead of building a graph per kind of unit.
//
// Units: metres, +Y up. Angles in this header are radians (the scene file and Lua use degrees).

#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

namespace engine::nav {

// A node of a NavGraph. Opaque; stays unique while the graph lives (a removed node's id is never
// handed out again until the graph is cleared).
struct NodeId {
    static constexpr std::uint32_t kInvalid = 0xFFFFFFFFu;
    std::uint32_t value = kInvalid;
    bool valid() const { return value != kInvalid; }
    friend bool operator==(NodeId, NodeId) = default;
    friend auto operator<=>(NodeId, NodeId) = default;
};

// Where a node came from.
enum class NodeKind : std::uint8_t {
    Generated,  // made from the collision geometry (NavGenerate.h)
    Manual,     // a waypoint: a `nav_waypoint` entity or nav.add_waypoint
    Special,    // a waypoint that marks a special place (bridge end, cave mouth, ladder)
};

inline constexpr std::uint8_t kNodeWater = 1u << 0;    // under water deeper than the wading depth (swim)
inline constexpr std::uint8_t kNodeBlocked = 1u << 1;  // closed at run time (nav.set_blocked): never entered
inline constexpr std::uint8_t kNodeRemoved = 1u << 2;  // removed; its id is not reused
inline constexpr std::uint8_t kNodeNoAuto = 1u << 3;   // a waypoint the connection generator leaves alone

struct NavNode {
    glm::vec3 position{0.0f};  // world: the feet of a unit standing there
    float slope = 0.0f;        // radians: the surface's slope at the node (0 for waypoints)
    NodeKind kind = NodeKind::Generated;
    std::uint8_t flags = 0;
    std::uint32_t user = 0;  // waypoints: the declaring entity (entt integral + 1); 0 = none
};

enum class EdgeKind : std::uint8_t {
    Walk,     // on foot, over the ground
    Climb,    // ladders, climbing walls (declared links only)
    Swim,     // through water deeper than the wading depth
    Fly,      // declared links only (no free flight is generated)
    Special,  // jumps, teleporters, doors: declared links only
};
inline constexpr std::uint32_t kEdgeKindCount = 5;

inline constexpr std::uint8_t kEdgePaired = 1u << 0;    // the reverse edge exists (drawn as one line)
inline constexpr std::uint8_t kEdgeExplicit = 1u << 1;  // declared (nav_link, nav.link): never regenerated

struct NavEdge {
    NodeId to;
    float distance = 0.0f;  // metres: length of the movement (along the ground for generated edges)
    float cost = 0.0f;      // before the profile's cost_scale; >= 0
    float slope = 0.0f;     // radians: steepest walked piece of the movement
    float step = 0.0f;      // metres: highest step up on the way
    EdgeKind kind = EdgeKind::Walk;
    std::uint8_t flags = 0;
};

// What a connection asks for (NavGraph::connect). The measures (slope, step) are set by whoever
// validated the movement; declared links leave them 0.
struct EdgeDesc {
    EdgeKind kind = EdgeKind::Walk;
    float cost = -1.0f;       // a -> b; negative = the distance
    float cost_back = -1.0f;  // b -> a; negative = the same as `cost`
    float slope = 0.0f;
    float step = 0.0f;
    std::uint8_t flags = 0;
};

// The movement limits of a unit. Searches know nothing about kinds of units: only profiles.
struct NavProfile {
    float max_slope_radians = 0.872665f;  // 50 degrees (the `character` default)
    float max_step = 0.35f;               // metres (the `character` step_height default)
    float cost_scale = 1.0f;              // multiplies the cost of every edge (> 0)
    bool climb = false;                   // may use Climb edges
    bool swim = false;                    // may use Swim edges and enter water nodes
    bool fly = false;                     // may use Fly edges
    bool special = true;                  // may use Special edges

    // A profile that accepts every edge of a graph (the default of nav.find_path).
    static NavProfile any() {
        NavProfile p;
        p.max_slope_radians = 1.5707964f;
        p.max_step = 1.0e30f;
        p.climb = p.swim = p.fly = p.special = true;
        return p;
    }
};

inline bool edge_allowed(const NavProfile& p, const NavEdge& e) {
    if (e.slope > p.max_slope_radians + 1e-6f || e.step > p.max_step + 1e-6f) return false;
    switch (e.kind) {
        case EdgeKind::Walk: return true;
        case EdgeKind::Climb: return p.climb;
        case EdgeKind::Swim: return p.swim;
        case EdgeKind::Fly: return p.fly;
        case EdgeKind::Special: return p.special;
    }
    return false;
}

// A route: the nodes in order from the start to the destination, and the sum of the costs of the
// edges between them (with the profile's cost_scale).
struct PathResult {
    std::vector<NodeId> nodes;
    float cost = 0.0f;
    bool found = false;
    void clear() {
        nodes.clear();
        cost = 0.0f;
        found = false;
    }
};

// One node of an area reached by a bounded search: its cost from the origin and the node it was
// reached from (invalid for the origin), so a route to it needs no second search.
struct ReachableNode {
    NodeId node;
    NodeId previous;
    float cost = 0.0f;
};

struct ReachableResult {
    NodeId origin;
    float budget = 0.0f;
    std::vector<ReachableNode> nodes;      // in the order they were settled: cost ascending
    std::vector<std::uint32_t> by_node;    // indices into `nodes`, sorted by node id (lookups)
    void clear() {
        origin = {};
        budget = 0.0f;
        nodes.clear();
        by_node.clear();
    }
};

inline constexpr std::string_view node_kind_name(NodeKind k) {
    switch (k) {
        case NodeKind::Generated: return "generated";
        case NodeKind::Manual: return "manual";
        case NodeKind::Special: return "special";
    }
    return "generated";
}
inline bool parse_node_kind(std::string_view s, NodeKind& out) {
    for (NodeKind k : {NodeKind::Generated, NodeKind::Manual, NodeKind::Special}) {
        if (node_kind_name(k) == s) {
            out = k;
            return true;
        }
    }
    return false;
}
inline constexpr std::string_view edge_kind_name(EdgeKind k) {
    switch (k) {
        case EdgeKind::Walk: return "walk";
        case EdgeKind::Climb: return "climb";
        case EdgeKind::Swim: return "swim";
        case EdgeKind::Fly: return "fly";
        case EdgeKind::Special: return "special";
    }
    return "walk";
}
inline bool parse_edge_kind(std::string_view s, EdgeKind& out) {
    for (EdgeKind k : {EdgeKind::Walk, EdgeKind::Climb, EdgeKind::Swim, EdgeKind::Fly, EdgeKind::Special}) {
        if (edge_kind_name(k) == s) {
            out = k;
            return true;
        }
    }
    return false;
}

}  // namespace engine::nav
