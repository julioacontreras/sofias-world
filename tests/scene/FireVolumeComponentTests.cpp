// fire_volume in the scene file: the mushroom preset and the size limit (1000 m a side).

#include <catch2/catch_test_macros.hpp>

#include <string>

#include "ecs/Components.h"
#include "scene/SceneSerializer.h"

using namespace engine;

TEST_CASE("fire_volume: the mushroom preset loads and sizes up to 1000 m are accepted", "[scene][fire]") {
    const SceneLoadResult r = parse_scene(R"({ "format_version": 1, "entities": [
        { "id": "cloud", "fire_volume": { "preset": "mushroom", "size": [1000, 1000, 800], "play_on_start": false } } ] })",
                                          "scenes/a.json");
    INFO((r.errors.empty() ? std::string() : r.errors.front()));
    REQUIRE(r.clean());
    const FireVolume& fv = r.scene->registry().get<FireVolume>(r.scene->find("cloud"));
    CHECK(fv.preset == "mushroom");
    CHECK(fv.desc->size == glm::vec3(1000.0f, 1000.0f, 800.0f));
    CHECK_FALSE(fv.desc->open_sides);
}

TEST_CASE("fire_volume: a side over 1000 m is an error and keeps the preset's size", "[scene][fire]") {
    const SceneLoadResult r = parse_scene(R"({ "format_version": 1, "entities": [
        { "id": "cloud", "fire_volume": { "preset": "mushroom", "size": [1001, 900, 600] } } ] })",
                                          "scenes/b.json");
    REQUIRE_FALSE(r.errors.empty());
    CHECK(r.errors.front().find("[0.1, 1000]") != std::string::npos);
    const FireVolume& fv = r.scene->registry().get<FireVolume>(r.scene->find("cloud"));
    CHECK(fv.desc->size == firevol::builtin_fire("mushroom")->size);
}
