// "[.bench]" (hidden; run with engine_tests "[.bench][navigation]"): what the navigation graph
// costs on a realistic map, a 256 m hilly terrain sampled every 1.5 m with real physics:
// build time, cache load time, memory (and what compressed sparse rows would save), and the
// time of A* across the map, of a turn's movement area and of nearest-node queries.

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

#include "TempGameFolder.h"
#include "navigation/NavSearch.h"
#include "runtime/GameSession.h"

using namespace engine;

namespace {

double ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

GameSessionDesc desc_for(const test::TempGameFolder& game) {
    GameSessionDesc d;
    d.game_folder = game.path();
    d.start_scene = "scenes/main.json";
    d.hot_reload = false;
    return d;
}

}  // namespace

TEST_CASE("Navigation cost on a 256 m terrain: build, cache, memory, searches", "[.bench][navigation]") {
    test::TempGameFolder game;
    game.write("scenes/main.json", R"({ "format_version": 1, "entities": [
        { "id": "land", "terrain": { "size": 320, "resolution": 512, "height": 12, "seed": 5, "feature_size": 80 } },
        { "id": "nav", "navigation": { "bounds": { "center": [0, 0, 0], "size": [256, 80, 256] }, "spacing": 1.5 } }
    ] })");
    double build_ms = 0.0;
    std::size_t nodes = 0;
    {
        GameSession session;
        REQUIRE(session.init(desc_for(game)));
        REQUIRE(session.navigation().ready());
        REQUIRE_FALSE(session.navigation().stats().from_cache);
        build_ms = session.navigation().stats().build_ms;
        nodes = session.navigation().graph().node_count();
    }
    GameSession session;
    REQUIRE(session.init(desc_for(game)));
    SceneNavigation& nav = session.navigation();
    REQUIRE(nav.stats().from_cache);
    const nav::NavGraph& g = nav.graph();
    REQUIRE(g.node_count() == nodes);

    // Memory: per-node edge vectors (what is stored) and compressed sparse rows (one edge array
    // and an offset per node), each with exact capacity.
    std::size_t vectors = g.capacity() * (sizeof(nav::NavNode) + sizeof(std::vector<nav::NavEdge>));
    vectors += g.edge_count() * sizeof(nav::NavEdge);
    const std::size_t csr =
        g.capacity() * (sizeof(nav::NavNode) + sizeof(std::uint32_t)) + g.edge_count() * sizeof(nav::NavEdge);

    // Searches between nodes far apart (corner to corner), a turn's area, nearest-node queries.
    const nav::NavProfile profile = SceneNavigation::default_profile();
    const nav::NodeId a = nav.nearest(glm::vec3(-120.0f, 0.0f, -120.0f), 40.0f);
    const nav::NodeId b = nav.nearest(glm::vec3(120.0f, 0.0f, 120.0f), 40.0f);
    REQUIRE(a.valid());
    REQUIRE(b.valid());
    nav::PathResult path;
    nav.find_path(a, b, profile, path);  // warms the buffers
    constexpr int kRuns = 20;
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < kRuns; ++i) nav.find_path(a, b, profile, path);
    const double astar_ms = ms_since(t0) / kRuns;
    REQUIRE(path.found);
    nav::ReachableResult area;
    nav.reachable(a, 15.0f, profile, area);
    t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < kRuns; ++i) nav.reachable(a, 15.0f, profile, area);
    const double area_ms = ms_since(t0) / kRuns;
    t0 = std::chrono::steady_clock::now();
    std::size_t found = 0;
    constexpr int kQueries = 10000;
    for (int i = 0; i < kQueries; ++i) {
        const float x = -120.0f + 240.0f * static_cast<float>((i * 37) % 1000) / 1000.0f;
        const float z = -120.0f + 240.0f * static_cast<float>((i * 91) % 1000) / 1000.0f;
        found += nav.nearest(glm::vec3(x, 0.0f, z), 30.0f).valid() ? 1 : 0;
    }
    const double nearest_us = ms_since(t0) * 1000.0 / kQueries;

    std::printf("navigation bench: %zu nodes, %zu edges, %zu rejected\n", g.node_count(), g.edge_count(),
                nav.stats().rejected);
    std::printf("  build %.1f ms (nodes and connections), cache load %.1f ms\n", build_ms, nav.stats().build_ms);
    std::printf("  memory: %.2f MB stored (with capacity slack: %.2f MB), %.2f MB as CSR (%.0f%% less)\n",
                static_cast<double>(vectors) / 1048576.0, static_cast<double>(g.memory_bytes()) / 1048576.0,
                static_cast<double>(csr) / 1048576.0, 100.0 * (1.0 - static_cast<double>(csr) / static_cast<double>(vectors)));
    std::printf("  A* corner to corner: %.2f ms (%zu nodes on the route, cost %.0f)\n", astar_ms, path.nodes.size(),
                static_cast<double>(path.cost));
    std::printf("  reachable(budget 15): %.3f ms (%zu nodes)\n", area_ms, area.nodes.size());
    std::printf("  nearest: %.2f us per query (%zu of %d found)\n", nearest_us, found, kQueries);
    CHECK(found > kQueries / 2);
}
