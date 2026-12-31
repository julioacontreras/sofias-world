// The `terrain` scene component (Phase 9a): parsing, defaults, errors and the save round trip.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

#include "scene/SceneSerializer.h"

using namespace engine;

namespace {

bool has_message(const std::vector<std::string>& messages, std::string_view needle) {
    return std::any_of(messages.begin(), messages.end(),
                       [&](const std::string& m) { return m.find(needle) != std::string::npos; });
}

const Terrain& terrain_of(const Scene& s, std::string_view id) {
    const Terrain* t = s.registry().try_get<Terrain>(s.find(id));
    REQUIRE(t != nullptr);
    return *t;
}

}  // namespace

TEST_CASE("terrain component: every key is read and saved back", "[scene][terrain]") {
    const SceneLoadResult r = parse_scene(R"({ "format_version": 1, "entities": [
        { "id": "land", "transform": { "position": [10, -5, 20] },
          "terrain": { "size": 3000, "resolution": 1024, "height": 450, "seed": 42, "feature_size": 1200,
                       "octaves": 8, "lacunarity": 2.1, "gain": 0.45, "ridges": 0.6, "warp": 0.5, "erosion": 0.7,
                       "valley_shape": 1.5, "border": 0.1, "casts_shadows": false, "lod_distance": 2.5,
                       "collider": false, "friction": 0.6,
                       "material": { "snow_height": 0.8, "snow_blend": 0.05, "rock_slope": 40, "rock_blend": 6,
                                     "dirt_amount": 0.2, "texture_scale": 1.5, "grass_tint": [0.9, 1, 0.8],
                                     "snow_tint": [1, 1, 1.05] } } }
    ] })",
                                          "scenes/t.json");
    INFO((r.errors.empty() ? std::string() : r.errors.front()));
    REQUIRE(r.clean());
    const Terrain& t = terrain_of(*r.scene, "land");
    const terrain::TerrainShape& s = t.desc.shape;
    CHECK(s.size == 3000.0f);
    CHECK(s.resolution == 1024);
    CHECK(s.height == 450.0f);
    CHECK(s.seed == 42);
    CHECK(s.feature_size == 1200.0f);
    CHECK(s.octaves == 8);
    CHECK(s.lacunarity == 2.1f);
    CHECK(s.gain == 0.45f);
    CHECK(s.ridges == 0.6f);
    CHECK(s.warp == 0.5f);
    CHECK(s.erosion == 0.7f);
    CHECK(s.valley_shape == 1.5f);
    CHECK(s.border == 0.1f);
    CHECK(s.procedural());
    CHECK_FALSE(t.desc.casts_shadows);
    CHECK(t.desc.lod_distance == 2.5f);
    CHECK_FALSE(t.collider);
    CHECK(t.friction == 0.6f);
    CHECK(t.desc.material.snow_height == 0.8f);
    CHECK(t.desc.material.rock_slope == 40.0f);
    CHECK(t.desc.material.texture_scale == 1.5f);
    CHECK(t.desc.material.grass_tint == glm::vec3(0.9f, 1.0f, 0.8f));
    CHECK(t.desc.material.dirt_tint == glm::vec3(1.0f));

    // Save and load again: the same component.
    const std::string saved = serialize_scene(*r.scene);
    const SceneLoadResult again = parse_scene(saved, "scenes/t.json");
    REQUIRE(again.clean());
    const Terrain& u = terrain_of(*again.scene, "land");
    CHECK(u.desc == t.desc);
    CHECK(u.collider == t.collider);
    CHECK(u.friction == t.friction);
    CHECK(serialize_scene(*again.scene) == saved);
}

TEST_CASE("terrain component: defaults, heightmap, errors and several per scene", "[scene][terrain]") {
    const SceneLoadResult r = parse_scene(R"({ "format_version": 1, "entities": [
        { "id": "a", "terrain": {} },
        { "id": "b", "terrain": { "heightmap": "assets/h.png" } },
        { "id": "c", "terrain": { "resolution": 1000, "octaves": 40, "seed": -1, "size": 5, "heightmap": "/abs.png",
                                  "material": { "rock_slope": 120, "grass_tint": [-1, 0, 0] }, "colour": 1 } }
    ] })",
                                          "scenes/t.json");
    REQUIRE(r.ok());
    const Terrain& a = terrain_of(*r.scene, "a");
    CHECK(a.desc == Terrain{}.desc);  // every default
    CHECK(a.collider);
    // Several terrains per scene (up to terrain::kMaxTerrains).
    CHECK(r.scene->registry().try_get<Terrain>(r.scene->find("b")) != nullptr);
    CHECK_FALSE(has_message(r.warnings, "terrains"));
    CHECK(has_message(r.errors, "power of two"));
    CHECK(has_message(r.errors, "octaves: expected a whole number in [1, 12]"));
    CHECK(has_message(r.errors, "seed: expected a whole number"));
    CHECK(has_message(r.errors, "size: expected a number in [16, 65536]"));
    CHECK(has_message(r.errors, "is an absolute path"));
    CHECK(has_message(r.errors, "rock_slope"));
    CHECK(has_message(r.errors, "tint values must not be negative"));
    CHECK(has_message(r.warnings, "colour: unknown key"));

    const SceneLoadResult h = parse_scene(R"({ "format_version": 1, "entities": [
        { "id": "b", "terrain": { "heightmap": "assets/h.png", "height": 300 } } ] })",
                                          "scenes/h.json");
    REQUIRE(h.clean());
    CHECK(terrain_of(*h.scene, "b").desc.shape.heightmap == "assets/h.png");
    CHECK_FALSE(terrain_of(*h.scene, "b").desc.shape.procedural());
    // A heightmap terrain saves its path, not the noise parameters.
    const std::string saved = serialize_scene(*h.scene);
    CHECK(saved.find("\"heightmap\": \"assets/h.png\"") != std::string::npos);
    CHECK(saved.find("feature_size") == std::string::npos);
}

TEST_CASE("terrain component: erosion, holes, at most four terrains", "[scene][terrain]") {
    const SceneLoadResult r = parse_scene(R"({ "format_version": 1, "entities": [
        { "id": "a", "terrain": { "hydraulic": { "droplets": 50000, "steps": 64, "capacity": 0.5, "seed": 3 },
                                  "thermal": { "iterations": 12, "talus": 33 },
                                  "holes": [ { "shape": "circle", "center": [10, -4], "radius": 6 },
                                             { "shape": "box", "center": [0, 0], "size": [4, 9], "rotation": 30 },
                                             { "shape": "star" } ],
                                  "hole_mask": "assets/holes.png" } },
        { "id": "b", "terrain": {} }, { "id": "c", "terrain": {} }, { "id": "d", "terrain": {} },
        { "id": "e", "terrain": {} }
    ] })",
                                          "scenes/t.json");
    REQUIRE(r.ok());
    const Terrain& a = terrain_of(*r.scene, "a");
    const terrain::TerrainShape& s = a.desc.shape;
    CHECK(s.erosion_sim.droplets_per_km2 == 50000.0f);
    CHECK(s.erosion_sim.steps == 64);
    CHECK(s.erosion_sim.thermal_iterations == 12);
    CHECK(s.erosion_sim.talus == 33.0f);
    CHECK_FALSE(s.gpu_generated());
    REQUIRE(s.holes.size() == 2);  // the star is skipped
    CHECK(s.holes[0].radius == 6.0f);
    CHECK(s.holes[1].shape == terrain::TerrainHole::Shape::Box);
    CHECK(s.holes[1].rotation == 30.0f);
    CHECK(s.hole_mask == "assets/holes.png");
    CHECK(has_message(r.errors, "\"circle\" or \"box\""));
    CHECK(r.scene->registry().try_get<Terrain>(r.scene->find("e")) == nullptr);
    CHECK(has_message(r.warnings, "at most 4 terrains"));
    // Round trip.
    const std::string saved = serialize_scene(*r.scene);
    CHECK(saved.find("\"hydraulic\"") != std::string::npos);
    CHECK(saved.find("\"thermal\"") != std::string::npos);
    CHECK(saved.find("\"holes\"") != std::string::npos);
    const SceneLoadResult again = parse_scene(saved, "scenes/t2.json");
    REQUIRE(again.ok());
    CHECK(terrain_of(*again.scene, "a").desc == a.desc);
}

TEST_CASE("terrain component: hex_grid is read, saved back and checked", "[scene][terrain][hexgrid]") {
    const SceneLoadResult r = parse_scene(R"({ "format_version": 1, "entities": [
        { "id": "land", "terrain": { "size": 512, "resolution": 256,
            "hex_grid": { "size": 6, "width": 0.4, "color": [1, 0.8, 0.3], "glow": 3, "opacity": 0.9,
                          "orientation": "flat", "origin": [12, -4] } } },
        { "id": "hidden", "transform": { "position": [1000, 0, 0] },
          "terrain": { "size": 512, "resolution": 256, "hex_grid": { "enabled": false, "size": 2, "width": 0.1 } } },
        { "id": "plain", "transform": { "position": [-1000, 0, 0] }, "terrain": { "size": 512, "resolution": 256 } }
    ] })",
                                          "scenes/t.json");
    INFO((r.errors.empty() ? std::string() : r.errors.front()));
    REQUIRE(r.clean());
    const terrain::HexGridDesc& g = terrain_of(*r.scene, "land").hex_grid;
    CHECK(g.enabled);
    CHECK(g.size == 6.0f);
    CHECK(g.width == 0.4f);
    CHECK(g.color == glm::vec3(1.0f, 0.8f, 0.3f));
    CHECK(g.glow == 3.0f);
    CHECK(g.opacity == 0.9f);
    CHECK(g.flat);
    CHECK(g.origin == glm::vec2(12.0f, -4.0f));
    CHECK_FALSE(terrain_of(*r.scene, "hidden").hex_grid.enabled);
    CHECK(terrain_of(*r.scene, "hidden").hex_grid.size == 2.0f);
    CHECK_FALSE(terrain_of(*r.scene, "plain").hex_grid.enabled);

    const std::string saved = serialize_scene(*r.scene);
    CHECK(saved.find("hex_grid") != std::string::npos);
    const SceneLoadResult again = parse_scene(saved, "scenes/t.json");
    REQUIRE(again.clean());
    for (const char* id : {"land", "hidden", "plain"}) {
        CHECK(terrain_of(*again.scene, id).hex_grid == terrain_of(*r.scene, id).hex_grid);
    }
    CHECK(serialize_scene(*again.scene) == saved);

    const SceneLoadResult bad = parse_scene(R"({ "format_version": 1, "entities": [
        { "id": "land", "terrain": { "hex_grid": { "size": 2, "width": 5, "orientation": "round", "glow": -1 } } }
    ] })",
                                            "scenes/bad.json");
    CHECK(has_message(bad.errors, "must not exceed size"));
    CHECK(has_message(bad.errors, "\"pointy\" or \"flat\""));
    CHECK(has_message(bad.errors, "hex_grid.glow"));
    const terrain::HexGridDesc& b = terrain_of(*bad.scene, "land").hex_grid;
    CHECK(b.width == 2.0f);
    CHECK_FALSE(b.flat);
    CHECK(b.glow == 1.0f);
}
