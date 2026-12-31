// Hex grid overlay (README "Hex grid overlay") in a running session: the scene's
// `terrain.hex_grid`, Lua's terrain.set_grid / grid / set_cell / clear_cells / cell_at /
// cell_center, and what reaches the render world (settings and the filled cells' table).

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <format>
#include <string>

#include "TempGameFolder.h"
#include "rendering/RenderWorld.h"
#include "runtime/GameSession.h"
#include "simulation/HexGrid.h"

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

GameSessionDesc desc_for(const test::TempGameFolder& game) {
    GameSessionDesc d;
    d.game_folder = game.path();
    d.start_scene = "scenes/main.json";
    d.hot_reload = false;
    return d;
}

RenderWorld render(const GameSession& s) {
    RenderWorld w;
    s.build_render_world(w);
    return w;
}

}  // namespace

TEST_CASE("hex grid: scene settings, Lua changes and the render world", "[hexgrid][session]") {
    test::TempGameFolder game;
    game.write("scenes/main.json", R"({ "format_version": 1, "entities": [
        { "id": "land", "transform": { "position": [0, 2, 0] },
          "terrain": { "size": 128, "resolution": 256, "height": 4, "seed": 5,
                       "hex_grid": { "size": 4, "width": 0.25, "color": [1, 0.9, 0.5], "glow": 2 } } }
    ] })");
    GameSession session;
    REQUIRE(session.init(desc_for(game)));
    frames(session, 1);

    // The scene's grid reaches the renderer with no filled cell.
    {
        const RenderWorld w = render(session);
        const terrain::HexGridDesc& d = w.terrain_grids[0].desc;
        CHECK(d.enabled);
        CHECK(d.size == 4.0f);
        CHECK(d.width == 0.25f);
        CHECK(d.color == glm::vec3(1.0f, 0.9f, 0.5f));
        CHECK(d.glow == 2.0f);
        CHECK_FALSE(d.flat);
        CHECK(w.terrain_grids[0].cells == nullptr);
        CHECK_FALSE(w.terrain_grids[1].desc.enabled);
    }

    lua(session, R"(
        local g = terrain.grid()
        assert(g.enabled and g.size == 4 and g.orientation == "pointy" and g.cells == 0)
        -- Fields left out keep their value.
        terrain.set_grid{ width = 0.5, orientation = "flat", origin = {10, -6} }
        g = terrain.grid()
        assert(g.size == 4 and g.width == 0.5 and g.orientation == "flat" and g.glow == 2)
        assert(g.origin[1] == 10 and g.origin[2] == -6)
        -- cell_at and cell_center agree; the centre stands on the ground.
        local q, r = terrain.cell_at(10, -6)
        assert(q == 0 and r == 0)
        local c = terrain.cell_center(3, -2)
        local q2, r2 = terrain.cell_at(c.x, c.z)
        assert(q2 == 3 and r2 == -2, q2 .. "," .. r2)
        assert(math.abs(c.y - terrain.height(c.x, c.z)) < 1e-4)
        -- Fills: a list with alpha, a vec3 (alpha 0.5), then one cleared.
        terrain.set_cell(0, 0, {0, 1, 0, 0.75})
        terrain.set_cell(1, 0, vec3(1, 0, 0))
        terrain.set_cell(2, 0, {0, 0, 1})
        terrain.set_cell(2, 0, nil)
        assert(terrain.grid().cells == 2)
    )");
    frames(session, 1);
    {
        const RenderWorld w = render(session);
        const terrain::HexGridDesc& d = w.terrain_grids[0].desc;
        CHECK(d.flat);
        CHECK(d.width == 0.5f);
        CHECK(d.origin == glm::vec2(10.0f, -6.0f));
        REQUIRE(w.terrain_grids[0].cells != nullptr);
        const terrain::HexCellTable& t = *w.terrain_grids[0].cells;
        CHECK(terrain::hex_table_lookup(t, {0, 0}).g == 1.0f);
        CHECK(terrain::hex_table_lookup(t, {0, 0}).a > 0.74f);
        CHECK(terrain::hex_table_lookup(t, {1, 0}).r == 1.0f);
        CHECK(terrain::hex_table_lookup(t, {1, 0}).a > 0.49f);
        CHECK(terrain::hex_table_lookup(t, {2, 0}).a == 0.0f);
    }

    // The table is rebuilt only when something changed (shared otherwise).
    {
        const auto before = render(session).terrain_grids[0].cells;
        lua(session, "terrain.set_cell(0, 0, {0, 1, 0, 0.75})");  // the same color
        frames(session, 1);
        CHECK(render(session).terrain_grids[0].cells == before);
    }

    // Hide, show, clear.
    lua(session, "terrain.set_grid(false)");
    frames(session, 1);
    CHECK_FALSE(render(session).terrain_grids[0].desc.enabled);
    lua(session, "terrain.set_grid(true); terrain.clear_cells(); assert(terrain.grid().cells == 0)");
    frames(session, 1);
    CHECK(render(session).terrain_grids[0].desc.enabled);
    CHECK(render(session).terrain_grids[0].cells == nullptr);

    // Errors.
    CHECK_THAT(lua_error(session, "terrain.set_grid{ size = 0 }"), ContainsSubstring("size must be between"));
    CHECK_THAT(lua_error(session, "terrain.set_grid{ width = 10 }"), ContainsSubstring("must not exceed size"));
    CHECK_THAT(lua_error(session, "terrain.set_grid{ orientation = 'round' }"), ContainsSubstring("\"pointy\" or \"flat\""));
    CHECK_THAT(lua_error(session, "terrain.set_grid{ colour = {1, 1, 1} }"), ContainsSubstring("unknown field 'colour'"));
    CHECK_THAT(lua_error(session, "terrain.set_grid{ id = 'nope' }"), ContainsSubstring("no terrain with the entity id"));
    CHECK_THAT(lua_error(session, "terrain.set_cell(0.5, 0, {1, 1, 1})"), ContainsSubstring("q must be a whole number"));
    CHECK_THAT(lua_error(session, "terrain.set_cell(0, 0, {1, 1, 1, 2})"), ContainsSubstring("alpha must be from 0 to 1"));
    CHECK_THAT(lua_error(session, "terrain.set_cell(0, 0, 'red')"), ContainsSubstring("must be a vec3 or a list"));
    // A failed call changes nothing.
    lua(session, "assert(terrain.grid().size == 4)");
}

TEST_CASE("hex grid: several terrains, the cell limit, and a scene without a grid", "[hexgrid][session]") {
    test::TempGameFolder game;
    game.write("scenes/main.json", R"({ "format_version": 1, "entities": [
        { "id": "west", "transform": { "position": [-64, 0, 0] }, "terrain": { "size": 128, "resolution": 256, "height": 2 } },
        { "id": "east", "transform": { "position": [64, 0, 0] }, "terrain": { "size": 128, "resolution": 256, "height": 2 } }
    ] })");
    GameSession session;
    REQUIRE(session.init(desc_for(game)));
    frames(session, 1);
    CHECK_FALSE(render(session).terrain_grids[0].desc.enabled);
    lua(session, R"(
        assert(terrain.grid().enabled == false)
        terrain.set_grid{ size = 3 }               -- every terrain
        terrain.set_grid{ size = 6, id = "east" }  -- one
        assert(terrain.grid("west").size == 3 and terrain.grid("east").size == 6)
        terrain.set_cell(1, 1, {1, 1, 1}, "east")
        assert(terrain.grid("west").cells == 0 and terrain.grid("east").cells == 1)
    )");
    frames(session, 1);
    const RenderWorld w = render(session);
    CHECK(w.terrain_grids[0].desc.size == 3.0f);
    CHECK(w.terrain_grids[1].desc.size == 6.0f);
    CHECK(w.terrain_grids[0].cells == nullptr);
    CHECK(w.terrain_grids[1].cells != nullptr);

    // At most kMaxHexCells filled cells per terrain.
    lua(session, std::format(R"(
        for i = 0, {} - 1 do terrain.set_cell(i % 64, math.floor(i / 64), {{1, 0, 0}}, "west") end
        terrain.set_cell(0, 0, {{0, 1, 0}}, "west")  -- replacing one is fine
    )",
                             terrain::kMaxHexCells));
    CHECK_THAT(lua_error(session, "terrain.set_cell(500, 500, {1, 0, 0}, 'west')"), ContainsSubstring("at most 4096"));
}
