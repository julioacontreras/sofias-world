#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "assets/Image.h"

using namespace engine;

TEST_CASE("Mip level count goes down to 1x1", "[rendering][image]") {
    REQUIRE(mip_level_count(1, 1) == 1);
    REQUIRE(mip_level_count(2, 2) == 2);
    REQUIRE(mip_level_count(2048, 2048) == 12);
    REQUIRE(mip_level_count(300, 17) == 9);
}

TEST_CASE("Mips average in linear space for sRGB images", "[rendering][image]") {
    // 2x2 image: two black and two white texels. The linear average is 0.5, which is
    // sRGB 188, not the naive byte average 128.
    ImageRgba8 img;
    img.width = 2;
    img.height = 2;
    img.mips.push_back({0, 0, 0, 255, 255, 255, 255, 255, 0, 0, 0, 255, 255, 255, 255, 255});
    generate_mips(img, /*srgb=*/true);
    REQUIRE(img.mips.size() == 2);
    REQUIRE(img.mips[1].size() == 4);
    REQUIRE(img.mips[1][0] == 188);
    REQUIRE(img.mips[1][3] == 255);  // alpha is averaged linearly

    ImageRgba8 lin = img;
    lin.mips.resize(1);
    generate_mips(lin, /*srgb=*/false);
    REQUIRE(lin.mips[1][0] == 128);
}

TEST_CASE("Mips of non-square, odd-sized images have the right sizes", "[rendering][image]") {
    ImageRgba8 img;
    img.width = 5;
    img.height = 2;
    img.mips.push_back(std::vector<std::uint8_t>(5 * 2 * 4, 100));
    generate_mips(img, true);
    REQUIRE(img.mips.size() == 3);
    REQUIRE(img.mips[1].size() == 2 * 1 * 4);
    REQUIRE(img.mips[2].size() == 1 * 1 * 4);
    REQUIRE(img.mips[2][0] == 100);  // a constant image stays constant
}

TEST_CASE("Alpha-tested mips keep mip 0's coverage", "[rendering][image]") {
    // Scattered "leaves": 30% of the texels opaque, the rest transparent. A plain average tends
    // to alpha 77 in the small mips, under a 0.5 cutoff: the leaves vanish at a distance.
    ImageRgba8 img;
    img.width = 128;
    img.height = 128;
    std::vector<std::uint8_t> px(128 * 128 * 4, 0);
    std::uint32_t state = 12345u;
    for (std::size_t i = 0; i < 128 * 128; ++i) {
        state = state * 1664525u + 1013904223u;
        px[i * 4 + 3] = (state >> 8) % 100u < 30u ? 255 : 0;
    }
    img.mips.push_back(px);
    generate_mips(img, true);
    auto coverage = [](const std::vector<std::uint8_t>& m) {
        std::size_t n = 0;
        for (std::size_t i = 3; i < m.size(); i += 4) n += m[i] >= 128 ? 1 : 0;
        return static_cast<double>(n) / static_cast<double>(m.size() / 4);
    };
    const double target = coverage(img.mips[0]);
    REQUIRE(coverage(img.mips[4]) < 0.05);  // averaged: gone (8x8)
    ImageRgba8 kept = img;
    preserve_alpha_coverage(kept, 0.5f);
    REQUIRE(kept.mips[0] == img.mips[0]);
    // Down to 8x8 (enough texels to count). Mips 1 and 2 average 4 and 16 binary texels, so
    // their alpha takes only 5 and 15 values and a single scale gets only so close (~35% and
    // ~24% for 30%); from mip 3 on the coverage matches.
    for (std::size_t level = 1; level <= 4; ++level) {
        REQUIRE(std::abs(coverage(kept.mips[level]) - target) <= (level <= 2 ? 0.07 : 0.02));
    }
}
