#pragma once

// The navigation of one scene (engine/navigation/README.md): the bridge between the scene's
// `navigation`, `nav_waypoint` and `nav_link` components, the physics world the graph is generated
// from, and the graph's queries (scripts: nav.*). GameSession owns one.
//
//   start(scene, physics, cache)  after the scene's physics is built: generated nodes (from the
//                     collision geometry), waypoints, connections, declared links. Or the graph
//                     cached in `cache` when its signature matches. With `build_steps` the work is
//                     spread over the following update() calls, a fixed amount per call, so a run
//                     with --fixed-dt is the same every time; ready() tells when it is done.
//   update()          once per frame: continues a spread build
//   queries           nearest(), find_path(), reachable(): see NavSearch.h
//   add_entity / remove_entity   waypoints spawned or destroyed during play
//   rebuild(center, radius)      the generated part of a region again (the world changed there)
//   collect_debug_lines          the navigation view (N), into the physics view's line list
//
// Threading: main thread only (it queries the physics world, which is single-threaded).
// Memory: building allocates; queries reuse their buffers (no allocation once they have grown),
// except the results they return.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <entt/entity/fwd.hpp>
#include <glm/glm.hpp>

#include "navigation/NavConnect.h"
#include "navigation/NavDesc.h"
#include "navigation/NavGenerate.h"
#include "navigation/NavGraph.h"
#include "navigation/NavSearch.h"
#include "navigation/NavSpatialIndex.h"
#include "physics/DebugLines.h"

namespace engine {

class Scene;
class ScenePhysics;

// Layers of the navigation view (nav.set_debug, N): each can be turned on and off.
namespace nav_debug {
inline constexpr std::uint32_t kNodes = 1u << 0;      // generated nodes: small crosses
inline constexpr std::uint32_t kWaypoints = 1u << 1;  // waypoints: diamonds
inline constexpr std::uint32_t kEdges = 1u << 2;      // two-way connections
inline constexpr std::uint32_t kOneWay = 1u << 3;     // one-way connections, with an arrow head
inline constexpr std::uint32_t kRejected = 1u << 4;   // pairs the validation rejected, colored by rule
inline constexpr std::uint32_t kPath = 1u << 5;       // the last route found
inline constexpr std::uint32_t kArea = 1u << 6;       // the last reachable area, colored by cost
inline constexpr std::uint32_t kDefault = kNodes | kWaypoints | kEdges | kOneWay | kPath | kArea;
}  // namespace nav_debug

// The view's color legend (static text, shown under its label).
inline constexpr std::string_view kNavDebugLegend =
    "light blue: node   blue: water node   yellow: waypoint   orange: special waypoint   red: blocked\n"
    "green: two-way   orange arrow: one-way   blue: swim   yellow: declared link   white: last route\n"
    "bars: last reachable area, green (cheap) to red (the budget)   rejected pairs (nav.set_debug):\n"
    "grey distance, brown ground, ochre surface, magenta step/drop limits, red obstacle";

class SceneNavigation {
public:
    struct Stats {
        std::size_t nodes = 0;
        std::size_t edges = 0;
        std::size_t generated = 0;   // generated nodes
        std::size_t waypoints = 0;
        std::size_t rejected = 0;    // pairs the validation rejected (all of them, not only those kept for the view)
        bool truncated = false;      // max_nodes was reached
        bool from_cache = false;
        double build_ms = 0.0;       // wall time of the build (all of it, across frames when spread)
        std::uint32_t build_frames = 0;
        std::uint32_t debug_lines = 0;  // lines of the last navigation view
    };

    SceneNavigation();
    ~SceneNavigation();
    SceneNavigation(const SceneNavigation&) = delete;
    SceneNavigation& operator=(const SceneNavigation&) = delete;

    // `physics` may be null (no generation; waypoints and links only). `cache` (empty = no cache):
    // the file of the generated graph (baked/<scene>/navigation.bin). `world_signature` (optional,
    // called only when the cache is used): a hash of what the scene file does not say about the
    // collision world (terrain heights, model files). Logs errors with entity ids.
    void start(Scene& scene, ScenePhysics* physics, const std::filesystem::path& cache,
               std::function<std::uint64_t()> world_signature = {});
    void stop();
    void update();

    bool active() const { return active_; }  // the scene has a `navigation` component
    bool ready() const { return active_ && phase_ == Phase::Done; }
    const nav::NavGraph& graph() const { return graph_; }
    const nav::NavigationDesc& desc() const { return desc_; }
    const Stats& stats() const { return stats_; }

    // The profile scripts get without naming one: every edge is allowed.
    static nav::NavProfile default_profile() { return nav::NavProfile::any(); }
    const nav::NavProfile* profile(std::string_view name) const;

    // Nearest node within `max_distance` (3D: under a bridge, the node on the level of `position`).
    nav::NodeId nearest(const glm::vec3& position, float max_distance) const;
    // The searches remember their last result for the navigation view.
    bool find_path(nav::NodeId from, nav::NodeId to, const nav::NavProfile& profile, nav::PathResult& out);
    void reachable(nav::NodeId from, float budget, const nav::NavProfile& profile, nav::ReachableResult& out);
    // The route to `target` inside the last reachable() area (no new search).
    bool path_in_area(nav::NodeId target, nav::PathResult& out) const;
    const nav::ReachableResult& last_area() const { return last_area_; }

    // Procedural waypoints (nav.add_waypoint, nav.link) and run-time changes.
    nav::NodeId add_waypoint(const glm::vec3& position, nav::NodeKind kind, bool auto_connect);
    bool link(nav::NodeId a, nav::NodeId b, const nav::EdgeDesc& desc, bool bidirectional);
    bool unlink(nav::NodeId a, nav::NodeId b);
    void set_blocked(nav::NodeId id, bool blocked);
    // The node of an entity's waypoint (invalid if it has none).
    nav::NodeId waypoint_of(entt::entity e) const;
    void add_entity(entt::entity e);     // spawned during play: its waypoint and links
    void remove_entity(entt::entity e);  // before it is destroyed: its waypoint goes

    // Regenerates the generated nodes and the connections in the horizontal disc (center, radius);
    // radius <= 0: the whole graph (built again from the start). Needs the physics world.
    void rebuild(const glm::vec3& center, float radius);

    void set_debug_mask(std::uint32_t mask) { debug_mask_ = mask; }
    std::uint32_t debug_mask() const { return debug_mask_; }
    // Appends the navigation view around `eye` (within `radius` metres, horizontally) to `out`.
    void collect_debug_lines(DebugLineList& out, const glm::vec3& eye, float radius = 60.0f);
    // One line for the view's label (no allocation once it has grown).
    std::string_view label() const { return label_; }

private:
    enum class Phase : std::uint8_t { Idle, Nodes, Waypoints, Connect, Links, Done };

    void begin_build();
    // Does up to `budget` work units (one sample column or one node's connections each); 0 = all.
    void run_build(std::uint32_t budget);
    void add_scene_waypoints();
    void add_scene_links();
    void add_waypoint_entity(entt::entity e);
    void add_links_of(entt::entity e);
    void finish_build();
    void rebuild_index();
    std::uint64_t compute_signature() const;
    bool load_cache();
    void save_cache() const;
    glm::vec3 world_position(entt::entity e) const;

    Scene* scene_ = nullptr;
    ScenePhysics* physics_ = nullptr;
    std::filesystem::path cache_;
    std::function<std::uint64_t()> world_signature_;
    std::uint64_t signature_ = 0;  // of the graph being built (computed once per build)
    bool active_ = false;
    nav::NavigationDesc desc_;
    nav::NavGraph graph_;
    nav::NavSpatialIndex index_;
    std::unique_ptr<nav::SurfaceSource> surfaces_;
    nav::NodeGenerator nodes_gen_;
    nav::ConnectionGenerator connect_gen_;
    Phase phase_ = Phase::Idle;
    std::int64_t build_start_ns_ = 0;
    double build_ms_ = 0.0;
    std::unordered_map<std::uint32_t, nav::NodeId> waypoints_;  // entt integral -> node
    nav::SearchScratch scratch_;
    nav::PathResult last_path_;
    nav::ReachableResult last_area_;
    std::uint32_t debug_mask_ = nav_debug::kDefault;
    std::vector<nav::NodeId> near_;  // reused by the debug view
    std::string label_;
    Stats stats_;
};

}  // namespace engine
