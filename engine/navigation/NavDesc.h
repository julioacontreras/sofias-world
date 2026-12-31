#pragma once

// Plain data of the navigation components (engine/navigation/README.md "Scene data"), shared by
// the scene format (scene/SceneJson.cpp), the components (ecs/Components.h) and the runtime
// (SceneNavigation). No ECS, physics, Lua or JSON types.
//
// Angles here are degrees, as in the scene file (the component convention); NavProfile is radians.

#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "navigation/NavTypes.h"

namespace engine::nav {

struct NamedProfile {
    std::string name;
    NavProfile profile;
};

// The `navigation` component: where and how the graph is generated, and the profiles scripts ask
// for by name. The generation limits (max_slope, max_step, max_drop) are the most permissive any
// profile will use: the graph keeps every movement within them, and each profile filters further.
struct NavigationDesc {
    glm::vec3 bounds_center{0.0f};
    glm::vec3 bounds_size{0.0f};  // required when `generate` is on (each side > 0)
    bool generate = true;         // false: a graph of waypoints and links only
    float spacing = 1.5f;         // metres between sample columns (node density)
    float jitter = 0.2f;          // 0..0.45 of `spacing`: deterministic offset per column (no rows)
    float min_distance = 1.0f;    // metres: no two generated nodes closer (3D)
    float agent_radius = 0.4f;    // the capsule movements are validated with
    float agent_height = 1.8f;
    float max_slope = 50.0f;      // degrees
    float max_step = 0.4f;        // metres: highest step up
    float max_drop = 1.0f;        // metres: highest step down (a one-way edge when it is above max_step)
    float connect_radius = 0.0f;  // metres: neighbours tried; 0 = 1.75 x spacing
    float wade_depth = 0.5f;      // metres of water a unit walks through; deeper is swimming
    float uphill_cost = 1.0f;     // extra cost per metre climbed per metre walked (cost = d x (1 + k x rise/run))
    float downhill_cost = 0.0f;   // the same going down
    float water_cost = 1.0f;      // extra cost per metre swum (cost = d x (1 + k))
    std::uint8_t layers = 1u << 1;  // collision layers that are ground and obstacles (default "static")
    std::vector<std::string> no_walk_tags;  // surfaces of entities with one of these tags are not ground
    std::uint32_t max_nodes = 262144;
    std::uint32_t seed = 1;
    std::uint32_t build_steps = 0;  // work units per frame for a build spread over frames; 0 = all at scene start
    bool cache = true;              // keep the generated graph in baked/<scene>/navigation.bin
    std::vector<NamedProfile> profiles;

    float connect_radius_or_default() const { return connect_radius > 0.0f ? connect_radius : 1.75f * spacing; }
};

// One declared connection of a `nav_link` component (from its entity's waypoint).
struct LinkDesc {
    std::string to;  // the other waypoint's entity id
    EdgeKind kind = EdgeKind::Walk;
    bool bidirectional = true;
    float cost = -1.0f;       // negative = the distance
    float cost_back = -1.0f;  // negative = the same as `cost`
};

}  // namespace engine::nav
