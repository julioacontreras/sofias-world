// Hex grid overlay on the terrain (README "Hex grid overlay"): lines along the borders of
// hexagonal cells and a fill color per cell, from the world position of each pixel (no
// geometry: the grid follows the ground). The math matches simulation/HexGrid.cpp: axial cells
// (q, r), `size` from a cell's centre to its corners, cell (0, 0) centred on hexOrigin;
// pointy cells have corners toward +-z, flat cells toward +-x.
//
// Filled cells: storage slot 11 (t11, space1), an open-addressing hash table of uint2
// (key, RGBA8 color) with linear probing; the key and hash are hex_key / hex_hash.
// Needs include/terrain_common.slang (TerrainUniforms) first.
#pragma once

[[vk::binding(75)]] StructuredBuffer<uint2> hexCells : register(t11, space1);

static const float kHexSqrt3 = 1.7320508075688772;
static const uint kHexEmptyKey = 0xffffffffu;

bool hexGridOn() { return (uint(terrain.hex1.w) & 1u) != 0u; }
bool hexGridFlat() { return (uint(terrain.hex1.w) & 2u) != 0u; }

struct HexCell
{
    int2 cell;      // axial q, r
    float border;   // distance to the cell's border (m)
};

HexCell hexCellAt(float2 worldXZ)
{
    float s = terrain.hex0.x;
    bool flat = hexGridFlat();
    float2 p = (worldXZ - terrain.hexOrigin.xy) / s;
    float2 a = flat ? float2(2.0 / 3.0 * p.x, kHexSqrt3 / 3.0 * p.y - p.x / 3.0)
                    : float2(kHexSqrt3 / 3.0 * p.x - p.y / 3.0, 2.0 / 3.0 * p.y);
    // Cube rounding (x = q, z = r, y = -q - r): fix the coordinate that moved most.
    float3 c = float3(a.x, -a.x - a.y, a.y);
    float3 rc = round(c);
    float3 d = abs(rc - c);
    if (d.x > d.y && d.x > d.z)
        rc.x = -rc.y - rc.z;
    else if (d.y <= d.z)
        rc.z = -rc.x - rc.y;
    HexCell h;
    h.cell = int2(rc.xz);
    float q = rc.x, r = rc.z;
    float2 centre = flat ? float2(1.5 * q, kHexSqrt3 * (r + 0.5 * q)) : float2(kHexSqrt3 * (q + 0.5 * r), 1.5 * r);
    float2 l = (p - centre) * s;  // metres from the cell's centre
    float m = flat ? max(abs(l.y), max(abs(0.5 * kHexSqrt3 * l.x + 0.5 * l.y), abs(0.5 * kHexSqrt3 * l.x - 0.5 * l.y)))
                   : max(abs(l.x), max(abs(0.5 * l.x + 0.5 * kHexSqrt3 * l.y), abs(-0.5 * l.x + 0.5 * kHexSqrt3 * l.y)));
    h.border = max(s * kHexSqrt3 * 0.5 - m, 0.0);
    return h;
}

uint hexKey(int2 cell)
{
    return ((uint(cell.x + 32768) & 0xffffu) << 16) | (uint(cell.y + 32768) & 0xffffu);
}

uint hexHash(uint h)
{
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}

// The cell's fill (linear rgb, a = cover); 0 when it has none.
float4 hexCellFill(int2 cell)
{
    uint size = terrain.hexCells.x;
    if (size == 0u)
        return 0.0;
    uint key = hexKey(cell);
    uint mask = size - 1u;
    uint slot = hexHash(key) & mask;
    for (uint i = 0u; i < size; ++i)
    {
        uint2 e = hexCells[slot];
        if (e.x == key)
            return float4(float(e.y & 0xffu), float((e.y >> 8) & 0xffu), float((e.y >> 16) & 0xffu), float(e.y >> 24)) / 255.0;
        if (e.x == kHexEmptyKey)
            break;
        slot = (slot + 1u) & mask;
    }
    return 0.0;
}

// How much of the pixel the grid's lines cover (0..1, times the opacity). Anti-aliased over the
// pixel's footprint; far away, where a line is thinner than a pixel, it keeps its average
// brightness, and where cells shrink to a few pixels the lines fade out (no moire).
float hexLineCover(float border)
{
    float halfWidth = terrain.hex0.y * 0.5;
    float fw = max(fwidth(border), 1e-5);
    float cover = 1.0 - smoothstep(halfWidth - fw, halfWidth + fw, border);
    cover *= saturate(terrain.hex0.y / (2.0 * fw));
    cover *= smoothstep(3.0, 8.0, terrain.hex0.x / fw);
    return cover * terrain.hex0.w;
}
