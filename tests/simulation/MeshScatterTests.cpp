// Vegetation on mesh triangles (the `foliage` component; README "Vegetation", "Foliage on
// meshes"): deterministic, on the surface, Poisson radius kept, density as asked, uniform by
// area, slope / height / sea rules, buried points, clearance between layers, and the time on a
// scan-sized mesh.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

#include "simulation/MeshScatter.h"

using namespace engine;
using namespace engine::vegetation;
using Catch::Approx;

namespace {

struct Mesh {
    std::vector<glm::vec3> positions;
    std::vector<std::uint32_t> indices;
};

// A square grid of n x n quads in the XZ plane at height y, `size` metres across, facing +Y.
Mesh plane(std::uint32_t n, float size, float y = 0.0f) {
    Mesh m;
    for (std::uint32_t j = 0; j <= n; ++j) {
        for (std::uint32_t i = 0; i <= n; ++i) {
            m.positions.emplace_back(size * static_cast<float>(i) / n - size * 0.5f, y,
                                     size * static_cast<float>(j) / n - size * 0.5f);
        }
    }
    for (std::uint32_t j = 0; j < n; ++j) {
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::uint32_t a = j * (n + 1) + i, b = a + 1, c = a + n + 1, d = c + 1;
            // Counter-clockwise seen from +Y: the face normal points up.
            m.indices.insert(m.indices.end(), {a, c, b, b, c, d});
        }
    }
    return m;
}

// A UV sphere of radius `radius` (outward normals).
Mesh sphere(std::uint32_t rings, std::uint32_t segments, float radius) {
    Mesh m;
    for (std::uint32_t r = 0; r <= rings; ++r) {
        const float v = 3.14159265f * static_cast<float>(r) / rings;
        for (std::uint32_t s = 0; s <= segments; ++s) {
            const float u = 6.2831853f * static_cast<float>(s) / segments;
            m.positions.emplace_back(radius * std::sin(v) * std::cos(u), radius * std::cos(v), radius * std::sin(v) * std::sin(u));
        }
    }
    for (std::uint32_t r = 0; r < rings; ++r) {
        for (std::uint32_t s = 0; s < segments; ++s) {
            const std::uint32_t a = r * (segments + 1) + s, b = a + 1, c = a + segments + 1, d = c + 1;
            m.indices.insert(m.indices.end(), {a, b, c, b, d, c});
        }
    }
    return m;
}

MeshScatterInput input(const Mesh& m) {
    MeshScatterInput in;
    in.positions = m.positions;
    in.indices = m.indices;
    in.seed = 3;
    return in;
}

float min_distance(const std::vector<Instance>& v) {
    float best = 1e30f;
    for (std::size_t i = 0; i < v.size(); ++i) {
        for (std::size_t j = i + 1; j < v.size(); ++j) best = std::min(best, glm::length(v[i].position - v[j].position));
    }
    return best;
}

}  // namespace

TEST_CASE("mesh scatter: deterministic, on the surface, Poisson radius and density", "[vegetation]") {
    const Mesh m = plane(64, 200.0f, 3.0f);
    ModelLayer l;
    l.density = 0.05f;  // 2000 instances on 200 x 200 m
    l.cluster = 0.0f;
    l.sink = 0.0f;
    l.slope = {0.0f, 70.0f};
    const MeshScatterResult a = scatter_on_mesh(input(m), l, 0);
    const MeshScatterResult b = scatter_on_mesh(input(m), l, 0);
    REQUIRE(a.instances.size() == b.instances.size());
    for (std::size_t i = 0; i < a.instances.size(); ++i) CHECK(a.instances[i].position == b.instances[i].position);
    CHECK(a.area == Approx(200.0 * 200.0).epsilon(1e-4));
    INFO(a.instances.size() << " instances from " << a.accepted << " Poisson points (" << a.darts << " darts); packing "
                            << static_cast<double>(a.accepted) * mesh_poisson_radius(l) * mesh_poisson_radius(l) / a.area);
    CHECK(static_cast<double>(a.instances.size()) == Approx(0.05 * 200.0 * 200.0).epsilon(0.15));
    CHECK(min_distance(a.instances) >= mesh_poisson_radius(l) - 1e-3f);
    for (const Instance& i : a.instances) {
        CHECK(i.position.y == Approx(3.0f).margin(1e-3));  // on the plane (within 1 mm)
        CHECK(std::abs(i.position.x) <= 100.0f);
        CHECK(std::abs(i.position.z) <= 100.0f);
    }
    // Another layer index scatters differently.
    const MeshScatterResult c = scatter_on_mesh(input(m), l, 1);
    REQUIRE_FALSE(c.instances.empty());
    CHECK(c.instances.front().position != a.instances.front().position);
}

TEST_CASE("mesh scatter: uniform by area and limited by slope on a sphere", "[vegetation]") {
    const Mesh m = sphere(48, 96, 20.0f);
    ModelLayer l;
    l.density = 0.5f;
    l.cluster = 0.0f;
    l.sink = 0.0f;
    l.align = 1.0f;
    l.slope = {0.0f, 60.0f};  // the cap above 30 degrees of latitude from the top... up to 60 from upright
    const MeshScatterResult r = scatter_on_mesh(input(m), l, 0);
    REQUIRE(r.instances.size() > 100);
    // Area of the cap within 60 degrees of the pole: 2 pi R^2 (1 - cos 60) = pi R^2 (faceted: a little less).
    CHECK(r.area == Approx(3.14159265 * 400.0).epsilon(0.03));
    int upper = 0;
    for (const Instance& i : r.instances) {
        CHECK(glm::length(i.position) == Approx(20.0f).margin(0.15f));  // on the (faceted) sphere
        const float from_up = glm::degrees(std::acos(std::clamp(i.position.y / glm::length(i.position), -1.0f, 1.0f)));
        CHECK(from_up <= 61.0f);
        // Tilted with the surface (align 1): the up axis leans outward.
        const glm::vec3 up = glm::normalize(glm::vec3(i.tilt_x, 1.0f, i.tilt_z));
        CHECK(glm::dot(up, glm::normalize(i.position)) > 0.95f);
        if (from_up < 41.4096f) ++upper;  // the cap within 41.41 degrees holds half the area of the 60 degree cap
    }
    // Uniform by area: about half the instances in the half-area cap.
    CHECK(static_cast<double>(upper) / r.instances.size() == Approx(0.5).margin(0.06));
}

TEST_CASE("mesh scatter: height, sea, buried points and clearance between layers", "[vegetation]") {
    const Mesh m = plane(32, 100.0f, 10.0f);
    ModelLayer l;
    l.density = 0.1f;
    l.cluster = 0.0f;
    MeshScatterInput in = input(m);
    // A sea above the plane: nothing.
    in.water.has_sea = true;
    in.water.sea_level = 9.5f;
    l.water_margin = 1.0f;
    CHECK(scatter_on_mesh(in, l, 0).instances.empty());
    in.water.has_sea = false;
    // Out of the height range: nothing (and no area).
    l.height = {20.0f, 30.0f};
    const MeshScatterResult high = scatter_on_mesh(in, l, 0);
    CHECK(high.instances.empty());
    CHECK(high.area == 0.0);
    l.height = {-1e9f, 1e9f};
    // Half the plane buried: only the other half.
    in.buried = [](const glm::vec3& p) { return p.x < 0.0f; };
    const MeshScatterResult half = scatter_on_mesh(in, l, 0);
    REQUIRE_FALSE(half.instances.empty());
    for (const Instance& i : half.instances) CHECK(i.position.x >= 0.0f);
    in.buried = nullptr;
    // Clearance: a first layer of rocks keeps the second layer 4 m away.
    ExclusionGrid grid(3.0f);
    in.exclusion = &grid;
    ModelLayer rocks = l;
    rocks.density = 0.005f;
    rocks.clearance = 3.0f;
    l.clearance = 1.0f;
    in.exclusion_group = 0;
    const MeshScatterResult r = scatter_on_mesh(in, rocks, 0);
    in.exclusion_group = 1;
    const MeshScatterResult p = scatter_on_mesh(in, l, 1);
    REQUIRE_FALSE(r.instances.empty());
    REQUIRE_FALSE(p.instances.empty());
    float closest = 1e30f;
    for (const Instance& a : r.instances) {
        for (const Instance& b : p.instances) closest = std::min(closest, glm::length(a.position - b.position));
    }
    CHECK(closest >= 4.0f - 1e-3f);
}

TEST_CASE("mesh scatter: a scan-sized mesh scatters in time", "[vegetation]") {
    // About a million triangles over 400 x 400 m, rough like a scan.
    Mesh m = plane(707, 400.0f);
    for (glm::vec3& p : m.positions) p.y = 3.0f * std::sin(p.x * 0.07f) * std::cos(p.z * 0.05f) + 0.4f * std::sin(p.x * 1.3f + p.z);
    ModelLayer l;
    l.density = 0.2f;  // about 32k instances
    l.cluster = 0.5f;
    const auto start = std::chrono::steady_clock::now();
    const MeshScatterResult r = scatter_on_mesh(input(m), l, 0);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    INFO(r.instances.size() << " instances in " << ms << " ms");
    CHECK(r.instances.size() > 10000);
#ifdef NDEBUG
    CHECK(ms < 250.0);  // Release (about 135 ms measured on an M4 Pro); debug builds are slower
#endif
}
