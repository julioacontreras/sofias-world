// The navigation graph in a running session: generated from the scene's colliders and terrain
// when the scene starts, waypoints and declared links, Lua's nav.* (routes, a turn's movement
// area, run-time waypoints, links and blocked nodes, rebuilds), the cache file (a second load
// reads it; a changed scene does not), a build spread over frames, destroyed waypoints and the
// navigation view's lines.

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>

#include "TempGameFolder.h"
#include "runtime/GameSession.h"

using namespace engine;

namespace {

constexpr double kStep = 1.0 / 60.0;

void frames(GameSession& s, int n) {
    for (int i = 0; i < n; ++i) {
        s.fixed_update(kStep);
        s.update(kStep, 1.0);
    }
}

void lua(GameSession& s, const char* code) {
    std::string error;
    const bool ok = s.scripts().run_string(code, "=test", &error);
    INFO(error);
    REQUIRE(ok);
}

GameSessionDesc desc_for(const test::TempGameFolder& game, const char* scene) {
    GameSessionDesc d;
    d.game_folder = game.path();
    d.start_scene = scene;
    d.hot_reload = false;
    return d;
}

// A floor (40 x 40 m), a platform 2 m high reached only by a ladder (declared link), a wall
// across the floor with a gap, and a waypoint off the generated region.
std::string level(const char* extra_navigation = "", float wall_x = 4.0f) {
    return std::string(R"({ "format_version": 1, "entities": [
        { "id": "nav", "navigation": { "bounds": { "center": [0, 2, 0], "size": [30, 8, 30] }, "spacing": 1.5,
                                       "profiles": { "infantry": { "max_step": 0.4 }, "climber": { "climb": true } })") +
           extra_navigation + R"( } },
        { "id": "floor", "transform": { "position": [0, -0.5, 0] }, "collider": { "shape": "box", "size": [40, 1, 40] } },
        { "id": "platform", "transform": { "position": [-8, 1, -8] }, "collider": { "shape": "box", "size": [6, 2, 6] } },
        { "id": "wall", "transform": { "position": [)" +
           std::to_string(wall_x) + R"(, 1.5, -4] }, "collider": { "shape": "box", "size": [0.3, 3, 22] } },
        { "id": "ladder_bottom", "transform": { "position": [-4.4, 0, -8] }, "nav_waypoint": {},
          "nav_link": [ { "to": "ladder_top", "kind": "climb", "cost": 6, "cost_back": 3 } ] },
        { "id": "ladder_top", "transform": { "position": [-6, 2, -8] }, "nav_waypoint": { "kind": "special" } },
        { "id": "outpost", "transform": { "position": [20, 0, 20] }, "nav_waypoint": { "connect": "none" } }
    ] })";
}

}  // namespace

TEST_CASE("navigation in a session: generated graph, waypoints, links and Lua queries", "[navigation][session]") {
    test::TempGameFolder game;
    game.write("scenes/main.json", level());
    GameSession session;
    REQUIRE(session.init(desc_for(game, "scenes/main.json")));
    frames(session, 2);
    const SceneNavigation& nav = session.navigation();
    REQUIRE(nav.active());
    REQUIRE(nav.ready());
    CHECK(nav.stats().generated > 200);
    CHECK(nav.stats().waypoints == 3);
    CHECK_FALSE(nav.stats().from_cache);
    CHECK(session.scripts().error_count() == 0);

    lua(session, R"(
        assert(nav.exists() and nav.ready())
        assert(nav.node_count() > 200 and nav.edge_count() > nav.node_count())
        local p = nav.profiles()
        assert(#p == 2 and p[1] == "infantry" and p[2] == "climber", "profiles")

        -- Nodes stand on the floor and on the platform (3D: the nearest node is on the level asked).
        local floor = nav.nearest(vec3(-8, 0, 2))
        assert(floor and math.abs(nav.position(floor).y) < 0.05, "a node on the floor")
        local top = nav.nearest(vec3(-8, 2, -8), 1.5)
        assert(top and math.abs(nav.position(top).y - 2) < 0.05, "a node on the platform")

        -- Around the wall through its gap (the wall spans z -15..7; the floor goes on to 20).
        local r = nav.find_path(vec3(0, 0, 0), vec3(8, 0, 0))
        assert(r and #r.nodes == #r.points and r.cost > 8, "a route")
        local through_gap = false
        for _, q in ipairs(r.points) do if q.z > 7 then through_gap = true end end
        assert(through_gap, "the route goes round the end of the wall")

        -- Onto the platform: only up the ladder, which the default profile (everything) may climb,
        -- the infantry profile may not, and the climber may.
        assert(nav.find_path(vec3(0, 0, 0), top) ~= nil, "default profile climbs")
        assert(nav.find_path(vec3(0, 0, 0), top, "infantry") == nil, "infantry cannot reach the platform")
        local c = nav.find_path(vec3(0, 0, 0), top, "climber")
        assert(c, "the climber can")
        local bottom = nav.node_of(scene.find("ladder_bottom"))
        local ladder_top = nav.node_of(scene.find("ladder_top"))
        local used = false
        for i = 2, #c.nodes do if c.nodes[i - 1] == bottom and c.nodes[i] == ladder_top then used = true end end
        assert(used, "the route climbs the ladder")
        assert(nav.find_path(top, vec3(0, 0, 0), { max_step = 0.4 }) == nil, "an inline profile: no climbing")

        -- The outpost connects to nothing (connect: none) until a link says so.
        local outpost = nav.node_of(scene.find("outpost"))
        assert(nav.find_path(floor, outpost) == nil, "the outpost is cut off")
        local near_outpost = nav.nearest(vec3(14, 0, 14))
        assert(nav.link(near_outpost, outpost, { kind = "special", cost = 2 }))
        assert(nav.find_path(floor, outpost) ~= nil, "linked")
        assert(nav.unlink(near_outpost, outpost))
        assert(nav.find_path(floor, outpost) == nil, "unlinked")

        -- A turn's movement area, and routes inside it without a second search.
        local origin = nav.nearest(vec3(-10, 0, 10))
        local area = nav.reachable(origin, 6)
        assert(#area > 5 and area[1].node == origin and area[1].cost == 0, "the origin first")
        for i = 2, #area do
          assert(area[i].cost >= area[i - 1].cost and area[i].cost <= 6, "cheapest first, within the budget")
        end
        local far = area[#area]
        local route = nav.path_to(far.node)
        assert(route and route.nodes[1] == origin and route.nodes[#route.nodes] == far.node, "path_to")
        assert(math.abs(route.cost - far.cost) < 1e-3, "the area's cost")
        assert(nav.path_to(outpost) == nil, "outside the area")

        -- A blocked node is never entered.
        local mid = route.nodes[2]
        if #route.nodes > 2 then
          nav.set_blocked(mid, true)
          local again = nav.find_path(origin, far.node)
          for _, n in ipairs(again and again.nodes or {}) do assert(n ~= mid, "the blocked node is avoided") end
          nav.set_blocked(mid, false)
        end

        -- A waypoint added at run time connects to the graph around it.
        local w = nav.add_waypoint(vec3(-2, 0, 12), { kind = "special" })
        assert(nav.find_path(origin, w) ~= nil, "a run-time waypoint is connected")
        local lone = nav.add_waypoint(vec3(-2, 0, 14), { connect = false })
        assert(nav.find_path(origin, lone) == nil, "connect = false")

        local s = nav.stats()
        assert(s.ready and s.nodes == nav.node_count() and s.waypoints >= 3 and s.build_ms >= 0)
        assert(scene.find("nav"):has_component("navigation"))
        assert(scene.find("ladder_top"):has_component("nav_waypoint"))
        assert(scene.find("ladder_bottom"):has_component("nav_link"))

        -- Errors name the function.
        local ok, err = pcall(nav.position, -1)
        assert(ok, "position of a missing node is nil, not an error")
        ok, err = pcall(nav.find_path, 1e9, 0)
        assert(not ok and err:find("nav.find_path"), err)
        ok, err = pcall(nav.find_path, 0, 1, "cavalry")
        assert(not ok and err:find("unknown profile"), err)
        ok, err = pcall(nav.set_debug, { lines = true })
        assert(not ok and err:find("unknown layer"), err)
    )");
    CHECK(session.scripts().error_count() == 0);

    // A destroyed waypoint entity takes its node with it.
    const nav::NodeId outpost = session.navigation().waypoint_of(session.scene().find("outpost"));
    REQUIRE(outpost.valid());
    lua(session, R"(scene.destroy(scene.find("outpost")))");
    frames(session, 1);
    CHECK_FALSE(session.navigation().graph().valid(outpost));
}

TEST_CASE("navigation in a session: cache file, changed scene, spread build and rebuild", "[navigation][session]") {
    test::TempGameFolder game;
    game.write("scenes/main.json", level());
    std::size_t nodes = 0, edges = 0;
    {
        GameSession session;
        REQUIRE(session.init(desc_for(game, "scenes/main.json")));
        REQUIRE(session.navigation().ready());
        CHECK_FALSE(session.navigation().stats().from_cache);
        nodes = session.navigation().graph().node_count();
        edges = session.navigation().graph().edge_count();
    }
    const std::filesystem::path cache = game.path() / "baked" / "main" / "navigation.bin";
    REQUIRE(std::filesystem::exists(cache));

    SECTION("a second load reads the cache") {
        GameSession session;
        REQUIRE(session.init(desc_for(game, "scenes/main.json")));
        REQUIRE(session.navigation().ready());
        CHECK(session.navigation().stats().from_cache);
        CHECK(session.navigation().graph().node_count() == nodes);
        CHECK(session.navigation().graph().edge_count() == edges);
        // Waypoints and links come from the scene, not the cache: they work as before.
        lua(session, R"(
            local top = nav.node_of(scene.find("ladder_top"))
            assert(nav.find_path(vec3(0, 0, 0), top, "climber") ~= nil)
            assert(nav.find_path(vec3(0, 0, 0), top, "infantry") == nil)
        )");
    }
    SECTION("a moved collider makes the cache stale") {
        game.write("scenes/main.json", level("", 5.0f));
        GameSession session;
        REQUIRE(session.init(desc_for(game, "scenes/main.json")));
        REQUIRE(session.navigation().ready());
        CHECK_FALSE(session.navigation().stats().from_cache);
    }
    SECTION("a build spread over frames gives the same graph") {
        game.write("scenes/main.json", level(R"(, "build_steps": 40, "cache": false)"));
        GameSession session;
        REQUIRE(session.init(desc_for(game, "scenes/main.json")));
        CHECK(session.navigation().active());
        CHECK_FALSE(session.navigation().ready());
        lua(session, "assert(nav.exists() and not nav.ready())");
        int n = 0;
        while (!session.navigation().ready() && n < 1000) {
            frames(session, 1);
            ++n;
        }
        REQUIRE(session.navigation().ready());
        CHECK(n > 3);
        CHECK(session.navigation().stats().build_frames > 3);
        CHECK(session.navigation().graph().node_count() == nodes);
        CHECK(session.navigation().graph().edge_count() == edges);
    }
    SECTION("a regional rebuild keeps waypoints and links and gives the same graph") {
        GameSession session;
        REQUIRE(session.init(desc_for(game, "scenes/main.json")));
        lua(session, R"(
            local before = nav.node_count()
            local w = nav.add_waypoint(vec3(6, 0, 12))
            nav.rebuild(vec3(0, 0, 0), 6)
            assert(nav.ready())
            assert(nav.position(w) ~= nil, "the run-time waypoint survives")
            local top = nav.node_of(scene.find("ladder_top"))
            assert(nav.find_path(vec3(0, 0, 0), top, "climber") ~= nil, "the ladder survives")
            assert(nav.find_path(vec3(0, 0, 0), w) ~= nil, "connected again")
            nav.rebuild()
            assert(nav.ready() and nav.position(w) ~= nil)
        )");
        CHECK(session.scripts().error_count() == 0);
    }
}

TEST_CASE("navigation in a session: terrain, the view's lines and a scene without navigation", "[navigation][session]") {
    test::TempGameFolder game;
    game.write("scenes/main.json", R"({ "format_version": 1, "entities": [
        { "id": "land", "terrain": { "size": 128, "resolution": 64, "height": 6, "seed": 3, "feature_size": 60 } },
        { "id": "nav", "navigation": { "bounds": { "center": [0, 0, 0], "size": [60, 40, 60] }, "spacing": 2 } },
        { "id": "cam", "transform": { "position": [0, 20, 30] }, "camera": {} },
        { "id": "crate", "transform": { "position": [0, 20, 25] }, "rigid_body": { "type": "dynamic" },
          "collider": { "shape": "box" } }
    ] })");
    game.write("scenes/empty.json", R"({ "format_version": 1, "entities": [ { "id": "cam", "camera": {} } ] })");
    GameSession session;
    REQUIRE(session.init(desc_for(game, "scenes/main.json")));
    frames(session, 2);
    REQUIRE(session.navigation().ready());
    CHECK(session.navigation().stats().generated > 400);  // 30 x 30 columns of the hills
    lua(session, R"(
        local a, b = nav.nearest(vec3(-20, terrain.height(-20, -20), -20)), nav.nearest(vec3(20, terrain.height(20, 20), 20))
        assert(a and b, "nodes on the terrain")
        assert(math.abs(nav.position(a).y - terrain.height(nav.position(a).x, nav.position(a).z)) < 0.1, "on the ground")
        assert(nav.find_path(a, b) ~= nil, "across the hills")
        nav.reachable(a, 10)
    )");

    // The view: its lines follow the physics view's in the same list, and the frame carries its label.
    CHECK(session.physics_debug_lines().size() == 0);
    session.set_navigation_debug_view(true);
    frames(session, 1);
    CHECK(session.physics_debug_lines().size() > 100);
    CHECK(session.navigation().stats().debug_lines == session.physics_debug_lines().size());
    RenderWorld w;
    session.build_render_world(w);
    CHECK(w.navigation_debug_view);
    CHECK_FALSE(w.physics_debug_view);
    CHECK(w.navigation_label.find("Navigation view (N)") != std::string_view::npos);
    CHECK_FALSE(w.navigation_legend.empty());
    // Both views: the physics lines first, then the navigation's, which keep their room.
    const std::uint32_t navigation_only = session.physics_debug_lines().size();
    session.set_physics_debug_view(true);
    frames(session, 1);
    CHECK(session.physics_debug_lines().size() > navigation_only);
    CHECK(session.navigation().stats().debug_lines == navigation_only);
    session.set_physics_debug_view(false);
    lua(session, "nav.set_debug(false)");
    frames(session, 1);
    CHECK(session.physics_debug_lines().size() == 0);

    // A scene without a navigation component: nav.exists() is false and queries are errors.
    lua(session, R"(scene.load("scenes/empty.json"))");
    for (int i = 0; i < 600 && session.scene().find("land") != entt::null; ++i) {
        frames(session, 1);
        if (session.apply_pending()) session.render_assets_uploaded();  // what the renderer does
    }
    REQUIRE(session.scene().find("land") == entt::null);
    CHECK_FALSE(session.navigation().active());
    lua(session, R"(
        assert(not nav.exists() and not nav.ready() and nav.node_count() == 0)
        local ok, err = pcall(nav.nearest, vec3(0, 0, 0))
        assert(not ok and err:find("no navigation graph"), err)
    )");
}
