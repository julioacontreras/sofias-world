// Wind and blasts on vegetation instances (README "Vegetation", "Falling trees"): the
// resistance hash, the blast's push, what a blast does to each kind of layer, the wind's
// threshold, the instance rotation and the removed mask.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "simulation/VegetationFall.h"

using namespace engine;
using namespace engine::vegetation;

TEST_CASE("vegetation fall: resistance is 0.8 to 1.2, deterministic and spread", "[vegetation][fall]") {
    float lo = 10.0f, hi = 0.0f, sum = 0.0f;
    for (std::uint32_t s = 0; s < 10000; ++s) {
        const float r = fall_resistance(s);
        REQUIRE(r >= 0.8f);
        REQUIRE(r <= 1.2f);
        CHECK(r == fall_resistance(s));
        lo = std::min(lo, r);
        hi = std::max(hi, r);
        sum += r;
    }
    CHECK(lo < 0.81f);
    CHECK(hi > 1.19f);
    CHECK(sum / 10000.0f == Catch::Approx(1.0f).margin(0.01f));
}

TEST_CASE("vegetation fall: a blast pushes with strength x (1 - d / r)", "[vegetation][fall]") {
    CHECK(blast_push(0.0f, 10.0f, 4.0f) == Catch::Approx(4.0f));
    CHECK(blast_push(5.0f, 10.0f, 4.0f) == Catch::Approx(2.0f));
    CHECK(blast_push(10.0f, 10.0f, 4.0f) == 0.0f);
    CHECK(blast_push(12.0f, 10.0f, 4.0f) == 0.0f);
    CHECK(blast_push(1.0f, 0.0f, 4.0f) == 0.0f);
}

TEST_CASE("vegetation fall: what a blast does to each kind of layer", "[vegetation][fall]") {
    ModelLayer tree;
    tree.collider.radius = 0.3f;
    tree.fall.enabled = true;
    tree.fall.strength = 1.0f;
    ModelLayer standing;  // a collider, no fall: stays
    standing.collider.radius = 0.3f;
    ModelLayer fern;      // no collider: torn away in the core
    ModelLayer rock;
    rock.fall.enabled = true;
    rock.fall.blast = BlastMode::None;
    CHECK(tree.blast_mode() == BlastMode::Fall);
    CHECK(standing.blast_mode() == BlastMode::None);
    CHECK(fern.blast_mode() == BlastMode::Remove);
    CHECK(rock.blast_mode() == BlastMode::None);

    // Strength 5, radius 20: a tree falls where 5 (1 - d / 20) >= its resistance (0.8..1.2):
    // always within 20 (1 - 1.2 / 5) = 15.2 m, never beyond 20 (1 - 0.8 / 5) = 16.8 m.
    for (std::uint32_t seed = 0; seed < 500; ++seed) {
        CHECK(blast_effect(tree, seed, 15.0f, 20.0f, 5.0f) == BlastEffect::Fall);
        CHECK(blast_effect(tree, seed, 16.9f, 20.0f, 5.0f) == BlastEffect::None);
        CHECK(blast_effect(standing, seed, 0.0f, 20.0f, 5.0f) == BlastEffect::None);
        CHECK(blast_effect(rock, seed, 0.0f, 20.0f, 50.0f) == BlastEffect::None);
        CHECK(blast_effect(fern, seed, 6.0f, 20.0f, 5.0f) == BlastEffect::Remove);
        CHECK(blast_effect(fern, seed, 7.5f, 20.0f, 50.0f) == BlastEffect::None);  // outside the core
    }
    // A stronger tree needs a stronger blast.
    tree.fall.strength = 3.0f;
    CHECK(blast_effect(tree, 7u, 12.0f, 20.0f, 5.0f) == BlastEffect::None);
    CHECK(blast_effect(tree, 7u, 0.0f, 20.0f, 5.0f) == BlastEffect::Fall);
}

TEST_CASE("vegetation fall: the wind fells from fall.wind x resistance", "[vegetation][fall]") {
    FallDesc f;
    CHECK_FALSE(wind_fells(f, 1u, 100.0f));  // no fall key
    f.enabled = true;
    CHECK_FALSE(wind_fells(f, 1u, 100.0f));  // wind 0: never
    f.wind = 25.0f;
    for (std::uint32_t seed = 0; seed < 500; ++seed) {
        CHECK_FALSE(wind_fells(f, seed, 19.9f));
        CHECK(wind_fells(f, seed, 30.0f));
        CHECK(wind_fells(f, seed, 25.0f * fall_resistance(seed)));
    }
}

TEST_CASE("vegetation fall: the instance rotation matches the shaders' yaw then tilt", "[vegetation][fall]") {
    Instance in;
    in.yaw = 0.7f;
    in.tilt_x = 0.3f;
    in.tilt_z = -0.2f;
    in.scale = 2.0f;
    in.position = glm::vec3(1, 2, 3);
    const glm::quat q = instance_rotation(in);
    // +Y goes to the up axis.
    const glm::vec3 up = q * glm::vec3(0, 1, 0);
    const glm::vec3 want = glm::normalize(glm::vec3(0.3f, 1.0f, -0.2f));
    CHECK(glm::length(up - want) < 1e-5f);
    // vegRotate (vegetation_common.slang) for a point, line by line.
    const glm::vec3 v(0.4f, 1.3f, -0.8f);
    const float s = std::sin(in.yaw), c = std::cos(in.yaw);
    const glm::vec3 r(c * v.x + s * v.z, v.y, -s * v.x + c * v.z);
    const glm::vec3 k(want.z, 0.0f, -want.x);
    const glm::vec3 shader = r * want.y + glm::cross(k, r) + k * (glm::dot(k, r) / (1.0f + want.y));
    CHECK(glm::length(q * v - shader) < 1e-5f);
    const glm::vec4 p = instance_matrix(in) * glm::vec4(v, 1.0f);
    CHECK(glm::length(glm::vec3(p) - (in.position + shader * 2.0f)) < 1e-5f);
}

TEST_CASE("vegetation fall: the removed mask", "[vegetation][fall]") {
    RemovedMask m;
    m.resize(70);
    CHECK(m.words().size() == 3);
    const std::uint64_t v0 = m.version();
    CHECK(m.set(0));
    CHECK(m.set(69));
    CHECK_FALSE(m.set(69));  // already
    CHECK_FALSE(m.set(70));  // out of range
    CHECK(m.test(0));
    CHECK(m.test(69));
    CHECK_FALSE(m.test(33));
    CHECK(m.removed() == 2);
    CHECK(m.version() != v0);
    CHECK(m.words()[2] == (1u << 5));
    m.clear();
    CHECK(m.removed() == 0);
    CHECK_FALSE(m.test(69));
}
