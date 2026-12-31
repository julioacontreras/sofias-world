// Hex grid overlay math (README "Hex grid overlay"; simulation/HexGrid.h): world <-> axial cells
// in both orientations, the distance to a cell's border, and the filled cells' hash table the
// terrain shader reads.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <set>
#include <unordered_map>
#include <utility>

#include "simulation/HexGrid.h"

using namespace engine;
using namespace engine::terrain;
using Catch::Approx;

namespace {

constexpr float kSqrt3 = 1.7320508075688772f;

HexGridDesc grid(bool flat, float size = 5.0f, glm::vec2 origin = glm::vec2(0.0f)) {
    HexGridDesc g;
    g.enabled = true;
    g.size = size;
    g.flat = flat;
    g.origin = origin;
    return g;
}

}  // namespace

TEST_CASE("hex grid: cell centres and the cells that hold them, both orientations", "[hexgrid]") {
    for (const bool flat : {false, true}) {
        const HexGridDesc g = grid(flat, 3.5f, glm::vec2(12.0f, -40.0f));
        CHECK(hex_cell_center(g, {0, 0}) == g.origin);
        for (int q = -6; q <= 6; ++q) {
            for (int r = -6; r <= 6; ++r) {
                const glm::vec2 c = hex_cell_center(g, {q, r});
                CHECK(hex_cell_at(g, c) == glm::ivec2(q, r));
                // Points well inside the cell (less than the inner radius) stay in it.
                for (int k = 0; k < 6; ++k) {
                    const float a = static_cast<float>(k) * 1.047f + 0.3f;
                    const glm::vec2 p = c + 0.8f * g.size * kSqrt3 * 0.5f * glm::vec2(std::cos(a), std::sin(a));
                    CHECK(hex_cell_at(g, p) == glm::ivec2(q, r));
                }
            }
        }
    }
}

TEST_CASE("hex grid: layout of neighbours and the corners' direction", "[hexgrid]") {
    // Pointy: neighbours along x are sqrt(3) * size apart; corners toward +-z.
    const HexGridDesc p = grid(false, 2.0f);
    CHECK(hex_cell_center(p, {1, 0}).x == Approx(2.0f * kSqrt3));
    CHECK(hex_cell_center(p, {1, 0}).y == Approx(0.0f));
    CHECK(hex_cell_center(p, {0, 1}).y == Approx(3.0f));
    CHECK(hex_border_distance(p, glm::vec2(0.0f, 2.0f)) == Approx(0.0f).margin(1e-4));  // a corner
    CHECK(hex_border_distance(p, glm::vec2(kSqrt3, 0.0f)) == Approx(0.0f).margin(1e-4));  // a side's middle
    // Flat: corners toward +-x.
    const HexGridDesc f = grid(true, 2.0f);
    CHECK(hex_cell_center(f, {1, 0}).x == Approx(3.0f));
    CHECK(hex_cell_center(f, {0, 1}).y == Approx(2.0f * kSqrt3));
    CHECK(hex_border_distance(f, glm::vec2(2.0f, 0.0f)) == Approx(0.0f).margin(1e-4));
    CHECK(hex_border_distance(f, glm::vec2(0.0f, kSqrt3)) == Approx(0.0f).margin(1e-4));
}

TEST_CASE("hex grid: distance to the border", "[hexgrid]") {
    for (const bool flat : {false, true}) {
        const HexGridDesc g = grid(flat, 4.0f);
        const float apothem = 4.0f * kSqrt3 * 0.5f;
        CHECK(hex_border_distance(g, hex_cell_center(g, {2, -1})) == Approx(apothem));
        // Continuous across a border: both sides of the shared side are equally close to it.
        const glm::vec2 a = hex_cell_center(g, {0, 0}), b = hex_cell_center(g, {1, 0});
        const glm::vec2 mid = 0.5f * (a + b), dir = glm::normalize(b - a);
        CHECK(hex_border_distance(g, mid - 0.1f * dir) == Approx(0.1f).margin(1e-4));
        CHECK(hex_border_distance(g, mid + 0.1f * dir) == Approx(0.1f).margin(1e-4));
        CHECK(hex_cell_at(g, mid - 0.1f * dir) == glm::ivec2(0, 0));
        CHECK(hex_cell_at(g, mid + 0.1f * dir) == glm::ivec2(1, 0));
    }
}

TEST_CASE("hex grid: keys and the filled cells' hash table", "[hexgrid]") {
    // Keys are distinct and never the empty key within the coordinate limit.
    std::set<std::uint32_t> keys;
    for (int q = -40; q <= 40; ++q) {
        for (int r = -40; r <= 40; ++r) keys.insert(hex_key({q, r}));
    }
    CHECK(keys.size() == 81u * 81u);
    CHECK(hex_key({kHexCoordLimit, kHexCoordLimit}) != kHexEmptyKey);
    CHECK(hex_key({-kHexCoordLimit, -kHexCoordLimit}) != kHexEmptyKey);

    CHECK(build_hex_cell_table({}).empty());
    CHECK(hex_table_lookup({}, {0, 0}).a == 0.0f);

    // A full table: every cell is found with its color; others are absent.
    std::unordered_map<std::uint32_t, glm::vec4> cells;
    for (std::size_t i = 0; i < kMaxHexCells; ++i) {
        const glm::ivec2 c(static_cast<int>(i % 64) - 32, static_cast<int>(i / 64) - 32);
        cells[hex_key(c)] = glm::vec4(static_cast<float>(i % 256) / 255.0f, 0.5f, 1.0f, 0.25f);
    }
    const HexCellTable table = build_hex_cell_table(cells);
    CHECK(table.size() == 2 * kMaxHexCells);  // a power of two, at most half full
    CHECK((table.size() & (table.size() - 1)) == 0);
    for (std::size_t i = 0; i < kMaxHexCells; ++i) {
        const glm::ivec2 c(static_cast<int>(i % 64) - 32, static_cast<int>(i / 64) - 32);
        const glm::vec4 v = hex_table_lookup(table, c);
        CHECK(v.r == Approx(static_cast<float>(i % 256) / 255.0f).margin(1.0f / 255.0f));
        CHECK(v.g == Approx(0.5f).margin(1.0f / 255.0f));
        CHECK(v.a == Approx(0.25f).margin(1.0f / 255.0f));
    }
    CHECK(hex_table_lookup(table, {100, 100}).a == 0.0f);
    CHECK(hex_table_lookup(table, {-33, 0}).a == 0.0f);

    // A small table has room to spare.
    const HexCellTable small = build_hex_cell_table({{hex_key({3, -2}), glm::vec4(1.0f, 0.0f, 0.0f, 1.0f)}});
    CHECK(small.size() == 16u);
    CHECK(hex_table_lookup(small, {3, -2}) == glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
    CHECK(hex_pack_color(glm::vec4(1.0f, 0.0f, 0.0f, 1.0f)) == 0xff0000ffu);
}
