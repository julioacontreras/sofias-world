// Fog cover in a running session (README "Fog cover"): Lua's fog.set_cover / clear_cover /
// cover, its checks, and what reaches the render world.

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <string>

#include "TempGameFolder.h"
#include "rendering/RenderWorld.h"
#include "runtime/GameSession.h"

using namespace engine;
using Catch::Matchers::ContainsSubstring;

namespace {

constexpr double kStep = 1.0 / 60.0;

void frames(GameSession& s, int n) {
    for (int i = 0; i < n; ++i) {
        s.fixed_update(kStep);
        s.update(kStep, 1.0);
    }
}

void lua(GameSession& s, const std::string& code) {
    std::string error;
    const bool ok = s.scripts().run_string(code, "=test", &error);
    INFO(error);
    REQUIRE(ok);
}

std::string lua_error(GameSession& s, const std::string& code) {
    std::string error;
    REQUIRE_FALSE(s.scripts().run_string(code, "=test", &error));
    return error;
}

RenderWorld render(const GameSession& s) {
    RenderWorld w;
    s.build_render_world(w);
    return w;
}

}  // namespace

TEST_CASE("fog cover: Lua sets it, the render world carries it, clearing removes it", "[fogcover][session]") {
    test::TempGameFolder game;
    game.write("scenes/main.json", R"({ "format_version": 1,
        "environment": { "fog": { "density": 0.002 } },
        "entities": [ { "id": "camera", "camera": {} } ] })");
    GameSession session;
    GameSessionDesc d;
    d.game_folder = game.path();
    d.start_scene = "scenes/main.json";
    d.hot_reload = false;
    REQUIRE(session.init(d));
    frames(session, 1);
    CHECK_FALSE(render(session).fog_cover.enabled);
    lua(session, "assert(fog.cover() == nil)");

    lua(session, R"(fog.set_cover{ x = -10, z = 4, cell = { 2, 3 }, width = 3, depth = 2,
                                    values = { 1, 1, 0, 0, 0.5, 1 }, top = 25, density = 0.2,
                                    color = { 0.9, 0.9, 1 }, edge = 0, fade = 0 })");
    frames(session, 1);
    {
        const RenderWorld w = render(session);
        REQUIRE(w.fog_cover.enabled);
        const fogcover::Desc& c = w.fog_cover.desc;
        CHECK(c.corner == glm::vec2(-10.0f, 4.0f));
        CHECK(c.cell == glm::vec2(2.0f, 3.0f));
        CHECK(c.width == 3u);
        CHECK(c.depth == 2u);
        CHECK(c.top == 25.0f);
        CHECK(c.density == 0.2f);
        CHECK(c.edge == 0.0f);
        REQUIRE(w.fog_cover.words.size() == 2);
        CHECK((w.fog_cover.words[0] & 0xFFu) == 255u);
        CHECK(((w.fog_cover.words[0] >> 16) & 0xFFu) == 0u);
        CHECK((w.fog_cover.words[1] & 0xFFu) == 128u);
    }
    lua(session, R"(local c = fog.cover()
        assert(c.width == 3 and c.depth == 2 and c.cell_x == 2 and c.cell_z == 3 and not c.fading))");

    // Bad calls say what is wrong.
    CHECK_THAT(lua_error(session, "fog.set_cover{ width = 2, depth = 2, values = { 1, 1, 1 } }"),
               ContainsSubstring("4 numbers"));
    CHECK_THAT(lua_error(session, "fog.set_cover{ width = 2, depth = 2, values = { 1, 1, 1, 2 } }"),
               ContainsSubstring("between 0 and 1"));
    CHECK_THAT(lua_error(session, "fog.set_cover{ width = 2, depth = 2, values = { 1, 1, 1, 1 }, thickness = 3 }"),
               ContainsSubstring("unknown field 'thickness'"));
    CHECK_THAT(lua_error(session, "fog.set_cover{ width = 1, depth = 2, values = { 1, 1 } }"),
               ContainsSubstring("at least 2"));

    // Clearing fades out over the given time, then nothing reaches the renderer.
    lua(session, "fog.clear_cover(0.1)");
    frames(session, 1);
    CHECK(render(session).fog_cover.enabled);
    frames(session, 10);
    CHECK_FALSE(render(session).fog_cover.enabled);
    lua(session, "assert(fog.cover() == nil)");
}
