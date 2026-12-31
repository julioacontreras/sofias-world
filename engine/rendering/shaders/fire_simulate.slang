// Fire volumes: one fixed simulation step, kernel by kernel (README "Fire volumes"). Mirrors
// engine/simulation/FireSolver.cpp (the stage names below are its functions):
//   fireSources    mark_obstacles + apply_sources + combust     (in place, per cell)
//   fireForces     apply_forces (buoyancy, wind, damping, blasts) (in place)
//   fireCurl       add_vorticity_confinement, the curl
//   fireConfine    add_vorticity_confinement, the force          (in place)
//   fireAdvect     advect: velocity (out) and the scalars' forward pass (mid, or out without MacCormack)
//   fireMacCormack advect_scalar_maccormack: back pass, correction and limiter (out)
//   fireDivergence project: divergence minus the expansion
//   fireJacobi     project: one Jacobi iteration (pressure in -> out)
//   fireGradient   project: the pressure gradient subtracted     (in place)
//   fireDecay      decay                                         (in place)
// and per frame:
//   firePack       the render texture: smoke, temperature, fuel and the sun's transmittance
//   fireClear      zeroes a new volume's arrays
//   fireExport     copies velocity and scalars out (tests)
// Bindings: b0 FireStepData, b1 FireDispatch, u8 work (float4), u9 fwork (float), u0 render
// texture (RGBA16F 3D), u10 export (float4).

#include "include/fire_common.slang"

[[vk::binding(0)]] ConstantBuffer<FireStepData> step : register(b0);
[[vk::binding(1)]] ConstantBuffer<FireDispatch> dispatch : register(b1);
[[vk::binding(48)]] RWTexture3D<float4> renderVolume : register(u0);
[[vk::binding(72)]] RWStructuredBuffer<float4> work : register(u8, space1);
[[vk::binding(73)]] RWStructuredBuffer<float> fwork : register(u9, space1);
[[vk::binding(74)]] RWStructuredBuffer<float4> exportBuffer : register(u10, space1);

static const uint kSideFluid = 0u;
static const uint kSideSolid = 1u;
static const uint kSideOpen = 2u;

uint3 cells() { return step.cells.xyz; }
bool outside(uint3 id) { return any(id >= step.cells.xyz); }
uint idx(uint3 c) { return fireIndex(c, step.cells.xyz); }

// FireSolver::side: the neighbour along `axis` in direction `dir`.
uint side(int3 c, int axis, int dir, uint velocityArray)
{
    int3 n = int3(step.cells.xyz);
    int3 q = c;
    q[axis] += dir;
    if (q[axis] < 0 || q[axis] >= n[axis])
    {
        if (axis == 1 && dir < 0) return kSideSolid;  // the floor
        return step.grid.w != 0.0 ? kSideOpen : kSideSolid;
    }
    return work[velocityArray + idx(uint3(q))].w != 0.0 ? kSideSolid : kSideFluid;
}

// Trilinear sample of a float4 array at g in cell units (centres at i + 0.5), clamped.
float4 sample4(uint array, float3 g)
{
    float3 n = float3(step.cells.xyz) - 1.0;
    g = clamp(g - 0.5, float3(0.0, 0.0, 0.0), n);
    uint3 i0 = min(uint3(g), step.cells.xyz - 2u);
    float3 t = g - float3(i0);
    float4 c000 = work[array + idx(i0)];
    float4 c100 = work[array + idx(i0 + uint3(1, 0, 0))];
    float4 c010 = work[array + idx(i0 + uint3(0, 1, 0))];
    float4 c110 = work[array + idx(i0 + uint3(1, 1, 0))];
    float4 c001 = work[array + idx(i0 + uint3(0, 0, 1))];
    float4 c101 = work[array + idx(i0 + uint3(1, 0, 1))];
    float4 c011 = work[array + idx(i0 + uint3(0, 1, 1))];
    float4 c111 = work[array + idx(i0 + uint3(1, 1, 1))];
    float4 c00 = c000 + (c100 - c000) * t.x;
    float4 c10 = c010 + (c110 - c010) * t.x;
    float4 c01 = c001 + (c101 - c001) * t.x;
    float4 c11 = c011 + (c111 - c011) * t.x;
    float4 c0 = c00 + (c10 - c00) * t.y;
    float4 c1 = c01 + (c11 - c01) * t.y;
    return c0 + (c1 - c0) * t.z;
}

// The range of the 8 cells around g (MacCormack limiter).
void range4(uint array, float3 g, out float4 lo, out float4 hi)
{
    float3 n = float3(step.cells.xyz) - 1.0;
    g = clamp(g - 0.5, float3(0.0, 0.0, 0.0), n);
    uint3 i0 = min(uint3(g), step.cells.xyz - 2u);
    lo = hi = work[array + idx(i0)];
    for (uint k = 1u; k < 8u; ++k)
    {
        float4 v = work[array + idx(i0 + uint3(k & 1u, (k >> 1) & 1u, (k >> 2) & 1u))];
        lo = min(lo, v);
        hi = max(hi, v);
    }
}

// ---- mark_obstacles + apply_sources + combust ----------------------------------------------------
[shader("compute")]
[numthreads(4, 4, 4)]
void fireSources(uint3 id : SV_DispatchThreadID)
{
    if (outside(id)) return;
    uint i = idx(id);
    float3 p = fireCellCenter(step, id);
    float dt = step.grid.z;
    float4 vel = work[dispatch.work0.x + i];
    float4 s = work[dispatch.work0.z + i];
    // Obstacles: a solid cell takes its shape's velocity.
    vel.w = 0.0;
    for (uint o = 0u; o < step.counts.y; ++o)
    {
        if (fireInsideObstacle(step.obstacles[o], p))
        {
            vel = float4(step.obstacles[o].velocity.xyz, 1.0);
            break;
        }
    }
    bool solid = vel.w != 0.0;
    bool burst = (step.counts.w & 1u) != 0u;
    for (uint k = 0u; k < step.counts.x; ++k)
    {
        FireSource src = step.sources[k];
        bool continuous = src.rates.w != 0.0;
        if (!continuous && !burst) continue;
        float w = fireSourceWeight(src, p, step.grid.x);
        if (w <= 0.0 || solid) continue;
        if (continuous)
        {
            s.z = min(1.0, s.z + src.rates.x * dt * w);
            s.y = max(s.y, src.rates.y);
            s.x += src.rates.z * dt * w;
            if (any(src.velocity.xyz != float3(0.0, 0.0, 0.0)))
                vel.xyz += (src.velocity.xyz - vel.xyz) * (w * step.forces.z);
        }
        if (burst)
        {
            s.z = max(s.z, src.burst.x * w);
            s.y = max(s.y, src.burst.y);
            s.x += src.burst.z * w;
            if (src.burst.w > 0.0) s.w = max(s.w, 3.0 * src.burst.w / src.velocity.w);
        }
    }
    // Combustion.
    float burned = 0.0;
    if (s.z > 0.0 && s.y >= step.physics0.x)
    {
        float b = min(s.z, step.physics0.y * dt);
        s.z -= b;
        s.y += step.physics0.z * b;
        s.x += step.physics0.w * b;
        burned = b / dt;
    }
    work[dispatch.work0.x + i] = vel;
    work[dispatch.work0.z + i] = s;
    fwork[dispatch.fwork.w + i] = burned;
}

// ---- apply_forces (before the confinement) ----------------------------------------------------------
[shader("compute")]
[numthreads(4, 4, 4)]
void fireForces(uint3 id : SV_DispatchThreadID)
{
    if (outside(id)) return;
    uint i = idx(id);
    float4 vel = work[dispatch.work0.x + i];
    if (vel.w != 0.0) return;
    float4 s = work[dispatch.work0.z + i];
    float dt = step.grid.z;
    vel.y += (step.physics1.y * s.y - step.physics1.z * s.x) * dt;
    vel.xyz += (step.wind.xyz - vel.xyz) * step.forces.x;
    vel.xyz *= step.forces.y;
    if (step.counts.z > 0u)
    {
        float3 p = fireCellCenter(step, id);
        for (uint b = 0u; b < step.counts.z; ++b)
        {
            float4 bl = step.blasts[2u * b];
            float radius = step.blasts[2u * b + 1u].x;
            float3 d = p - bl.xyz;
            float len = length(d);
            if (len >= radius || len < 1e-6) continue;
            vel.xyz += d / len * (bl.w * (1.0 - len / radius));
        }
    }
    work[dispatch.work0.x + i] = vel;
}

float3 velAt(int3 c)
{
    int3 n = int3(step.cells.xyz);
    c = clamp(c, int3(0, 0, 0), n - 1);
    return work[dispatch.work0.x + idx(uint3(c))].xyz;
}

[shader("compute")]
[numthreads(4, 4, 4)]
void fireCurl(uint3 id : SV_DispatchThreadID)
{
    if (outside(id)) return;
    int3 c = int3(id);
    float inv2h = 0.5 * step.grid.y;
    float3 dx = (velAt(c + int3(1, 0, 0)) - velAt(c - int3(1, 0, 0))) * inv2h;
    float3 dy = (velAt(c + int3(0, 1, 0)) - velAt(c - int3(0, 1, 0))) * inv2h;
    float3 dz = (velAt(c + int3(0, 0, 1)) - velAt(c - int3(0, 0, 1))) * inv2h;
    float3 w = float3(dy.z - dz.y, dz.x - dx.z, dx.y - dy.x);
    work[dispatch.work1.y + idx(id)] = float4(w, length(w));
}

float curlLength(int3 c)
{
    int3 n = int3(step.cells.xyz);
    c = clamp(c, int3(0, 0, 0), n - 1);
    return work[dispatch.work1.y + idx(uint3(c))].w;
}

[shader("compute")]
[numthreads(4, 4, 4)]
void fireConfine(uint3 id : SV_DispatchThreadID)
{
    if (outside(id)) return;
    uint i = idx(id);
    float4 vel = work[dispatch.work0.x + i];
    if (vel.w != 0.0) return;
    int3 c = int3(id);
    float inv2h = 0.5 * step.grid.y;
    float3 eta = float3((curlLength(c + int3(1, 0, 0)) - curlLength(c - int3(1, 0, 0))) * inv2h,
                        (curlLength(c + int3(0, 1, 0)) - curlLength(c - int3(0, 1, 0))) * inv2h,
                        (curlLength(c + int3(0, 0, 1)) - curlLength(c - int3(0, 0, 1))) * inv2h);
    float len = length(eta);
    if (len < 1e-5) return;
    float3 w = work[dispatch.work1.y + i].xyz;
    vel.xyz += step.physics1.w * cross(eta / len, w) * step.grid.z;
    work[dispatch.work0.x + i] = vel;
}

// ---- advect ------------------------------------------------------------------------------------------
[shader("compute")]
[numthreads(4, 4, 4)]
void fireAdvect(uint3 id : SV_DispatchThreadID)
{
    if (outside(id)) return;
    uint i = idx(id);
    float4 vel = work[dispatch.work0.x + i];
    float k = step.grid.z * step.grid.y;
    float3 g = float3(id) + 0.5 - vel.xyz * k;
    float4 nv = vel.w != 0.0 ? vel : float4(sample4(dispatch.work0.x, g).xyz, vel.w);
    work[dispatch.work0.y + i] = nv;
    float4 s = sample4(dispatch.work0.z, g);
    s.w = work[dispatch.work0.z + i].w;  // the blast expansion stays where it is
    bool maccormack = (step.counts.w & 2u) != 0u;
    work[(maccormack ? dispatch.work1.x : dispatch.work0.w) + i] = s;
}

[shader("compute")]
[numthreads(4, 4, 4)]
void fireMacCormack(uint3 id : SV_DispatchThreadID)
{
    if (outside(id)) return;
    uint i = idx(id);
    float3 vel = work[dispatch.work0.x + i].xyz;
    float k = step.grid.z * step.grid.y;
    float4 forward = work[dispatch.work1.x + i];
    float4 back = sample4(dispatch.work1.x, float3(id) + 0.5 + vel * k);
    float4 orig = work[dispatch.work0.z + i];
    float4 v = forward + 0.5 * (orig - back);
    float4 lo, hi;
    range4(dispatch.work0.z, float3(id) + 0.5 - vel * k, lo, hi);
    for (uint c = 0u; c < 3u; ++c)
    {
        if (v[c] < lo[c] || v[c] > hi[c]) v[c] = forward[c];
    }
    v.w = orig.w;
    work[dispatch.work0.w + i] = v;
}

// ---- project -----------------------------------------------------------------------------------------
// The velocity component of a neighbour as the divergence sees it.
float neighbourComponent(int3 c, int axis, int dir, float own)
{
    uint sd = side(c, axis, dir, dispatch.work0.x);
    int3 q = c;
    q[axis] += dir;
    int3 n = int3(step.cells.xyz);
    if (sd == kSideFluid) return work[dispatch.work0.x + idx(uint3(q))][axis];
    if (sd == kSideOpen) return own;
    if (q[axis] >= 0 && q[axis] < n[axis]) return work[dispatch.work0.x + idx(uint3(q))][axis];
    return 0.0;  // the walls are still
}

[shader("compute")]
[numthreads(4, 4, 4)]
void fireDivergence(uint3 id : SV_DispatchThreadID)
{
    if (outside(id)) return;
    uint i = idx(id);
    float4 vel = work[dispatch.work0.x + i];
    if (vel.w != 0.0)
    {
        fwork[dispatch.fwork.z + i] = 0.0;
        return;
    }
    int3 c = int3(id);
    float inv2h = 0.5 * step.grid.y;
    float div = 0.0;
    for (int a = 0; a < 3; ++a)
    {
        float lo = neighbourComponent(c, a, -1, vel[a]);
        float hi = neighbourComponent(c, a, 1, vel[a]);
        div += (hi - lo) * inv2h;
    }
    float expansion = work[dispatch.work0.z + i].w;
    fwork[dispatch.fwork.z + i] = div - step.physics1.x * fwork[dispatch.fwork.w + i] - expansion;
}

float pressureIn(uint i) { return dispatch.misc.x != 0u ? 0.0 : fwork[dispatch.fwork.x + i]; }

[shader("compute")]
[numthreads(4, 4, 4)]
void fireJacobi(uint3 id : SV_DispatchThreadID)
{
    if (outside(id)) return;
    uint i = idx(id);
    if (work[dispatch.work0.x + i].w != 0.0)
    {
        fwork[dispatch.fwork.y + i] = 0.0;
        return;
    }
    int3 c = int3(id);
    float own = pressureIn(i);
    float sum = 0.0;
    for (int a = 0; a < 3; ++a)
    {
        for (int dir = -1; dir <= 1; dir += 2)
        {
            uint sd = side(c, a, dir, dispatch.work0.x);
            if (sd == kSideFluid)
            {
                int3 q = c;
                q[a] += dir;
                sum += pressureIn(idx(uint3(q)));
            }
            else if (sd == kSideSolid)
            {
                sum += own;
            }
        }
    }
    float h2 = step.grid.x * step.grid.x;
    fwork[dispatch.fwork.y + i] = (sum - h2 * fwork[dispatch.fwork.z + i]) / 6.0;
}

[shader("compute")]
[numthreads(4, 4, 4)]
void fireGradient(uint3 id : SV_DispatchThreadID)
{
    if (outside(id)) return;
    uint i = idx(id);
    float4 vel = work[dispatch.work0.x + i];
    if (vel.w != 0.0) return;  // keeps its obstacle's velocity
    int3 c = int3(id);
    float inv2h = 0.5 * step.grid.y;
    float own = fwork[dispatch.fwork.x + i];
    float3 grad;
    for (int a = 0; a < 3; ++a)
    {
        float p[2];
        for (int s = 0; s < 2; ++s)
        {
            int dir = s == 0 ? -1 : 1;
            uint sd = side(c, a, dir, dispatch.work0.x);
            int3 q = c;
            q[a] += dir;
            p[s] = sd == kSideFluid ? fwork[dispatch.fwork.x + idx(uint3(q))] : (sd == kSideSolid ? own : 0.0);
        }
        grad[a] = (p[1] - p[0]) * inv2h;
    }
    vel.xyz -= grad;
    work[dispatch.work0.x + i] = vel;
}

// ---- decay -------------------------------------------------------------------------------------------
[shader("compute")]
[numthreads(4, 4, 4)]
void fireDecay(uint3 id : SV_DispatchThreadID)
{
    if (outside(id)) return;
    uint i = idx(id);
    float4 s = work[dispatch.work0.z + i];
    if (work[dispatch.work0.x + i].w != 0.0)
    {
        s = float4(0.0, 0.0, 0.0, 0.0);
    }
    else
    {
        s.w *= step.decay.w;
        s.y = max(s.y * step.decay.x, 0.0);
        s.x = max(s.x * step.decay.y, 0.0);
        s.z = max(s.z * step.decay.z, 0.0);
    }
    work[dispatch.work0.z + i] = s;
}

// ---- per frame -----------------------------------------------------------------------------------------
// The render texture: smoke, temperature, fuel, and the transmittance toward the sun through the
// smoke (a march of one cell per step, nearest cell), so the smoke shadows itself and the fire.
[shader("compute")]
[numthreads(4, 4, 4)]
void firePack(uint3 id : SV_DispatchThreadID)
{
    if (outside(id)) return;
    uint i = idx(id);
    float4 s = work[dispatch.work0.z + i];
    float3 dir = step.light.xyz;
    float3 n = float3(step.cells.xyz);
    float3 g = float3(id) + 0.5 + dir;
    float depth = 0.0;
    for (uint k = 0u; k < 64u; ++k)
    {
        if (any(g < float3(0.0, 0.0, 0.0)) || any(g >= n)) break;
        float4 q = work[dispatch.work0.z + idx(uint3(g))];
        depth += q.x * step.light.w + q.z * step.light2.x;
        g += dir;
    }
    renderVolume[id] = float4(s.x, s.y, s.z, exp(-depth * step.grid.x));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void fireClear(uint3 id : SV_DispatchThreadID)
{
    uint n = step.cells.w;
    if (id.x >= n) return;
    for (uint a = 0u; a < 6u; ++a) work[a * n + id.x] = float4(0.0, 0.0, 0.0, 0.0);
    for (uint b = 0u; b < 4u; ++b) fwork[b * n + id.x] = 0.0;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void fireExport(uint3 id : SV_DispatchThreadID)
{
    uint n = step.cells.w;
    if (id.x >= n) return;
    exportBuffer[id.x] = work[dispatch.work0.x + id.x];
    exportBuffer[n + id.x] = work[dispatch.work0.z + id.x];
}
