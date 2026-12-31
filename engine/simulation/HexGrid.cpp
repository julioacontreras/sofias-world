#include "simulation/HexGrid.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace engine::terrain {
namespace {

constexpr float kSqrt3 = 1.7320508075688772f;

float safe_size(const HexGridDesc& g) { return std::max(g.size, 1e-3f); }

}  // namespace

glm::vec2 hex_axial(const HexGridDesc& g, glm::vec2 world_xz) {
    const glm::vec2 p = (world_xz - g.origin) / safe_size(g);
    if (g.flat) return glm::vec2(2.0f / 3.0f * p.x, (kSqrt3 / 3.0f) * p.y - p.x / 3.0f);
    return glm::vec2((kSqrt3 / 3.0f) * p.x - p.y / 3.0f, 2.0f / 3.0f * p.y);
}

glm::ivec2 hex_cell_at(const HexGridDesc& g, glm::vec2 world_xz) {
    const glm::vec2 a = hex_axial(g, world_xz);
    // Cube rounding: round x = q, z = r, y = -q - r and fix the one that moved most.
    const float x = a.x, z = a.y, y = -x - z;
    float rx = std::round(x), ry = std::round(y), rz = std::round(z);
    const float dx = std::abs(rx - x), dy = std::abs(ry - y), dz = std::abs(rz - z);
    if (dx > dy && dx > dz) {
        rx = -ry - rz;
    } else if (dy <= dz) {
        rz = -rx - ry;
    }
    return glm::ivec2(static_cast<int>(rx), static_cast<int>(rz));
}

glm::vec2 hex_cell_center(const HexGridDesc& g, glm::ivec2 cell) {
    const float q = static_cast<float>(cell.x), r = static_cast<float>(cell.y), s = safe_size(g);
    if (g.flat) return g.origin + s * glm::vec2(1.5f * q, kSqrt3 * (r + 0.5f * q));
    return g.origin + s * glm::vec2(kSqrt3 * (q + 0.5f * r), 1.5f * r);
}

float hex_border_distance(const HexGridDesc& g, glm::vec2 world_xz) {
    const glm::vec2 p = world_xz - hex_cell_center(g, hex_cell_at(g, world_xz));
    const float apothem = safe_size(g) * kSqrt3 * 0.5f;
    float m = 0.0f;
    if (g.flat) {
        m = std::max({std::abs(p.y), std::abs(0.5f * kSqrt3 * p.x + 0.5f * p.y), std::abs(0.5f * kSqrt3 * p.x - 0.5f * p.y)});
    } else {
        m = std::max({std::abs(p.x), std::abs(0.5f * p.x + 0.5f * kSqrt3 * p.y), std::abs(-0.5f * p.x + 0.5f * kSqrt3 * p.y)});
    }
    return std::max(apothem - m, 0.0f);
}

std::uint32_t hex_key(glm::ivec2 cell) {
    const auto q = static_cast<std::uint32_t>(cell.x + 32768) & 0xffffu;
    const auto r = static_cast<std::uint32_t>(cell.y + 32768) & 0xffffu;
    return (q << 16) | r;
}

std::uint32_t hex_hash(std::uint32_t h) {
    // lowbias32 (Chris Wellons): every input bit moves every output bit.
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}

std::uint32_t hex_pack_color(const glm::vec4& rgba) {
    const glm::vec4 c = glm::clamp(rgba, 0.0f, 1.0f) * 255.0f + 0.5f;
    return static_cast<std::uint32_t>(c.r) | (static_cast<std::uint32_t>(c.g) << 8) |
           (static_cast<std::uint32_t>(c.b) << 16) | (static_cast<std::uint32_t>(c.a) << 24);
}

HexCellTable build_hex_cell_table(const std::unordered_map<std::uint32_t, glm::vec4>& cells) {
    HexCellTable table;
    if (cells.empty()) return table;
    const std::size_t capacity = std::max<std::size_t>(16, std::bit_ceil(cells.size() * 2));
    table.assign(capacity, glm::uvec2(kHexEmptyKey, 0u));
    const std::uint32_t mask = static_cast<std::uint32_t>(capacity - 1);
    for (const auto& [key, color] : cells) {
        std::uint32_t slot = hex_hash(key) & mask;
        while (table[slot].x != kHexEmptyKey) slot = (slot + 1) & mask;
        table[slot] = glm::uvec2(key, hex_pack_color(color));
    }
    return table;
}

glm::vec4 hex_table_lookup(const HexCellTable& table, glm::ivec2 cell) {
    if (table.empty()) return glm::vec4(0.0f);
    const std::uint32_t key = hex_key(cell);
    const std::uint32_t mask = static_cast<std::uint32_t>(table.size() - 1);
    std::uint32_t slot = hex_hash(key) & mask;
    for (std::size_t i = 0; i < table.size(); ++i) {
        const glm::uvec2 e = table[slot];
        if (e.x == key) {
            return glm::vec4(static_cast<float>(e.y & 0xffu), static_cast<float>((e.y >> 8) & 0xffu),
                             static_cast<float>((e.y >> 16) & 0xffu), static_cast<float>(e.y >> 24)) /
                   255.0f;
        }
        if (e.x == kHexEmptyKey) break;
        slot = (slot + 1) & mask;
    }
    return glm::vec4(0.0f);
}

}  // namespace engine::terrain
