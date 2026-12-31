// Fire volumes (README "Fire volumes"): what the simulation and the draw share. The simulation
// mirrors the CPU reference solver (engine/simulation/FireSolver.cpp) stage by stage and formula
// by formula; keep the two in step.
//
// Storage (per volume, FireVolumeRenderer): `work` holds float4 arrays of `cells` elements each:
//   velocity A / B  xyz m/s, w 1 = a solid cell (an obstacle)
//   scalars A / B   x smoke, y temperature (K above ambient), z fuel, w blast expansion (1/s)
//   scalars mid     the MacCormack forward pass
//   curl            xyz vorticity, w its length
// `fwork` holds float arrays: pressure A / B, divergence, fuel burned per second.
// Cell (x, y, z) is element x + nx (y + ny z); the array offsets come with each dispatch.

#ifndef FIRE_COMMON_SLANG
#define FIRE_COMMON_SLANG

static const uint kFireMaxSources = 8;
static const uint kFireMaxObstacles = 16;
static const uint kFireMaxBlasts = 8;

struct FireSource
{
    float4 position;  // xyz centre (volume space), w shape (0 sphere, 1 box, 2 disc)
    float4 size;      // xyz box half extents, w radius
    float4 rates;     // x fuel /s, y temperature K, z smoke /s, w 1 = continuous rates active this step
    float4 velocity;  // xyz m/s, w extent (radius or largest half extent)
    float4 burst;     // x fuel, y temperature, z smoke, w impulse (rim speed, m/s)
};

struct FireObstacle
{
    float4 position;  // xyz, w type (0 sphere, 1 box)
    float4 rotation;  // quaternion xyzw
    float4 size;      // xyz (sphere: x radius; box: half extents)
    float4 velocity;  // xyz m/s
};

// One simulation step of one volume (b0).
struct FireStepData
{
    uint4 cells;      // xyz cells, w count
    float4 grid;      // x cell size (m), y 1 / cell, z dt, w 1 = open sides and top
    float4 origin;    // xyz grid minimum corner (volume space), w unused
    float4 physics0;  // x ignition, y burn rate, z heat per fuel, w smoke per fuel
    float4 physics1;  // x expansion, y buoyancy (temperature), z buoyancy (smoke), w vorticity
    float4 decay;     // x cooling factor, y smoke factor, z fuel factor, w blast expansion factor (exp(-k dt))
    float4 forces;    // x wind blend (1 - exp(-wind dt)), y damping factor, z source velocity blend, w unused
    float4 wind;      // xyz m/s (volume space)
    float4 light;     // xyz direction toward the sun, w smoke extinction (1/m per unit)
    float4 light2;    // x fire extinction (1/m per unit fuel), yzw unused
    uint4 counts;     // x sources, y obstacles, z blasts, w flags: 1 burst this step, 2 MacCormack
    FireSource sources[kFireMaxSources];
    FireObstacle obstacles[kFireMaxObstacles];
    float4 blasts[kFireMaxBlasts * 2];  // per blast: (centre xyz, speed), (radius, 0, 0, 0)
};

// Which arrays a dispatch reads and writes (b1).
struct FireDispatch
{
    uint4 work0;  // x velocity in, y velocity out, z scalars in, w scalars out   (float4 offsets)
    uint4 work1;  // x scalars mid, y curl, z unused, w unused                    (float4 offsets)
    uint4 fwork;  // x pressure in, y pressure out, z divergence, w burned        (float offsets)
    uint4 misc;   // x 1 = the first Jacobi iteration (pressure in = 0), yzw unused
};

uint fireIndex(uint3 c, uint3 n) { return c.x + n.x * (c.y + n.y * c.z); }

// Volume-space centre of a cell.
float3 fireCellCenter(FireStepData d, uint3 c) { return d.origin.xyz + (float3(c) + 0.5) * d.grid.x; }

float fireSmoothEdge(float d01)
{
    float t = saturate((d01 - 0.5) / 0.5);
    return 1.0 - t * t * (3.0 - 2.0 * t);
}

// FireSolver.cpp source_weight.
float fireSourceWeight(FireSource s, float3 p, float cell)
{
    float3 d = p - s.position.xyz;
    uint shape = uint(s.position.w);
    if (shape == 0u)
    {
        float d01 = length(d) / max(s.size.w, 1e-4);
        return d01 >= 1.0 ? 0.0 : fireSmoothEdge(d01);
    }
    if (shape == 1u)
    {
        float3 h = max(s.size.xyz, float3(1e-4, 1e-4, 1e-4));
        float d01 = max(max(abs(d.x) / h.x, abs(d.y) / h.y), abs(d.z) / h.z);
        return d01 >= 1.0 ? 0.0 : fireSmoothEdge(d01);
    }
    if (abs(d.y) > 0.5 * cell + 1e-5) return 0.0;
    float d01 = sqrt(d.x * d.x + d.z * d.z) / max(s.size.w, 1e-4);
    return d01 >= 1.0 ? 0.0 : fireSmoothEdge(d01);
}

float3 fireRotateInverse(float4 q, float3 v)
{
    // Rotate by the conjugate quaternion.
    float3 u = -q.xyz;
    float3 t = 2.0 * cross(u, v);
    return v + q.w * t + cross(u, t);
}

bool fireInsideObstacle(FireObstacle o, float3 p)
{
    if (asuint(o.position.w) == 0u) return length(p - o.position.xyz) <= o.size.x;
    float3 l = fireRotateInverse(o.rotation, p - o.position.xyz);
    return abs(l.x) <= o.size.x && abs(l.y) <= o.size.y && abs(l.z) <= o.size.z;
}

// Blackbody radiance of a temperature (kelvin), sampled at three wavelengths (610, 550, 465 nm)
// and normalized to 1 for 555 nm at 1600 K: orange at 1500 K, yellow-white near 2500 K,
// growing roughly as T^4 (a hot core outshines the cooler edges).
float3 fireBlackbody(float kelvin)
{
    if (kelvin < 400.0) return float3(0.0, 0.0, 0.0);
    const float c2 = 14388.0;  // um K
    const float3 lambda = float3(0.610, 0.550, 0.465);
    float3 l5 = lambda * lambda * lambda * lambda * lambda;
    float3 b = 1.0 / (l5 * (exp(min(c2 / (lambda * kelvin), float3(80.0, 80.0, 80.0))) - 1.0));
    const float reference = 1.0 / (0.05277 * (exp(c2 / (0.555 * 1600.0)) - 1.0));
    return b / reference;
}

#endif
