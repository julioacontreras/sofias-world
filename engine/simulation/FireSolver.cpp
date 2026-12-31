#include "simulation/FireSolver.h"

#include <algorithm>
#include <cmath>

namespace engine::firevol {
namespace {

float smooth_edge(float d01) {
    // 1 inside half the radius, smooth to 0 at the edge.
    const float t = std::clamp((d01 - 0.5f) / 0.5f, 0.0f, 1.0f);
    return 1.0f - t * t * (3.0f - 2.0f * t);
}

glm::vec3 rotate_inverse(const glm::vec4& q, const glm::vec3& v) {
    const glm::quat r(q.w, q.x, q.y, q.z);
    return glm::inverse(r) * v;
}

}  // namespace

float source_weight(const SourceDesc& s, const glm::vec3& p, float cell) {
    const glm::vec3 d = p - s.position;
    switch (s.shape) {
    case SourceShape::Sphere: {
        const float r = std::max(s.radius, 1e-4f);
        const float d01 = glm::length(d) / r;
        return d01 >= 1.0f ? 0.0f : smooth_edge(d01);
    }
    case SourceShape::Box: {
        const glm::vec3 h = glm::max(s.half_extents, glm::vec3(1e-4f));
        const float d01 = std::max({std::abs(d.x) / h.x, std::abs(d.y) / h.y, std::abs(d.z) / h.z});
        return d01 >= 1.0f ? 0.0f : smooth_edge(d01);
    }
    case SourceShape::Disc: {
        if (std::abs(d.y) > 0.5f * cell + 1e-5f) return 0.0f;
        const float r = std::max(s.radius, 1e-4f);
        const float d01 = std::sqrt(d.x * d.x + d.z * d.z) / r;
        return d01 >= 1.0f ? 0.0f : smooth_edge(d01);
    }
    }
    return 0.0f;
}

float source_extent(const SourceDesc& s) {
    return s.shape == SourceShape::Box ? std::max({s.half_extents.x, s.half_extents.y, s.half_extents.z, 1e-4f})
                                       : std::max(s.radius, 1e-4f);
}

glm::vec3 source_outward(const SourceDesc& s, const glm::vec3& p, float& distance01) {
    glm::vec3 d = p - s.position;
    if (s.shape == SourceShape::Disc) d.y = 0.0f;
    const float len = glm::length(d);
    const float r = source_extent(s);
    distance01 = std::min(len / r, 1.0f);
    return len > 1e-6f ? d / len : glm::vec3(0.0f, 1.0f, 0.0f);
}

bool inside_obstacle(const Obstacle& o, const glm::vec3& p) {
    if (o.type == ObstacleType::Sphere) return glm::length(p - o.position) <= o.size.x;
    const glm::vec3 l = rotate_inverse(o.rotation, p - o.position);
    return std::abs(l.x) <= o.size.x && std::abs(l.y) <= o.size.y && std::abs(l.z) <= o.size.z;
}

FireSolver::FireSolver(const FireVolumeDesc& desc) : desc_(desc), grid_(grid_size(desc)), origin_(grid_origin(desc)) {
    const std::size_t n = grid_.count();
    vel_.assign(n, glm::vec3(0.0f));
    vel_tmp_ = curl_ = vel_;
    smoke_.assign(n, 0.0f);
    temp_ = fuel_ = burned_ = expansion_ = pressure_ = pressure_tmp_ = divergence_ = tmp_a_ = tmp_b_ = smoke_;
    solid_.assign(n, 0);
}

void FireSolver::ignite() {
    burning_ = true;
    burst_pending_ = true;
    time_ = 0.0f;
}

void FireSolver::extinguish() { burning_ = false; }

glm::vec3 FireSolver::cell_center(std::uint32_t x, std::uint32_t y, std::uint32_t z) const {
    return origin_ + (glm::vec3(x, y, z) + 0.5f) * grid_.cell;
}

// ---- Sampling ----------------------------------------------------------------------------------

float FireSolver::sample(const std::vector<float>& f, glm::vec3 g) const {
    const glm::vec3 n = glm::vec3(grid_.cells) - 1.0f;
    g = glm::clamp(g - 0.5f, glm::vec3(0.0f), n);
    const glm::uvec3 i0 = glm::min(glm::uvec3(g), grid_.cells - 2u);
    const glm::vec3 t = g - glm::vec3(i0);
    auto at = [&](std::uint32_t dx, std::uint32_t dy, std::uint32_t dz) { return f[index(i0.x + dx, i0.y + dy, i0.z + dz)]; };
    const float c00 = at(0, 0, 0) + (at(1, 0, 0) - at(0, 0, 0)) * t.x;
    const float c10 = at(0, 1, 0) + (at(1, 1, 0) - at(0, 1, 0)) * t.x;
    const float c01 = at(0, 0, 1) + (at(1, 0, 1) - at(0, 0, 1)) * t.x;
    const float c11 = at(0, 1, 1) + (at(1, 1, 1) - at(0, 1, 1)) * t.x;
    const float c0 = c00 + (c10 - c00) * t.y;
    const float c1 = c01 + (c11 - c01) * t.y;
    return c0 + (c1 - c0) * t.z;
}

glm::vec3 FireSolver::sample(const std::vector<glm::vec3>& f, glm::vec3 g) const {
    const glm::vec3 n = glm::vec3(grid_.cells) - 1.0f;
    g = glm::clamp(g - 0.5f, glm::vec3(0.0f), n);
    const glm::uvec3 i0 = glm::min(glm::uvec3(g), grid_.cells - 2u);
    const glm::vec3 t = g - glm::vec3(i0);
    auto at = [&](std::uint32_t dx, std::uint32_t dy, std::uint32_t dz) { return f[index(i0.x + dx, i0.y + dy, i0.z + dz)]; };
    const glm::vec3 c00 = glm::mix(at(0, 0, 0), at(1, 0, 0), t.x);
    const glm::vec3 c10 = glm::mix(at(0, 1, 0), at(1, 1, 0), t.x);
    const glm::vec3 c01 = glm::mix(at(0, 0, 1), at(1, 0, 1), t.x);
    const glm::vec3 c11 = glm::mix(at(0, 1, 1), at(1, 1, 1), t.x);
    return glm::mix(glm::mix(c00, c10, t.y), glm::mix(c01, c11, t.y), t.z);
}

void FireSolver::sample_range(const std::vector<float>& f, glm::vec3 g, float& lo, float& hi) const {
    const glm::vec3 n = glm::vec3(grid_.cells) - 1.0f;
    g = glm::clamp(g - 0.5f, glm::vec3(0.0f), n);
    const glm::uvec3 i0 = glm::min(glm::uvec3(g), grid_.cells - 2u);
    lo = hi = f[index(i0.x, i0.y, i0.z)];
    for (std::uint32_t k = 1; k < 8; ++k) {
        const float v = f[index(i0.x + (k & 1u), i0.y + ((k >> 1) & 1u), i0.z + ((k >> 2) & 1u))];
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
}

// ---- Stages ------------------------------------------------------------------------------------

void FireSolver::mark_obstacles(std::span<const Obstacle> obstacles) {
    const std::size_t count = std::min<std::size_t>(obstacles.size(), kMaxObstacles);
    for (std::uint32_t z = 0; z < grid_.cells.z; ++z) {
        for (std::uint32_t y = 0; y < grid_.cells.y; ++y) {
            for (std::uint32_t x = 0; x < grid_.cells.x; ++x) {
                const std::uint32_t i = index(x, y, z);
                const glm::vec3 p = cell_center(x, y, z);
                solid_[i] = 0;
                for (std::size_t o = 0; o < count; ++o) {
                    if (inside_obstacle(obstacles[o], p)) {
                        solid_[i] = 1;
                        vel_[i] = obstacles[o].velocity;  // a solid cell's velocity is its obstacle's
                        break;
                    }
                }
            }
        }
    }
}

void FireSolver::apply_sources(float dt) {
    const bool burst = burst_pending_;
    burst_pending_ = false;
    const float approach = 1.0f - std::exp(-10.0f * dt);
    for (std::uint32_t s = 0; s < desc_.source_count && s < kMaxSources; ++s) {
        const SourceDesc& src = desc_.sources[s];
        const bool continuous = burning_ && (src.duration <= 0.0f || time_ < src.duration);
        if (!continuous && !burst) continue;
        for (std::uint32_t z = 0; z < grid_.cells.z; ++z) {
            for (std::uint32_t y = 0; y < grid_.cells.y; ++y) {
                for (std::uint32_t x = 0; x < grid_.cells.x; ++x) {
                    const glm::vec3 p = cell_center(x, y, z);
                    const float w = source_weight(src, p, grid_.cell);
                    if (w <= 0.0f) continue;
                    const std::uint32_t i = index(x, y, z);
                    if (solid_[i]) continue;
                    if (continuous) {
                        fuel_[i] = std::min(1.0f, fuel_[i] + src.fuel * dt * w);
                        temp_[i] = std::max(temp_[i], src.temperature);  // the igniter heats the whole shape
                        smoke_[i] += src.smoke * dt * w;
                        if (src.velocity != glm::vec3(0.0f)) vel_[i] += (src.velocity - vel_[i]) * (w * approach);
                    }
                    if (burst) {
                        fuel_[i] = std::max(fuel_[i], src.burst_fuel * w);
                        temp_[i] = std::max(temp_[i], src.burst_temperature);
                        smoke_[i] += src.burst_smoke * w;
                        // A blast: the gas in the shape expands (a divergence the projection turns into
                        // an outward flow; a velocity pushed outward would be projected away). A ball
                        // of radius R whose rim moves at v has divergence 3 v / R.
                        if (src.burst_impulse > 0.0f) {
                            expansion_[i] = std::max(expansion_[i], 3.0f * src.burst_impulse / source_extent(src));
                        }
                    }
                }
            }
        }
    }
}

void FireSolver::combust(float dt) {
    burned_total_ = 0.0f;
    const float max_burn = desc_.burn_rate * dt;
    for (std::size_t i = 0; i < fuel_.size(); ++i) {
        burned_[i] = 0.0f;
        if (fuel_[i] <= 0.0f || temp_[i] < desc_.ignition) continue;
        const float b = std::min(fuel_[i], max_burn);
        fuel_[i] -= b;
        temp_[i] += desc_.heat_per_fuel * b;
        smoke_[i] += desc_.smoke_per_fuel * b;
        burned_[i] = b / dt;  // fuel per second
        burned_total_ += b / dt;
    }
}

void FireSolver::add_vorticity_confinement(float dt) {
    if (desc_.vorticity <= 0.0f) return;
    const glm::ivec3 n(grid_.cells);
    const float inv2h = 0.5f / grid_.cell;
    auto v = [&](int x, int y, int z) {
        x = std::clamp(x, 0, n.x - 1);
        y = std::clamp(y, 0, n.y - 1);
        z = std::clamp(z, 0, n.z - 1);
        return vel_[index(x, y, z)];
    };
    for (int z = 0; z < n.z; ++z) {
        for (int y = 0; y < n.y; ++y) {
            for (int x = 0; x < n.x; ++x) {
                const glm::vec3 dx = (v(x + 1, y, z) - v(x - 1, y, z)) * inv2h;
                const glm::vec3 dy = (v(x, y + 1, z) - v(x, y - 1, z)) * inv2h;
                const glm::vec3 dz = (v(x, y, z + 1) - v(x, y, z - 1)) * inv2h;
                curl_[index(x, y, z)] = {dy.z - dz.y, dz.x - dx.z, dx.y - dy.x};
            }
        }
    }
    auto w = [&](int x, int y, int z) {
        x = std::clamp(x, 0, n.x - 1);
        y = std::clamp(y, 0, n.y - 1);
        z = std::clamp(z, 0, n.z - 1);
        return glm::length(curl_[index(x, y, z)]);
    };
    for (int z = 0; z < n.z; ++z) {
        for (int y = 0; y < n.y; ++y) {
            for (int x = 0; x < n.x; ++x) {
                const std::uint32_t i = index(x, y, z);
                if (solid_[i]) continue;
                const glm::vec3 eta{(w(x + 1, y, z) - w(x - 1, y, z)) * inv2h, (w(x, y + 1, z) - w(x, y - 1, z)) * inv2h,
                                    (w(x, y, z + 1) - w(x, y, z - 1)) * inv2h};
                const float len = glm::length(eta);
                if (len < 1e-5f) continue;
                vel_[i] += desc_.vorticity * glm::cross(eta / len, curl_[i]) * dt;
            }
        }
    }
}

void FireSolver::apply_forces(const StepInputs& in, float dt) {
    const float wind_k = 1.0f - std::exp(-desc_.wind * dt);
    const float damp = std::exp(-desc_.velocity_damping * dt);
    for (std::uint32_t z = 0; z < grid_.cells.z; ++z) {
        for (std::uint32_t y = 0; y < grid_.cells.y; ++y) {
            for (std::uint32_t x = 0; x < grid_.cells.x; ++x) {
                const std::uint32_t i = index(x, y, z);
                if (solid_[i]) continue;
                glm::vec3& u = vel_[i];
                u.y += (desc_.buoyancy_temperature * temp_[i] - desc_.buoyancy_smoke * smoke_[i]) * dt;
                u += (in.wind - u) * wind_k;
                u *= damp;
                if (!in.blasts.empty()) {
                    const glm::vec3 p = cell_center(x, y, z);
                    for (const Blast& b : in.blasts) {
                        const glm::vec3 d = p - b.center;
                        const float len = glm::length(d);
                        if (len >= b.radius || len < 1e-6f) continue;
                        u += d / len * (b.speed * (1.0f - len / b.radius));
                    }
                }
            }
        }
    }
    add_vorticity_confinement(dt);
}

void FireSolver::advect_scalar(const std::vector<float>& src, std::vector<float>& dst, float dt) const {
    const float k = dt / grid_.cell;
    for (std::uint32_t z = 0; z < grid_.cells.z; ++z) {
        for (std::uint32_t y = 0; y < grid_.cells.y; ++y) {
            for (std::uint32_t x = 0; x < grid_.cells.x; ++x) {
                const std::uint32_t i = index(x, y, z);
                const glm::vec3 g = glm::vec3(x, y, z) + 0.5f - vel_[i] * k;
                dst[i] = sample(src, g);
            }
        }
    }
}

void FireSolver::advect_scalar_maccormack(std::vector<float>& field, float dt) {
    if (!desc_.maccormack) {
        advect_scalar(field, tmp_a_, dt);
        field.swap(tmp_a_);
        return;
    }
    advect_scalar(field, tmp_a_, dt);    // forward
    advect_scalar(tmp_a_, tmp_b_, -dt);  // back again
    const float k = dt / grid_.cell;
    for (std::uint32_t z = 0; z < grid_.cells.z; ++z) {
        for (std::uint32_t y = 0; y < grid_.cells.y; ++y) {
            for (std::uint32_t x = 0; x < grid_.cells.x; ++x) {
                const std::uint32_t i = index(x, y, z);
                float v = tmp_a_[i] + 0.5f * (field[i] - tmp_b_[i]);
                float lo = 0.0f, hi = 0.0f;
                sample_range(field, glm::vec3(x, y, z) + 0.5f - vel_[i] * k, lo, hi);
                if (v < lo || v > hi) v = tmp_a_[i];  // limiter: fall back to first order
                tmp_b_[i] = v;
            }
        }
    }
    field.swap(tmp_b_);
}

void FireSolver::advect(float dt) {
    const float k = dt / grid_.cell;
    for (std::uint32_t z = 0; z < grid_.cells.z; ++z) {
        for (std::uint32_t y = 0; y < grid_.cells.y; ++y) {
            for (std::uint32_t x = 0; x < grid_.cells.x; ++x) {
                const std::uint32_t i = index(x, y, z);
                vel_tmp_[i] = solid_[i] ? vel_[i] : sample(vel_, glm::vec3(x, y, z) + 0.5f - vel_[i] * k);
            }
        }
    }
    // Scalars ride the velocity before this step's advection (both read the same field).
    advect_scalar_maccormack(smoke_, dt);
    advect_scalar_maccormack(temp_, dt);
    advect_scalar_maccormack(fuel_, dt);
    vel_.swap(vel_tmp_);
}

FireSolver::Side FireSolver::side(int x, int y, int z, int axis, int dir) const {
    glm::ivec3 c(x, y, z);
    c[axis] += dir;
    const glm::ivec3 n(grid_.cells);
    if (c[axis] < 0 || c[axis] >= n[axis]) {
        if (axis == 1 && dir < 0) return Side::Solid;  // the floor
        return desc_.open_sides ? Side::Open : Side::Solid;
    }
    return solid_[index(c.x, c.y, c.z)] ? Side::Solid : Side::Fluid;
}

void FireSolver::project() {
    const glm::ivec3 n(grid_.cells);
    const float h = grid_.cell;
    const float inv2h = 0.5f / h;
    // Divergence, with the expansion of burning gas as its target.
    for (int z = 0; z < n.z; ++z) {
        for (int y = 0; y < n.y; ++y) {
            for (int x = 0; x < n.x; ++x) {
                const std::uint32_t i = index(x, y, z);
                if (solid_[i]) {
                    divergence_[i] = 0.0f;
                    continue;
                }
                float div = 0.0f;
                for (int a = 0; a < 3; ++a) {
                    float comp[2];
                    for (int s = 0; s < 2; ++s) {
                        const int dir = s == 0 ? -1 : 1;
                        const Side sd = side(x, y, z, a, dir);
                        glm::ivec3 c(x, y, z);
                        c[a] += dir;
                        if (sd == Side::Fluid) comp[s] = vel_[index(c.x, c.y, c.z)][a];
                        else if (sd == Side::Open) comp[s] = vel_[i][a];
                        else if (c[a] >= 0 && c[a] < n[a]) comp[s] = vel_[index(c.x, c.y, c.z)][a];
                        else comp[s] = 0.0f;  // the walls are still
                    }
                    div += (comp[1] - comp[0]) * inv2h;
                }
                divergence_[i] = div - desc_.expansion * burned_[i] - expansion_[i];
            }
        }
    }
    // Jacobi: sum of the neighbours' pressure - 6 p = h^2 div.
    std::fill(pressure_.begin(), pressure_.end(), 0.0f);
    const float h2 = h * h;
    for (std::uint32_t it = 0; it < desc_.pressure_iterations; ++it) {
        for (int z = 0; z < n.z; ++z) {
            for (int y = 0; y < n.y; ++y) {
                for (int x = 0; x < n.x; ++x) {
                    const std::uint32_t i = index(x, y, z);
                    if (solid_[i]) {
                        pressure_tmp_[i] = 0.0f;
                        continue;
                    }
                    float sum = 0.0f;
                    for (int a = 0; a < 3; ++a) {
                        for (int dir = -1; dir <= 1; dir += 2) {
                            const Side sd = side(x, y, z, a, dir);
                            if (sd == Side::Fluid) {
                                glm::ivec3 c(x, y, z);
                                c[a] += dir;
                                sum += pressure_[index(c.x, c.y, c.z)];
                            } else if (sd == Side::Solid) {
                                sum += pressure_[i];  // no flow through: the same pressure
                            }  // Open: 0
                        }
                    }
                    pressure_tmp_[i] = (sum - h2 * divergence_[i]) / 6.0f;
                }
            }
        }
        pressure_.swap(pressure_tmp_);
    }
    // Subtract the gradient.
    for (int z = 0; z < n.z; ++z) {
        for (int y = 0; y < n.y; ++y) {
            for (int x = 0; x < n.x; ++x) {
                const std::uint32_t i = index(x, y, z);
                if (solid_[i]) continue;  // keeps its obstacle's velocity
                glm::vec3 grad(0.0f);
                for (int a = 0; a < 3; ++a) {
                    float p[2];
                    for (int s = 0; s < 2; ++s) {
                        const int dir = s == 0 ? -1 : 1;
                        const Side sd = side(x, y, z, a, dir);
                        glm::ivec3 c(x, y, z);
                        c[a] += dir;
                        p[s] = sd == Side::Fluid ? pressure_[index(c.x, c.y, c.z)] : sd == Side::Solid ? pressure_[i] : 0.0f;
                    }
                    grad[a] = (p[1] - p[0]) * inv2h;
                }
                vel_[i] -= grad;
            }
        }
    }
}

float FireSolver::divergence_rms() const {
    const glm::ivec3 n(grid_.cells);
    const float inv2h = 0.5f / grid_.cell;
    double sum = 0.0;
    std::size_t count = 0;
    for (int z = 0; z < n.z; ++z) {
        for (int y = 0; y < n.y; ++y) {
            for (int x = 0; x < n.x; ++x) {
                const std::uint32_t i = index(x, y, z);
                if (solid_[i]) continue;
                float div = 0.0f;
                for (int a = 0; a < 3; ++a) {
                    float comp[2];
                    for (int s = 0; s < 2; ++s) {
                        const int dir = s == 0 ? -1 : 1;
                        const Side sd = side(x, y, z, a, dir);
                        glm::ivec3 c(x, y, z);
                        c[a] += dir;
                        if (sd == Side::Fluid) comp[s] = vel_[index(c.x, c.y, c.z)][a];
                        else if (sd == Side::Open) comp[s] = vel_[i][a];
                        else if (c[a] >= 0 && c[a] < n[a]) comp[s] = vel_[index(c.x, c.y, c.z)][a];
                        else comp[s] = 0.0f;
                    }
                    div += (comp[1] - comp[0]) * inv2h;
                }
                sum += static_cast<double>(div) * div;
                ++count;
            }
        }
    }
    return count == 0 ? 0.0f : static_cast<float>(std::sqrt(sum / static_cast<double>(count)));
}

void FireSolver::decay(float dt) {
    const float cool = std::exp(-desc_.cooling * dt);
    const float smoke = std::exp(-desc_.smoke_dissipation * dt);
    const float fuel = std::exp(-desc_.fuel_dissipation * dt);
    const float expand = std::exp(-kBlastDecay * dt);
    for (std::size_t i = 0; i < temp_.size(); ++i) {
        if (solid_[i]) {
            temp_[i] = smoke_[i] = fuel_[i] = expansion_[i] = 0.0f;
            continue;
        }
        expansion_[i] *= expand;
        temp_[i] = std::max(temp_[i] * cool, 0.0f);
        smoke_[i] = std::max(smoke_[i] * smoke, 0.0f);
        fuel_[i] = std::max(fuel_[i] * fuel, 0.0f);
    }
}

void FireSolver::step(const StepInputs& in) {
    const float dt = kFixedStep;
    mark_obstacles(in.obstacles);
    apply_sources(dt);
    combust(dt);
    apply_forces(in, dt);
    advect(dt);
    project();
    decay(dt);
    time_ += dt;
}

// ---- Summaries -----------------------------------------------------------------------------------

float FireSolver::total_smoke() const {
    double s = 0.0;
    for (float v : smoke_) s += v;
    return static_cast<float>(s);
}

float FireSolver::total_fuel() const {
    double s = 0.0;
    for (float v : fuel_) s += v;
    return static_cast<float>(s);
}

float FireSolver::max_temperature() const {
    float m = 0.0f;
    for (float v : temp_) m = std::max(m, v);
    return m;
}

glm::vec3 FireSolver::heat_center() const {
    double w = 0.0;
    glm::dvec3 c(0.0);
    for (std::uint32_t z = 0; z < grid_.cells.z; ++z) {
        for (std::uint32_t y = 0; y < grid_.cells.y; ++y) {
            for (std::uint32_t x = 0; x < grid_.cells.x; ++x) {
                const float t = temp_[index(x, y, z)];
                if (t <= 0.0f) continue;
                w += t;
                c += glm::dvec3(cell_center(x, y, z)) * static_cast<double>(t);
            }
        }
    }
    if (w <= 0.0) return origin_ + 0.5f * desc_.size;
    return glm::vec3(c / w);
}

bool FireSolver::visible() const {
    for (std::size_t i = 0; i < smoke_.size(); ++i) {
        if (smoke_[i] > 0.01f || temp_[i] > 50.0f) return true;
    }
    return false;
}

}  // namespace engine::firevol
