// The `navigation`, `nav_waypoint` and `nav_link` scene components: parsing, defaults, errors,
// one graph per scene, profiles starting from the generation limits, and the save round trip.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <string>

#include <glm/glm.hpp>

#include "scene/SceneSerializer.h"

using namespace engine;
using Catch::Matchers::WithinAbs;

namespace {

bool has_message(const std::vector<std::string>& messages, std::string_view needle) {
    return std::any_of(messages.begin(), messages.end(),
                       [&](const std::string& m) { return m.find(needle) != std::string::npos; });
}

}  // namespace

TEST_CASE("navigation component: every key is read and saved back", "[scene][navigation]") {
    const SceneLoadResult r = parse_scene(R"({ "format_version": 1, "entities": [
        { "id": "nav", "navigation": {
            "bounds": { "center": [10, 2, -5], "size": [200, 40, 120] },
            "generate": true, "spacing": 2, "jitter": 0.3, "min_distance": 1.2,
            "agent": { "radius": 0.5, "height": 2 },
            "max_slope": 40, "max_step": 0.5, "max_drop": 2, "connect_radius": 3.5, "wade_depth": 0.6,
            "uphill_cost": 2, "downhill_cost": 0.5, "water_cost": 3, "layers": ["static", "default"],
            "no_walk_tags": ["roof", "water_plane"], "max_nodes": 5000, "seed": 9, "build_steps": 64,
            "cache": false,
            "profiles": { "infantry": { "max_slope": 35, "swim": true },
                          "cavalry": { "max_step": 0.2, "cost_scale": 1.5, "special": false } } } },
        { "id": "ladder_bottom", "transform": { "position": [0, 0, 0] },
          "nav_waypoint": { "kind": "special", "connect": "auto" },
          "nav_link": [ { "to": "ladder_top", "kind": "climb", "cost": 4, "cost_back": 2 } ] },
        { "id": "ladder_top", "transform": { "position": [0, 5, 0] }, "nav_waypoint": { "connect": "none" },
          "nav_link": { "to": "ladder_bottom", "kind": "special", "bidirectional": false } }
    ] })",
                                          "scenes/n.json");
    INFO((r.errors.empty() ? std::string() : r.errors.front()));
    INFO((r.warnings.empty() ? std::string() : r.warnings.front()));
    REQUIRE(r.clean());
    const Navigation* n = r.scene->registry().try_get<Navigation>(r.scene->find("nav"));
    REQUIRE(n != nullptr);
    const nav::NavigationDesc& d = n->desc;
    CHECK(d.bounds_center == glm::vec3(10.0f, 2.0f, -5.0f));
    CHECK(d.bounds_size == glm::vec3(200.0f, 40.0f, 120.0f));
    CHECK(d.generate);
    CHECK(d.spacing == 2.0f);
    CHECK(d.jitter == 0.3f);
    CHECK(d.min_distance == 1.2f);
    CHECK(d.agent_radius == 0.5f);
    CHECK(d.agent_height == 2.0f);
    CHECK(d.max_slope == 40.0f);
    CHECK(d.max_step == 0.5f);
    CHECK(d.max_drop == 2.0f);
    CHECK(d.connect_radius == 3.5f);
    CHECK(d.connect_radius_or_default() == 3.5f);
    CHECK(d.wade_depth == 0.6f);
    CHECK(d.uphill_cost == 2.0f);
    CHECK(d.downhill_cost == 0.5f);
    CHECK(d.water_cost == 3.0f);
    CHECK(d.layers == ((1u << 1) | (1u << 0)));
    REQUIRE(d.no_walk_tags.size() == 2);
    CHECK(d.no_walk_tags[1] == "water_plane");
    CHECK(d.max_nodes == 5000u);
    CHECK(d.seed == 9u);
    CHECK(d.build_steps == 64u);
    CHECK_FALSE(d.cache);
    REQUIRE(d.profiles.size() == 2);
    const auto profile = [&](std::string_view name) -> const nav::NavProfile* {
        for (const nav::NamedProfile& p : d.profiles) {
            if (p.name == name) return &p.profile;
        }
        return nullptr;
    };
    const nav::NavProfile* inf = profile("infantry");
    const nav::NavProfile* cav = profile("cavalry");
    REQUIRE(inf != nullptr);
    REQUIRE(cav != nullptr);
    CHECK_THAT(inf->max_slope_radians, WithinAbs(glm::radians(35.0f), 1e-5));
    CHECK(inf->max_step == 0.5f);  // from the generation limits
    CHECK(inf->swim);
    CHECK_THAT(cav->max_slope_radians, WithinAbs(glm::radians(40.0f), 1e-5));  // from the generation limits
    CHECK(cav->max_step == 0.2f);
    CHECK(cav->cost_scale == 1.5f);
    CHECK_FALSE(cav->special);

    const entt::entity bottom = r.scene->find("ladder_bottom");
    const NavWaypoint* wb = r.scene->registry().try_get<NavWaypoint>(bottom);
    REQUIRE(wb != nullptr);
    CHECK(wb->kind == nav::NodeKind::Special);
    CHECK(wb->auto_connect);
    const NavLink* lb = r.scene->registry().try_get<NavLink>(bottom);
    REQUIRE(lb != nullptr);
    REQUIRE(lb->links.size() == 1);
    CHECK(lb->links[0].to == "ladder_top");
    CHECK(lb->links[0].kind == nav::EdgeKind::Climb);
    CHECK(lb->links[0].bidirectional);
    CHECK(lb->links[0].cost == 4.0f);
    CHECK(lb->links[0].cost_back == 2.0f);
    const entt::entity top = r.scene->find("ladder_top");
    const NavWaypoint* wt = r.scene->registry().try_get<NavWaypoint>(top);
    REQUIRE(wt != nullptr);
    CHECK(wt->kind == nav::NodeKind::Manual);
    CHECK_FALSE(wt->auto_connect);
    const NavLink* lt = r.scene->registry().try_get<NavLink>(top);
    REQUIRE(lt != nullptr);
    REQUIRE(lt->links.size() == 1);  // a single object is one link
    CHECK(lt->links[0].kind == nav::EdgeKind::Special);
    CHECK_FALSE(lt->links[0].bidirectional);
    CHECK(lt->links[0].cost < 0.0f);  // the distance

    // Saved and read again: the same components, and the same text.
    const std::string saved = serialize_scene(*r.scene);
    const SceneLoadResult again = parse_scene(saved, "scenes/n.json");
    INFO(saved);
    REQUIRE(again.clean());
    const Navigation* n2 = again.scene->registry().try_get<Navigation>(again.scene->find("nav"));
    REQUIRE(n2 != nullptr);
    CHECK(n2->desc.spacing == 2.0f);
    CHECK(n2->desc.bounds_size == d.bounds_size);
    CHECK(n2->desc.profiles.size() == 2);
    CHECK(n2->desc.no_walk_tags == d.no_walk_tags);
    CHECK(n2->desc.layers == d.layers);
    CHECK_FALSE(n2->desc.cache);
    const NavLink* lb2 = again.scene->registry().try_get<NavLink>(again.scene->find("ladder_bottom"));
    REQUIRE(lb2 != nullptr);
    REQUIRE(lb2->links.size() == 1);
    CHECK(lb2->links[0].kind == nav::EdgeKind::Climb);
    CHECK(lb2->links[0].cost_back == 2.0f);
    CHECK(again.scene->registry().get<NavWaypoint>(again.scene->find("ladder_top")).auto_connect == false);
    CHECK(serialize_scene(*again.scene) == saved);
}

TEST_CASE("navigation component: defaults and a minimal component", "[scene][navigation]") {
    const SceneLoadResult r = parse_scene(R"({ "format_version": 1, "entities": [
        { "id": "nav", "navigation": { "bounds": { "size": [50, 20, 50] } } },
        { "id": "w", "nav_waypoint": {} }
    ] })",
                                          "scenes/n.json");
    REQUIRE(r.clean());
    const nav::NavigationDesc& d = r.scene->registry().get<Navigation>(r.scene->find("nav")).desc;
    const nav::NavigationDesc def;
    CHECK(d.bounds_center == glm::vec3(0.0f));
    CHECK(d.generate);
    CHECK(d.spacing == def.spacing);
    CHECK(d.connect_radius_or_default() == 1.75f * def.spacing);
    CHECK(d.layers == def.layers);
    CHECK(d.profiles.empty());
    CHECK(d.cache);
    const NavWaypoint& w = r.scene->registry().get<NavWaypoint>(r.scene->find("w"));
    CHECK(w.kind == nav::NodeKind::Manual);
    CHECK(w.auto_connect);

    // A minimal component saves as a minimal component (defaults left out) and reads back clean.
    const std::string saved = serialize_scene(*r.scene);
    CHECK(saved.find("\"spacing\"") == std::string::npos);
    CHECK(parse_scene(saved, "scenes/n.json").clean());
}

TEST_CASE("navigation component: errors name the key and fall back", "[scene][navigation]") {
    SECTION("a generated graph without bounds generates nothing") {
        const SceneLoadResult r =
            parse_scene(R"({ "format_version": 1, "entities": [ { "id": "nav", "navigation": { "spacing": 2 } } ] })",
                        "scenes/n.json");
        CHECK(has_message(r.errors, "bounds"));
        const Navigation* n = r.scene->registry().try_get<Navigation>(r.scene->find("nav"));
        REQUIRE(n != nullptr);
        CHECK_FALSE(n->desc.generate);
    }
    SECTION("a waypoint-only graph needs no bounds") {
        const SceneLoadResult r = parse_scene(
            R"({ "format_version": 1, "entities": [ { "id": "nav", "navigation": { "generate": false } } ] })",
            "scenes/n.json");
        CHECK(r.clean());
    }
    SECTION("out-of-range numbers, unknown keys and kinds") {
        const SceneLoadResult r = parse_scene(R"({ "format_version": 1, "entities": [
            { "id": "nav", "navigation": { "bounds": { "size": [10, 0, 10] }, "spacing": 0, "jitter": 0.9,
                                           "max_slope": 95, "colour": 1,
                                           "profiles": { "p": { "max_slope": 120, "teleport": true } } } },
            { "id": "w", "nav_waypoint": { "kind": "door", "connect": "maybe" },
              "nav_link": [ { "kind": "jump" }, { "to": "nav", "kind": "warp" } ] }
        ] })",
                                              "scenes/n.json");
        CHECK(has_message(r.errors, "every side must be in"));
        CHECK(has_message(r.errors, "navigation.spacing"));
        CHECK(has_message(r.errors, "navigation.jitter"));
        CHECK(has_message(r.errors, "navigation.max_slope"));
        CHECK(has_message(r.warnings, "colour"));
        CHECK(has_message(r.errors, "profiles.p.max_slope"));
        CHECK(has_message(r.warnings, "teleport"));
        CHECK(has_message(r.errors, "\"manual\" or \"special\""));
        CHECK(has_message(r.errors, "\"auto\" or \"none\""));
        CHECK(has_message(r.errors, "a link needs \"to\""));
        CHECK(has_message(r.errors, "warp"));
        const NavLink* l = r.scene->registry().try_get<NavLink>(r.scene->find("w"));
        REQUIRE(l != nullptr);
        REQUIRE(l->links.size() == 1);  // the one without "to" is skipped
        CHECK(l->links[0].kind == nav::EdgeKind::Walk);
    }
    SECTION("one graph per scene") {
        const SceneLoadResult r = parse_scene(R"({ "format_version": 1, "entities": [
            { "id": "a", "navigation": { "generate": false } },
            { "id": "b", "navigation": { "generate": false } }
        ] })",
                                              "scenes/n.json");
        CHECK(has_message(r.warnings, "one navigation graph"));
        CHECK(r.scene->registry().all_of<Navigation>(r.scene->find("a")));
        CHECK_FALSE(r.scene->registry().all_of<Navigation>(r.scene->find("b")));
    }
}
