#pragma once

// A hexagonal grid drawn on the terrain (README "Hex grid overlay"): glowing lines along the
// cell borders and a fill color per cell, computed in the terrain's shader (no geometry), so it
// follows the ground. Plain data and math shared by the scene format (`terrain.hex_grid`), Lua
// (terrain.set_grid, set_cell, cell_at, cell_center), the session and the renderer. No GPU,
// Lua or JSON types.
//
// Cells use axial coordinates (q, r) (redblobgames.com/grids/hexagons). `size` is the radius
// from a cell's centre to its corners; cell (0, 0) is centred on `origin` (world x, z).
//   pointy (corners toward +z and -z): x = size * sqrt(3) * (q + r / 2),  z = size * 3/2 * r
//   flat   (corners toward +x and -x): x = size * 3/2 * q,  z = size * sqrt(3) * (r + q / 2)
//
// Filled cells reach the GPU as an open-addressing hash table (HexCellTable): a power-of-two
// array of (key, color) pairs, linear probing, at most half full, so a pixel finds its cell in
// a few reads. include/terrain_hexgrid.slang has the same key and hash.

#include <cstdint>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

namespace engine::terrain {

struct HexGridDesc {
    bool enabled = false;
    float size = 5.0f;        // m, centre to corner (0.25..1000)
    float width = 0.3f;       // m, line width (0..size)
    glm::vec3 color{1.0f};    // linear rgb of the lines
    float glow = 1.0f;        // line brightness: 1 = a white surface in the scene's light; > 1 blooms (0..100)
    float opacity = 1.0f;     // lines over the ground (0..1)
    bool flat = false;        // false = pointy (corners toward +-z), true = flat (corners toward +-x)
    glm::vec2 origin{0.0f};   // world x, z of the centre of cell (0, 0)

    bool operator==(const HexGridDesc&) const = default;
};

// Cell coordinates are limited so that a cell packs into 32 bits (16 bits each).
inline constexpr int kHexCoordLimit = 30000;
// Filled cells per terrain at most.
inline constexpr std::size_t kMaxHexCells = 4096;
// The empty slot of HexCellTable (no cell packs to it within kHexCoordLimit).
inline constexpr std::uint32_t kHexEmptyKey = 0xffffffffu;

// Fractional axial coordinates of a world point (x, z).
glm::vec2 hex_axial(const HexGridDesc& g, glm::vec2 world_xz);
// The cell holding a world point (cube rounding).
glm::ivec2 hex_cell_at(const HexGridDesc& g, glm::vec2 world_xz);
// World x, z of a cell's centre.
glm::vec2 hex_cell_center(const HexGridDesc& g, glm::ivec2 cell);
// Distance from a world point to the border of the cell that holds it (m; 0 on the border).
float hex_border_distance(const HexGridDesc& g, glm::vec2 world_xz);

// 32-bit key of a cell (|q|, |r| <= kHexCoordLimit) and the slot hash the shader uses too.
std::uint32_t hex_key(glm::ivec2 cell);
std::uint32_t hex_hash(std::uint32_t key);
// Linear rgba 0..1 -> RGBA8 (r in the low byte).
std::uint32_t hex_pack_color(const glm::vec4& rgba);

// The GPU table: pairs (key, packed color); size a power of two (0 = no filled cell).
using HexCellTable = std::vector<glm::uvec2>;
HexCellTable build_hex_cell_table(const std::unordered_map<std::uint32_t, glm::vec4>& cells);
// Looks a cell up in a table built above (tests; the shader does the same). Alpha 0 = absent.
glm::vec4 hex_table_lookup(const HexCellTable& table, glm::ivec2 cell);

// A terrain's grid while the scene runs: owned by the session, changed by Lua. `version`
// changes with every change (the session then rebuilds the GPU table).
struct HexGridState {
    HexGridDesc desc;
    std::unordered_map<std::uint32_t, glm::vec4> cells;  // hex_key -> linear rgba
    std::uint64_t version = 0;
};

}  // namespace engine::terrain
