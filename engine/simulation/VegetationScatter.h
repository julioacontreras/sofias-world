#pragma once

// Scattering of vegetation model layers over a terrain (Phase 9c), on the CPU when a scene
// loads (runtime/SceneVegetation.h runs it on a worker). Deterministic: the same terrain,
// description and seed give the same instances on every machine.
//
// Two distributions (VegetationDesc::distribution):
//   Grid (the original): each layer is a jittered grid of candidate cells `spacing` metres
//   apart over the terrain's square. A candidate is kept with probability density x spacing^2 (modulated by a low-frequency
// noise when `cluster` > 0: groves and clearings), then the rules are checked at its jittered
// position: ground slope, local height, the terrain material layer that shows there, and the
// clearance above the sea level and the beach line. The material layer comes from the same
// slope / height / beach rules as the terrain shader (shaders/terrain.slang) without its
// small-scale noise, so trees stay off rock faces, snow and sand.
//   Poisson: Poisson disk sampling (Bridson's dart throwing on a background grid) over the
//   terrain's square: candidates at least poisson_radius(layer) apart, then the same keep
//   probability, grove noise and rules. Instances of a layer never come closer than that radius,
//   and an ExclusionGrid keeps the layers `clearance` apart. Mesh surfaces use the same rules
//   through simulation/MeshScatter.h.

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>

#include "simulation/TerrainDesc.h"
#include "simulation/VegetationDesc.h"

namespace engine::terrain {
struct TerrainHeightfield;
}

namespace engine::vegetation {

// Weights of the terrain's four material layers at a point (sum 1), from the terrain shader's
// rules without its noise. `height` is the local height, `normal` the smooth normal,
// `min_height` / `max_height` the heightfield's range and `vertical_scale` the shape's height.
struct SurfaceWeights {
    float grass = 1.0f, dirt = 0.0f, rock = 0.0f, snow = 0.0f;
    // Sum of the weights of the layers in `mask` (Surface bits).
    float of(std::uint32_t mask) const;
};
SurfaceWeights surface_weights(const terrain::TerrainMaterial& m, float height, const glm::vec3& normal,
                               float min_height, float max_height, float vertical_scale);

// What a placement rule sees at a candidate point.
struct Site {
    float height = 0.0f;           // local height (m above the terrain's base)
    float world_height = 0.0f;     // world y
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    SurfaceWeights surfaces;
};

// Clearance rules of the whole scene: the sea (if any) and the terrain's beach line.
struct WaterLine {
    bool has_sea = false;
    float sea_level = 0.0f;     // world y
    float beach_height = 0.0f;  // local height of the terrain's beach line (0 = no beach)
};

// True when `layer`'s rules allow an instance at `site`.
bool layer_allows(const ModelLayer& layer, const Site& site, const WaterLine& water);

// Candidate cell size of a layer (metres): `spacing`, or 1 / sqrt(density), at least 0.25 m.
// Without a spacing, clustering makes the cells 1 / sqrt(1 + cluster) of that (scatter_layer).
float cell_size(const ModelLayer& layer);

// Poisson disk radius of a layer (metres): `spacing`, or the radius whose densest packing holds
// (1 + cluster) x density instances per square metre (kPoissonPacking / r^2), at least 0.25 m.
inline constexpr float kPoissonPacking = 0.61f;  // Bridson points x r^2 per square metre (measured: VegetationTests)
float poisson_radius(const ModelLayer& layer);
// Share of the Poisson candidates a layer keeps before its rules (density / packing density).
float poisson_keep(const ModelLayer& layer);

// The instances placed so far (every layer, every surface), for the clearance between layers.
// Two instances of different groups conflict when their distance (3D) is below the sum of their
// clearances and either clearance is above 0 (a group is a layer: within a layer the Poisson
// radius rules). Not thread-safe: one scatter at a time.
class ExclusionGrid {
public:
    // `max_clearance`: the largest clearance of any layer that will be added or tested.
    explicit ExclusionGrid(float max_clearance);
    bool active() const { return active_; }
    bool blocked(const glm::vec3& p, float clearance, std::uint32_t group) const;
    void add(const glm::vec3& p, float clearance, std::uint32_t group);
    std::size_t size() const { return count_; }

private:
    struct Entry {
        glm::vec3 p;
        float clearance;
        std::uint32_t group;
    };
    std::uint64_t key(const glm::ivec3& c) const;
    glm::ivec3 cell_of(const glm::vec3& p) const;
    float cell_ = 1.0f;
    float max_clearance_ = 0.0f;
    bool active_ = false;
    std::size_t count_ = 0;
    std::unordered_map<std::uint64_t, std::vector<Entry>> cells_;
};

// A placed instance from its ground point (world), the ground normal, the layer and a random
// hash (scale, yaw, tilt from `align`, sink and seed). Shared by the Poisson and mesh scatters.
Instance make_instance(const ModelLayer& layer, std::uint32_t h, const glm::vec3& ground, const glm::vec3& normal);

// Small deterministic hashes shared by the scatters.
std::uint32_t scatter_hash(std::uint32_t x);
std::uint32_t scatter_hash3(std::uint32_t a, std::uint32_t b, std::uint32_t c);
float scatter_unit(std::uint32_t h);  // [0, 1)
float grove_value(float x, float z, float cluster_size, std::uint32_t seed);  // [0, 1], groves and clearings

// A placement mask (Lua vegetation.set_mask): a density factor in [0, 1] on a width x depth grid
// of nodes covering the terrain's square corner to corner (node (i, j) at local
// (i / (width - 1), j / (depth - 1)) x size; row-major, j along +z), sampled bilinearly. It
// multiplies a candidate's keep probability, so 0 keeps nothing there and 1 changes nothing.
struct PlacementMask {
    std::uint32_t width = 0, depth = 0;
    std::vector<float> values;  // width x depth, each in [0, 1]
    bool valid() const { return width >= 2 && depth >= 2 && values.size() == std::size_t(width) * depth; }
    // At local (x, z) of a terrain of side `size` (clamped to the square).
    float sample(float x, float z, float size) const;
    friend bool operator==(const PlacementMask&, const PlacementMask&) = default;
};

struct ScatterInput {
    const terrain::TerrainHeightfield* heights = nullptr;
    terrain::TerrainMaterial material;
    glm::vec3 origin{0.0f};  // world position of the terrain's local (0, 0, 0)
    WaterLine water;
    std::uint32_t seed = 1;  // VegetationDesc::seed
    Distribution distribution = Distribution::Grid;
    ExclusionGrid* exclusion = nullptr;  // Poisson: the other layers' instances (tested and added); optional
    std::uint32_t exclusion_group = 0;   // this layer's group in `exclusion`
    // This layer's placement mask (optional). A layer with `script_mask` and no mask places nothing.
    const PlacementMask* mask = nullptr;
};

struct LayerResult {
    std::vector<Instance> instances;
    std::uint64_t candidates = 0;  // cells visited
    bool truncated = false;        // more than kMaxInstancesPerLayer passed the rules
};

// Scatters one layer (layer_index mixes into the seed). Allocates the result only.
LayerResult scatter_layer(const ScatterInput& in, const ModelLayer& layer, std::uint32_t layer_index);

}  // namespace engine::vegetation
