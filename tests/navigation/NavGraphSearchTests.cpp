// The navigation graph and its searches (engine/navigation/NavGraph.h, NavSearch.h), on graphs made
// by hand: directed edges, costs apart from distances, profiles, blocked and water nodes, the
// movement budget, A* against Dijkstra, determinism, no allocation in steady state, and the cache
// file.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <random>
#include <string>
#include <unistd.h>

#include "AllocationCounter.h"
#include "navigation/NavFile.h"
#include "navigation/NavGraph.h"
#include "navigation/NavSearch.h"
#include "navigation/NavSpatialIndex.h"

using namespace engine;
using namespace engine::nav;
using Catch::Approx;

namespace {

NodeId node(NavGraph& g, glm::vec3 p, std::uint8_t flags = 0) {
    NavNode n;
    n.position = p;
    n.flags = flags;
    return g.add_node(n);
}

// A line of `n` nodes 1 m apart along +x, connected both ways with cost 1.
std::vector<NodeId> line(NavGraph& g, int n) {
    std::vector<NodeId> ids;
    for (int i = 0; i < n; ++i) ids.push_back(node(g, {static_cast<float>(i), 0, 0}));
    for (int i = 1; i < n; ++i) REQUIRE(g.connect(ids[i - 1], ids[i], {}, true));
    return ids;
}

}  // namespace

TEST_CASE("NavGraph: directed edges, pairing, replacement and removal", "[navigation]") {
    NavGraph g;
    const NodeId a = node(g, {0, 0, 0}), b = node(g, {3, 4, 0}), c = node(g, {0, 0, 2});
    REQUIRE(g.node_count() == 3);
    EdgeDesc d;
    d.cost = 2.0f;
    d.cost_back = 7.0f;
    REQUIRE(g.connect(a, b, d, true));
    REQUIRE(g.edge_count() == 2);
    REQUIRE(g.find_edge(a, b)->cost == 2.0f);
    REQUIRE(g.find_edge(b, a)->cost == 7.0f);
    REQUIRE(g.find_edge(a, b)->distance == Approx(5.0f));
    REQUIRE((g.find_edge(a, b)->flags & kEdgePaired) != 0);
    REQUIRE(g.min_cost_per_metre() == Approx(0.4f));  // 2 over 5 m

    REQUIRE(g.connect(a, c, {}, false));  // one way, cost = distance
    REQUIRE(g.find_edge(c, a) == nullptr);
    REQUIRE((g.find_edge(a, c)->flags & kEdgePaired) == 0);
    REQUIRE_FALSE(g.connect(a, a, {}, true));  // no self edges

    NavEdge e;
    e.to = b;
    e.cost = 3.0f;
    REQUIRE(g.add_edge(a, e));  // replaces a -> b
    REQUIRE(g.edge_count() == 3);
    REQUIRE(g.find_edge(a, b)->cost == 3.0f);

    REQUIRE(g.remove_edge(b, a));
    REQUIRE((g.find_edge(a, b)->flags & kEdgePaired) == 0);

    g.remove_node(c);
    REQUIRE_FALSE(g.valid(c));
    REQUIRE(g.node_count() == 2);
    REQUIRE(g.find_edge(a, c) == nullptr);
    REQUIRE(g.edge_count() == 1);
    const NodeId d2 = node(g, {9, 9, 9});
    REQUIRE(d2.value == 3);  // a removed id is not reused
}

TEST_CASE("Searches follow directed edges, costs and the profile", "[navigation]") {
    NavGraph g;
    const std::vector<NodeId> n = line(g, 5);
    SearchScratch s;
    PathResult path;
    REQUIRE(find_path(g, n[0], n[4], NavProfile::any(), s, path));
    REQUIRE(path.nodes == n);
    REQUIRE(path.cost == Approx(4.0f));

    // One-way shortcut 0 -> 4 at cost 1: used forward, not backward.
    EdgeDesc cheap;
    cheap.cost = 1.0f;
    REQUIRE(g.connect(n[0], n[4], cheap, false));
    REQUIRE(find_path(g, n[0], n[4], NavProfile::any(), s, path));
    REQUIRE(path.nodes.size() == 2);
    REQUIRE(path.cost == Approx(1.0f));
    REQUIRE(find_path(g, n[4], n[0], NavProfile::any(), s, path));
    REQUIRE(path.cost == Approx(4.0f));

    // Kinds and measures: a climb edge is used only by climbers, a steep one only by steep walkers.
    NavGraph k;
    const NodeId a = node(k, {0, 0, 0}), b = node(k, {1, 0, 0}), c = node(k, {2, 0, 0});
    EdgeDesc climb;
    climb.kind = EdgeKind::Climb;
    REQUIRE(k.connect(a, b, climb, true));
    EdgeDesc steep;
    steep.slope = glm::radians(40.0f);
    REQUIRE(k.connect(b, c, steep, true));
    NavProfile walker;
    walker.max_slope_radians = glm::radians(45.0f);
    REQUIRE_FALSE(find_path(k, a, c, walker, s, path));
    walker.climb = true;
    REQUIRE(find_path(k, a, c, walker, s, path));
    walker.max_slope_radians = glm::radians(30.0f);
    REQUIRE_FALSE(find_path(k, a, c, walker, s, path));

    // cost_scale multiplies the costs.
    NavProfile slow = NavProfile::any();
    slow.cost_scale = 2.5f;
    REQUIRE(find_path(g, n[4], n[0], slow, s, path));
    REQUIRE(path.cost == Approx(10.0f));
}

TEST_CASE("Blocked and water nodes", "[navigation]") {
    NavGraph g;
    std::vector<NodeId> n = line(g, 3);
    const NodeId around = node(g, {1, 0, 1});
    REQUIRE(g.connect(n[0], around, {}, true));
    REQUIRE(g.connect(around, n[2], {}, true));
    SearchScratch s;
    PathResult p;
    g.set_flag(n[1], kNodeBlocked, true);
    REQUIRE(find_path(g, n[0], n[2], NavProfile::any(), s, p));
    REQUIRE(p.nodes == std::vector<NodeId>{n[0], around, n[2]});
    REQUIRE_FALSE(find_path(g, n[0], n[1], NavProfile::any(), s, p));  // a blocked target
    g.set_flag(n[0], kNodeBlocked, true);
    REQUIRE(find_path(g, n[0], n[2], NavProfile::any(), s, p));  // the origin may be blocked (the unit itself)
    g.set_flag(n[0], kNodeBlocked, false);
    g.set_flag(n[1], kNodeBlocked, false);

    g.set_flag(around, kNodeWater, true);
    g.set_flag(n[1], kNodeWater, true);
    NavProfile dry;
    dry.swim = false;
    REQUIRE_FALSE(find_path(g, n[0], n[2], dry, s, p));
    dry.swim = true;
    REQUIRE(find_path(g, n[0], n[2], dry, s, p));
}

TEST_CASE("reachable() keeps exactly the nodes within the budget, with their routes", "[navigation]") {
    NavGraph g;
    const std::vector<NodeId> n = line(g, 6);
    SearchScratch s;
    ReachableResult area;
    reachable(g, n[1], 3.0f, NavProfile::any(), s, area);
    REQUIRE(area.nodes.size() == 5);  // nodes 0..4: costs 1, 0, 1, 2, 3 (node 5 costs 4)
    REQUIRE(area.nodes[0].node == n[1]);
    REQUIRE(area.nodes[0].cost == 0.0f);
    for (std::size_t i = 1; i < area.nodes.size(); ++i) REQUIRE(area.nodes[i].cost >= area.nodes[i - 1].cost);
    PathResult p;
    REQUIRE(reachable_path(area, n[4], p));
    REQUIRE(p.nodes == std::vector<NodeId>{n[1], n[2], n[3], n[4]});
    REQUIRE(p.cost == Approx(3.0f));
    REQUIRE_FALSE(reachable_path(area, n[5], p));
    reachable(g, n[1], 2.999f, NavProfile::any(), s, area);
    REQUIRE(area.nodes.size() == 4);
}

TEST_CASE("A* finds the same cost as Dijkstra, also with edges cheaper than their length", "[navigation]") {
    std::mt19937 rng(12345);
    std::uniform_real_distribution<float> pos(0.0f, 50.0f), u(0.0f, 1.0f);
    for (int trial = 0; trial < 20; ++trial) {
        NavGraph g;
        for (int i = 0; i < 200; ++i) node(g, {pos(rng), pos(rng) * 0.2f, pos(rng)});
        for (int e = 0; e < 900; ++e) {
            const NodeId a{static_cast<std::uint32_t>(rng() % 200)}, b{static_cast<std::uint32_t>(rng() % 200)};
            if (a == b) continue;
            EdgeDesc d;
            const float dist = glm::distance(g.node(a).position, g.node(b).position);
            d.cost = dist * (u(rng) < 0.1f ? 0.2f + 0.5f * u(rng) : 1.0f + u(rng));  // some roads
            d.cost_back = dist * (1.0f + u(rng));
            g.connect(a, b, d, u(rng) < 0.7f);
        }
        SearchScratch s;
        for (int q = 0; q < 20; ++q) {
            const NodeId a{static_cast<std::uint32_t>(rng() % 200)}, b{static_cast<std::uint32_t>(rng() % 200)};
            ReachableResult all;
            reachable(g, a, 1.0e9f, NavProfile::any(), s, all);
            PathResult via_area, astar;
            const bool in_area = reachable_path(all, b, via_area);
            REQUIRE(find_path(g, a, b, NavProfile::any(), s, astar) == in_area);
            if (in_area) REQUIRE(astar.cost == Approx(via_area.cost).epsilon(1e-4));
        }
    }
}

TEST_CASE("Searches are deterministic and allocate nothing once warmed up", "[navigation]") {
    NavGraph g;
    for (int z = 0; z < 30; ++z) {
        for (int x = 0; x < 30; ++x) node(g, {static_cast<float>(x), 0, static_cast<float>(z)});
    }
    for (int z = 0; z < 30; ++z) {
        for (int x = 0; x < 30; ++x) {
            const NodeId a{static_cast<std::uint32_t>(z * 30 + x)};
            if (x + 1 < 30) g.connect(a, NodeId{a.value + 1}, {}, true);
            if (z + 1 < 30) g.connect(a, NodeId{a.value + 30}, {}, true);
        }
    }
    SearchScratch s;
    PathResult p1, p2;
    ReachableResult area;
    REQUIRE(find_path(g, NodeId{0}, NodeId{899}, NavProfile::any(), s, p1));
    REQUIRE(find_path(g, NodeId{0}, NodeId{899}, NavProfile::any(), s, p2));
    REQUIRE(p1.nodes == p2.nodes);  // many routes cost the same: ties are broken the same way
    reachable(g, NodeId{450}, 1.0e9f, NavProfile::any(), s, area);
    const std::uint64_t before = test::allocation_count();
    for (int i = 0; i < 50; ++i) {
        find_path(g, NodeId{static_cast<std::uint32_t>(i)}, NodeId{899u - static_cast<std::uint32_t>(i)},
                  NavProfile::any(), s, p1);
        reachable(g, NodeId{static_cast<std::uint32_t>(i * 7)}, 12.0f, NavProfile::any(), s, area);
    }
    REQUIRE(test::allocation_count() == before);
}

TEST_CASE("NavSpatialIndex: radius queries and the nearest node in 3D", "[navigation]") {
    NavGraph g;
    const NodeId low = node(g, {0, 0, 0}), high = node(g, {0, 3, 0}), side = node(g, {1.5f, 0, 0});
    NavSpatialIndex idx;
    idx.reset(1.0f);
    for (NodeId id : {low, high, side}) idx.insert(id, g.node(id).position);
    std::vector<NodeId> out;
    idx.query({0, 0, 0}, 1.6f, g.nodes(), out);
    REQUIRE(out == std::vector<NodeId>{low, side});
    const auto any = [](NodeId) { return true; };
    REQUIRE(idx.nearest({0.2f, 2.6f, 0}, 5.0f, g.nodes(), any) == high);  // under a bridge: the level counts
    REQUIRE(idx.nearest({0.2f, 0.4f, 0}, 5.0f, g.nodes(), any) == low);
    REQUIRE_FALSE(idx.nearest({30, 0, 0}, 5.0f, g.nodes(), any).valid());
    idx.remove(low, g.node(low).position);
    REQUIRE(idx.nearest({0.2f, 0.4f, 0}, 5.0f, g.nodes(), any) == side);
    REQUIRE(idx.any_within({1.4f, 0, 0}, 0.2f, g.nodes()));
}

TEST_CASE("The cache file restores the same graph and rejects another signature", "[navigation]") {
    NavGraph g;
    const std::vector<NodeId> n = line(g, 4);
    EdgeDesc special;
    special.kind = EdgeKind::Special;
    special.cost = 0.5f;
    g.connect(n[0], n[3], special, false);
    g.remove_node(n[2]);
    g.set_flag(n[1], kNodeWater, true);
    const std::filesystem::path file =
        std::filesystem::temp_directory_path() / ("engine_nav_" + std::to_string(::getpid()) + "/navigation.bin");
    NavFileInfo info;
    info.signature = 42;
    info.truncated = true;
    info.waypoints = {{"ladder", n[3]}};
    std::string error;
    REQUIRE(write_graph(file, g, info, error));

    NavGraph back;
    NavFileInfo read;
    REQUIRE(read_graph(file, 42, back, read, error));
    REQUIRE(back.capacity() == g.capacity());
    REQUIRE(back.node_count() == g.node_count());
    REQUIRE(back.edge_count() == g.edge_count());
    REQUIRE_FALSE(back.valid(n[2]));
    REQUIRE((back.node(n[1]).flags & kNodeWater) != 0);
    REQUIRE(back.find_edge(n[0], n[3])->kind == EdgeKind::Special);
    REQUIRE(back.min_cost_per_metre() == Approx(g.min_cost_per_metre()));
    REQUIRE(read.truncated);
    REQUIRE(read.waypoints.size() == 1);
    REQUIRE(read.waypoints[0].first == "ladder");

    REQUIRE_FALSE(read_graph(file, 43, back, read, error));
    REQUIRE(error.find("changed") != std::string::npos);
    std::filesystem::remove_all(file.parent_path());
}
