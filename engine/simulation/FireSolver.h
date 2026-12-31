#pragma once

// Fire volume solver (README "Fire volumes"): the CPU reference of the GPU simulation in
// rendering/shaders/fire_simulate.slang. The GPU runs the same steps with the same formulas on
// grids up to 128 cells a side; this one is for tests, docs and small grids.
//
// One fixed step (kFixedStep), after Stam ("Stable Fluids" 1999, "Interacting with Smoke and
// Fire in Real Time" 2000) on a collocated grid (all fields at cell centres):
//   1. obstacles:  the step's shapes marked solid; a solid cell's velocity is its shape's (kept by
//                  every later stage)
//   2. sources:    fuel, heat, smoke and velocity of the sources; the burst once per ignition (a
//                  blast is an expansion of the gas in the shape that dies down at kBlastDecay)
//   3. combustion: fuel above the ignition temperature burns at burn_rate into heat and smoke;
//                  the burned amount also sets how fast the gas expands there (projection target)
//   4. forces:     buoyancy (heat lifts, soot weighs), vorticity confinement (Fedkiw, Stam and
//                  Jensen 2001: f = epsilon (N x w), N = grad|w| / |grad|w||), wind, damping, blasts
//   5. advection:  velocity semi-Lagrangian (back-trace and trilinear sample); smoke, heat and fuel
//                  MacCormack (forward + backward pass, error halved, clamped to the back-traced
//                  neighbourhood so it never overshoots)
//   6. projection: divergence (minus the expansion of burning gas and blasts), Jacobi iterations of the pressure Poisson
//                  equation, the pressure gradient subtracted: the velocity becomes divergence free
//   7. decay:      cooling, smoke and fuel dissipation
// Boundaries: the floor is solid; the sides and top are open when FireVolumeDesc::open_sides
// (pressure 0, velocity and fields copied outward) and solid otherwise. Solid cells (walls and
// obstacles) give their velocity to the divergence and copy the cell's pressure (no flow through).

#include <cstdint>
#include <span>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "simulation/FireVolumeDesc.h"

namespace engine::firevol {

// A solid shape the gas flows around (physics bodies near the volume), in the volume's space
// (relative to the entity, like the sources). Mirrored by the GPU (FireObstacle, 64 bytes).
enum class ObstacleType : std::uint32_t { Sphere = 0, Box = 1 };
struct Obstacle {
    glm::vec3 position{0.0f};
    ObstacleType type = ObstacleType::Sphere;
    glm::vec4 rotation{0.0f, 0.0f, 0.0f, 1.0f};  // quaternion xyzw (box)
    glm::vec3 size{0.5f};    // sphere: x radius; box: half extents
    float pad0 = 0.0f;
    glm::vec3 velocity{0.0f};  // m/s
    float pad1 = 0.0f;
};
static_assert(sizeof(Obstacle) == 64);

// A push on the gas (fire.blast): velocity added outward from `center`, `speed` m/s at the centre
// falling linearly to 0 at `radius`. Volume space.
struct Blast {
    glm::vec3 center{0.0f};
    float speed = 0.0f;
    float radius = 1.0f;
};

struct StepInputs {
    glm::vec3 wind{0.0f};                // m/s, volume space (the scene's wind)
    std::span<const Obstacle> obstacles;  // at most kMaxObstacles are used
    std::span<const Blast> blasts;
};

// The weight of a source at point `p` (volume space): 1 at the centre, 0 outside, smooth edge.
float source_weight(const SourceDesc& s, const glm::vec3& p, float cell);
// The size of a source (radius; the largest half extent of a box).
float source_extent(const SourceDesc& s);
// How fast a blast's expansion dies down (1/s): over its life the gas grows by about e^(3 v / (R k)).
inline constexpr float kBlastDecay = 8.0f;
// The outward unit direction and normalized distance (0 centre .. 1 edge) of `p` from a source.
glm::vec3 source_outward(const SourceDesc& s, const glm::vec3& p, float& distance01);
// Is `p` inside the obstacle?
bool inside_obstacle(const Obstacle& o, const glm::vec3& p);

class FireSolver {
public:
    explicit FireSolver(const FireVolumeDesc& desc);

    const FireVolumeDesc& desc() const { return desc_; }
    const GridSize& grid() const { return grid_; }

    // Starts burning: the sources' bursts are applied in the next step, the continuous rates run.
    void ignite();
    // Stops the sources (what burns goes on until the fuel is gone).
    void extinguish();
    bool burning() const { return burning_; }
    float time() const { return time_; }  // seconds since the last ignition

    void step(const StepInputs& in);

    // ---- Fields (cell (x, y, z) at index x + nx (y + ny z)) ----
    std::uint32_t index(std::uint32_t x, std::uint32_t y, std::uint32_t z) const {
        return x + grid_.cells.x * (y + grid_.cells.y * z);
    }
    glm::vec3 cell_center(std::uint32_t x, std::uint32_t y, std::uint32_t z) const;  // volume space
    std::vector<glm::vec3>& velocity() { return vel_; }
    std::vector<float>& smoke() { return smoke_; }
    std::vector<float>& temperature() { return temp_; }
    std::vector<float>& fuel() { return fuel_; }
    const std::vector<glm::vec3>& velocity() const { return vel_; }
    const std::vector<float>& smoke() const { return smoke_; }
    const std::vector<float>& temperature() const { return temp_; }
    const std::vector<float>& fuel() const { return fuel_; }
    const std::vector<std::uint8_t>& solid() const { return solid_; }

    // ---- Individual stages (tests) ----
    void project();                    // step 6 on the current velocity
    float divergence_rms() const;      // root mean square of the velocity divergence (1/s), fluid cells
    void add_vorticity_confinement(float dt);
    void advect(float dt);

    // ---- Summaries (lights, lifetime, tests) ----
    float total_smoke() const;
    float total_fuel() const;
    float burn_rate_now() const { return burned_total_; }  // fuel burned per second in the last step
    float max_temperature() const;
    glm::vec3 heat_center() const;  // temperature-weighted centre (volume space); the box centre when cold
    // Something still visible (smoke or heat above small thresholds).
    bool visible() const;

private:
    float sample(const std::vector<float>& f, glm::vec3 g) const;  // g in cell units (centres at i + 0.5)
    glm::vec3 sample(const std::vector<glm::vec3>& f, glm::vec3 g) const;
    void sample_range(const std::vector<float>& f, glm::vec3 g, float& lo, float& hi) const;
    void advect_scalar(const std::vector<float>& src, std::vector<float>& dst, float dt) const;
    void advect_scalar_maccormack(std::vector<float>& field, float dt);
    void apply_sources(float dt);
    void combust(float dt);
    void apply_forces(const StepInputs& in, float dt);
    void mark_obstacles(std::span<const Obstacle> obstacles);
    void decay(float dt);
    // Neighbour rules of the projection: is the neighbour of (x, y, z) along `axis` in direction
    // `dir` (-1, +1) outside the grid and open, outside and solid, a solid cell, or fluid.
    enum class Side : std::uint8_t { Fluid, Solid, Open };
    Side side(int x, int y, int z, int axis, int dir) const;

    FireVolumeDesc desc_;
    GridSize grid_;
    glm::vec3 origin_{0.0f};
    std::vector<glm::vec3> vel_, vel_tmp_;
    std::vector<float> smoke_, temp_, fuel_, burned_, expansion_;
    std::vector<float> pressure_, pressure_tmp_, divergence_, tmp_a_, tmp_b_;
    std::vector<glm::vec3> curl_;
    std::vector<std::uint8_t> solid_;
    bool burning_ = false;
    bool burst_pending_ = false;
    float time_ = 0.0f;
    float burned_total_ = 0.0f;
};

}  // namespace engine::firevol
