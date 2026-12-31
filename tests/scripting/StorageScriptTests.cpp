// Lua API for save files (engine/scripting/bindings/Storage.cpp).

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <filesystem>

#include "TempGameFolder.h"
#include "scene/Scene.h"
#include "scripting/ScriptHost.h"

using namespace engine;
using Catch::Matchers::ContainsSubstring;

namespace {

struct Api {
    test::TempGameFolder game;
    std::unique_ptr<Scene> scene = std::make_unique<Scene>();
    ScriptTime time;
    ScriptHost host;

    Api() {
        ScriptContext ctx;
        ctx.game_folder = game.path();
        ctx.time = &time;
        ctx.instruction_budget = 5'000'000;
        REQUIRE(host.init(*scene, std::move(ctx)));
    }
    void run(std::string_view code) {
        std::string error;
        const bool ok = host.run_string(code, "=test", &error);
        INFO(error);
        REQUIRE(ok);
    }
    std::string run_error(std::string_view code) {
        std::string error;
        REQUIRE_FALSE(host.run_string(code, "=test", &error));
        return error;
    }
};

}  // namespace

TEST_CASE("storage.save and storage.load round-trip plain tables", "[scripting][storage]") {
    Api a;
    a.run(R"(
        local data = {
          version = 1, ratio = 0.25, big = 9007199254740993, negative = -7, name = "Ronda 3 · día",
          ok = true, off = false, empty = {},
          list = { 3, 1, 2 }, nested = { { id = 1, cells = { 10, 11 } }, { id = 2, cells = {} } },
        }
        assert(storage.save("slot_1", data) == true)
        local back = storage.load("slot_1")
        assert(back.version == 1 and math.type(back.version) == "integer")
        assert(back.ratio == 0.25 and math.type(back.ratio) == "float")
        assert(back.big == 9007199254740993 and back.negative == -7)
        assert(back.name == "Ronda 3 · día" and back.ok == true and back.off == false)
        assert(#back.list == 3 and back.list[1] == 3 and back.list[3] == 2)
        assert(back.nested[1].cells[2] == 11 and #back.nested[2].cells == 0)
        assert(next(back.empty) == nil)
    )");
    CHECK(std::filesystem::is_regular_file(a.game.path() / "saves" / "slot_1.json"));
    CHECK_FALSE(std::filesystem::exists(a.game.path() / "saves" / "slot_1.json.tmp"));
}

TEST_CASE("storage.exists, delete and list", "[scripting][storage]") {
    Api a;
    a.run(R"(
        assert(storage.load("nothing") == nil)
        assert(not storage.exists("manual"))
        assert(#storage.list() == 0)
        storage.save("manual", { round = 2 })
        storage.save("auto", { round = 3 })
        assert(storage.exists("manual"))
        local l = storage.list()
        assert(#l == 2 and l[1].name == "auto" and l[2].name == "manual")
        assert(math.type(l[1].modified) == "integer" and l[1].modified > 1600000000)
        assert(math.abs(l[1].modified - os.time()) < 3600)
        assert(storage.delete("auto") == true)
        assert(storage.delete("auto") == false)
        assert(#storage.list() == 1)
    )");
}

TEST_CASE("storage rejects bad names and values with the key path", "[scripting][storage]") {
    Api a;
    CHECK_THAT(a.run_error("storage.save('../x', {})"), ContainsSubstring("expected 1 to 64 characters"));
    CHECK_THAT(a.run_error("storage.save('Slot', {})"), ContainsSubstring("expected 1 to 64 characters"));
    CHECK_THAT(a.run_error("storage.load(3)"), ContainsSubstring("must be a string"));
    CHECK_THAT(a.run_error("storage.save('s', 5)"), ContainsSubstring("must be a table"));
    CHECK_THAT(a.run_error("storage.save('s', { entities = { { turn = { print } } } })"),
               ContainsSubstring("entities[1].turn[1]: a function cannot be saved"));
    CHECK_THAT(a.run_error("storage.save('s', { a = { 1, 2, x = 3 } })"), ContainsSubstring("a: the table mixes"));
    CHECK_THAT(a.run_error("storage.save('s', { cells = { [1] = 1, [3] = 3 } })"), ContainsSubstring("cells: the list has a gap"));
    CHECK_THAT(a.run_error("storage.save('s', { p = vec3(1, 2, 3) })"), ContainsSubstring("p: a userdata cannot be saved"));
    CHECK_THAT(a.run_error("local t = {}; t.me = t; storage.save('s', t)"), ContainsSubstring("me: the table contains itself"));
    CHECK_THAT(a.run_error("storage.save('s', { x = 0/0 })"), ContainsSubstring("x: numbers must be finite"));
    CHECK_THAT(a.run_error("storage.save('s', { o = setmetatable({}, {}) })"), ContainsSubstring("o: a table with a metatable"));
    // Nothing was written by the failed saves.
    CHECK_FALSE(std::filesystem::exists(a.game.path() / "saves" / "s.json"));
}

TEST_CASE("storage.load reports a damaged file", "[scripting][storage]") {
    Api a;
    a.game.write("saves/broken.json", "{ \"round\": 3, ");
    a.run(R"(
        local t, err = storage.load("broken")
        assert(t == nil and err:find("saves/broken.json", 1, true))
    )");
}

TEST_CASE("storage writes to the context's saves folder when one is given", "[scripting][storage]") {
    test::TempGameFolder game;
    test::TempGameFolder user;
    auto scene = std::make_unique<Scene>();
    ScriptTime time;
    ScriptHost host;
    ScriptContext ctx;
    ctx.game_folder = game.path();
    ctx.saves_folder = user.path() / "saves";
    ctx.time = &time;
    ctx.instruction_budget = 5'000'000;
    REQUIRE(host.init(*scene, std::move(ctx)));
    std::string error;
    REQUIRE(host.run_string(R"(assert(storage.save("auto", { turn = 3 }) == true)
                               assert(storage.load("auto").turn == 3))",
                            "=test", &error));
    CHECK(std::filesystem::is_regular_file(user.path() / "saves" / "auto.json"));
    CHECK_FALSE(std::filesystem::exists(game.path() / "saves"));
}
