// The `wind` and `vegetation` scene components (Phase 9c): parsing, defaults, errors and the
// save round trip; an ocean without a wind of its own follows the scene's wind.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

#include "scene/SceneSerializer.h"

using namespace engine;

namespace {

bool has_message(const std::vector<std::string>& messages, std::string_view needle) {
    return std::any_of(messages.begin(), messages.end(),
                       [&](const std::string& m) { return m.find(needle) != std::string::npos; });
}

}  // namespace

TEST_CASE("wind and vegetation components: every key is read and saved back", "[scene][vegetation]") {
    const SceneLoadResult r = parse_scene(R"({ "format_version": 1, "entities": [
        { "id": "air", "wind": { "direction": 45, "speed": 6.5, "gusts": 0.7, "gust_size": 30, "turbulence": 0.4,
                                 "updraft": 0.5 } },
        { "id": "land", "terrain": { "size": 1024, "resolution": 512 },
          "vegetation": {
            "seed": 9,
            "trunks": { "pool": true, "budget": 48, "distance": 25 },
            "grass": { "density": 50, "height": 0.6, "height_variation": 0.3, "width": 0.05, "distance": 90,
                       "bend": 0.2, "sway": 1.5, "color": [0.9, 1, 0.8], "tip_color": [1, 1, 0.7],
                       "on": ["grass", "dirt"], "max_slope": 30, "height_range": [5, 400], "water_margin": 1 },
            "layers": [
              { "name": "pines", "model": "assets/pine.gltf", "density": 0.004, "spacing": 6, "scale": [0.7, 1.4],
                "slope": [0, 32], "height": [50, 600], "on": ["grass"], "water_margin": 3, "cluster": 0.8,
                "cluster_size": 200, "align": 0.2, "sink": 0.3, "sway": 1.2, "casts_shadows": false,
                "max_distance": 900, "lod_bias": 0.5, "seed": 4, "collider": { "radius": 0.3, "height": 6 },
                "impostor": { "distance": 150, "shadow_distance": 120, "frames": 12, "resolution": 256, "hemisphere": false } },
              { "model": "assets/rocks/boulder.gltf", "density": 0.001, "scale": 2, "impostor": false }
            ] } }
    ] })",
                                          "scenes/v.json");
    INFO((r.errors.empty() ? std::string() : r.errors.front()));
    REQUIRE(r.clean());
    const Wind* w = r.scene->registry().try_get<Wind>(r.scene->find("air"));
    REQUIRE(w != nullptr);
    CHECK(w->desc.direction == 45.0f);
    CHECK(w->desc.speed == 6.5f);
    CHECK(w->desc.gusts == 0.7f);
    CHECK(w->desc.gust_size == 30.0f);
    CHECK(w->desc.turbulence == 0.4f);
    CHECK(w->desc.updraft == 0.5f);
    const Vegetation* v = r.scene->registry().try_get<Vegetation>(r.scene->find("land"));
    REQUIRE(v != nullptr);
    CHECK(v->desc.seed == 9);
    CHECK(v->desc.trunks.enabled);
    CHECK(v->desc.trunks.budget == 48);
    CHECK(v->desc.trunks.distance == 25.0f);
    const vegetation::GrassDesc& g = v->desc.grass;
    CHECK(g.enabled);
    CHECK(g.density == 50.0f);
    CHECK(g.height == 0.6f);
    CHECK(g.distance == 90.0f);
    CHECK(g.surfaces == (vegetation::kGrass | vegetation::kDirt));
    CHECK(g.min_height == 5.0f);
    CHECK(g.max_height == 400.0f);
    REQUIRE(v->desc.layers.size() == 2);
    const vegetation::ModelLayer& p = v->desc.layers[0];
    CHECK(p.name == "pines");
    CHECK(p.model == "assets/pine.gltf");
    CHECK(p.spacing == 6.0f);
    CHECK(p.scale == glm::vec2(0.7f, 1.4f));
    CHECK(p.slope == glm::vec2(0.0f, 32.0f));
    CHECK(p.height == glm::vec2(50.0f, 600.0f));
    CHECK(p.surfaces == vegetation::kGrass);
    CHECK_FALSE(p.casts_shadows);
    CHECK(p.max_distance == 900.0f);
    CHECK(p.impostor.distance == 150.0f);
    CHECK(p.impostor.shadow_distance == 120.0f);
    CHECK(p.impostor.frames == 12);
    CHECK(p.impostor.resolution == 256);
    CHECK_FALSE(p.impostor.hemisphere);
    CHECK(p.collider.radius == 0.3f);
    CHECK(p.collider.height == 6.0f);
    const vegetation::ModelLayer& b = v->desc.layers[1];
    CHECK(b.name == "boulder");  // from the file name
    CHECK(b.scale == glm::vec2(2.0f));
    CHECK_FALSE(b.impostor.enabled);
    CHECK(b.collider.radius == 0.0f);  // no collider unless asked

    const std::string saved = serialize_scene(*r.scene);
    const SceneLoadResult again = parse_scene(saved, "scenes/v.json");
    INFO(saved);
    REQUIRE(again.clean());
    const Vegetation* v2 = again.scene->registry().try_get<Vegetation>(again.scene->find("land"));
    REQUIRE(v2 != nullptr);
    CHECK(v2->desc == v->desc);
    CHECK(again.scene->registry().get<Wind>(again.scene->find("air")).desc == w->desc);
    CHECK(serialize_scene(*again.scene) == saved);
}

TEST_CASE("vegetation component: defaults and errors", "[scene][vegetation]") {
    const SceneLoadResult r = parse_scene(R"({ "format_version": 1, "entities": [
        { "id": "a", "vegetation": { "grass": true, "layers": [ { "density": 0.01 },
            { "model": "t.gltf", "on": ["lava"], "slope": [40, 10], "density": 99 } ] } },
        { "id": "b", "vegetation": {} },
        { "id": "c", "wind": { "speed": 100 } },
        { "id": "d", "wind": {} }
    ] })",
                                          "scenes/bad.json");
    const Vegetation* v = r.scene->registry().try_get<Vegetation>(r.scene->find("a"));
    REQUIRE(v != nullptr);
    CHECK(v->desc.grass.enabled);
    CHECK(v->desc.grass.density == vegetation::GrassDesc{}.density);
    REQUIRE(v->desc.layers.size() == 1);  // the layer without a model is skipped
    const vegetation::ModelLayer& l = v->desc.layers[0];
    CHECK(l.surfaces == vegetation::ModelLayer{}.surfaces);
    CHECK(l.slope == vegetation::ModelLayer{}.slope);
    CHECK(l.density == vegetation::ModelLayer{}.density);
    CHECK(has_message(r.errors, "needs a \"model\""));
    CHECK(has_message(r.errors, "unknown terrain layer"));
    CHECK(has_message(r.errors, "[min, max]"));
    CHECK(has_message(r.warnings, "one vegetation component"));
    CHECK(has_message(r.warnings, "one wind"));
    CHECK(r.scene->registry().get<Wind>(r.scene->find("c")).desc.speed == wind::WindDesc{}.speed);
}

TEST_CASE("ocean without a wind of its own follows the scene's wind", "[scene][vegetation][ocean]") {
    const SceneLoadResult r = parse_scene(R"({ "format_version": 1, "entities": [
        { "id": "sea", "ocean": { "fetch": 50000 } } ] })",
                                          "scenes/o.json");
    REQUIRE(r.clean());
    CHECK(r.scene->registry().get<Ocean>(r.scene->find("sea")).wind_from_scene);
    const std::string saved = serialize_scene(*r.scene);
    CHECK(saved.find("wind_speed") == std::string::npos);  // still follows after a save
    const SceneLoadResult again = parse_scene(saved, "scenes/o.json");
    CHECK(again.scene->registry().get<Ocean>(again.scene->find("sea")).wind_from_scene);
    const SceneLoadResult own = parse_scene(R"({ "format_version": 1, "entities": [
        { "id": "sea", "ocean": { "wind_speed": 4 } } ] })",
                                            "scenes/o.json");
    CHECK_FALSE(own.scene->registry().get<Ocean>(own.scene->find("sea")).wind_from_scene);
}

TEST_CASE("vegetation distribution, layer clearance and foliage: read and saved back", "[scene][vegetation][foliage]") {
    const SceneLoadResult r = parse_scene(R"({ "format_version": 1, "entities": [
        { "id": "land", "terrain": { "size": 256, "resolution": 256 },
          "vegetation": { "distribution": "poisson",
                          "layers": [ { "model": "assets/pine.gltf", "density": 0.004, "clearance": 3 } ] } },
        { "id": "rock", "mesh_renderer": { "model": "assets/rock.gltf" },
          "foliage": { "seed": 7, "layers": [
              { "name": "ferns", "model": "assets/fern.gltf", "density": 0.5, "clearance": 0.4, "slope": [0, 55] },
              { "model": "assets/pebble.gltf", "density": 2 } ] } }
    ] })",
                                          "scenes/f.json");
    INFO((r.errors.empty() ? std::string() : r.errors.front()));
    REQUIRE(r.clean());
    const Vegetation* v = r.scene->registry().try_get<Vegetation>(r.scene->find("land"));
    REQUIRE(v != nullptr);
    CHECK(v->desc.distribution == vegetation::Distribution::Poisson);
    REQUIRE(v->desc.layers.size() == 1);
    CHECK(v->desc.layers[0].clearance == 3.0f);
    const Foliage* f = r.scene->registry().try_get<Foliage>(r.scene->find("rock"));
    REQUIRE(f != nullptr);
    CHECK(f->desc.seed == 7);
    REQUIRE(f->desc.layers.size() == 2);
    CHECK(f->desc.layers[0].name == "ferns");
    CHECK(f->desc.layers[0].clearance == 0.4f);
    CHECK(f->desc.layers[0].slope == glm::vec2(0.0f, 55.0f));
    // Foliage layers default to steeper ground than terrain layers.
    CHECK(f->desc.layers[1].name == "pebble");
    CHECK(f->desc.layers[1].slope == glm::vec2(0.0f, 70.0f));
    CHECK(f->desc.layers[1].clearance == 0.0f);

    const std::string saved = serialize_scene(*r.scene);
    INFO(saved);
    CHECK(saved.find("\"distribution\": \"poisson\"") != std::string::npos);
    const SceneLoadResult again = parse_scene(saved, "scenes/f.json");
    REQUIRE(again.clean());
    CHECK(again.scene->registry().get<Vegetation>(again.scene->find("land")).desc == v->desc);
    CHECK(again.scene->registry().get<Foliage>(again.scene->find("rock")).desc == f->desc);
    CHECK(serialize_scene(*again.scene) == saved);
}

TEST_CASE("vegetation distribution: grid by default, unknown values are errors", "[scene][vegetation][foliage]") {
    const SceneLoadResult r = parse_scene(R"({ "format_version": 1, "entities": [
        { "id": "b", "vegetation": { "distribution": "hexagons" } },
        { "id": "c", "foliage": { "layers": [ { "model": "t.gltf", "clearance": 500 } ], "colour": 1 } }
    ] })",
                                          "scenes/bad.json");
    const SceneLoadResult plain = parse_scene(
        R"({ "format_version": 1, "entities": [ { "id": "a", "vegetation": { "layers": [ { "model": "t.gltf" } ] } } ] })",
        "scenes/a.json");
    REQUIRE(plain.clean());
    CHECK(plain.scene->registry().get<Vegetation>(plain.scene->find("a")).desc.distribution ==
          vegetation::Distribution::Grid);
    // A scene without a "distribution" keeps saving without one.
    CHECK(serialize_scene(*plain.scene).find("\"distribution\"") == std::string::npos);
    CHECK(r.scene->registry().get<Vegetation>(r.scene->find("b")).desc.distribution == vegetation::Distribution::Grid);
    CHECK(has_message(r.errors, "unknown distribution \"hexagons\""));
    const Foliage* f = r.scene->registry().try_get<Foliage>(r.scene->find("c"));
    REQUIRE(f != nullptr);
    REQUIRE(f->desc.layers.size() == 1);
    CHECK(f->desc.layers[0].clearance == 0.0f);  // out of range: left at its default
    CHECK(has_message(r.errors, "clearance"));
    CHECK((has_message(r.errors, "colour") || has_message(r.warnings, "colour")));
}

TEST_CASE("vegetation fall and fallen: read, defaults, errors and saved back", "[scene][vegetation][fall]") {
    const SceneLoadResult r = parse_scene(R"({ "format_version": 1, "entities": [
        { "id": "land", "terrain": { "size": 256, "resolution": 256 },
          "vegetation": { "fallen": { "budget": 12, "linger": 30 }, "layers": [
              { "name": "pines", "model": "p.gltf", "collider": { "radius": 0.3 }, "fall": { "wind": 28, "strength": 1.5 } },
              { "name": "oaks", "model": "o.gltf", "fall": true },
              { "name": "ferns", "model": "f.gltf", "fall": { "blast": "none" } },
              { "name": "rocks", "model": "r.gltf" } ] } }
    ] })",
                                          "scenes/f.json");
    INFO((r.errors.empty() ? std::string() : r.errors.front()));
    REQUIRE(r.clean());
    const Vegetation& v = r.scene->registry().get<Vegetation>(r.scene->find("land"));
    CHECK(v.desc.fallen.budget == 12);
    CHECK(v.desc.fallen.linger == 30.0f);
    REQUIRE(v.desc.layers.size() == 4);
    CHECK(v.desc.layers[0].fall.enabled);
    CHECK(v.desc.layers[0].fall.wind == 28.0f);
    CHECK(v.desc.layers[0].fall.strength == 1.5f);
    CHECK(v.desc.layers[0].blast_mode() == vegetation::BlastMode::Fall);
    CHECK(v.desc.layers[1].fall.enabled);
    CHECK(v.desc.layers[1].fall.wind == 0.0f);
    CHECK(v.desc.layers[2].blast_mode() == vegetation::BlastMode::None);
    CHECK_FALSE(v.desc.layers[3].fall.enabled);
    CHECK(v.desc.layers[3].blast_mode() == vegetation::BlastMode::Remove);  // no collider: torn away

    const std::string saved = serialize_scene(*r.scene);
    INFO(saved);
    const SceneLoadResult again = parse_scene(saved, "scenes/f.json");
    REQUIRE(again.clean());
    CHECK(again.scene->registry().get<Vegetation>(again.scene->find("land")).desc == v.desc);
    CHECK(serialize_scene(*again.scene) == saved);

    const SceneLoadResult bad = parse_scene(R"({ "format_version": 1, "entities": [
        { "id": "land", "vegetation": { "fallen": { "budget": 0 }, "layers": [
              { "model": "p.gltf", "fall": { "blast": "explode", "wind": -3, "gust": 1 } } ] } }
    ] })",
                                            "scenes/bad.json");
    CHECK(has_message(bad.errors, "unknown blast \"explode\""));
    CHECK(has_message(bad.errors, "fall.wind"));
    CHECK(has_message(bad.errors, "budget"));
    const Vegetation& bv = bad.scene->registry().get<Vegetation>(bad.scene->find("land"));
    CHECK(bv.desc.fallen.budget == vegetation::FallenDesc{}.budget);
    CHECK(bv.desc.layers[0].fall.wind == 0.0f);
}
