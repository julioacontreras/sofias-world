#pragma once

// Fire volumes: fire and smoke simulated as a fluid on a 3D grid (Stam, "Interacting with Smoke
// and Fire in Real Time", 2000; "Stable Fluids", 1999), with vorticity confinement (Fedkiw, Stam
// and Jensen, "Visual Simulation of Smoke", 2001). Plain data shared by the scene format (the
// `fire_volume` component), the runtime (simulation/FireSolver.h is the CPU reference) and the
// renderer, which simulates and raymarches the grid on the GPU (rendering/FireVolumeRenderer.h).
// No GPU, Lua, JSON or ECS types. See engine/rendering/README.md "Fire volumes".
//
// The grid fills a box that stands on the entity's position: x and z centred on it, y from it up
// to size.y. Cells are cubes; `resolution` is the number of cells along the longest side. Every
// cell carries a velocity (m/s), smoke density (0 = clear), temperature (kelvin above the
// ambient air) and fuel (0..1 of a "full" cell of burnable gas).
//
// Units: metres, seconds, kelvin. Positions in this description are relative to the entity.

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <glm/glm.hpp>

namespace engine::firevol {

inline constexpr std::uint32_t kMinResolution = 16;
inline constexpr std::uint32_t kMaxResolution = 128;
inline constexpr std::uint32_t kMaxSources = 8;
inline constexpr std::uint32_t kMaxObstacles = 16;  // per step (nearest to the volume)
inline constexpr float kMaxSize = 1000.0f;  // metres, longest side of the box
inline constexpr float kFixedStep = 1.0f / 60.0f;  // seconds per simulation step

enum class SourceShape : std::uint8_t {
    Sphere,  // radius
    Box,     // half extents
    Disc,    // radius, one cell thick, in the local XZ plane
};

// Where fuel, heat, smoke and velocity enter the grid. A source adds its continuous rates every
// step while the volume is burning, and its burst once when the volume starts (or ignites again).
// Weight inside the shape: 1 at the centre falling smoothly to 0 at the edge.
struct SourceDesc {
    SourceShape shape = SourceShape::Sphere;
    glm::vec3 position{0.0f, 0.3f, 0.0f};  // centre, relative to the entity
    float radius = 0.3f;
    glm::vec3 half_extents{0.3f};
    // Continuous, per second.
    float fuel = 0.0f;          // fuel added per second (cells approach 1)
    float temperature = 0.0f;   // K: the cells in the shape are heated at least to this (an igniter)
    float smoke = 0.0f;         // smoke density added per second
    glm::vec3 velocity{0.0f};   // m/s the gas is pushed toward
    // Burst, once per ignition.
    float burst_fuel = 0.0f;         // fuel set in the shape
    float burst_temperature = 0.0f;  // K
    float burst_smoke = 0.0f;
    float burst_impulse = 0.0f;      // m/s: the shape's rim moves outward at about this speed (a blast)
    float duration = 0.0f;  // seconds the continuous rates last; 0 = while the volume burns
};

struct FireVolumeDesc {
    std::string name;
    // ---- Grid ----
    glm::vec3 size{4.0f, 6.0f, 4.0f};  // metres
    std::uint32_t resolution = 64;     // cells along the longest side
    bool open_sides = true;            // sides and top let gas out; false = a closed box (the floor is always solid)
    // ---- Sources ----
    std::array<SourceDesc, kMaxSources> sources{};
    std::uint32_t source_count = 0;
    // ---- Physics ----
    float ignition = 450.0f;        // K: fuel burns above this temperature
    float burn_rate = 1.0f;         // fuel burned per second in a burning cell
    float heat_per_fuel = 1600.0f;  // K added per unit of fuel burned
    float smoke_per_fuel = 3.0f;    // smoke density per unit of fuel burned
    float expansion = 0.0f;         // m/s outward per unit of fuel burned per second (hot gas expands)
    float buoyancy_temperature = 0.006f;  // m/s^2 up per K above the ambient air
    float buoyancy_smoke = 0.15f;         // m/s^2 down per unit of smoke (heavy soot sinks)
    float cooling = 1.2f;           // 1/s: temperature decays toward the ambient air
    float smoke_dissipation = 0.05f;  // 1/s
    float fuel_dissipation = 0.0f;    // 1/s (unburned gas dilutes)
    float velocity_damping = 0.05f;   // 1/s
    float vorticity = 0.35f;          // confinement strength (epsilon x cell size, m/s^2 per 1/s of curl)
    float wind = 0.6f;                // 1/s: how fast the gas takes the scene's wind speed
    std::uint32_t pressure_iterations = 24;  // Jacobi iterations of the projection
    bool maccormack = true;          // second-order advection of smoke, heat and fuel (sharper)
    // ---- Look (renderer) ----
    float ambient_temperature = 290.0f;  // K of the air (the blackbody colour of temperature T is
                                         // that of ambient_temperature + T)
    float fire_intensity = 1.0f;         // emission multiplier (HDR, feeds bloom)
    float blackbody_scale = 1.0f;        // multiplies the temperature before the blackbody colour
    glm::vec3 smoke_color{0.03f, 0.028f, 0.027f};  // albedo of the soot (linear)
    float smoke_extinction = 6.0f;       // 1/m per unit of smoke density
    float fire_extinction = 0.0f;        // 1/m per unit of fuel (glowing gas is mostly clear)
    // Sunlight bounced inside thick smoke (an approximation of multiple scattering): lifts and
    // warms the shadowed side of pale smoke, which otherwise only gets the blue sky light.
    // 0 = single scattering only; 1 = as much as the lit side scatters, isotropically.
    float multiple_scattering = 0.0f;
    // Billows finer than the grid (the renderer's noise): the smoke breaks into rounded lumps of
    // about `detail_size` metres, lit brighter on the side toward the sun. 0 = smooth (the grid only).
    float detail = 0.0f;
    float detail_size = 1.0f;  // metres
    // ---- Light ----
    float light_intensity = 600.0f;  // candela at full burn (scaled by the burning fuel)
    float light_radius = 14.0f;
    // ---- Lifetime ----
    // Seconds after which a non-looping volume is finished (its slot freed); 0 = burns until
    // extinguished, then lives until `fade_time` passes.
    float lifetime = 0.0f;
    float fade_time = 8.0f;  // seconds the smoke lingers after the fire is out
};

// Grid dimensions (cells per axis) and the cell size of a description.
struct GridSize {
    glm::uvec3 cells{1};
    float cell = 1.0f;  // metres
    std::uint32_t count() const { return cells.x * cells.y * cells.z; }
};
inline GridSize grid_size(const FireVolumeDesc& d) {
    const glm::vec3 s = glm::max(d.size, glm::vec3(0.01f));
    const float longest = std::max({s.x, s.y, s.z});
    const std::uint32_t res = std::clamp(d.resolution, kMinResolution, kMaxResolution);
    GridSize g;
    g.cell = longest / static_cast<float>(res);
    for (int a = 0; a < 3; ++a) {
        g.cells[a] = std::clamp(static_cast<std::uint32_t>(std::lround(s[a] / g.cell)), 4u, kMaxResolution);
    }
    return g;
}

// The box's minimum corner relative to the entity (x and z centred, the floor at the entity).
inline glm::vec3 grid_origin(const FireVolumeDesc& d) { return {-0.5f * d.size.x, 0.0f, -0.5f * d.size.z}; }

// Built-in descriptions: campfire, explosion, smoulder, chimney, mushroom. A scene can start from one
// ("preset") and change fields.
std::span<const std::string_view> builtin_fire_names();
std::optional<FireVolumeDesc> builtin_fire(std::string_view name);

// The description's tunable numbers by name (the scene file, scripts and the editor share it):
// every float field of FireVolumeDesc but the grid and the sources, with its valid range.
struct FloatField {
    std::string_view name;
    float FireVolumeDesc::*member;
    float min;
    float max;
};
std::span<const FloatField> float_fields();
const FloatField* find_float_field(std::string_view name);

}  // namespace engine::firevol
