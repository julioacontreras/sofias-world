#pragma once

// Fire volumes on the GPU (README "Fire volumes"): fire and smoke simulated as a fluid on a 3D
// grid per volume (shaders/fire_simulate.slang, the mirror of simulation/FireSolver.cpp) and drawn
// by raymarching it (shaders/fire_render.slang).
//
// Per frame (RenderWorld::fire_volumes):
//   set()               matches the volumes to grid slots by id (a new id gets a slot, sized for
//                       its grid; a missing id frees its slot, whose buffers are kept for reuse)
//   prepare()           the draw data of each live volume, far to near
//   record_simulation() graph pass "Fire simulation" (before the shadows): each volume's fixed
//                       steps, kernel by kernel, then the render texture (smoke, temperature,
//                       fuel, the sun's transmittance)
//   record_draw()       graph pass "Fire" (after the clouds' composite, before the particles):
//                       one full-screen raymarch per volume blended onto the HDR color
//
// Memory per volume of n cells: 6 float4 arrays and 4 float arrays (112 bytes a cell) plus the
// RGBA16F render texture (8 bytes a cell): 30 MB for a 64^3 grid. Slots are created the first
// time a volume needs one (and grown when a larger grid comes), not every frame.

#include <array>
#include <cstdint>
#include <memory>
#include <span>

#include <glm/glm.hpp>

#include "rendering/RenderWorld.h"
#include "rendering/ShaderHotReload.h"
#include "rendering/UniformRing.h"
#include "rendering/rhi/Device.h"
#include "simulation/FireVolumeDesc.h"

namespace engine {

// GPU mirrors of shaders/include/fire_common.slang.
namespace gpu {
struct FireSource {
    glm::vec4 position;  // xyz, w shape
    glm::vec4 size;      // xyz half extents, w radius
    glm::vec4 rates;     // fuel, temperature, smoke, continuous active
    glm::vec4 velocity;  // xyz, w extent
    glm::vec4 burst;     // fuel, temperature, smoke, impulse
};
static_assert(sizeof(FireSource) == 80);

struct FireStepData {
    glm::uvec4 cells;
    glm::vec4 grid;
    glm::vec4 origin;
    glm::vec4 physics0;
    glm::vec4 physics1;
    glm::vec4 decay;
    glm::vec4 forces;
    glm::vec4 wind;
    glm::vec4 light;
    glm::vec4 light2;
    glm::uvec4 counts;
    FireSource sources[firevol::kMaxSources];
    firevol::Obstacle obstacles[firevol::kMaxObstacles];
    glm::vec4 blasts[8 * 2];
};
static_assert(sizeof(FireStepData) == 176 + 640 + 1024 + 256);

struct FireDispatch {
    glm::uvec4 work0;
    glm::uvec4 work1;
    glm::uvec4 fwork;
    glm::uvec4 misc;
};

struct FireDrawData {
    glm::vec4 box_min;
    glm::vec4 box_size;
    glm::vec4 look;
    glm::vec4 smoke_color;
    glm::vec4 sky;
    glm::vec4 sun;
    glm::vec4 shade;  // x multiple scattering, y detail, z 1 / detail size (1/m), w time (s)
};
}  // namespace gpu

class FireVolumeRenderer {
public:
    static constexpr std::uint32_t kMaxVolumes = 4;
    static constexpr std::uint32_t kMaxBlasts = 8;

    bool init(rhi::Device& device, PipelineRegistry& pipelines, rhi::Format hdr_format);
    void shutdown(rhi::Device& device);

    // This frame's volumes (at most kMaxVolumes are kept; the rest are ignored and counted).
    void set(rhi::Device& device, std::span<const RenderFireVolume> volumes);

    struct FrameInputs {
        std::uint32_t frame_index = 0;     // frame slot (uniform ring)
        std::uint64_t frame = 0;           // frame counter (march jitter)
        glm::vec3 camera{0.0f};
        glm::vec3 to_sun{0.0f, 1.0f, 0.0f};
        glm::vec3 sun_illuminance{0.0f};   // as FrameData::sun_color
        glm::vec3 sky_radiance{0.0f};      // mean sky light on the smoke
        bool simulate = true;              // false while the renderer warms up
    };
    void prepare(const FrameInputs& in);
    bool active() const { return live_ > 0; }

    void record_simulation(rhi::CommandList& cmd, std::uint32_t timing_slot);
    void record_draw(rhi::CommandList& cmd, const UniformRing::Allocation& frame, rhi::TextureHandle hdr,
                     rhi::TextureHandle depth, rhi::SamplerHandle linear_clamp, std::uint32_t timing_slot);

    struct Stats {
        std::uint32_t volumes = 0;   // live this frame
        std::uint32_t dropped = 0;   // volumes past kMaxVolumes
        std::uint32_t cells = 0;     // simulated cells, all volumes
        std::uint32_t passes = 0;    // compute passes recorded this frame
        std::size_t gpu_bytes = 0;   // all slots' buffers and textures
    };
    const Stats& stats() const { return stats_; }

    // ---- Tests: the state of the volume `id` (velocity then scalars, cells float4 each) ----
    std::size_t export_bytes(std::uint64_t id) const;
    bool record_export(rhi::CommandList& cmd, std::uint64_t id, rhi::BufferHandle readback);

private:
    struct Slot {
        std::uint64_t id = 0;     // 0 = free
        std::shared_ptr<const firevol::FireVolumeDesc> desc;
        firevol::GridSize grid;
        std::uint32_t capacity = 0;  // cells the buffers hold
        rhi::BufferHandle work, fwork;
        rhi::TextureHandle texture;
        glm::uvec3 texture_cells{0};
        rhi::ResourceState texture_state = rhi::ResourceState::Undefined;
        std::uint32_t current = 0;   // which velocity / scalar arrays hold the state (0 = A, 1 = B)
        bool clear = true;           // zero the arrays before the first step
        bool packed = false;         // the render texture holds this state
        // This frame.
        glm::vec3 position{0.0f};
        std::uint32_t steps = 0;
        bool ignite = false, burning = true;
        float time = 0.0f;
        glm::vec3 wind{0.0f};
        float intensity = 1.0f;
        std::array<firevol::Obstacle, firevol::kMaxObstacles> obstacles{};
        std::uint32_t obstacle_count = 0;
        std::array<firevol::Blast, kMaxBlasts> blasts{};
        std::uint32_t blast_count = 0;
        UniformRing::Allocation draw;
        float distance = 0.0f;
    };

    bool ensure_buffers(rhi::Device& device, Slot& s);
    gpu::FireStepData step_data(const Slot& s, std::uint32_t step) const;
    void pass(rhi::CommandList& cmd, const Slot& s, std::string_view label, rhi::ComputePipelineHandle pipeline,
              const UniformRing::Allocation& step, const gpu::FireDispatch& d, bool per_cell,
              std::uint32_t timing_slot = rhi::kNoTiming);
    void pack(rhi::CommandList& cmd, Slot& s, const UniformRing::Allocation& step, const gpu::FireDispatch& d);

    rhi::ComputePipelineHandle sources_, forces_, curl_, confine_, advect_, maccormack_, divergence_, jacobi_,
        gradient_, decay_, pack_, clear_, export_;
    rhi::GraphicsPipelineHandle draw_pipeline_;
    UniformRing ring_;
    std::array<Slot, kMaxVolumes> slots_{};
    std::array<std::uint32_t, kMaxVolumes> order_{};  // live slots, far to near
    std::uint32_t live_ = 0;
    glm::vec3 to_sun_{0.0f, 1.0f, 0.0f};
    bool simulate_ = true;
    Stats stats_;
};

}  // namespace engine
