// Fire volumes: the GPU simulation (fire_simulate.slang, run by FireVolumeRenderer) against the
// CPU reference solver (simulation/FireSolver.cpp). Runs the real compute shaders on the GPU (no
// window); skipped when no GPU device can be created.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include "rendering/FireVolumeRenderer.h"
#include "rendering/ShaderHotReload.h"
#include "rendering/rhi/Device.h"
#include "simulation/FireSolver.h"

using namespace engine;

namespace {

firevol::FireVolumeDesc test_volume() {
    firevol::FireVolumeDesc d;
    d.size = {1.0f, 1.5f, 1.0f};
    d.resolution = 24;
    d.pressure_iterations = 16;
    d.vorticity = 0.5f;
    d.expansion = 0.3f;
    firevol::SourceDesc& a = d.sources[0];
    a.shape = firevol::SourceShape::Sphere;
    a.position = {0.0f, 0.35f, 0.0f};
    a.radius = 0.2f;
    a.burst_fuel = 1.0f;
    a.burst_temperature = 1200.0f;
    a.burst_impulse = 2.0f;
    firevol::SourceDesc& b = d.sources[1];
    b.shape = firevol::SourceShape::Disc;
    b.position = {0.1f, 0.05f, 0.0f};
    b.radius = 0.2f;
    b.smoke = 2.0f;
    b.fuel = 1.0f;
    b.temperature = 600.0f;
    b.velocity = {0.0f, 0.5f, 0.0f};
    d.source_count = 2;
    return d;
}

}  // namespace

TEST_CASE("fire: GPU steps equal the CPU reference solver", "[fire][gpu]") {
    rhi::DeviceDesc dd;
    dd.shader_dir = ENGINE_SHADER_DIR;
    dd.frames_in_flight = 1;
    std::unique_ptr<rhi::Device> device = rhi::create_device(dd);
    if (!device) SKIP("no GPU device");

    PipelineRegistry pipelines;
    FireVolumeRenderer renderer;
    REQUIRE(renderer.init(*device, pipelines, rhi::Format::RGBA16Float));

    auto desc = std::make_shared<firevol::FireVolumeDesc>(test_volume());
    firevol::FireSolver cpu(*desc);
    cpu.ignite();

    firevol::Obstacle obstacle;
    obstacle.position = {-0.2f, 0.6f, 0.1f};
    obstacle.type = firevol::ObstacleType::Box;
    obstacle.rotation = {0.0f, 0.3826834f, 0.0f, 0.9238795f};  // 45 degrees about y
    obstacle.size = {0.12f, 0.08f, 0.12f};
    obstacle.velocity = {0.3f, 0.0f, 0.0f};
    const firevol::Blast blast{{0.3f, 0.5f, 0.0f}, 1.5f, 0.4f};
    const glm::vec3 wind(0.4f, 0.0f, -0.2f);

    constexpr int kSteps = 12;
    for (int k = 0; k < kSteps; ++k) {
        RenderFireVolume v;
        v.id = 7;
        v.desc = desc;
        v.steps = 1;
        v.ignite = k == 0;
        v.burning = true;
        v.time = static_cast<float>(k) * firevol::kFixedStep;
        v.wind = wind;
        v.obstacles = std::span<const firevol::Obstacle>(&obstacle, 1);
        if (k == 3) v.blasts = std::span<const firevol::Blast>(&blast, 1);
        renderer.set(*device, std::span<const RenderFireVolume>(&v, 1));
        FireVolumeRenderer::FrameInputs in;
        renderer.prepare(in);
        rhi::CommandList& cmd = device->begin_immediate();
        renderer.record_simulation(cmd, rhi::kNoTiming);
        REQUIRE(device->submit_immediate());

        firevol::StepInputs si;
        si.wind = wind;
        si.obstacles = std::span<const firevol::Obstacle>(&obstacle, 1);
        if (k == 3) si.blasts = std::span<const firevol::Blast>(&blast, 1);
        cpu.step(si);
    }

    rhi::BufferDesc bd;
    bd.size = renderer.export_bytes(7);
    REQUIRE(bd.size > 0);
    bd.usage = rhi::BufferUsage::Storage;
    bd.memory = rhi::MemoryType::Readback;
    const rhi::BufferHandle readback = device->create_buffer(bd);
    REQUIRE(readback.valid());
    {
        FireVolumeRenderer::FrameInputs in;
        renderer.prepare(in);
        rhi::CommandList& cmd = device->begin_immediate();
        REQUIRE(renderer.record_export(cmd, 7, readback));
        REQUIRE(device->submit_immediate());
    }
    const std::size_t n = cpu.grid().count();
    std::vector<glm::vec4> gpu(2 * n);
    std::memcpy(gpu.data(), device->mapped_data(readback), gpu.size() * sizeof(glm::vec4));

    float worst_v = 0.0f, worst_smoke = 0.0f, worst_t = 0.0f, worst_fuel = 0.0f;
    float max_v = 0.0f, max_smoke = 0.0f, max_t = 0.0f;
    std::size_t solid_mismatch = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const glm::vec3 gv(gpu[i]);
        worst_v = std::max(worst_v, glm::length(gv - cpu.velocity()[i]));
        max_v = std::max(max_v, glm::length(cpu.velocity()[i]));
        if ((gpu[i].w != 0.0f) != (cpu.solid()[i] != 0)) ++solid_mismatch;
        const glm::vec4 s = gpu[n + i];
        worst_smoke = std::max(worst_smoke, std::abs(s.x - cpu.smoke()[i]));
        worst_t = std::max(worst_t, std::abs(s.y - cpu.temperature()[i]));
        worst_fuel = std::max(worst_fuel, std::abs(s.z - cpu.fuel()[i]));
        max_smoke = std::max(max_smoke, cpu.smoke()[i]);
        max_t = std::max(max_t, cpu.temperature()[i]);
    }
    INFO("worst velocity " << worst_v << " of " << max_v << " m/s, smoke " << worst_smoke << " of " << max_smoke
                           << ", temperature " << worst_t << " of " << max_t << " K, fuel " << worst_fuel);
    CHECK(max_v > 0.1f);
    CHECK(max_smoke > 0.01f);
    CHECK(max_t > 500.0f);
    CHECK(solid_mismatch == 0);
    // Float differences between GPU and CPU math (FMA contraction, fast exp): small against the values.
    CHECK(worst_v < 1e-3f * std::max(max_v, 1.0f) + 1e-3f);
    CHECK(worst_smoke < 1e-3f * std::max(max_smoke, 1.0f));
    CHECK(worst_t < 1e-3f * max_t);
    CHECK(worst_fuel < 1e-3f);

    device->destroy(readback);
    renderer.shutdown(*device);
    pipelines.destroy_all(*device);
}
