// Wind and vegetation (Phase 9c) in a running session: the layers are scattered while the
// scene loads and handed to the renderer with their models, the wind component drives the
// render world (particles' wind, the vegetation's field) and the ocean when it has no wind of
// its own, scripts change it, and environment.wind still sets the mean wind.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>
#include <format>
#include <string>

#include "TempGameFolder.h"
#include "physics/ScenePhysics.h"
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

// A one-triangle glTF (positions and 16-bit indices in a data URI), 2 m tall.
constexpr const char* kTriangle = R"({ "asset": { "version": "2.0" }, "scene": 0, "scenes": [ { "nodes": [0] } ],
    "nodes": [ { "mesh": 0 } ], "meshes": [ { "primitives": [ { "attributes": { "POSITION": 0 }, "indices": 1 } ] } ],
    "accessors": [
      { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 2, 0] },
      { "bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR" } ],
    "bufferViews": [ { "buffer": 0, "byteOffset": 0, "byteLength": 36 }, { "buffer": 0, "byteOffset": 36, "byteLength": 6 } ],
    "buffers": [ { "byteLength": 44,
      "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAAEAAAAAAAAABAAIAAAA=" } ] })";

}  // namespace

TEST_CASE("vegetation in a session: scatter, models and wind reach the renderer", "[vegetation][session]") {
    test::TempGameFolder game;
    game.write("assets/tree.gltf", kTriangle);
    game.write("scenes/main.json", R"({ "format_version": 1, "entities": [
        { "id": "air", "wind": { "direction": 90, "speed": 5, "gusts": 0.4 } },
        { "id": "land", "terrain": { "size": 512, "resolution": 256, "height": 40, "seed": 3, "feature_size": 300 },
          "vegetation": { "grass": { "density": 30 },
                          "layers": [ { "name": "trees", "model": "assets/tree.gltf", "density": 0.004, "slope": [0, 60],
                                        "height": [-100, 1000], "on": ["grass", "dirt", "rock", "snow"] } ] } },
        { "id": "camera", "transform": { "position": [10, 30, 20] }, "camera": {} }
    ] })");
    GameSession session;
    REQUIRE(session.init(desc_for(game, "scenes/main.json")));
    REQUIRE(session.has_started());
    const SceneVegetation::Build* v = session.vegetation();
    REQUIRE(v != nullptr);
    REQUIRE(v->instances.size() == 1);
    // 512 x 512 m at 0.004 / m^2: about 1050 instances (the rules allow everything here).
    CHECK(v->instances[0]->size() > 700);
    CHECK(v->instances[0]->size() < 1400);

    const SceneRenderAssets assets = session.render_assets();
    REQUIRE(assets.vegetation.enabled);
    CHECK(assets.vegetation.grass.enabled);
    CHECK(assets.vegetation.grass.density == 30.0f);
    REQUIRE(assets.vegetation.layers.size() == 1);
    const RenderVegetationLayer& layer = assets.vegetation.layers[0];
    CHECK(layer.desc.name == "trees");
    CHECK(layer.instances == v->instances[0]);
    CHECK(assets.vegetation.version == v->version);
    // The layer's model is one of the scene's models.
    bool listed = false;
    for (const RenderModelAsset& m : assets.models) listed = listed || m.id == layer.model;
    CHECK(listed);
    // Every instance stands on the terrain.
    const SceneTerrain::Build* t = session.terrain();
    REQUIRE(t != nullptr);
    lua(session, R"(
        _G.check = function(x, y, z)
          local h = terrain.height(x, z)
          assert(h and math.abs(h - y) < 1.5, "instance at " .. y .. ", ground " .. tostring(h))
        end)");
    for (std::size_t i = 0; i < v->instances[0]->size(); i += 97) {
        const vegetation::Instance& inst = (*v->instances[0])[i];
        lua(session, std::format("check({}, {}, {})", inst.position.x, inst.position.y, inst.position.z).c_str());
    }

    // The wind: the component's field, the particles' wind at the camera.
    frames(session, 3);
    RenderWorld world;
    session.build_render_world(world);
    CHECK(world.wind_field.desc.speed == 5.0f);
    CHECK(world.wind_field.desc.direction == 90.0f);
    CHECK(world.wind_field.phase.gust > 0.0);  // gusts have moved
    const glm::vec3 expected = wind::wind_at(world.wind_field.desc, world.wind_field.phase, glm::vec3(10, 30, 20));
    CHECK(glm::length(world.wind - expected) < 1e-4f);
    CHECK(world.wind.x < 0.0f);  // 90 degrees blows toward -X
    lua(session, "wind.set_speed(12); wind.set_direction(0)");
    frames(session, 1);
    session.build_render_world(world);
    CHECK(world.wind_field.desc.speed == 12.0f);
    CHECK(world.wind.z < 0.0f);
}

TEST_CASE("wind: the ocean follows it when its file gives no wind; environment.wind still works",
          "[vegetation][session][ocean]") {
    test::TempGameFolder game;
    game.write("scenes/follow.json", R"({ "format_version": 1, "entities": [
        { "id": "air", "wind": { "direction": 30, "speed": 9 } },
        { "id": "sea", "ocean": {} } ] })");
    game.write("scenes/own.json", R"({ "format_version": 1, "entities": [
        { "id": "air", "wind": { "direction": 30, "speed": 9 } },
        { "id": "sea", "ocean": { "wind_speed": 4, "wind_direction": 180 } } ] })");
    game.write("scenes/legacy.json", R"({ "format_version": 1, "entities": [
        { "id": "env", "environment": { "wind": [3, 0, -4] } } ] })");
    {
        GameSession session;
        REQUIRE(session.init(desc_for(game, "scenes/follow.json")));
        REQUIRE(session.ocean() != nullptr);
        CHECK(session.ocean()->waves().wind_speed == 9.0f);
        CHECK(session.ocean()->waves().wind_direction == 30.0f);
        lua(session, "wind.set_speed(3)");
        frames(session, 1);
        CHECK(session.ocean()->waves().wind_speed == 3.0f);
    }
    {
        GameSession session;
        REQUIRE(session.init(desc_for(game, "scenes/own.json")));
        REQUIRE(session.ocean() != nullptr);
        CHECK(session.ocean()->waves().wind_speed == 4.0f);
        lua(session, "wind.set_speed(3)");
        frames(session, 1);
        CHECK(session.ocean()->waves().wind_speed == 4.0f);
    }
    {
        GameSession session;
        REQUIRE(session.init(desc_for(game, "scenes/legacy.json")));
        CHECK(std::abs(session.wind().speed - 5.0f) < 1e-5f);
        const glm::vec3 mean = wind::mean_velocity(session.wind());
        CHECK(glm::length(mean - glm::vec3(3, 0, -4)) < 1e-4f);
        lua(session, "assert((scene.wind() - vec3(3, 0, -4)):length() < 1e-4)");
    }
}

TEST_CASE("vegetation: layers with a collider get solid trunks; others stay passable", "[vegetation][session][physics]") {
    test::TempGameFolder game;
    game.write("assets/tree.gltf", kTriangle);
    game.write("scenes/main.json", R"({ "format_version": 1, "entities": [
        { "id": "land", "terrain": { "size": 512, "resolution": 256, "height": 40, "seed": 3, "feature_size": 300 },
          "vegetation": { "layers": [
            { "name": "trees", "model": "assets/tree.gltf", "density": 0.002, "slope": [0, 60], "height": [-100, 1000],
              "on": ["grass", "dirt", "rock", "snow"], "collider": { "radius": 0.4, "height": 5 } },
            { "name": "bushes", "model": "assets/tree.gltf", "density": 0.002, "slope": [0, 60], "height": [-100, 1000],
              "on": ["grass", "dirt", "rock", "snow"], "seed": 7 } ] } }
    ] })");
    GameSession session;
    REQUIRE(session.init(desc_for(game, "scenes/main.json")));
    const SceneVegetation::Build* v = session.vegetation();
    REQUIRE(v != nullptr);
    REQUIRE(v->instances.size() == 2);
    CHECK(v->collider_capsules == v->instances[0]->size());  // the trees only
    CHECK(v->colliders.size() == 16);                        // 512 m in 128 m tiles
    ScenePhysics* physics = session.physics();
    REQUIRE(physics != nullptr);
    const entt::entity land = session.scene().find("land");

    // A horizontal ray 1 m above a tree's base, aimed at its axis from 3 m away, hits the
    // trunk 0.4 m (times the scale) before the axis; the terrain entity owns it.
    auto ray_at = [&](const vegetation::Instance& inst, SceneRayHit& hit) {
        const glm::vec3 axis = inst.position + glm::vec3(0.0f, 1.0f, 0.0f);
        return physics->raycast(axis - glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 3.0f,
                                kPhysicsAllLayers, entt::null, hit);
    };
    int checked = 0;
    for (std::size_t i = 0; i < v->instances[0]->size(); i += 53) {
        const vegetation::Instance& inst = (*v->instances[0])[i];
        SceneRayHit hit;
        REQUIRE(ray_at(inst, hit));
        CHECK(hit.entity == land);
        // Closer than the trunk's surface only if another trunk or the ground is in the way.
        CHECK(hit.distance <= 3.0f - 0.4f * inst.scale + 1e-3f);
        ++checked;
    }
    CHECK(checked > 5);
    // A bush with no tree within 4 m: the ray reaches its axis unobstructed (or only the ground).
    int passable = 0;
    for (const vegetation::Instance& b : *v->instances[1]) {
        bool near_tree = false;
        for (const vegetation::Instance& t : *v->instances[0]) {
            near_tree = near_tree || glm::length(glm::vec2(t.position.x - b.position.x, t.position.z - b.position.z)) < 4.0f;
        }
        if (near_tree) continue;
        SceneRayHit hit;
        const bool blocked = ray_at(b, hit) && hit.distance < 2.99f;
        // The ground may rise across the ray; check flat spots only.
        if (blocked && std::abs(hit.normal.y) > 0.5f) continue;
        CHECK_FALSE(blocked);
        if (++passable == 10) break;
    }
    CHECK(passable == 10);
}

TEST_CASE("vegetation: pooled trunk colliders follow the camera within their budget", "[vegetation][session][physics]") {
    test::TempGameFolder game;
    game.write("assets/tree.gltf", kTriangle);
    game.write("scenes/main.json", R"({ "format_version": 1, "entities": [
        { "id": "cam", "camera": {}, "transform": { "position": [0, 60, 0] } },
        { "id": "land", "terrain": { "size": 512, "resolution": 256, "height": 40, "seed": 3, "feature_size": 300 },
          "vegetation": { "trunks": { "pool": true, "budget": 12, "distance": 30 }, "layers": [
            { "name": "trees", "model": "assets/tree.gltf", "density": 0.01, "slope": [0, 60], "height": [-100, 1000],
              "on": ["grass", "dirt", "rock", "snow"], "scale": [0.8, 1.2], "collider": { "radius": 0.4, "height": 5 } } ] } }
    ] })");
    GameSession session;
    REQUIRE(session.init(desc_for(game, "scenes/main.json")));
    const SceneVegetation::Build* v = session.vegetation();
    REQUIRE(v != nullptr);
    CHECK(v->colliders.empty());  // no static tiles
    REQUIRE(v->trunk_cells.trunks.size() == v->instances[0]->size());
    const VegetationColliderPool& pool = session.trunk_pool();
    REQUIRE(pool.active());
    CHECK(pool.budget() == 12);
    ScenePhysics* physics = session.physics();
    REQUIRE(physics != nullptr);

    auto check_near = [&](const glm::vec3& eye) {
        session.scene().registry().get<Transform>(session.scene().find("cam")).set_position(eye);
        frames(session, 2);
        // The trunks within reach, nearest first (distance as the pool measures it).
        std::vector<std::pair<float, const CapsulePlacement*>> near;
        for (const CapsulePlacement& c : v->trunk_cells.trunks) {
            const float dy = std::max({c.base.y - eye.y, eye.y - (c.base.y + c.height), 0.0f});
            const float d = std::sqrt((c.base.x - eye.x) * (c.base.x - eye.x) + (c.base.z - eye.z) * (c.base.z - eye.z) + dy * dy);
            if (d <= 30.0f) near.push_back({d, &c});
        }
        std::sort(near.begin(), near.end());
        INFO("eye " << eye.x << " " << eye.z << ", " << near.size() << " trunks in reach");
        CHECK(pool.in_world() == std::min<std::size_t>(near.size(), 12));
        CHECK(pool.in_world() <= pool.budget());
        // The nearest trunk is solid: a horizontal ray at its axis hits it before the axis.
        if (!near.empty()) {
            const CapsulePlacement& c = *near.front().second;
            const glm::vec3 axis = c.base + glm::vec3(0.0f, 1.0f, 0.0f);
            SceneRayHit hit;
            REQUIRE(physics->raycast(axis - glm::vec3(3, 0, 0), glm::vec3(1, 0, 0), 3.0f, kPhysicsAllLayers, entt::null, hit));
            CHECK(hit.distance <= 3.0f - c.radius + 0.03f);
            CHECK(hit.entity == session.scene().find("land"));
        }
        // A trunk beyond the budget's reach is passable.
        for (const CapsulePlacement& c : v->trunk_cells.trunks) {
            const float d = glm::length(glm::vec2(c.base.x - eye.x, c.base.z - eye.z));
            if (d < 120.0f) continue;
            const glm::vec3 axis = c.base + glm::vec3(0.0f, 1.0f, 0.0f);
            SceneRayHit hit;
            const bool blocked = physics->raycast(axis - glm::vec3(3, 0, 0), glm::vec3(1, 0, 0), 3.0f,
                                                  kPhysicsAllLayers, entt::null, hit) &&
                                 std::abs(hit.normal.y) < 0.5f;
            CHECK_FALSE(blocked);
            break;
        }
    };
    const float ground = session.vegetation()->heights->height_at(0.0f, 0.0f);
    check_near({0.0f, ground + 1.7f, 0.0f});
    const std::uint64_t moves = pool.moves();
    check_near({0.3f, ground + 1.7f, 0.2f});  // under the refresh distance: nothing moves
    CHECK(pool.moves() == moves);
    const float g2 = session.vegetation()->heights->height_at(150.0f, -100.0f);
    check_near({150.0f, g2 + 1.7f, -100.0f});
    CHECK(pool.moves() > moves);
    CHECK(pool.cached_shapes() <= 40);  // sizes rounded: a few cooked capsules serve all trunks
}

TEST_CASE("foliage: layers scattered on a mesh_renderer's triangles reach the renderer and Lua", "[vegetation][session][foliage]") {
    test::TempGameFolder game;
    game.write("assets/tree.gltf", kTriangle);
    // A flat 20 x 20 m quad facing up (two triangles).
    game.write("assets/slab.gltf", R"({ "asset": { "version": "2.0" }, "scene": 0, "scenes": [ { "nodes": [0] } ],
        "nodes": [ { "mesh": 0 } ], "meshes": [ { "primitives": [ { "attributes": { "POSITION": 0 }, "indices": 1 } ] } ],
        "accessors": [
          { "bufferView": 0, "componentType": 5126, "count": 4, "type": "VEC3", "min": [0, 0, 0], "max": [20, 0, 20] },
          { "bufferView": 1, "componentType": 5123, "count": 6, "type": "SCALAR" } ],
        "bufferViews": [ { "buffer": 0, "byteOffset": 0, "byteLength": 48 }, { "buffer": 0, "byteOffset": 48, "byteLength": 12 } ],
        "buffers": [ { "byteLength": 60,
          "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAAAAAAAAAAAAAKBBAACgQQAAAAAAAKBBAACgQQAAAAAAAAAAAAABAAIAAAACAAMA" } ] })");
    game.write("scenes/main.json", R"({ "format_version": 1, "entities": [
        { "id": "slab", "transform": { "position": [100, 5, -50] }, "mesh_renderer": { "model": "assets/slab.gltf" },
          "foliage": { "layers": [ { "name": "shrubs", "model": "assets/tree.gltf", "density": 0.5, "sink": 0 } ] } },
        { "id": "camera", "transform": { "position": [110, 10, -40] }, "camera": {} }
    ] })");
    GameSession session;
    REQUIRE(session.init(desc_for(game, "scenes/main.json")));
    REQUIRE(session.has_started());
    const SceneVegetation::Build* v = session.vegetation();
    REQUIRE(v != nullptr);
    REQUIRE(v->foliage.size() == 1);
    REQUIRE(v->instances.size() == 1);
    const auto& instances = *v->instances[0];
    // 400 m^2 at 0.5 / m^2: about 200 (cluster 0.3 thins some groves away).
    CHECK(instances.size() > 100);
    CHECK(instances.size() < 260);
    for (const vegetation::Instance& in : instances) {
        CHECK(std::abs(in.position.y - 5.0f) < 1e-3f);
        CHECK(in.position.x >= 100.0f);
        CHECK(in.position.x <= 120.0f);
        CHECK(in.position.z >= -50.0f);
        CHECK(in.position.z <= -30.0f);
    }
    const SceneRenderAssets assets = session.render_assets();
    REQUIRE(assets.vegetation.layers.size() == 1);
    CHECK(assets.vegetation.layers[0].desc.name == "shrubs");
    CHECK(assets.vegetation.layers[0].instances == v->instances[0]);

    lua(session, std::format(R"(
        local layers = vegetation.layers()
        assert(#layers == 1, "layers: " .. #layers)
        assert(layers[1].name == "shrubs" and layers[1].kind == "foliage", layers[1].kind)
        assert(layers[1].instances == {}, "instances " .. layers[1].instances)
        assert(layers[1].radius > 0.5 and layers[1].radius < 3)
        assert(vegetation.distribution() == "none", vegetation.distribution()))",
                                 instances.size())
                         .c_str());
}

TEST_CASE("falling trees: a blast fells trees as bodies, tears plants away, and restore stands them up",
          "[vegetation][session][physics][fall]") {
    test::TempGameFolder game;
    game.write("assets/tree.gltf", kTriangle);
    game.write("scripts/listen.lua", R"(
        function on_start(self) self.heard = 0; self.blast = 0 end
        function on_message(self, name, info)
          if name == "tree_fallen" then
            self.heard = self.heard + 1
            if info.cause == "blast" and info.layer ~= nil and info.position ~= nil then self.blast = self.blast + 1 end
          end
        end)");
    game.write("scenes/main.json", R"({ "format_version": 1, "entities": [
        { "id": "cam", "camera": {}, "transform": { "position": [0, 60, 0] } },
        { "id": "ears", "script": { "path": "scripts/listen.lua" } },
        { "id": "land", "terrain": { "size": 512, "resolution": 256, "height": 40, "seed": 3, "feature_size": 300 },
          "vegetation": { "distribution": "poisson", "fallen": { "budget": 6, "linger": 0 }, "layers": [
            { "name": "trees", "model": "assets/tree.gltf", "density": 0.02, "slope": [0, 60], "height": [-100, 1000],
              "on": ["grass", "dirt", "rock", "snow"], "scale": [1, 1], "cluster": 0,
              "collider": { "radius": 0.2, "height": 2 }, "fall": { "strength": 1 } },
            { "name": "ferns", "model": "assets/tree.gltf", "density": 0.05, "slope": [0, 60], "height": [-100, 1000],
              "on": ["grass", "dirt", "rock", "snow"], "scale": [0.3, 0.3], "cluster": 0 } ] } }
    ] })");
    GameSession session;
    REQUIRE(session.init(desc_for(game, "scenes/main.json")));
    const SceneVegetation::Build* v = session.vegetation();
    REQUIRE(v != nullptr);
    REQUIRE(v->instances.size() == 2);
    REQUIRE_FALSE(v->colliders.empty());
    const auto& trees = *v->instances[0];
    const auto& ferns = *v->instances[1];
    REQUIRE(trees.size() > 100);
    const glm::vec3 center = trees[trees.size() / 2].position;
    const VegetationDamage& damage = session.vegetation_damage();
    REQUIRE(damage.active());
    ScenePhysics* physics = session.physics();
    REQUIRE(physics != nullptr);
    // A trunk near the centre is solid before the blast.
    auto blocked = [&](const glm::vec3& base) {
        SceneRayHit hit;
        return physics->raycast(base + glm::vec3(-2.0f, 1.5f, 0.0f), glm::vec3(1, 0, 0), 2.0f, kPhysicsAllLayers, entt::null,
                                hit) &&
               std::abs(hit.normal.y) < 0.7f;
    };
    CHECK(blocked(center));

    session.scene().registry().get<Transform>(session.scene().find("cam")).set_position(center + glm::vec3(0, 3, 12));
    frames(session, 1);  // the camera's world position (fallen trees get bodies near it)
    lua(session, std::format("_G.f, _G.r = vegetation.blast(vec3({}, {}, {}), 15, 5)", center.x, center.y, center.z).c_str());
    lua(session, "assert(f > 0, 'felled ' .. f); assert(r > 0, 'removed ' .. r)");
    // Within (1 - 1.2 / 5) x 15 = 11.4 m every tree fell (the strongest resist 1.2); beyond 12.6 m none.
    const vegetation::RemovedMask& mask = damage.removed();
    for (std::uint32_t i = 0; i < trees.size(); ++i) {
        const float d = glm::length(trees[i].position - center);
        if (d < 11.3f) CHECK(mask.test(i));
        if (d > 12.7f) CHECK_FALSE(mask.test(i));
    }
    // Ferns: torn away in the core (35% of the radius) only.
    const std::uint32_t fern0 = static_cast<std::uint32_t>(trees.size());
    for (std::uint32_t i = 0; i < ferns.size(); ++i) {
        const float d = glm::length(ferns[i].position - center);
        if (d < 3.0f) CHECK(mask.test(fern0 + i));
        if (d > 0.35f * 15.0f + 0.01f) CHECK_FALSE(mask.test(fern0 + i));
    }
    CHECK(damage.bodies() <= 6);  // the budget
    CHECK(damage.bodies() > 0);
    lua(session, std::format("assert(vegetation.fallen() == {})", damage.fallen()).c_str());

    // The fallen trees are drawn as meshes, the removed instances are in the frame's mask, and
    // the wave travels.
    frames(session, 1);
    RenderWorld world;
    session.build_render_world(world);
    CHECK(world.vegetation_removed.size() == (trees.size() + ferns.size() + 31) / 32);
    CHECK(world.vegetation_blasts.size() == 1);
    std::size_t tree_meshes = 0;
    for (const RenderMeshInstance& m : world.meshes) tree_meshes += m.model != kInvalidRenderModel ? 1 : 0;
    CHECK(tree_meshes >= damage.bodies());

    // They fall over: after 3 s nothing stands where the centre's trunk was.
    frames(session, 180);
    CHECK_FALSE(blocked(center));
    lua(session, "local s = scene.find('ears'):script(); assert(s.heard > 0 and s.blast == s.heard, s.heard .. ' ' .. s.blast)");

    // Restore: every instance back, its trunk solid again, no bodies.
    lua(session, "vegetation.restore()");
    CHECK(mask.removed() == 0);
    CHECK(damage.bodies() == 0);
    CHECK(blocked(center));
    session.build_render_world(world);
    CHECK(world.vegetation_removed.empty());
}

TEST_CASE("falling trees: a gale fells only trees of layers with fall.wind, a few per second", "[vegetation][session][fall]") {
    test::TempGameFolder game;
    game.write("assets/tree.gltf", kTriangle);
    game.write("scenes/main.json", R"({ "format_version": 1, "entities": [
        { "id": "cam", "camera": {}, "transform": { "position": [0, 60, 0] } },
        { "id": "air", "wind": { "speed": 10, "gusts": 0.2 } },
        { "id": "land", "terrain": { "size": 512, "resolution": 256, "height": 40, "seed": 3, "feature_size": 300 },
          "vegetation": { "layers": [
            { "name": "pines", "model": "assets/tree.gltf", "density": 0.01, "slope": [0, 60], "height": [-100, 1000],
              "on": ["grass", "dirt", "rock", "snow"], "collider": { "radius": 0.2, "height": 2 }, "fall": { "wind": 25 } },
            { "name": "oaks", "model": "assets/tree.gltf", "density": 0.01, "slope": [0, 60], "height": [-100, 1000],
              "on": ["grass", "dirt", "rock", "snow"], "collider": { "radius": 0.2, "height": 2 }, "fall": true } ] } }
    ] })");
    GameSession session;
    REQUIRE(session.init(desc_for(game, "scenes/main.json")));
    const SceneVegetation::Build* v = session.vegetation();
    REQUIRE(v != nullptr);
    const VegetationDamage& damage = session.vegetation_damage();
    REQUIRE(damage.active());
    const glm::vec3 eye = (*v->instances[0])[0].position + glm::vec3(0, 2, 0);
    session.scene().registry().get<Transform>(session.scene().find("cam")).set_position(eye);
    // A breeze fells nothing.
    frames(session, 120);
    CHECK(damage.fallen() == 0);
    // A gale: 40 m/s fells pines (25 x at most 1.2 = 30 m/s), at most 3 a second; oaks stand.
    lua(session, "wind.set_speed(40)");
    frames(session, 120);  // 2 s
    const std::uint32_t fallen = damage.fallen();
    CHECK(fallen > 0);
    CHECK(fallen <= 10);  // a burst of 3 (the tokens saved up), then 3 a second
    const std::uint32_t pines = static_cast<std::uint32_t>(v->instances[0]->size());
    const vegetation::RemovedMask& mask = damage.removed();
    for (std::uint32_t i = 0; i < v->instances[1]->size(); ++i) CHECK_FALSE(mask.test(pines + i));
    // Only near the camera.
    for (std::uint32_t i = 0; i < pines; ++i) {
        if (!mask.test(i)) continue;
        const glm::vec3 p = (*v->instances[0])[i].position;
        CHECK(glm::length(glm::vec2(p.x - eye.x, p.z - eye.z)) <= VegetationDamage::kWindReach + 0.01f);
    }
}

TEST_CASE("heights and placement masks from a script: one new scatter that physics and the renderer follow",
          "[vegetation][session][terrain]") {
    test::TempGameFolder game;
    game.write("assets/tree.gltf", kTriangle);
    // The terrain's square is [-256, 256]^2 (centred on the origin), 2 m between samples.
    game.write("scenes/main.json", R"({ "format_version": 1, "entities": [
        { "id": "land", "terrain": { "size": 512, "resolution": 256, "height": 40, "seed": 3, "feature_size": 300 },
          "vegetation": { "layers": [
            { "name": "trees", "model": "assets/tree.gltf", "density": 0.004, "slope": [0, 60], "height": [-100, 1000],
              "on": ["grass", "dirt", "rock", "snow"], "mask": "script", "collider": { "radius": 0.4, "height": 5 } },
            { "name": "bushes", "model": "assets/tree.gltf", "density": 0.002, "slope": [0, 60], "height": [-100, 1000],
              "on": ["grass", "dirt", "rock", "snow"], "seed": 7 } ] } }
    ] })");
    GameSession session;
    REQUIRE(session.init(desc_for(game, "scenes/main.json")));
    const SceneVegetation::Build* before = session.vegetation();
    REQUIRE(before != nullptr);
    REQUIRE(before->layers[0].script_mask);
    CHECK(before->instances[0]->empty());  // waits for its mask
    CHECK_FALSE(before->instances[1]->empty());
    const std::uint64_t serial = session.render_assets_serial();

    lua(session, R"(
        -- A point-symmetric 9 x 9 grid: a 30 m mound in the middle, 0 at the edges.
        local values = {}
        for j = 0, 8 do
          for i = 0, 8 do
            local dx, dz = i - 4, j - 4
            values[#values + 1] = math.max(0, 30 - 8 * math.sqrt(dx * dx + dz * dz))
          end
        end
        local id = terrain.erode(100, 100, 30, { droplets = 5000 })
        assert(terrain.erosion_pending() == 1)
        terrain.set_heights{ width = 9, depth = 9, values = values }
        assert(terrain.erosion_pending() == 0, "pending erosion on the terrain is dropped")
        -- Exact at the grid's nodes (every 64 m), and point-symmetric about the centre.
        assert(math.abs(terrain.height(0, 0) - 30) < 1e-3, "centre " .. terrain.height(0, 0))
        assert(math.abs(terrain.height(-256, -256)) < 1e-3)
        for _, q in ipairs({ {10, 6}, {37, -81}, {-120, 44}, {200, 200} }) do
          local a, b = terrain.height(q[1], q[2]), terrain.height(-q[1], -q[2])
          assert(math.abs(a - b) < 1e-4, "symmetric " .. a .. " vs " .. b)
          local hit = physics.raycast(vec3(q[1], 500, q[2]), vec3(0, -1, 0), 1000)
          assert(hit and math.abs(hit.point.y - a) < 0.03, "physics follows: " .. hit.point.y .. " vs " .. a)
        end
        -- Trees on the east half only (x > 0: the mask's columns 2..3 of 4).
        vegetation.set_mask("trees", { width = 4, depth = 2, values = { 0, 0, 1, 1, 0, 0, 1, 1 } })
        assert(vegetation.scattering(), "a scatter is pending")
        -- Bad input.
        assert(not pcall(vegetation.set_mask, "palms", { width = 2, depth = 2, values = { 1, 1, 1, 1 } }))
        assert(not pcall(vegetation.set_mask, "trees", { width = 2, depth = 2, values = { 1, 2, 1, 1 } }))
        assert(not pcall(terrain.set_heights, { width = 3, depth = 3, values = { 1, 2 } }))
        assert(not pcall(terrain.set_heights, { width = 3, depth = 3, values = { 0, 0, 0, 0, 0 / 0, 0, 0, 0, 0 } }))
    )");
    // The renderer is handed the whole terrain as one edit.
    RenderWorld w;
    session.build_render_world(w);
    REQUIRE(w.terrain_live[0].edit_count >= 1);
    const glm::uvec4 r = w.terrain_live[0].edits[w.terrain_live[0].edit_count - 1].rect;
    CHECK(r == glm::uvec4(0, 0, 257, 257));
    CHECK(w.terrain_live[0].data == session.terrain()->heights);
    // Edited heights: a later full upload copies them instead of generating the shape again.
    CHECK(session.terrain()->heights->edited);

    // One scatter for both changes (no job system: it runs in apply_pending).
    CHECK(session.apply_pending());
    CHECK(session.render_assets_serial() == serial + 1);
    CHECK_FALSE(session.apply_pending());
    lua(session, "assert(not vegetation.scattering())");
    const SceneVegetation::Build* after = session.vegetation();
    REQUIRE(after != nullptr);
    CHECK(after->version != before->version);
    CHECK(after->heights == session.terrain()->heights);
    REQUIRE_FALSE(after->instances[0]->empty());
    for (const vegetation::Instance& t : *after->instances[0]) CHECK(t.position.x > -256.0f + 512.0f / 3.0f - 1e-3f);
    // Every plant stands on the new ground.
    lua(session, R"(
        _G.check = function(x, y, z)
          local h = terrain.height(x, z)
          assert(h and math.abs(h - y) < 1.5, "instance at " .. y .. ", ground " .. tostring(h))
        end)");
    for (const auto& layer : {after->instances[0], after->instances[1]}) {
        for (std::size_t i = 0; i < layer->size(); i += 41) {
            const vegetation::Instance& inst = (*layer)[i];
            lua(session, std::format("check({}, {}, {})", inst.position.x, inst.position.y, inst.position.z).c_str());
        }
    }
    // The renderer gets the new instances.
    const SceneRenderAssets assets = session.render_assets();
    CHECK(assets.vegetation.version == after->version);
    REQUIRE(assets.vegetation.layers.size() == 2);
    CHECK(assets.vegetation.layers[0].instances == after->instances[0]);
    // The new trees have trunks.
    CHECK(after->collider_capsules == after->instances[0]->size());
    ScenePhysics* physics = session.physics();
    REQUIRE(physics != nullptr);
    const vegetation::Instance& tree = after->instances[0]->front();
    SceneRayHit hit;
    const glm::vec3 axis = tree.position + glm::vec3(0.0f, 1.0f, 0.0f);
    REQUIRE(physics->raycast(axis - glm::vec3(3.0f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 3.0f, kPhysicsAllLayers,
                             entt::null, hit));
    CHECK(hit.distance <= 3.0f - 0.4f * tree.scale + 1e-3f);
    // Blasts still work on the new scatter; removing the mask empties the layer again.
    frames(session, 2);
    lua(session, R"(
        vegetation.blast(vec3(0, 30, 0), 60, 5)
        vegetation.restore()
        vegetation.set_mask("trees", nil)
    )");
    CHECK(session.apply_pending());
    CHECK(session.vegetation()->instances[0]->empty());
    CHECK(session.vegetation()->collider_capsules == 0);
    frames(session, 2);
    CHECK(session.scripts().error_count() == 0);
}
