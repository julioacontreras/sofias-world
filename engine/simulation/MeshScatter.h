#pragma once

// Vegetation on the triangles of a model (the `foliage` component; README "Vegetation",
// "Foliage on meshes"), on the CPU when a scene loads (runtime/SceneVegetation.h runs it on a
// worker). After "GPU-Based Foliage Instancing on Triangular Meshes using Poisson Disk
// Sampling" (CEV 2026), at load time instead of per frame:
//
//   1. the triangles the layer may grow on (slope of the face normal, world height) are
//      weighted by area: candidates are uniform over the surface, not per triangle;
//   2. darts are thrown at random over that surface and kept when no kept dart lies within the
//      layer's Poisson radius (3D distance, a hashed background grid): random sequential
//      Poisson disk sampling, about 8 darts per point of the densest packing;
//   3. the kept points go through the layer's keep probability, grove noise, rules (sea
//      clearance, under-the-ground test) and the clearance between layers (ExclusionGrid).
//
// Deterministic: the same triangles, layer and seed give the same instances on every machine.
// The instance stands on the surface, tilted toward the face normal by `align` (at most about
// 78 degrees from upright, the Instance layout's limit), so the default slope range on meshes
// is 0..70 degrees.

#include <cstdint>
#include <functional>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "simulation/VegetationDesc.h"
#include "simulation/VegetationScatter.h"

namespace engine::vegetation {

// Per-triangle data of a mesh shared by its layers (prepare_triangles): the face normal, the
// area and the height range, so each layer only filters.
struct MeshTriangles {
    std::vector<glm::vec3> normals;  // unit; zero for a degenerate triangle
    std::vector<float> areas;        // square metres
    std::vector<glm::vec2> heights;  // lowest, highest y
};
MeshTriangles prepare_triangles(std::span<const glm::vec3> positions, std::span<const std::uint32_t> indices);

struct MeshScatterInput {
    std::span<const glm::vec3> positions;     // world space
    std::span<const std::uint32_t> indices;   // triangle list into `positions`
    const MeshTriangles* triangles = nullptr; // prepare_triangles of the same mesh; null = computed here
    WaterLine water;                          // sea clearance (beach_height is ignored)
    std::uint32_t seed = 1;
    // True when a point is under another surface that hides it (such as the terrain under a
    // half-buried rock): no plant there. Optional.
    std::function<bool(const glm::vec3&)> buried;
    ExclusionGrid* exclusion = nullptr;  // optional: tested and added to
    std::uint32_t exclusion_group = 0;
    const ExclusionGrid* blocked_by = nullptr;  // optional: only tested (read-only, may be shared between threads)
};

struct MeshScatterResult {
    std::vector<Instance> instances;
    std::uint64_t darts = 0;      // candidates thrown
    std::uint64_t accepted = 0;   // Poisson points before keep and rules
    double area = 0.0;            // square metres the layer may grow on
    bool truncated = false;       // more than kMaxInstancesPerLayer passed
};

// Random sequential sampling packs less densely than Bridson's dart throwing on the terrain
// (kPoissonPacking): about 0.555 points x r^2 per square metre with 8 darts per point.
inline constexpr float kMeshPacking = 0.555f;
// The layer's Poisson radius on meshes: `spacing`, or the radius whose packing holds
// (1 + cluster) x density instances per square metre, at least 0.25 m.
float mesh_poisson_radius(const ModelLayer& layer);

// Scatters one layer over the triangles. Allocates the result and its work buffers only.
MeshScatterResult scatter_on_mesh(const MeshScatterInput& in, const ModelLayer& layer, std::uint32_t layer_index);

}  // namespace engine::vegetation
