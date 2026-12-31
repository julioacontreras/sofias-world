// Fog cover (README "Fog cover"; simulation/FogCover.h): checks, packing, fades and clearing.

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

#include "simulation/FogCover.h"

using namespace engine;

namespace {

std::uint32_t byte_at(const fogcover::FogCover& c, std::size_t i) {
    return (c.words()[i >> 2] >> ((i & 3u) * 8u)) & 0xFFu;
}

fogcover::Desc grid(std::uint32_t w, std::uint32_t d) {
    fogcover::Desc desc;
    desc.width = w;
    desc.depth = d;
    return desc;
}

}  // namespace

TEST_CASE("fog cover: bad grids are refused and change nothing", "[fogcover]") {
    fogcover::FogCover c;
    std::string error;
    const std::vector<float> four(4, 1.0f);
    CHECK_FALSE(c.set(grid(1, 4), four, 0.0f, error));
    CHECK_FALSE(c.set(grid(2, 3), four, 0.0f, error));  // 6 values needed
    CHECK(error.find("need 6") != std::string::npos);
    CHECK_FALSE(c.set(grid(2, 2), std::vector<float>{0.0f, 1.0f, 1.5f, 0.0f}, 0.0f, error));
    fogcover::Desc bad = grid(2, 2);
    bad.cell = glm::vec2(0.0f, 1.0f);
    CHECK_FALSE(c.set(bad, four, 0.0f, error));
    bad = grid(2, 2);
    bad.density = -1.0f;
    CHECK_FALSE(c.set(bad, four, 0.0f, error));
    CHECK_FALSE(c.set(grid(512, 512), std::vector<float>(512 * 512, 0.0f), 0.0f, error));
    CHECK_FALSE(c.active());
    CHECK(c.words().empty());
}

TEST_CASE("fog cover: values are packed four bytes per word", "[fogcover]") {
    fogcover::FogCover c;
    std::string error;
    const std::vector<float> v{0.0f, 1.0f, 0.5f, 0.25f, 1.0f, 0.0f};  // 3 x 2
    REQUIRE(c.set(grid(3, 2), v, 0.0f, error));
    CHECK(c.active());
    CHECK_FALSE(c.fading());
    REQUIRE(c.words().size() == 2);
    CHECK(byte_at(c, 0) == 0u);
    CHECK(byte_at(c, 1) == 255u);
    CHECK(byte_at(c, 2) == 128u);
    CHECK(byte_at(c, 3) == 64u);
    CHECK(byte_at(c, 4) == 255u);
    CHECK(byte_at(c, 5) == 0u);
    CHECK((c.words()[1] >> 16) == 0u);  // padding
}

TEST_CASE("fog cover: a new grid fades from what is shown; clearing fades out", "[fogcover]") {
    fogcover::FogCover c;
    std::string error;
    // The first grid fades in from nothing.
    REQUIRE(c.set(grid(2, 2), std::vector<float>(4, 1.0f), 2.0f, error));
    CHECK(c.fading());
    CHECK(byte_at(c, 0) == 0u);
    c.update(1.0f);  // half way: smoothstep(0.5) = 0.5
    CHECK(byte_at(c, 0) == 128u);
    const std::uint64_t v = c.version();
    c.update(1.0f);
    CHECK(byte_at(c, 0) == 255u);
    CHECK_FALSE(c.fading());
    CHECK(c.version() > v);
    const std::uint64_t still = c.version();
    c.update(1.0f);  // nothing to do
    CHECK(c.version() == still);

    // Reveal one value: it goes from 1 to 0, the others stay.
    REQUIRE(c.set(grid(2, 2), std::vector<float>{0.0f, 1.0f, 1.0f, 1.0f}, 1.0f, error));
    CHECK(byte_at(c, 0) == 255u);
    c.update(0.5f);
    CHECK(byte_at(c, 0) == 128u);
    // A change half way starts from what is shown.
    REQUIRE(c.set(grid(2, 2), std::vector<float>(4, 1.0f), 1.0f, error));
    CHECK(byte_at(c, 0) == 128u);
    CHECK(byte_at(c, 1) == 255u);
    c.update(1.0f);
    CHECK(byte_at(c, 0) == 255u);

    // Clearing fades every value out, then the cover is off.
    c.clear(1.0f);
    CHECK(c.active());
    c.update(0.5f);
    CHECK(byte_at(c, 1) == 128u);
    c.update(0.5f);
    CHECK_FALSE(c.active());
    CHECK(c.words().empty());

    // At once.
    REQUIRE(c.set(grid(2, 2), std::vector<float>(4, 0.5f), 0.0f, error));
    CHECK(byte_at(c, 3) == 128u);
    c.clear(0.0f);
    CHECK_FALSE(c.active());
}
