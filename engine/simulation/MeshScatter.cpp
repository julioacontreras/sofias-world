#include "simulation/MeshScatter.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace engine::vegetation {
namespace {

float smoothstep(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Darts thrown per point of the densest packing: random sequential sampling gets close to its
// jamming density with this many (kMeshPacking, measured in tests/simulation/MeshScatterTests.cpp).
constexpr double kDartsPerPoint = 8.0;
// Largest number of Poisson points generated for one layer on one model (time and memory bound);
// a larger request widens the radius and keeps more of the points instead.
constexpr double kMaxPoints = 2.0e6;

struct Grid3 {
    float cell = 1.0f;
    std::unordered_map<std::uint64_t, std::uint32_t> head;  // cell -> first point
    std::vector<std::uint32_t> next;                         // point -> next point in its cell
    static std::uint64_t key(const glm::ivec3& c) {
        auto b = [](int v) { return static_cast<std::uint64_t>(static_cast<std::uint32_t>(v) & 0x1FFFFFu); };
        return b(c.x) | (b(c.y) << 21) | (b(c.z) << 42);
    }
    glm::ivec3 cell_of(const glm::vec3& p) const {
        return glm::ivec3(static_cast<int>(std::floor(p.x / cell)), static_cast<int>(std::floor(p.y / cell)),
                          static_cast<int>(std::floor(p.z / cell)));
    }
};

}  // namespace

MeshTriangles prepare_triangles(std::span<const glm::vec3> positions, std::span<const std::uint32_t> indices) {
    MeshTriangles out;
    const std::size_t count = indices.size() / 3;
    out.normals.resize(count, glm::vec3(0.0f));
    out.areas.resize(count, 0.0f);
    out.heights.resize(count, glm::vec2(0.0f));
    for (std::size_t t = 0; t < count; ++t) {
        const std::uint32_t i0 = indices[3 * t], i1 = indices[3 * t + 1], i2 = indices[3 * t + 2];
        if (i0 >= positions.size() || i1 >= positions.size() || i2 >= positions.size()) continue;
        const glm::vec3 a = positions[i0], b = positions[i1], c = positions[i2];
        const glm::vec3 cr = glm::cross(b - a, c - a);
        const float len = glm::length(cr);
        if (!(len > 1.0e-10f)) continue;
        out.normals[t] = cr / len;
        out.areas[t] = 0.5f * len;
        out.heights[t] = glm::vec2(std::min({a.y, b.y, c.y}), std::max({a.y, b.y, c.y}));
    }
    return out;
}

float mesh_poisson_radius(const ModelLayer& layer) {
    if (layer.spacing > 0.0f) return std::max(layer.spacing, 0.25f);
    if (layer.density <= 0.0f) return 0.0f;
    const float candidates = layer.density * (1.0f + std::clamp(layer.cluster, 0.0f, 1.0f));
    return std::max(std::sqrt(kMeshPacking / candidates), 0.25f);
}

MeshScatterResult scatter_on_mesh(const MeshScatterInput& in, const ModelLayer& layer, std::uint32_t layer_index) {
    MeshScatterResult r;
    if (layer.density <= 0.0f || in.indices.size() < 3) return r;
    const float slope_lo = std::min(layer.slope.x, layer.slope.y), slope_hi = std::max(layer.slope.x, layer.slope.y);
    // 1. The triangles the layer may grow on, weighted by area (a cumulative table). The slope
    // test compares the normal's y with the cosines of the range.
    MeshTriangles own;
    const MeshTriangles& tdata = in.triangles != nullptr ? *in.triangles : (own = prepare_triangles(in.positions, in.indices));
    const float cos_lo = std::cos(glm::radians(std::clamp(slope_lo, 0.0f, 180.0f)));
    const float cos_hi = std::cos(glm::radians(std::clamp(slope_hi, 0.0f, 180.0f)));
    std::vector<std::uint32_t> tris;
    std::vector<double> cumulative;
    const std::size_t count = tdata.areas.size();
    double area = 0.0;
    for (std::size_t t = 0; t < count; ++t) {
        const float a = tdata.areas[t];
        if (!(a > 0.0f)) continue;
        const float ny = tdata.normals[t].y;
        if (ny > cos_lo || ny < cos_hi) continue;
        // Whole triangles outside the height range are skipped here; partial ones per point below.
        if (tdata.heights[t].y < layer.height.x || tdata.heights[t].x > layer.height.y) continue;
        area += static_cast<double>(a);
        tris.push_back(static_cast<std::uint32_t>(t));
        cumulative.push_back(area);
    }
    r.area = area;
    if (tris.empty() || !(area > 0.0)) return r;

    // 2. Random sequential Poisson disk sampling over that surface.
    float radius = mesh_poisson_radius(layer);
    float keep = std::min(layer.density * radius * radius / kMeshPacking, 1.0f);
    const double expected = static_cast<double>(kMeshPacking) * area / (static_cast<double>(radius) * radius);
    if (expected > kMaxPoints) {
        const float widen = static_cast<float>(std::sqrt(expected / kMaxPoints));
        radius *= widen;
        keep = std::min(keep * widen * widen, 1.0f);
    }
    const auto darts = static_cast<std::uint64_t>(
        std::ceil(kDartsPerPoint * static_cast<double>(kMeshPacking) * area / (static_cast<double>(radius) * radius)));
    const std::uint32_t seed = scatter_hash3(in.seed, layer.seed, layer_index + 0x51u);
    Grid3 grid;
    grid.cell = radius;
    grid.head.reserve(static_cast<std::size_t>(std::min<double>(expected, kMaxPoints)) + 16);
    struct Point {
        glm::vec3 p;
        std::uint32_t tri;  // index into `tris`
    };
    std::vector<Point> points;
    points.reserve(static_cast<std::size_t>(std::min<double>(expected, kMaxPoints)) + 16);
    const float r2 = radius * radius;
    for (std::uint64_t d = 0; d < darts; ++d) {
        const auto lo = static_cast<std::uint32_t>(d), hi = static_cast<std::uint32_t>(d >> 32);
        const std::uint32_t h = scatter_hash3(lo, hi ^ seed, seed);
        // Triangle by area, then a uniform point in it.
        const double u = (static_cast<double>(h) + 0.5) / 4294967296.0 * area;
        const std::size_t k = std::min<std::size_t>(
            static_cast<std::size_t>(std::upper_bound(cumulative.begin(), cumulative.end(), u) - cumulative.begin()),
            tris.size() - 1);
        const std::uint32_t t = tris[k];
        const glm::vec3 a = in.positions[in.indices[3 * t]], b = in.positions[in.indices[3 * t + 1]],
                        c = in.positions[in.indices[3 * t + 2]];
        const float s1 = std::sqrt(scatter_unit(scatter_hash(h ^ 0xa5a5a5a5u)));
        const float s2 = scatter_unit(scatter_hash(h ^ 0x3c3c3c3cu));
        const glm::vec3 p = a * (1.0f - s1) + b * (s1 * (1.0f - s2)) + c * (s1 * s2);
        const glm::ivec3 cell = grid.cell_of(p);
        bool free = true;
        for (int z = -1; z <= 1 && free; ++z) {
            for (int y = -1; y <= 1 && free; ++y) {
                for (int x = -1; x <= 1 && free; ++x) {
                    auto it = grid.head.find(Grid3::key(cell + glm::ivec3(x, y, z)));
                    if (it == grid.head.end()) continue;
                    for (std::uint32_t q = it->second; q != ~0u; q = grid.next[q]) {
                        const glm::vec3 dd = points[q].p - p;
                        if (glm::dot(dd, dd) < r2) {
                            free = false;
                            break;
                        }
                    }
                }
            }
        }
        if (!free) continue;
        const auto id = static_cast<std::uint32_t>(points.size());
        points.push_back({p, static_cast<std::uint32_t>(k)});
        auto [it, inserted] = grid.head.try_emplace(Grid3::key(cell), id);
        grid.next.push_back(inserted ? ~0u : it->second);
        if (!inserted) it->second = id;
    }
    r.darts = darts;
    r.accepted = points.size();

    // 3. Keep probability, groves, rules, clearance between layers.
    const float cluster = std::clamp(layer.cluster, 0.0f, 1.0f);
    const float cluster_size = std::max(layer.cluster_size, 1.0f);
    for (const Point& pt : points) {
        const glm::vec3& p = pt.p;
        const std::uint32_t h0 = scatter_hash3(static_cast<std::uint32_t>(static_cast<std::int32_t>(p.x * 1000.0f)),
                                               static_cast<std::uint32_t>(static_cast<std::int32_t>(p.z * 1000.0f)),
                                               seed ^ static_cast<std::uint32_t>(static_cast<std::int32_t>(p.y * 1000.0f)));
        float prob = keep;
        if (cluster > 0.0f) {
            prob *= 1.0f + cluster * (2.0f * smoothstep(0.32f, 0.68f, grove_value(p.x, p.z, cluster_size, seed)) - 1.0f);
        }
        if (scatter_unit(h0) >= prob) continue;
        if (p.y < layer.height.x || p.y > layer.height.y) continue;
        if (in.water.has_sea && p.y < in.water.sea_level + layer.water_margin) continue;
        if (in.buried && in.buried(p)) continue;
        if (in.exclusion != nullptr && in.exclusion->blocked(p, layer.clearance, in.exclusion_group)) continue;
        if (in.blocked_by != nullptr && in.blocked_by->blocked(p, layer.clearance, in.exclusion_group)) continue;
        if (r.instances.size() >= kMaxInstancesPerLayer) {
            r.truncated = true;
            continue;
        }
        r.instances.push_back(make_instance(layer, h0, p, tdata.normals[tris[pt.tri]]));
        if (in.exclusion != nullptr) in.exclusion->add(p, layer.clearance, in.exclusion_group);
    }
    return r;
}

}  // namespace engine::vegetation
