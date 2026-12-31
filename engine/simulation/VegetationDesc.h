#pragma once

// Vegetation on a terrain (Phase 9c): plain data shared by the scene format (the `vegetation`
// component), the CPU scatter (simulation/VegetationScatter.h) and the renderer
// (rendering/VegetationRenderer.h). No GPU, Lua or JSON types. See docs/scene-format.md
// ("vegetation") and engine/rendering/README.md ("Vegetation").
//
// Two kinds of vegetation:
//   - grass: blades generated on the GPU every frame in tiles around the camera (nothing is
//     stored), on the terrain's grass (or other) layers, thinning out and shrinking with
//     distance until the terrain's own grass texture takes over;
//   - model layers: any glTF model (trees, bushes, rocks, ruins) scattered over the whole
//     terrain when the scene loads, by density rules (slope, height, terrain material layer,
//     clearance above the beach and the sea). Drawn with GPU culling, mesh LODs and, far away,
//     octahedral impostors baked from the model at load.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

namespace engine::vegetation {

// Terrain material layers a layer may grow on (bit mask).
enum Surface : std::uint32_t {
    kGrass = 1u << 0,
    kDirt = 1u << 1,
    kRock = 1u << 2,
    kSnow = 1u << 3,
    kAllSurfaces = 0xFu,
};

// Largest number of model layers per scene, and of instances per layer.
inline constexpr std::uint32_t kMaxLayers = 16;
inline constexpr std::uint32_t kMaxInstancesPerLayer = 1u << 18;  // 262144
inline constexpr std::uint32_t kMaxInstances = 1u << 20;          // all layers together

struct GrassDesc {
    bool enabled = false;
    float density = 60.0f;          // blades per square metre near the camera (1..200)
    float height = 0.45f;           // mean blade height (m)
    float height_variation = 0.45f;  // share of the height that varies per blade (0..1)
    float width = 0.035f;           // blade width at its base (m)
    float distance = 70.0f;         // drawn up to this distance (m, 10..250); thins out over the last half
    float shadow_distance = 20.0f;  // casts into the nearest sun cascades up to this distance (m, 0..100; 0 = no)
    float bend = 0.35f;             // how much blades curve over at rest (0..1)
    float sway = 1.0f;              // response to the wind (0..3)
    glm::vec3 color{1.0f};          // multiplies the terrain's grass color at the blade's root
    glm::vec3 tip_color{1.15f, 1.1f, 0.8f};  // multiplies it again toward the tip (sun-bleached)
    std::uint32_t surfaces = kGrass;  // terrain layers it grows on
    float max_slope = 38.0f;        // degrees
    float min_height = -1.0e9f;     // metres above the terrain's base (local height)
    float max_height = 1.0e9f;
    float water_margin = 0.6f;      // metres above the sea level and the beach line kept bare
    friend bool operator==(const GrassDesc&, const GrassDesc&) = default;
};

struct ImpostorDesc {
    bool enabled = true;
    // Distance (m) where the impostor has fully replaced the mesh; 0 = from the model's size
    // (12 times its height, at least 40 m). The cross-fade runs over the last 15%.
    float distance = 0.0f;
    // Distance (m) from which the shadows use the impostor; 0 = 40% of `distance` (cheap: the far
    // cascades cannot resolve the mesh). Set it to `distance` when the camera keeps the plants
    // around that range, so a shadow does not change shape while its plant is still a mesh.
    float shadow_distance = 0.0f;
    std::uint32_t frames = 8;        // views per side of the octahedral grid (4..16): frames^2 views
    std::uint32_t resolution = 128;  // texels per view (32..512)
    bool hemisphere = true;          // views from above only (ground objects); false = whole sphere
    friend bool operator==(const ImpostorDesc&, const ImpostorDesc&) = default;
};

// A solid trunk (or core) per instance: an upright capsule in model units (times the
// instance's scale), standing on the instance's origin. Characters and bodies collide with
// it; leaves and branches stay passable. radius 0 = no collider (grass, ferns).
struct TrunkCollider {
    float radius = 0.0f;  // model units
    float height = 0.0f;  // model units, caps included; 0 = 8 times the radius
    friend bool operator==(const TrunkCollider&, const TrunkCollider&) = default;
};

// What wind and blasts do to a layer's instances (README "Vegetation", "Falling trees").
//   Fall:   the instance breaks off and falls as a rigid body (trees);
//   Remove: it disappears (ferns, bushes torn away by a blast's core);
//   None:   it stays.
// Auto (the default) is Fall for a layer with `fall`, Remove for a layer without a collider and
// None for a layer with a collider but no `fall` (trees that stand).
enum class BlastMode : std::uint8_t { Auto, Fall, Remove, None };

struct FallDesc {
    bool enabled = false;      // the layer has a `fall` key: its instances can fall
    float wind = 0.0f;         // local wind speed (m/s) that fells an instance; 0 = the wind never does
    float strength = 1.0f;     // resistance to blasts (a blast of strength s fells it within (1 - strength / s) of its radius)
    BlastMode blast = BlastMode::Auto;
    friend bool operator==(const FallDesc&, const FallDesc&) = default;
};

struct ModelLayer {
    std::string name;                // for logs and Lua
    std::string model;               // glTF path in the game folder
    float density = 0.002f;          // instances per square metre where the rules allow (0..10)
    float spacing = 0.0f;            // metres between candidates (the scatter cell); 0 = 1 / sqrt(density)
    glm::vec2 scale{0.8f, 1.2f};     // uniform scale range
    glm::vec2 slope{0.0f, 30.0f};    // allowed ground slope, degrees
    glm::vec2 height{-1.0e9f, 1.0e9f};  // allowed local height (metres above the terrain's base)
    std::uint32_t surfaces = kGrass | kDirt;  // terrain layers it grows on
    float water_margin = 1.0f;       // metres above the sea level and the beach line kept bare
    float cluster = 0.5f;            // 0 = even spread, 1 = in groves and clearings
    float cluster_size = 120.0f;     // metres across a grove
    float align = 0.0f;              // 0 = upright, 1 = tilted with the ground's normal
    float sink = 0.15f;              // metres pushed into the ground (times the scale)
    float sway = 1.0f;               // response to the wind (0 for rocks; 0..3)
    bool casts_shadows = true;
    float max_distance = 0.0f;       // metres beyond which instances are not drawn; 0 = no limit
    float lod_bias = 0.0f;           // added to the game's lod_bias for this layer
    ImpostorDesc impostor;
    TrunkCollider collider;          // physics (none by default)
    std::uint32_t seed = 0;          // mixed with the vegetation seed
    // Metres kept free around each instance from the instances of the other layers (Poisson
    // scatter only): two instances of different layers stay clearance_a + clearance_b apart
    // when either is above 0. Layers are placed largest clearance first.
    float clearance = 0.0f;
    FallDesc fall;                   // wind and blasts (none by default)
    // "mask": "script": the layer places nothing until a script gives it a placement mask
    // (Lua vegetation.set_mask; README "Vegetation", "Placement masks").
    bool script_mask = false;
    // What a blast does to it (Auto resolved: see BlastMode).
    BlastMode blast_mode() const {
        if (fall.blast != BlastMode::Auto) return fall.blast;
        if (fall.enabled) return BlastMode::Fall;
        return collider.radius > 0.0f ? BlastMode::None : BlastMode::Remove;
    }
    friend bool operator==(const ModelLayer&, const ModelLayer&) = default;
};

// Trunk colliders as a pool near the player (README "Vegetation", "Tree colliders"): instead of
// every trunk of the terrain cooked into static tiles at load, `budget` capsule bodies follow
// the cameras and characters, each on one of the nearest trunks within `distance`.
struct TrunkPool {
    bool enabled = false;
    std::uint32_t budget = 64;   // bodies (1..1024)
    float distance = 40.0f;      // m around each camera and character (1..1000)
    friend bool operator==(const TrunkPool&, const TrunkPool&) = default;
};

// How a layer's candidates are spread (README "Vegetation", "Poisson scatter"):
//   Grid: a jittered grid, one candidate per cell (the original scatter; two instances can
//         almost touch);
//   Poisson: Poisson disk sampling, instances at least a radius apart (blue noise: no clumps,
//         no overlaps), and the layers' `clearance` keeps the layers apart.
enum class Distribution : std::uint8_t { Grid, Poisson };

// Fallen trees (README "Vegetation", "Falling trees"): at most `budget` rigid bodies at once;
// a fallen tree that has come to rest sinks into the ground after `linger` seconds (0 = stays
// until its body is needed for a newer fall).
struct FallenDesc {
    std::uint32_t budget = 48;  // bodies (1..256)
    float linger = 60.0f;       // seconds (0..3600)
    friend bool operator==(const FallenDesc&, const FallenDesc&) = default;
};

struct VegetationDesc {
    GrassDesc grass;
    std::vector<ModelLayer> layers;
    std::uint32_t seed = 1;
    TrunkPool trunks;
    Distribution distribution = Distribution::Grid;  // scenes without the key keep the grid
    FallenDesc fallen;
    friend bool operator==(const VegetationDesc&, const VegetationDesc&) = default;
};

// One scattered model instance (world space). 32 bytes, the GPU layout of
// VegetationInstance in shaders/include/vegetation_common.slang.
struct Instance {
    glm::vec3 position{0.0f};  // world position of the model's origin
    float scale = 1.0f;
    float yaw = 0.0f;          // radians about the (tilted) up axis
    float tilt_x = 0.0f;       // up axis = normalize(tilt_x, 1, tilt_z) (ground alignment)
    float tilt_z = 0.0f;
    std::uint32_t seed = 0;    // per-instance variation (color, sway phase)
    friend bool operator==(const Instance&, const Instance&) = default;
};
static_assert(sizeof(Instance) == 32);

// Vegetation on the triangles of a mesh_renderer model (the `foliage` component; README
// "Vegetation", "Foliage on meshes"): Poisson disk sampling over the model's surface in world
// space at load. A layer's `slope` is the triangle's slope, `height` the world height range,
// `water_margin` the clearance above the sea; `surfaces` (terrain layers) is ignored.
struct FoliageDesc {
    std::vector<ModelLayer> layers;
    std::uint32_t seed = 1;
    friend bool operator==(const FoliageDesc&, const FoliageDesc&) = default;
};

// Parses a surface name ("grass", "dirt", "rock", "snow"); 0 when unknown.
std::uint32_t surface_from_name(std::string_view name);
const char* surface_name(std::uint32_t bit);

}  // namespace engine::vegetation
