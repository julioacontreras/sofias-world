#include "simulation/VegetationScatter.h"

#include <algorithm>
#include <cmath>

#include "simulation/TerrainHeightfield.h"

namespace engine::vegetation {
namespace {

float smoothstep(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

std::uint32_t hash(std::uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

std::uint32_t hash3(std::uint32_t a, std::uint32_t b, std::uint32_t c) {
    return hash(a * 0x8da6b343u ^ hash(b * 0xd8163841u ^ hash(c + 0x9e3779b9u)));
}

float unit(std::uint32_t h) { return static_cast<float>(h >> 8) * (1.0f / 16777216.0f); }

// Smooth value noise in [0, 1] (groves and clearings).
float grove_noise(float x, float y, std::uint32_t seed) {
    const float fx = std::floor(x), fy = std::floor(y);
    const auto ix = static_cast<std::uint32_t>(static_cast<std::int32_t>(fx));
    const auto iy = static_cast<std::uint32_t>(static_cast<std::int32_t>(fy));
    auto s = [](float t) { return t * t * (3.0f - 2.0f * t); };
    const float tx = s(x - fx), ty = s(y - fy);
    const float a = unit(hash3(ix, iy, seed)), b = unit(hash3(ix + 1, iy, seed));
    const float c = unit(hash3(ix, iy + 1, seed)), d = unit(hash3(ix + 1, iy + 1, seed));
    const float top = a + (b - a) * tx, bottom = c + (d - c) * tx;
    return top + (bottom - top) * ty;
}

}  // namespace

std::uint32_t surface_from_name(std::string_view name) {
    if (name == "grass") return kGrass;
    if (name == "dirt") return kDirt;
    if (name == "rock") return kRock;
    if (name == "snow") return kSnow;
    return 0;
}

const char* surface_name(std::uint32_t bit) {
    switch (bit) {
        case kGrass: return "grass";
        case kDirt: return "dirt";
        case kRock: return "rock";
        case kSnow: return "snow";
        default: return "?";
    }
}

float SurfaceWeights::of(std::uint32_t mask) const {
    float s = 0.0f;
    if (mask & kGrass) s += grass;
    if (mask & kDirt) s += dirt;
    if (mask & kRock) s += rock;
    if (mask & kSnow) s += snow;
    return s;
}

SurfaceWeights surface_weights(const terrain::TerrainMaterial& m, float h, const glm::vec3& normal, float min_height,
                               float max_height, float vertical_scale) {
    // shaders/terrain.slang (terrainLayerWeights) with its noise terms at 0 and the large-scale
    // occlusion at 1; TerrainRenderer::prepare packs the same uniforms.
    const float height = std::max(vertical_scale, 1.0f);
    const float slope_cos = normal.y;
    const float h01 = std::clamp((h - min_height) / std::max(max_height - min_height, 1.0f), 0.0f, 1.0f);
    const float rock_angle = glm::radians(std::clamp(m.rock_slope, 5.0f, 85.0f));
    const float rock_blend = std::sin(rock_angle) * glm::radians(std::clamp(m.rock_blend, 0.5f, 30.0f)) * 0.5f;
    const float rock_cos = std::cos(rock_angle) + 0.1f * smoothstep(0.5f, 0.9f, h01);
    const float rock = 1.0f - smoothstep(rock_cos - rock_blend, rock_cos + rock_blend, slope_cos);
    const float snow_line = m.snow_height * height;
    const float snow_width = std::max(m.snow_blend * height, 0.5f);
    const float snow = smoothstep(snow_line - snow_width, snow_line + snow_width, h) * smoothstep(0.62f, 0.8f, slope_cos);
    const float amount = std::clamp(m.dirt_amount, 0.0f, 1.0f);
    float dirt = smoothstep(1.0f - amount, 1.25f - amount, 0.5f);
    dirt = std::max(dirt, (1.0f - smoothstep(rock_cos + 0.01f, rock_cos + 0.05f, slope_cos)) * 0.55f);
    if (m.beach_height > 0.0f) dirt = std::max(dirt, 1.0f - smoothstep(m.beach_height - 0.8f, m.beach_height + 0.8f, h));
    SurfaceWeights w;
    w.snow = snow;
    w.rock = rock * (1.0f - snow);
    w.dirt = dirt * (1.0f - w.snow - w.rock);
    w.grass = 1.0f - w.dirt - w.rock - w.snow;
    return w;
}

bool layer_allows(const ModelLayer& layer, const Site& site, const WaterLine& water) {
    const float slope = glm::degrees(std::acos(std::clamp(site.normal.y, -1.0f, 1.0f)));
    if (slope < layer.slope.x || slope > layer.slope.y) return false;
    if (site.height < layer.height.x || site.height > layer.height.y) return false;
    if (water.has_sea && site.world_height < water.sea_level + layer.water_margin) return false;
    if (water.beach_height > 0.0f && site.height < water.beach_height + layer.water_margin) return false;
    // The allowed layers must cover most of the ground there.
    return site.surfaces.of(layer.surfaces) >= 0.5f;
}

float cell_size(const ModelLayer& layer) {
    if (layer.spacing > 0.0f) return std::max(layer.spacing, 0.25f);
    if (layer.density <= 0.0f) return 0.0f;
    return std::max(1.0f / std::sqrt(layer.density), 0.25f);
}

namespace {

LayerResult scatter_grid(const ScatterInput& in, const ModelLayer& layer, std::uint32_t layer_index) {
    LayerResult r;
    const terrain::TerrainHeightfield* t = in.heights;
    const float cluster = std::clamp(layer.cluster, 0.0f, 1.0f);
    float c = cell_size(layer);
    if (t == nullptr || c <= 0.0f || layer.density <= 0.0f) return r;
    // Groves need room above the mean density: with clustering, candidates are 1 + cluster times
    // denser (keep <= 1 / (1 + cluster)), so a grove can hold up to (1 + cluster) x the density.
    if (layer.spacing <= 0.0f && cluster > 0.0f) c = std::max(c / std::sqrt(1.0f + cluster), 0.25f);
    const auto cells = static_cast<std::uint32_t>(std::ceil(t->size / c));
    const float keep = std::min(layer.density * c * c, 1.0f);
    const float cluster_size = std::max(layer.cluster_size, 1.0f);
    const std::uint32_t seed = hash3(in.seed, layer.seed, layer_index + 1u);
    const float vertical_scale = t->shape.height;
    const float align = std::clamp(layer.align, 0.0f, 1.0f);
    const float scale_lo = std::min(layer.scale.x, layer.scale.y), scale_hi = std::max(layer.scale.x, layer.scale.y);
    // A rough reservation: the share of cells kept before the rules.
    r.instances.reserve(std::min<std::size_t>(static_cast<std::size_t>(static_cast<double>(cells) * cells * keep * 0.6) + 16,
                                              kMaxInstancesPerLayer));
    for (std::uint32_t j = 0; j < cells; ++j) {
        for (std::uint32_t i = 0; i < cells; ++i) {
            ++r.candidates;
            const std::uint32_t h0 = hash3(i, j, seed);
            const float x = (static_cast<float>(i) + 0.1f + 0.8f * unit(hash(h0 ^ 0x1u))) * c;
            const float z = (static_cast<float>(j) + 0.1f + 0.8f * unit(hash(h0 ^ 0x2u))) * c;
            if (x > t->size || z > t->size) continue;
            float p = keep;
            if (cluster > 0.0f) {
                const float g = grove_noise(x / cluster_size, z / cluster_size, seed ^ 0x5bd1e995u) * 0.7f +
                                grove_noise(x / (cluster_size * 0.37f), z / (cluster_size * 0.37f), seed ^ 0x27d4eb2fu) * 0.3f;
                p *= 1.0f + cluster * (2.0f * smoothstep(0.32f, 0.68f, g) - 1.0f);
            }
            if (in.mask != nullptr) p *= in.mask->sample(x, z, t->size);
            if (unit(h0) >= p) continue;
            if (t->hole_at(x, z)) continue;  // terrain holes: no ground
            Site s;
            s.height = t->height_at(x, z);
            s.world_height = in.origin.y + s.height;
            s.normal = t->normal_at(x, z);
            s.surfaces = surface_weights(in.material, s.height, s.normal, t->min_height, t->max_height, vertical_scale);
            if (!layer_allows(layer, s, in.water)) continue;
            if (r.instances.size() >= kMaxInstancesPerLayer) {
                r.truncated = true;
                continue;
            }
            Instance inst;
            inst.scale = scale_lo + (scale_hi - scale_lo) * unit(hash(h0 ^ 0x3u));
            inst.yaw = unit(hash(h0 ^ 0x4u)) * 6.2831853f;
            const glm::vec3 up = glm::normalize(glm::mix(glm::vec3(0.0f, 1.0f, 0.0f), s.normal, align));
            inst.tilt_x = up.x / std::max(up.y, 0.2f);
            inst.tilt_z = up.z / std::max(up.y, 0.2f);
            inst.position = in.origin + glm::vec3(x, s.height - layer.sink * inst.scale, z);
            inst.seed = hash(h0 ^ 0x5u);
            r.instances.push_back(inst);
        }
    }
    return r;
}

// ---- Poisson disk scatter ---------------------------------------------------------------------

// Bridson's dart throwing ("Fast Poisson disk sampling in arbitrary dimensions", 2007) over the
// square [0, size]^2: a background grid of r / sqrt(2) cells holds at most one point each; each
// active point throws `kTries` darts in the annulus [r, 2r] around it. Deterministic (a counter
// hash, not a random device). Points are returned in generation order.
std::vector<glm::vec2> bridson(float size, float r, std::uint32_t seed) {
    constexpr std::uint32_t kTries = 20;
    std::vector<glm::vec2> points;
    if (!(size > 0.0f) || !(r > 0.0f)) return points;
    const float cell = r / std::sqrt(2.0f);
    const auto n = static_cast<std::int32_t>(std::ceil(size / cell));
    std::vector<std::uint32_t> grid(static_cast<std::size_t>(n) * static_cast<std::size_t>(n), ~0u);
    std::vector<std::uint32_t> active;
    std::uint32_t counter = 0;
    auto next = [&] { return unit(hash3(counter++, seed, 0x2545f491u)); };
    const float r2 = r * r;
    auto fits = [&](const glm::vec2& p) {
        if (p.x < 0.0f || p.y < 0.0f || p.x >= size || p.y >= size) return false;
        const auto cx = static_cast<std::int32_t>(p.x / cell), cy = static_cast<std::int32_t>(p.y / cell);
        for (std::int32_t y = std::max(cy - 2, 0); y <= std::min(cy + 2, n - 1); ++y) {
            for (std::int32_t x = std::max(cx - 2, 0); x <= std::min(cx + 2, n - 1); ++x) {
                const std::uint32_t q = grid[static_cast<std::size_t>(y) * static_cast<std::size_t>(n) + static_cast<std::size_t>(x)];
                if (q == ~0u) continue;
                const glm::vec2 d = points[q] - p;
                if (glm::dot(d, d) < r2) return false;
            }
        }
        return true;
    };
    auto insert = [&](const glm::vec2& p) {
        const auto cx = static_cast<std::int32_t>(p.x / cell), cy = static_cast<std::int32_t>(p.y / cell);
        grid[static_cast<std::size_t>(cy) * static_cast<std::size_t>(n) + static_cast<std::size_t>(cx)] =
            static_cast<std::uint32_t>(points.size());
        active.push_back(static_cast<std::uint32_t>(points.size()));
        points.push_back(p);
    };
    insert(glm::vec2(next() * size, next() * size));
    while (!active.empty()) {
        const std::size_t slot = std::min(static_cast<std::size_t>(next() * static_cast<float>(active.size())), active.size() - 1);
        const glm::vec2 base = points[active[slot]];
        bool placed = false;
        for (std::uint32_t t = 0; t < kTries; ++t) {
            // Uniform in the annulus's area.
            const float a = next() * 6.2831853f;
            const float d = r * std::sqrt(1.0f + 3.0f * next());
            const glm::vec2 p = base + d * glm::vec2(std::cos(a), std::sin(a));
            if (fits(p)) {
                insert(p);
                placed = true;
                break;
            }
        }
        if (!placed) {
            active[slot] = active.back();
            active.pop_back();
        }
    }
    return points;
}

// Largest number of Poisson candidates generated for one layer on one terrain (memory and time
// bound: the background grid is about twice this many cells). A larger request widens the
// radius (logged by the caller through `widened`).
inline constexpr double kMaxPoissonCandidates = 4.0e6;

LayerResult scatter_poisson(const ScatterInput& in, const ModelLayer& layer, std::uint32_t layer_index) {
    LayerResult r;
    const terrain::TerrainHeightfield* t = in.heights;
    if (t == nullptr || layer.density <= 0.0f) return r;
    float radius = poisson_radius(layer);
    float keep = poisson_keep(layer);
    const double expected = static_cast<double>(kPoissonPacking) * t->size * t->size / (static_cast<double>(radius) * radius);
    if (expected > kMaxPoissonCandidates) {
        const float widen = static_cast<float>(std::sqrt(expected / kMaxPoissonCandidates));
        radius *= widen;
        keep = std::min(keep * widen * widen, 1.0f);  // the same density from fewer candidates
    }
    const float cluster = std::clamp(layer.cluster, 0.0f, 1.0f);
    const float cluster_size = std::max(layer.cluster_size, 1.0f);
    const std::uint32_t seed = hash3(in.seed, layer.seed, layer_index + 1u);
    const float vertical_scale = t->shape.height;
    const std::vector<glm::vec2> points = bridson(t->size, radius, seed ^ 0x68e31da4u);
    r.candidates = points.size();
    for (const glm::vec2& pt : points) {
        const float x = pt.x, z = pt.y;
        // The candidate's own hash: from its position (millimetres), so it does not depend on order.
        const std::uint32_t h0 = hash3(static_cast<std::uint32_t>(static_cast<std::int32_t>(x * 1000.0f)),
                                       static_cast<std::uint32_t>(static_cast<std::int32_t>(z * 1000.0f)), seed);
        float p = keep;
        if (cluster > 0.0f) p *= 1.0f + cluster * (2.0f * smoothstep(0.32f, 0.68f, grove_value(x, z, cluster_size, seed)) - 1.0f);
        if (in.mask != nullptr) p *= in.mask->sample(x, z, t->size);
        if (unit(h0) >= p) continue;
        if (t->hole_at(x, z)) continue;
        Site s;
        s.height = t->height_at(x, z);
        s.world_height = in.origin.y + s.height;
        s.normal = t->normal_at(x, z);
        s.surfaces = surface_weights(in.material, s.height, s.normal, t->min_height, t->max_height, vertical_scale);
        if (!layer_allows(layer, s, in.water)) continue;
        const glm::vec3 ground = in.origin + glm::vec3(x, s.height, z);
        if (in.exclusion != nullptr && in.exclusion->blocked(ground, layer.clearance, in.exclusion_group)) continue;
        if (r.instances.size() >= kMaxInstancesPerLayer) {
            r.truncated = true;
            continue;
        }
        r.instances.push_back(make_instance(layer, h0, ground, s.normal));
        if (in.exclusion != nullptr) in.exclusion->add(ground, layer.clearance, in.exclusion_group);
    }
    return r;
}

}  // namespace

float PlacementMask::sample(float x, float z, float size) const {
    if (!valid() || !(size > 0.0f)) return 1.0f;
    const float fx = std::clamp(x / size, 0.0f, 1.0f) * static_cast<float>(width - 1);
    const float fz = std::clamp(z / size, 0.0f, 1.0f) * static_cast<float>(depth - 1);
    const auto i0 = std::min(static_cast<std::uint32_t>(fx), width - 2);
    const auto j0 = std::min(static_cast<std::uint32_t>(fz), depth - 2);
    const float tx = fx - static_cast<float>(i0), tz = fz - static_cast<float>(j0);
    auto at = [&](std::uint32_t i, std::uint32_t j) { return values[std::size_t(j) * width + i]; };
    const float a = at(i0, j0) + (at(i0 + 1, j0) - at(i0, j0)) * tx;
    const float b = at(i0, j0 + 1) + (at(i0 + 1, j0 + 1) - at(i0, j0 + 1)) * tx;
    return std::clamp(a + (b - a) * tz, 0.0f, 1.0f);
}

std::uint32_t scatter_hash(std::uint32_t x) { return hash(x); }
std::uint32_t scatter_hash3(std::uint32_t a, std::uint32_t b, std::uint32_t c) { return hash3(a, b, c); }
float scatter_unit(std::uint32_t h) { return unit(h); }

float grove_value(float x, float z, float cluster_size, std::uint32_t seed) {
    return grove_noise(x / cluster_size, z / cluster_size, seed ^ 0x5bd1e995u) * 0.7f +
           grove_noise(x / (cluster_size * 0.37f), z / (cluster_size * 0.37f), seed ^ 0x27d4eb2fu) * 0.3f;
}

float poisson_radius(const ModelLayer& layer) {
    if (layer.spacing > 0.0f) return std::max(layer.spacing, 0.25f);
    if (layer.density <= 0.0f) return 0.0f;
    const float candidates = layer.density * (1.0f + std::clamp(layer.cluster, 0.0f, 1.0f));
    return std::max(std::sqrt(kPoissonPacking / candidates), 0.25f);
}

float poisson_keep(const ModelLayer& layer) {
    const float r = poisson_radius(layer);
    if (!(r > 0.0f)) return 0.0f;
    return std::min(layer.density * r * r / kPoissonPacking, 1.0f);
}

Instance make_instance(const ModelLayer& layer, std::uint32_t h, const glm::vec3& ground, const glm::vec3& normal) {
    const float scale_lo = std::min(layer.scale.x, layer.scale.y), scale_hi = std::max(layer.scale.x, layer.scale.y);
    const float align = std::clamp(layer.align, 0.0f, 1.0f);
    Instance inst;
    inst.scale = scale_lo + (scale_hi - scale_lo) * unit(hash(h ^ 0x3u));
    inst.yaw = unit(hash(h ^ 0x4u)) * 6.2831853f;
    const glm::vec3 up = glm::normalize(glm::mix(glm::vec3(0.0f, 1.0f, 0.0f), normal, align));
    inst.tilt_x = up.x / std::max(up.y, 0.2f);
    inst.tilt_z = up.z / std::max(up.y, 0.2f);
    inst.position = ground - glm::vec3(0.0f, layer.sink * inst.scale, 0.0f);
    inst.seed = hash(h ^ 0x5u);
    return inst;
}

ExclusionGrid::ExclusionGrid(float max_clearance)
    : cell_(std::max(2.0f * max_clearance, 0.5f)), max_clearance_(max_clearance), active_(max_clearance > 0.0f) {}

glm::ivec3 ExclusionGrid::cell_of(const glm::vec3& p) const {
    return glm::ivec3(static_cast<int>(std::floor(p.x / cell_)), static_cast<int>(std::floor(p.y / cell_)),
                      static_cast<int>(std::floor(p.z / cell_)));
}

std::uint64_t ExclusionGrid::key(const glm::ivec3& c) const {
    // 21 bits per axis (about +-1M cells).
    auto b = [](int v) { return static_cast<std::uint64_t>(static_cast<std::uint32_t>(v) & 0x1FFFFFu); };
    return b(c.x) | (b(c.y) << 21) | (b(c.z) << 42);
}

bool ExclusionGrid::blocked(const glm::vec3& p, float clearance, std::uint32_t group) const {
    if (!active_) return false;
    const glm::ivec3 c = cell_of(p);
    for (int z = -1; z <= 1; ++z) {
        for (int y = -1; y <= 1; ++y) {
            for (int x = -1; x <= 1; ++x) {
                auto it = cells_.find(key(c + glm::ivec3(x, y, z)));
                if (it == cells_.end()) continue;
                for (const Entry& e : it->second) {
                    if (e.group == group) continue;
                    const float reach = clearance + e.clearance;
                    if (!(reach > 0.0f)) continue;
                    const glm::vec3 d = e.p - p;
                    if (glm::dot(d, d) < reach * reach) return true;
                }
            }
        }
    }
    return false;
}

void ExclusionGrid::add(const glm::vec3& p, float clearance, std::uint32_t group) {
    if (!active_) return;
    cells_[key(cell_of(p))].push_back({p, std::min(clearance, max_clearance_), group});
    ++count_;
}

LayerResult scatter_layer(const ScatterInput& in, const ModelLayer& layer, std::uint32_t layer_index) {
    if (layer.script_mask && (in.mask == nullptr || !in.mask->valid())) return {};  // waits for its mask
    return in.distribution == Distribution::Poisson ? scatter_poisson(in, layer, layer_index)
                                                    : scatter_grid(in, layer, layer_index);
}

}  // namespace engine::vegetation
