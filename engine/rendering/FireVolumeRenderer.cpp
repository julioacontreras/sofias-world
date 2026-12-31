#include "rendering/FireVolumeRenderer.h"

#include <algorithm>
#include <cmath>

#include "core/Log.h"
#include "core/Profiler.h"
#include "simulation/FireSolver.h"

namespace engine {
namespace {

// Emission per metre of the blackbody colour at fire_intensity 1 (scene radiance units). With
// it a metre of gas at 1500 K glows about as bright as the particle fire's flames.
constexpr float kFireEmission = 2.0f;
constexpr float kPhaseAsymmetry = 0.3f;  // soot scatters forward a little
constexpr std::size_t kRingBytes = 1024 * 1024;

std::uint32_t groups3(std::uint32_t n) { return (n + 3u) / 4u; }

}  // namespace

bool FireVolumeRenderer::init(rhi::Device& device, PipelineRegistry& pipelines, rhi::Format hdr_format) {
    ENGINE_PROFILE_FUNCTION();
    using namespace rhi;
    const ShaderLibraryHandle sim = pipelines.load(device, "fire_simulate");
    const ShaderLibraryHandle render = pipelines.load(device, "fire_render");
    if (!sim.valid() || !render.valid()) return false;
    auto compute = [&](std::string_view entry, std::string_view name, std::uint32_t g, ComputePipelineHandle& out) {
        ComputePipelineDesc d;
        d.compute = {sim, entry};
        d.thread_group_size = g == 1 ? std::array<std::uint32_t, 3>{64, 1, 1} : std::array<std::uint32_t, 3>{4, 4, 4};
        d.debug_name = name;
        return pipelines.add(device, d, out);
    };
    bool ok = compute("fireSources", "Fire sources", 3, sources_);
    ok = compute("fireForces", "Fire forces", 3, forces_) && ok;
    ok = compute("fireCurl", "Fire curl", 3, curl_) && ok;
    ok = compute("fireConfine", "Fire vorticity confinement", 3, confine_) && ok;
    ok = compute("fireAdvect", "Fire advection", 3, advect_) && ok;
    ok = compute("fireMacCormack", "Fire MacCormack", 3, maccormack_) && ok;
    ok = compute("fireDivergence", "Fire divergence", 3, divergence_) && ok;
    ok = compute("fireJacobi", "Fire pressure (Jacobi)", 3, jacobi_) && ok;
    ok = compute("fireGradient", "Fire pressure gradient", 3, gradient_) && ok;
    ok = compute("fireDecay", "Fire decay", 3, decay_) && ok;
    ok = compute("firePack", "Fire render volume", 3, pack_) && ok;
    ok = compute("fireClear", "Fire clear", 1, clear_) && ok;
    ok = compute("fireExport", "Fire export", 1, export_) && ok;
    GraphicsPipelineDesc d;
    d.debug_name = "Fire";
    d.vertex = {render, "vertexMain"};
    d.fragment = {render, "fragmentMain"};
    d.cull_mode = CullMode::None;
    d.color_count = 1;
    d.color_formats[0] = hdr_format;
    d.blend[0].enable = true;  // color x transmittance + radiance
    d.blend[0].src_color = BlendFactor::One;
    d.blend[0].dst_color = BlendFactor::SrcAlpha;
    d.blend[0].src_alpha = BlendFactor::Zero;
    d.blend[0].dst_alpha = BlendFactor::One;
    ok = pipelines.add(device, d, draw_pipeline_) && ok;
    ok = ring_.init(device, kRingBytes, "Fire volume uniforms") && ok;
    return ok;
}

void FireVolumeRenderer::shutdown(rhi::Device& device) {
    for (Slot& s : slots_) {
        if (s.work.valid()) device.destroy(s.work);
        if (s.fwork.valid()) device.destroy(s.fwork);
        if (s.texture.valid()) device.destroy(s.texture);
        s = Slot{};
    }
    ring_.shutdown(device);
    live_ = 0;
}

bool FireVolumeRenderer::ensure_buffers(rhi::Device& device, Slot& s) {
    using namespace rhi;
    const std::uint32_t n = s.grid.count();
    if (s.capacity < n || !s.work.valid() || !s.fwork.valid()) {
        if (s.work.valid()) device.destroy(s.work);
        if (s.fwork.valid()) device.destroy(s.fwork);
        BufferDesc bd;
        bd.size = std::size_t{n} * 6u * 16u;
        bd.usage = BufferUsage::Storage;
        bd.debug_name = "Fire volume (float4 arrays)";
        s.work = device.create_buffer(bd);
        bd.size = std::size_t{n} * 4u * 4u;
        bd.debug_name = "Fire volume (float arrays)";
        s.fwork = device.create_buffer(bd);
        s.capacity = n;
    }
    if (s.texture_cells != s.grid.cells || !s.texture.valid()) {
        if (s.texture.valid()) device.destroy(s.texture);
        TextureDesc td;
        td.type = TextureType::Texture3D;
        td.width = s.grid.cells.x;
        td.height = s.grid.cells.y;
        td.depth = s.grid.cells.z;
        td.format = Format::RGBA16Float;
        td.usage = TextureUsage::Sampled | TextureUsage::Storage;
        td.debug_name = "Fire volume (render)";
        s.texture = device.create_texture(td);
        s.texture_cells = s.grid.cells;
        s.texture_state = ResourceState::Undefined;
    }
    return s.work.valid() && s.fwork.valid() && s.texture.valid();
}

void FireVolumeRenderer::set(rhi::Device& device, std::span<const RenderFireVolume> volumes) {
    std::array<bool, kMaxVolumes> seen{};
    stats_.dropped = 0;
    for (const RenderFireVolume& v : volumes) {
        if (v.id == 0 || !v.desc) continue;
        Slot* slot = nullptr;
        for (std::uint32_t i = 0; i < kMaxVolumes; ++i) {
            if (slots_[i].id == v.id) {
                slot = &slots_[i];
                seen[i] = true;
                break;
            }
        }
        if (slot == nullptr) {
            for (std::uint32_t i = 0; i < kMaxVolumes; ++i) {
                if (slots_[i].id == 0 && !seen[i]) {
                    slot = &slots_[i];
                    seen[i] = true;
                    break;
                }
            }
            if (slot == nullptr) {
                ++stats_.dropped;
                continue;
            }
            slot->id = v.id;
            slot->desc = v.desc;
            slot->grid = firevol::grid_size(*v.desc);
            slot->current = 0;
            slot->clear = true;
            slot->packed = false;
            if (!ensure_buffers(device, *slot)) {
                ENGINE_LOG_ERROR("Fire volume: could not create the GPU buffers of a {}x{}x{} grid", slot->grid.cells.x,
                                 slot->grid.cells.y, slot->grid.cells.z);
                slot->id = 0;
                continue;
            }
        }
        slot->desc = v.desc;  // scripts may change the look
        slot->position = v.position;
        slot->steps = std::min(v.steps, 4u);
        slot->ignite = v.ignite;
        slot->burning = v.burning;
        slot->time = v.time;
        slot->wind = v.wind;
        slot->intensity = v.intensity;
        slot->obstacle_count = static_cast<std::uint32_t>(std::min<std::size_t>(v.obstacles.size(), firevol::kMaxObstacles));
        std::copy_n(v.obstacles.begin(), slot->obstacle_count, slot->obstacles.begin());
        slot->blast_count = static_cast<std::uint32_t>(std::min<std::size_t>(v.blasts.size(), kMaxBlasts));
        std::copy_n(v.blasts.begin(), slot->blast_count, slot->blasts.begin());
    }
    for (std::uint32_t i = 0; i < kMaxVolumes; ++i) {
        if (!seen[i] && slots_[i].id != 0) {
            slots_[i].id = 0;  // freed; the buffers stay for the next volume
            slots_[i].desc.reset();
        }
    }
    stats_.gpu_bytes = 0;
    for (const Slot& s : slots_) {
        if (s.work.valid()) stats_.gpu_bytes += std::size_t{s.capacity} * (6u * 16u + 4u * 4u);
        if (s.texture.valid()) stats_.gpu_bytes += std::size_t{s.texture_cells.x} * s.texture_cells.y * s.texture_cells.z * 8u;
    }
}

void FireVolumeRenderer::prepare(const FrameInputs& in) {
    ring_.begin_frame(in.frame_index);
    simulate_ = in.simulate;
    to_sun_ = glm::length(in.to_sun) > 1e-6f ? glm::normalize(in.to_sun) : glm::vec3(0.0f, 1.0f, 0.0f);
    live_ = 0;
    stats_.volumes = 0;
    stats_.cells = 0;
    stats_.passes = 0;
    for (std::uint32_t i = 0; i < kMaxVolumes; ++i) {
        Slot& s = slots_[i];
        if (s.id == 0 || !s.desc) continue;
        const firevol::FireVolumeDesc& d = *s.desc;
        const glm::vec3 size = glm::vec3(s.grid.cells) * s.grid.cell;
        const glm::vec3 lo = s.position + firevol::grid_origin(d);
        gpu::FireDrawData dd{};
        dd.box_min = glm::vec4(lo, s.grid.cell);
        dd.box_size = glm::vec4(size, 1.0f);
        dd.look = glm::vec4(d.fire_intensity * s.intensity * kFireEmission, d.blackbody_scale, d.ambient_temperature,
                            d.smoke_extinction);
        dd.smoke_color = glm::vec4(d.smoke_color, d.fire_extinction);
        dd.sky = glm::vec4(in.sky_radiance, static_cast<float>(in.frame % 1024u));
        dd.sun = glm::vec4(in.sun_illuminance, kPhaseAsymmetry);
        dd.shade = glm::vec4(d.multiple_scattering, d.detail, 1.0f / std::max(d.detail_size, 0.01f),
                             std::fmod(s.time, 1000.0f));
        s.draw = ring_.push(dd);
        s.distance = glm::length(lo + 0.5f * size - in.camera);
        order_[live_++] = i;
        ++stats_.volumes;
        stats_.cells += s.grid.count();
    }
    std::sort(order_.begin(), order_.begin() + live_,
              [&](std::uint32_t a, std::uint32_t b) { return slots_[a].distance > slots_[b].distance; });
}

gpu::FireStepData FireVolumeRenderer::step_data(const Slot& s, std::uint32_t step) const {
    const firevol::FireVolumeDesc& d = *s.desc;
    const float dt = firevol::kFixedStep;
    gpu::FireStepData p{};
    p.cells = glm::uvec4(s.grid.cells, s.grid.count());
    p.grid = glm::vec4(s.grid.cell, 1.0f / s.grid.cell, dt, d.open_sides ? 1.0f : 0.0f);
    p.origin = glm::vec4(firevol::grid_origin(d), 0.0f);
    p.physics0 = glm::vec4(d.ignition, d.burn_rate, d.heat_per_fuel, d.smoke_per_fuel);
    p.physics1 = glm::vec4(d.expansion, d.buoyancy_temperature, d.buoyancy_smoke, d.vorticity);
    p.decay = glm::vec4(std::exp(-d.cooling * dt), std::exp(-d.smoke_dissipation * dt), std::exp(-d.fuel_dissipation * dt),
                        std::exp(-firevol::kBlastDecay * dt));
    p.forces = glm::vec4(1.0f - std::exp(-d.wind * dt), std::exp(-d.velocity_damping * dt), 1.0f - std::exp(-10.0f * dt),
                         0.0f);
    p.wind = glm::vec4(s.wind, 0.0f);
    p.light = glm::vec4(to_sun_, d.smoke_extinction);
    p.light2 = glm::vec4(d.fire_extinction, 0.0f, 0.0f, 0.0f);
    const bool burst = s.ignite && step == 0;
    const bool maccormack = d.maccormack;
    const float time = s.time + static_cast<float>(step) * dt;
    const std::uint32_t sources = std::min(d.source_count, firevol::kMaxSources);
    for (std::uint32_t k = 0; k < sources; ++k) {
        const firevol::SourceDesc& src = d.sources[k];
        gpu::FireSource& g = p.sources[k];
        g.position = glm::vec4(src.position, static_cast<float>(src.shape));
        g.size = glm::vec4(src.half_extents, src.radius);
        const bool continuous = s.burning && (src.duration <= 0.0f || time < src.duration);
        g.rates = glm::vec4(src.fuel, src.temperature, src.smoke, continuous ? 1.0f : 0.0f);
        g.velocity = glm::vec4(src.velocity, firevol::source_extent(src));
        g.burst = glm::vec4(src.burst_fuel, src.burst_temperature, src.burst_smoke, src.burst_impulse);
    }
    std::copy_n(s.obstacles.begin(), s.obstacle_count, p.obstacles);
    const std::uint32_t blasts = step == 0 ? s.blast_count : 0u;
    for (std::uint32_t b = 0; b < blasts; ++b) {
        p.blasts[2 * b] = glm::vec4(s.blasts[b].center, s.blasts[b].speed);
        p.blasts[2 * b + 1] = glm::vec4(s.blasts[b].radius, 0.0f, 0.0f, 0.0f);
    }
    p.counts = glm::uvec4(sources, s.obstacle_count, blasts, (burst ? 1u : 0u) | (maccormack ? 2u : 0u));
    return p;
}

void FireVolumeRenderer::pass(rhi::CommandList& cmd, const Slot& s, std::string_view label,
                              rhi::ComputePipelineHandle pipeline, const UniformRing::Allocation& step,
                              const gpu::FireDispatch& d, bool per_cell, std::uint32_t timing_slot) {
    using S = rhi::ResourceState;
    const UniformRing::Allocation da = ring_.push(d);
    if (!da) return;
    // Vulkan: every kernel reads what the previous one wrote (Metal tracks buffers itself).
    cmd.buffer_barrier(s.work, S::ShaderWrite, S::ShaderWrite);
    cmd.buffer_barrier(s.fwork, S::ShaderWrite, S::ShaderWrite);
    cmd.begin_compute_pass(label, timing_slot);
    cmd.set_compute_pipeline(pipeline);
    cmd.set_uniform_buffer(0, step.buffer, step.offset);
    cmd.set_uniform_buffer(1, da.buffer, da.offset);
    cmd.set_storage_buffer(8, s.work, 0);
    cmd.set_storage_buffer(9, s.fwork, 0);
    if (per_cell) {
        cmd.dispatch(groups3(s.grid.cells.x), groups3(s.grid.cells.y), groups3(s.grid.cells.z));
    } else {
        cmd.dispatch((s.grid.count() + 63u) / 64u);
    }
    cmd.end_compute_pass();
    ++stats_.passes;
}

void FireVolumeRenderer::pack(rhi::CommandList& cmd, Slot& s, const UniformRing::Allocation& step,
                              const gpu::FireDispatch& d) {
    using S = rhi::ResourceState;
    const UniformRing::Allocation da = ring_.push(d);
    if (!da) return;
    cmd.buffer_barrier(s.work, S::ShaderWrite, S::ShaderRead);
    cmd.barrier(s.texture, s.texture_state, S::ShaderWrite);
    cmd.begin_compute_pass("Fire render volume");
    cmd.set_compute_pipeline(pack_);
    cmd.set_uniform_buffer(0, step.buffer, step.offset);
    cmd.set_uniform_buffer(1, da.buffer, da.offset);
    cmd.set_storage_buffer(8, s.work, 0);
    cmd.set_storage_buffer(9, s.fwork, 0);
    cmd.set_storage_texture(0, s.texture);
    cmd.dispatch(groups3(s.grid.cells.x), groups3(s.grid.cells.y), groups3(s.grid.cells.z));
    cmd.end_compute_pass();
    cmd.barrier(s.texture, S::ShaderWrite, S::ShaderRead);
    cmd.buffer_barrier(s.work, S::ShaderRead, S::ShaderWrite);
    s.texture_state = S::ShaderRead;
    s.packed = true;
    ++stats_.passes;
}

void FireVolumeRenderer::record_simulation(rhi::CommandList& cmd, std::uint32_t timing_slot) {
    if (live_ == 0 || !simulate_) return;
    ENGINE_PROFILE_SCOPE("Record fire simulation");
    cmd.push_debug_group("Fire simulation");
    std::uint32_t last_volume = 0;
    for (std::uint32_t o = 0; o < live_; ++o) {
        if (slots_[order_[o]].steps > 0 || slots_[order_[o]].clear || !slots_[order_[o]].packed) last_volume = o;
    }
    for (std::uint32_t o = 0; o < live_; ++o) {
        Slot& s = slots_[order_[o]];
        const std::uint32_t n = s.grid.count();
        if (s.clear) {
            gpu::FireStepData p = step_data(s, 0);
            const UniformRing::Allocation a = ring_.push(p);
            if (!a) break;
            pass(cmd, s, "Fire clear", clear_, a, gpu::FireDispatch{}, false);
            s.clear = false;
            s.current = 0;
        }
        for (std::uint32_t k = 0; k < s.steps; ++k) {
            const UniformRing::Allocation a = ring_.push(step_data(s, k));
            if (!a) break;
            const std::uint32_t cur = s.current;
            const std::uint32_t vel_in = cur * n, vel_out = (1u - cur) * n;
            const std::uint32_t sc_in = 2u * n + cur * n, sc_out = 2u * n + (1u - cur) * n;
            gpu::FireDispatch d{};
            d.work0 = glm::uvec4(vel_in, vel_out, sc_in, sc_out);
            d.work1 = glm::uvec4(4u * n, 5u * n, 0u, 0u);
            d.fwork = glm::uvec4(0u, n, 2u * n, 3u * n);
            pass(cmd, s, "Fire sources", sources_, a, d, true);
            pass(cmd, s, "Fire forces", forces_, a, d, true);
            if (s.desc->vorticity > 0.0f) {
                pass(cmd, s, "Fire curl", curl_, a, d, true);
                pass(cmd, s, "Fire vorticity confinement", confine_, a, d, true);
            }
            pass(cmd, s, "Fire advection", advect_, a, d, true);
            if (s.desc->maccormack) pass(cmd, s, "Fire MacCormack", maccormack_, a, d, true);
            // The projection works on the advected velocity and scalars.
            gpu::FireDispatch q = d;
            q.work0 = glm::uvec4(vel_out, 0u, sc_out, 0u);
            pass(cmd, s, "Fire divergence", divergence_, a, q, true);
            const std::uint32_t iterations = std::max(s.desc->pressure_iterations, 1u);
            std::uint32_t pin = 0u, pout = n;
            for (std::uint32_t it = 0; it < iterations; ++it) {
                gpu::FireDispatch j = q;
                j.fwork = glm::uvec4(pin, pout, 2u * n, 3u * n);
                j.misc = glm::uvec4(it == 0 ? 1u : 0u, 0u, 0u, 0u);
                pass(cmd, s, "Fire pressure (Jacobi)", jacobi_, a, j, true);
                std::swap(pin, pout);
            }
            gpu::FireDispatch gr = q;
            gr.fwork = glm::uvec4(pin, 0u, 2u * n, 3u * n);  // pin: the last iteration's output
            pass(cmd, s, "Fire pressure gradient", gradient_, a, gr, true);
            const bool timed = o == last_volume && k + 1 == s.steps;
            pass(cmd, s, "Fire decay", decay_, a, q, true, timed ? timing_slot : rhi::kNoTiming);
            s.current = 1u - cur;
        }
        if (s.steps > 0 || !s.packed) {
            const UniformRing::Allocation a = ring_.push(step_data(s, 0));
            if (!a) break;
            gpu::FireDispatch d{};
            d.work0 = glm::uvec4(s.current * n, 0u, 2u * n + s.current * n, 0u);
            pack(cmd, s, a, d);
        }
    }
    cmd.pop_debug_group();
}

void FireVolumeRenderer::record_draw(rhi::CommandList& cmd, const UniformRing::Allocation& frame, rhi::TextureHandle hdr,
                                     rhi::TextureHandle depth, rhi::SamplerHandle linear_clamp,
                                     std::uint32_t timing_slot) {
    rhi::RenderPassDesc rp;
    rp.label = "Fire";
    rp.timing_slot = timing_slot;
    rp.color_count = 1;
    rp.colors[0] = {hdr, rhi::LoadOp::Load, rhi::StoreOp::Store, {}};
    cmd.begin_render_pass(rp);
    if (frame && draw_pipeline_.valid()) {
        cmd.set_pipeline(draw_pipeline_);
        cmd.set_uniform_buffer(0, frame.buffer, frame.offset);
        cmd.set_texture(1, depth);
        cmd.set_sampler(1, linear_clamp);
        for (std::uint32_t o = 0; o < live_; ++o) {
            const Slot& s = slots_[order_[o]];
            if (!s.packed || !s.draw) continue;
            cmd.set_uniform_buffer(1, s.draw.buffer, s.draw.offset);
            cmd.set_texture(0, s.texture);
            cmd.draw(3);
        }
    }
    cmd.end_render_pass();
}

std::size_t FireVolumeRenderer::export_bytes(std::uint64_t id) const {
    for (const Slot& s : slots_) {
        if (s.id == id) return std::size_t{s.grid.count()} * 2u * 16u;
    }
    return 0;
}

bool FireVolumeRenderer::record_export(rhi::CommandList& cmd, std::uint64_t id, rhi::BufferHandle readback) {
    for (Slot& s : slots_) {
        if (s.id != id || !s.desc) continue;
        const std::uint32_t n = s.grid.count();
        const UniformRing::Allocation a = ring_.push(step_data(s, 0));
        gpu::FireDispatch d{};
        d.work0 = glm::uvec4(s.current * n, 0u, 2u * n + s.current * n, 0u);
        const UniformRing::Allocation da = ring_.push(d);
        if (!a || !da) return false;
        using S = rhi::ResourceState;
        cmd.buffer_barrier(s.work, S::ShaderWrite, S::ShaderRead);
        cmd.begin_compute_pass("Fire export");
        cmd.set_compute_pipeline(export_);
        cmd.set_uniform_buffer(0, a.buffer, a.offset);
        cmd.set_uniform_buffer(1, da.buffer, da.offset);
        cmd.set_storage_buffer(8, s.work, 0);
        cmd.set_storage_buffer(9, s.fwork, 0);
        cmd.set_storage_buffer(10, readback, 0);
        cmd.dispatch((n + 63u) / 64u);
        cmd.end_compute_pass();
        cmd.buffer_barrier(s.work, S::ShaderRead, S::ShaderWrite);
        return true;
    }
    return false;
}

}  // namespace engine
