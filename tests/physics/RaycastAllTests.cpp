// PhysicsWorld::raycast_all (navigation: surfaces stacked at one x, z) and the capsule sweep the
// navigation generators use for clearance (a sweep that starts overlapping reports a hit).

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <string>
#include <vector>

#include "AllocationCounter.h"
#include "physics/PhysicsWorld.h"

using namespace engine;
using Catch::Approx;

namespace {

void add_static_box(PhysicsWorld& w, glm::vec3 pos, glm::vec3 half, std::uint64_t user) {
    BodyDesc d;
    d.shape.type = ShapeType::Box;
    d.shape.half_extents = half;
    d.position = pos;
    d.user_data = user;
    d.layer = kLayerStatic;
    std::string error;
    REQUIRE(w.create_body(d, error).valid());
}

}  // namespace

TEST_CASE("raycast_all reports every surface along a ray, nearest first", "[physics][navigation]") {
    PhysicsWorld w;
    REQUIRE(w.init());
    add_static_box(w, {0, -0.5f, 0}, {20, 0.5f, 20}, 1);  // ground, top at y = 0
    add_static_box(w, {0, 3.0f, 0}, {2, 0.25f, 2}, 2);    // a bridge deck, top at y = 3.25
    // A one-sided mesh floor at y = 6 (faces up).
    const std::vector<glm::vec3> verts = {{-1, 6, -1}, {1, 6, -1}, {1, 6, 1}, {-1, 6, 1}};
    const std::vector<std::uint32_t> idx = {0, 2, 1, 0, 3, 2};
    std::string error;
    BodyDesc m;
    m.shape.type = ShapeType::Cooked;
    m.shape.cooked = cook_triangle_mesh(verts, idx, error);
    m.user_data = 3;
    m.layer = kLayerStatic;
    REQUIRE(w.create_body(m, error).valid());

    std::array<RayHit, 8> hits;
    const std::uint32_t n = w.raycast_all({0.3f, 10, -0.2f}, {0, -1, 0}, 20.0f, hits);  // off the quad's diagonal
    REQUIRE(n == 3);
    REQUIRE(hits[0].user_data == 3);
    REQUIRE(hits[0].point.y == Approx(6.0f).margin(1e-3f));
    REQUIRE_FALSE(hits[0].back_face);
    REQUIRE(hits[1].user_data == 2);
    REQUIRE(hits[1].point.y == Approx(3.25f).margin(1e-3f));
    REQUIRE(hits[1].normal.y == Approx(1.0f).margin(1e-3f));
    REQUIRE(hits[2].user_data == 1);
    REQUIRE(hits[2].point.y == Approx(0.0f).margin(1e-3f));

    // From below, the mesh floor is a back face; its normal still faces the ray's origin.
    const std::uint32_t up = w.raycast_all({0.3f, 4.5f, -0.2f}, {0, 1, 0}, 5.0f, hits);
    REQUIRE(up == 1);
    REQUIRE(hits[0].back_face);
    REQUIRE(hits[0].normal.y == Approx(-1.0f).margin(1e-3f));

    // A short list keeps the nearest hits.
    std::array<RayHit, 2> two;
    REQUIRE(w.raycast_all({0.3f, 10, -0.2f}, {0, -1, 0}, 20.0f, two) == 2);
    REQUIRE(two[0].user_data == 3);
    REQUIRE(two[1].user_data == 2);

    // Layers filter, and a ray starting inside a box reports it at distance 0.
    QueryFilter f;
    f.layers = 1u << kLayerDefault;
    REQUIRE(w.raycast_all({0, 10, 0}, {0, -1, 0}, 20.0f, hits, f) == 0);
    const std::uint32_t inside = w.raycast_all({0, 3.0f, 0}, {0, -1, 0}, 10.0f, hits);
    REQUIRE(inside == 2);
    REQUIRE(hits[0].distance == Approx(0.0f).margin(1e-4f));

    // No allocation per call.
    const std::uint64_t before = test::allocation_count();
    for (int i = 0; i < 100; ++i) w.raycast_all({0.01f * static_cast<float>(i), 10, 0}, {0, -1, 0}, 20.0f, hits);
    REQUIRE(test::allocation_count() == before);
}

TEST_CASE("A capsule sweep that starts overlapping a body reports a hit", "[physics][navigation]") {
    PhysicsWorld w;
    REQUIRE(w.init());
    add_static_box(w, {0, 1, 0}, {0.5f, 1, 0.5f}, 1);
    ShapeDesc capsule;
    capsule.type = ShapeType::Capsule;
    capsule.radius = 0.4f;
    capsule.half_height = 0.5f;
    RayHit hit;
    REQUIRE(w.shape_cast(capsule, {0.6f, 1, 0}, glm::quat(1, 0, 0, 0), {0, 1, 0}, 0.01f, hit));
    REQUIRE_FALSE(w.shape_cast(capsule, {2.0f, 1, 0}, glm::quat(1, 0, 0, 0), {0, 1, 0}, 0.01f, hit));
}
