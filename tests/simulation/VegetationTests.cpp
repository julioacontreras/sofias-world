// Vegetation scatter (Phase 9c): the terrain material layer rules, a layer's placement rules,
// and the scatter itself (deterministic, density, bounds, rules respected, clearance above the
// sea and the beach, clustering).

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

#include "simulation/TerrainHeightfield.h"
#include "simulation/VegetationScatter.h"

using namespace engine;
using namespace engine::vegetation;
using Catch::Approx;

namespace {

// A heightfield built by hand: height(x, z) for local coordinates, `cells` cells of `spacing` m.
template <typename Fn>
terrain::TerrainHeightfield make_heightfield(std::uint32_t cells, float spacing, Fn height) {
    terrain::TerrainHeightfield h;
    h.samples = cells + 1;
    h.spacing = spacing;
    h.size = static_cast<float>(cells) * spacing;
    h.shape.height = 100.0f;
    h.shape.resolution = cells;
    h.shape.size = h.size;
    h.heights.resize(std::size_t{h.samples} * h.samples);
    h.min_height = 1e30f;
    h.max_height = -1e30f;
    for (std::uint32_t j = 0; j < h.samples; ++j) {
        for (std::uint32_t i = 0; i < h.samples; ++i) {
            const float y = height(static_cast<float>(i) * spacing, static_cast<float>(j) * spacing);
            h.heights[std::size_t{j} * h.samples + i] = y;
            h.min_height = std::min(h.min_height, y);
            h.max_height = std::max(h.max_height, y);
        }
    }
    return h;
}

}  // namespace

TEST_CASE("vegetation: terrain layer weights follow the terrain shader's rules", "[vegetation]") {
    terrain::TerrainMaterial m;  // snow above 72% of the height, rock above 34 degrees
    const glm::vec3 flat(0.0f, 1.0f, 0.0f);
    const glm::vec3 steep = glm::normalize(glm::vec3(1.0f, 0.6f, 0.0f));  // about 59 degrees
    SurfaceWeights w = surface_weights(m, 10.0f, flat, 0.0f, 100.0f, 100.0f);
    CHECK(w.grass + w.dirt + w.rock + w.snow == Approx(1.0f));
    CHECK(w.grass > 0.5f);
    w = surface_weights(m, 10.0f, steep, 0.0f, 100.0f, 100.0f);
    CHECK(w.rock > 0.9f);
    w = surface_weights(m, 95.0f, flat, 0.0f, 100.0f, 100.0f);
    CHECK(w.snow > 0.9f);
    m.beach_height = 5.0f;
    w = surface_weights(m, 2.0f, flat, 0.0f, 100.0f, 100.0f);
    CHECK(w.dirt > 0.9f);
    CHECK(w.of(kGrass | kDirt) == Approx(w.grass + w.dirt));
}

TEST_CASE("vegetation: a layer's placement rules", "[vegetation]") {
    ModelLayer l;
    l.slope = {0.0f, 30.0f};
    l.height = {10.0f, 200.0f};
    l.surfaces = kGrass;
    l.water_margin = 1.0f;
    Site s;
    s.height = 50.0f;
    s.world_height = 50.0f;
    s.normal = glm::vec3(0.0f, 1.0f, 0.0f);
    s.surfaces = SurfaceWeights{};
    WaterLine water;
    CHECK(layer_allows(l, s, water));
    Site steep = s;
    steep.normal = glm::normalize(glm::vec3(1.0f, 1.0f, 0.0f));  // 45 degrees
    CHECK_FALSE(layer_allows(l, steep, water));
    Site low = s;
    low.height = 5.0f;
    CHECK_FALSE(layer_allows(l, low, water));
    Site rocky = s;
    rocky.surfaces = {0.2f, 0.0f, 0.8f, 0.0f};
    CHECK_FALSE(layer_allows(l, rocky, water));
    l.surfaces = kGrass | kRock;
    CHECK(layer_allows(l, rocky, water));
    // The sea: world height must clear the sea level by the margin.
    water.has_sea = true;
    water.sea_level = 49.5f;
    CHECK_FALSE(layer_allows(l, s, water));
    water.sea_level = 48.0f;
    CHECK(layer_allows(l, s, water));
    // The beach line (local height).
    water.has_sea = false;
    water.beach_height = 49.5f;
    CHECK_FALSE(layer_allows(l, s, water));

    ModelLayer d;
    d.density = 0.01f;
    CHECK(cell_size(d) == Approx(10.0f));
    d.spacing = 4.0f;
    CHECK(cell_size(d) == 4.0f);
}

TEST_CASE("vegetation: scatter is deterministic, dense as asked and on the ground", "[vegetation]") {
    const terrain::TerrainHeightfield flat = make_heightfield(256, 1.0f, [](float, float) { return 20.0f; });
    ScatterInput in;
    in.heights = &flat;
    in.origin = glm::vec3(-128.0f, 5.0f, -128.0f);
    in.seed = 7;
    ModelLayer l;
    l.density = 0.02f;  // 0.02 / m^2 over 256 x 256 m: about 1311 instances
    l.cluster = 0.0f;
    l.height = {0.0f, 100.0f};
    l.scale = {0.5f, 2.0f};
    l.sink = 0.1f;
    const LayerResult a = scatter_layer(in, l, 0);
    const LayerResult b = scatter_layer(in, l, 0);
    REQUIRE(a.instances.size() == b.instances.size());
    for (std::size_t i = 0; i < a.instances.size(); ++i) {
        CHECK(a.instances[i].position == b.instances[i].position);
        CHECK(a.instances[i].seed == b.instances[i].seed);
    }
    const double expected = 0.02 * 256.0 * 256.0;
    CHECK(static_cast<double>(a.instances.size()) == Approx(expected).epsilon(0.1));
    for (const Instance& inst : a.instances) {
        CHECK(inst.position.x >= -128.0f);
        CHECK(inst.position.x <= 128.0f);
        CHECK(inst.position.z >= -128.0f);
        CHECK(inst.position.z <= 128.0f);
        CHECK(inst.scale >= 0.5f);
        CHECK(inst.scale <= 2.0f);
        CHECK(inst.position.y == Approx(25.0f - 0.1f * inst.scale));  // origin + ground - sink
        CHECK(inst.tilt_x == 0.0f);                                   // flat ground, upright
    }
    // Another layer index or seed scatters differently.
    const LayerResult c = scatter_layer(in, l, 1);
    REQUIRE_FALSE(c.instances.empty());
    CHECK(c.instances.front().position != a.instances.front().position);
}

TEST_CASE("vegetation: scatter respects slope, height, water and clusters", "[vegetation]") {
    // A ramp: flat below x = 100, a 45 degree slope above.
    const terrain::TerrainHeightfield ramp =
        make_heightfield(256, 1.0f, [](float x, float) { return x < 100.0f ? 10.0f : 10.0f + (x - 100.0f); });
    ScatterInput in;
    in.heights = &ramp;
    ModelLayer l;
    l.density = 0.05f;
    l.slope = {0.0f, 25.0f};
    l.surfaces = kAllSurfaces;
    l.cluster = 0.0f;
    LayerResult r = scatter_layer(in, l, 0);
    REQUIRE_FALSE(r.instances.empty());
    for (const Instance& inst : r.instances) CHECK(inst.position.x < 101.5f);

    // Only above 60 m (on the slope) and steep enough.
    l.slope = {30.0f, 60.0f};
    l.height = {60.0f, 1000.0f};
    r = scatter_layer(in, l, 0);
    REQUIRE_FALSE(r.instances.empty());
    for (const Instance& inst : r.instances) CHECK(inst.position.y >= 60.0f - l.sink * inst.scale - 1e-3f);

    // A sea at 50 m keeps everything below 50 + margin bare.
    l.slope = {0.0f, 90.0f};
    l.height = {-1e9f, 1e9f};
    in.water.has_sea = true;
    in.water.sea_level = 50.0f;
    l.water_margin = 2.0f;
    r = scatter_layer(in, l, 0);
    REQUIRE_FALSE(r.instances.empty());
    for (const Instance& inst : r.instances) CHECK(inst.position.y + l.sink * inst.scale >= 52.0f - 1e-3f);

    // Alignment tilts instances on the slope.
    l.align = 1.0f;
    r = scatter_layer(in, l, 0);
    REQUIRE_FALSE(r.instances.empty());
    CHECK(std::abs(r.instances.front().tilt_x) > 0.5f);

    // Clusters: about the same total, less even (more empty cells in clearings).
    const terrain::TerrainHeightfield flat = make_heightfield(512, 1.0f, [](float, float) { return 0.0f; });
    ScatterInput f;
    f.heights = &flat;
    ModelLayer even;
    even.density = 0.01f;
    even.cluster = 0.0f;
    even.height = {-10.0f, 10.0f};
    ModelLayer grove = even;
    grove.cluster = 1.0f;
    grove.cluster_size = 60.0f;
    const auto e = scatter_layer(f, even, 0).instances.size();
    const auto g = scatter_layer(f, grove, 0).instances.size();
    CHECK(static_cast<double>(g) == Approx(static_cast<double>(e)).epsilon(0.35));
    // Count instances per 32 m block: clustering raises the spread between blocks.
    auto spread = [&](const ModelLayer& layer) {
        std::vector<int> blocks(16 * 16, 0);
        for (const Instance& inst : scatter_layer(f, layer, 0).instances) {
            const int bx = std::clamp(static_cast<int>(inst.position.x / 32.0f), 0, 15);
            const int bz = std::clamp(static_cast<int>(inst.position.z / 32.0f), 0, 15);
            ++blocks[static_cast<std::size_t>(bz * 16 + bx)];
        }
        double mean = 0.0, var = 0.0;
        for (int n : blocks) mean += n;
        mean /= blocks.size();
        for (int n : blocks) var += (n - mean) * (n - mean);
        return var / blocks.size();
    };
    CHECK(spread(grove) > 2.0 * spread(even));
}

TEST_CASE("vegetation: surface names", "[vegetation]") {
    CHECK(surface_from_name("grass") == kGrass);
    CHECK(surface_from_name("rock") == kRock);
    CHECK(surface_from_name("lava") == 0u);
    CHECK(std::string(surface_name(kSnow)) == "snow");
}

// ---- Poisson scatter (README "Vegetation", "Poisson scatter") ---------------------------------

namespace {

// Smallest horizontal distance between two instances of a list (brute force on a sorted sweep).
float min_distance_xz(const std::vector<Instance>& v) {
    std::vector<glm::vec2> p;
    for (const Instance& i : v) p.emplace_back(i.position.x, i.position.z);
    std::sort(p.begin(), p.end(), [](const glm::vec2& a, const glm::vec2& b) { return a.x < b.x; });
    float best = 1e30f;
    for (std::size_t i = 0; i < p.size(); ++i) {
        for (std::size_t j = i + 1; j < p.size() && p[j].x - p[i].x < best; ++j) best = std::min(best, glm::length(p[j] - p[i]));
    }
    return best;
}

}  // namespace

TEST_CASE("vegetation: Poisson scatter keeps its radius, its density and is deterministic", "[vegetation]") {
    const terrain::TerrainHeightfield flat = make_heightfield(512, 1.0f, [](float, float) { return 20.0f; });
    ScatterInput in;
    in.heights = &flat;
    in.origin = glm::vec3(-256.0f, 5.0f, -256.0f);
    in.seed = 7;
    in.distribution = Distribution::Poisson;
    ModelLayer l;
    l.cluster = 0.0f;
    l.height = {0.0f, 100.0f};
    l.sink = 0.0f;
    for (float density : {0.004f, 0.02f, 0.1f}) {
        l.density = density;
        const LayerResult a = scatter_layer(in, l, 0);
        const LayerResult b = scatter_layer(in, l, 0);
        REQUIRE(a.instances.size() == b.instances.size());
        for (std::size_t i = 0; i < a.instances.size(); ++i) CHECK(a.instances[i].position == b.instances[i].position);
        const double expected = static_cast<double>(density) * 512.0 * 512.0;
        INFO("density " << density << ": " << a.instances.size() << " instances, expected " << expected
                        << ", candidates " << a.candidates << ", packing "
                        << static_cast<double>(a.candidates) * poisson_radius(l) * poisson_radius(l) / (512.0 * 512.0));
        CHECK(static_cast<double>(a.instances.size()) == Approx(expected).epsilon(0.15));
        // Never closer than the Poisson radius (the grid scatter has pairs almost touching).
        CHECK(min_distance_xz(a.instances) >= poisson_radius(l) - 1e-3f);
        for (const Instance& inst : a.instances) {
            CHECK(inst.position.x >= -256.0f);
            CHECK(inst.position.x <= 256.0f);
            CHECK(inst.position.y == Approx(25.0f));
        }
    }
    // The grid scatter of the same layer: pairs much closer than the Poisson radius.
    l.density = 0.02f;
    in.distribution = Distribution::Grid;
    CHECK(min_distance_xz(scatter_layer(in, l, 0).instances) < 0.5f * poisson_radius(l));
}

TEST_CASE("vegetation: Poisson scatter with clusters keeps the mean density", "[vegetation]") {
    const terrain::TerrainHeightfield flat = make_heightfield(1024, 1.0f, [](float, float) { return 20.0f; });
    ScatterInput in;
    in.heights = &flat;
    in.distribution = Distribution::Poisson;
    ModelLayer l;
    l.density = 0.01f;
    l.cluster = 0.8f;
    l.cluster_size = 120.0f;
    const LayerResult a = scatter_layer(in, l, 0);
    CHECK(static_cast<double>(a.instances.size()) == Approx(0.01 * 1024.0 * 1024.0).epsilon(0.2));
    CHECK(min_distance_xz(a.instances) >= poisson_radius(l) - 1e-3f);
}

TEST_CASE("vegetation: the clearance keeps layers apart", "[vegetation]") {
    const terrain::TerrainHeightfield flat = make_heightfield(256, 1.0f, [](float, float) { return 0.0f; });
    ScatterInput in;
    in.heights = &flat;
    in.distribution = Distribution::Poisson;
    ModelLayer trees;
    trees.density = 0.01f;
    trees.cluster = 0.0f;
    trees.clearance = 3.0f;
    ModelLayer ferns;
    ferns.density = 0.3f;
    ferns.cluster = 0.0f;
    ferns.clearance = 2.0f;
    ExclusionGrid grid(3.0f);
    in.exclusion = &grid;
    in.exclusion_group = 0;
    const LayerResult t = scatter_layer(in, trees, 0);
    in.exclusion_group = 1;
    const LayerResult f = scatter_layer(in, ferns, 1);
    REQUIRE_FALSE(t.instances.empty());
    REQUIRE_FALSE(f.instances.empty());
    float closest = 1e30f;
    for (const Instance& a : t.instances) {
        for (const Instance& b : f.instances) closest = std::min(closest, glm::length(a.position - b.position));
    }
    CHECK(closest >= 5.0f - 1e-3f);
    // Within the ferns, only the Poisson radius applies (not twice the clearance).
    CHECK(min_distance_xz(f.instances) < 2.0f * ferns.clearance);
    // Without the grid the ferns cover the trees' spots too.
    in.exclusion = nullptr;
    CHECK(scatter_layer(in, ferns, 1).instances.size() > f.instances.size());
}

TEST_CASE("vegetation: a placement mask keeps instances where it allows them", "[vegetation]") {
    const terrain::TerrainHeightfield flat = make_heightfield(256, 1.0f, [](float, float) { return 20.0f; });
    ModelLayer l;
    l.density = 0.02f;
    l.cluster = 0.0f;
    l.height = {0.0f, 100.0f};
    // Mask: 0 on the west half (x < 128), 1 on the east half; sharp edge between nodes 1 and 2
    // of a 4 x 2 grid (x = 85.3 .. 170.7 blends).
    PlacementMask half;
    half.width = 4;
    half.depth = 2;
    half.values = {0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f};
    REQUIRE(half.valid());
    CHECK(half.sample(0.0f, 0.0f, 256.0f) == 0.0f);
    CHECK(half.sample(256.0f, 100.0f, 256.0f) == 1.0f);
    CHECK(half.sample(128.0f, 50.0f, 256.0f) == Approx(0.5f));
    PlacementMask ones;
    ones.width = 2;
    ones.depth = 2;
    ones.values = {1.0f, 1.0f, 1.0f, 1.0f};

    for (const Distribution d : {Distribution::Grid, Distribution::Poisson}) {
        ScatterInput in;
        in.heights = &flat;
        in.seed = 7;
        in.distribution = d;
        const LayerResult free = scatter_layer(in, l, 0);
        REQUIRE_FALSE(free.instances.empty());
        // A mask of ones changes nothing.
        in.mask = &ones;
        const LayerResult same = scatter_layer(in, l, 0);
        REQUIRE(same.instances.size() == free.instances.size());
        for (std::size_t i = 0; i < same.instances.size(); ++i) CHECK(same.instances[i].position == free.instances[i].position);
        // The half mask: nothing where it is 0, every instance of the unmasked scatter where it is 1.
        in.mask = &half;
        const LayerResult masked = scatter_layer(in, l, 0);
        std::size_t east = 0;
        for (const Instance& inst : masked.instances) CHECK(inst.position.x > 85.3f);
        for (const Instance& inst : free.instances) east += inst.position.x >= 170.7f ? 1 : 0;
        std::size_t masked_east = 0;
        for (const Instance& inst : masked.instances) masked_east += inst.position.x >= 170.7f ? 1 : 0;
        CHECK(masked_east == east);
        CHECK(masked.instances.size() < free.instances.size());
    }

    // A layer waiting for its script's mask places nothing until it has one.
    ScatterInput in;
    in.heights = &flat;
    l.script_mask = true;
    CHECK(scatter_layer(in, l, 0).instances.empty());
    in.mask = &ones;
    CHECK_FALSE(scatter_layer(in, l, 0).instances.empty());
}

TEST_CASE("terrain: heights from a script are resampled exactly at the nodes and keep symmetry", "[terrain]") {
    // A 5 x 4 grid, point-symmetric (value(i, j) == value(4 - i, 3 - j)).
    const std::vector<float> grid = {0.0f, 2.0f, 5.0f, 1.0f, 3.0f,  //
                                     4.0f, 7.0f, 1.0f, 6.0f, 2.0f,  //
                                     2.0f, 6.0f, 1.0f, 7.0f, 4.0f,  //
                                     3.0f, 1.0f, 5.0f, 2.0f, 0.0f};
    const std::uint32_t samples = 9;  // nodes x fall on samples 0, 2, 4, 6, 8; z nodes on 0, 8/3, ...
    const std::vector<float> out = terrain::resample_heights(5, 4, grid, samples);
    REQUIRE(out.size() == std::size_t{samples} * samples);
    // Exact at the corners and wherever a node falls on a sample (x nodes on even samples, z rows 0 and 8).
    for (std::uint32_t i = 0; i < 5; ++i) {
        CHECK(out[2 * i] == grid[i]);
        CHECK(out[std::size_t{8} * samples + 2 * i] == grid[std::size_t{3} * 5 + i]);
    }
    // Point symmetry, bit for bit.
    for (std::uint32_t j = 0; j < samples; ++j) {
        for (std::uint32_t i = 0; i < samples; ++i) {
            CHECK(out[std::size_t{j} * samples + i] == out[std::size_t{samples - 1 - j} * samples + (samples - 1 - i)]);
        }
    }
    // A plane stays a plane (Catmull-Rom reproduces linear data).
    std::vector<float> plane(6 * 3);
    for (std::uint32_t j = 0; j < 3; ++j) {
        for (std::uint32_t i = 0; i < 6; ++i) plane[j * 6 + i] = 2.0f * static_cast<float>(i) + 3.0f * static_cast<float>(j);
    }
    const std::vector<float> p = terrain::resample_heights(6, 3, plane, 11);
    REQUIRE(p.size() == 121);
    CHECK(p[std::size_t{5} * 11 + 7] == Approx(2.0f * 7.0f * 5.0f / 10.0f + 3.0f * 5.0f * 2.0f / 10.0f));
    // Bad input: empty.
    CHECK(terrain::resample_heights(1, 4, std::vector<float>(4), 9).empty());
    CHECK(terrain::resample_heights(5, 4, std::vector<float>(3), 9).empty());
}
