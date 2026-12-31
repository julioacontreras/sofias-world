// Fire volumes: the raymarch (README "Fire volumes"). One full-screen triangle per volume, drawn
// far to near after the opaque scene and the clouds, before the particles, blended (One, SrcAlpha)
// onto the HDR color: color x transmittance + radiance. Each pixel's ray is clipped to the
// volume's box and to the scene depth, then marched at about one sample per cell from a start
// offset that changes every frame (the temporal anti-aliasing smooths it).
// Per sample (the render texture: smoke, temperature, fuel, transmittance toward the sun):
//   emission   blackbody(ambient + temperature x scale) x fire intensity, per metre
//   extinction smoke x smoke extinction + fuel x fire extinction
//   scattering soot albedo x (sun x (its transmittance x Henyey-Greenstein phase + bounce) + sky light)
// Bindings: b0 FrameData, b1 FireDrawData, t0 render volume, t1 scene depth, s1 linear clamp.

#include "include/common.slang"
#include "include/fire_common.slang"

struct FireDrawData
{
    float4 boxMin;     // xyz world minimum corner, w cell size (m)
    float4 boxSize;    // xyz world size, w step scale (samples per cell)
    float4 look;       // x fire intensity, y blackbody scale, z ambient temperature (K), w smoke extinction
    float4 smokeColor; // rgb soot albedo, w fire extinction
    float4 sky;        // rgb sky light (radiance), w frame number (jitter)
    float4 sun;        // rgb sun illuminance, w phase asymmetry g
    float4 shade;      // x multiple scattering (sunlight bounced inside the smoke), y detail, z 1 / detail size, w time (s)
};

[[vk::binding(0)]] ConstantBuffer<FrameData> frame : register(b0);
[[vk::binding(1)]] ConstantBuffer<FireDrawData> draw : register(b1);
[[vk::binding(16)]] Texture3D<float4> volume : register(t0);
[[vk::binding(17)]] Texture2D<float> sceneDepth : register(t1);
[[vk::binding(33)]] SamplerState linearClamp : register(s1);

struct VSOutput
{
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
};

[shader("vertex")]
VSOutput vertexMain(uint id : SV_VertexID)
{
    VSOutput output;
    output.uv = float2(float((id << 1) & 2), float(id & 2));
    output.position = float4(output.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return output;
}

float interleavedGradientNoise(float2 p)
{
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

float henyeyGreenstein(float cosTheta, float g)
{
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * PI * pow(max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4), 1.5));
}

// Value noise in 3D, 0..1 (as in fog_inject.slang).
float fireHash3(float3 p)
{
    p = frac(p * 0.3183099 + 0.1);
    p *= 17.0;
    return frac(p.x * p.y * p.z * (p.x + p.y + p.z));
}

float fireValueNoise(float3 p)
{
    float3 i = floor(p);
    float3 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(lerp(fireHash3(i), fireHash3(i + float3(1, 0, 0)), f.x),
                     lerp(fireHash3(i + float3(0, 1, 0)), fireHash3(i + float3(1, 1, 0)), f.x), f.y),
                lerp(lerp(fireHash3(i + float3(0, 0, 1)), fireHash3(i + float3(1, 0, 1)), f.x),
                     lerp(fireHash3(i + float3(0, 1, 1)), fireHash3(i + float3(1, 1, 1)), f.x), f.y), f.z);
}

// Billows, 0..1: rounded lumps (1 inside a lump, 0 in the creases between them), three octaves,
// rising and churning slowly with time.
float fireBillows(float3 q, float time)
{
    q += float3(0.0, -0.05 * time, 0.0);
    float b = 0.0;
    b += 0.55 * (1.0 - abs(fireValueNoise(q) * 2.0 - 1.0));
    b += 0.30 * (1.0 - abs(fireValueNoise(q * 2.13 + float3(5.2, 1.3, 7.7) + 0.03 * time) * 2.0 - 1.0));
    b += 0.15 * (1.0 - abs(fireValueNoise(q * 4.37 + float3(1.9, 8.1, 3.4) - 0.05 * time) * 2.0 - 1.0));
    return b;
}

[shader("fragment")]
float4 fragmentMain(VSOutput input) : SV_Target0
{
    float2 ndc = float2(input.uv.x * 2.0 - 1.0, 1.0 - input.uv.y * 2.0);
    float3 camera = frame.cameraPosition.xyz;
    float4 nearPoint = mul(frame.invViewProj, float4(ndc, 1.0, 1.0));  // reverse Z: 1 = near
    float3 dir = normalize(nearPoint.xyz / nearPoint.w - camera);

    // The ray through the box.
    float3 inv = 1.0 / (abs(dir) > 1e-6 ? dir : float3(1e-6, 1e-6, 1e-6));
    float3 t0 = (draw.boxMin.xyz - camera) * inv;
    float3 t1 = (draw.boxMin.xyz + draw.boxSize.xyz - camera) * inv;
    float3 tmin = min(t0, t1), tmax = max(t0, t1);
    float enter = max(max(max(tmin.x, tmin.y), tmin.z), 0.0);
    float leave = min(min(tmax.x, tmax.y), tmax.z);
    if (leave <= enter) return float4(0.0, 0.0, 0.0, 1.0);

    // Stop at the scene surface.
    float depth = sceneDepth.Load(int3(int2(input.position.xy), 0));
    if (depth > 0.0)
    {
        float4 sp = mul(frame.invViewProj, float4(ndc, depth, 1.0));
        leave = min(leave, length(sp.xyz / sp.w - camera));
        if (leave <= enter) return float4(0.0, 0.0, 0.0, 1.0);
    }

    float cell = draw.boxMin.w;
    float stepLength = cell / max(draw.boxSize.w, 0.25);
    uint count = min(uint(ceil((leave - enter) / stepLength)), 384u);
    stepLength = (leave - enter) / float(max(count, 1u));
    float jitter = frac(interleavedGradientNoise(input.position.xy) + draw.sky.w * 0.61803398875);

    float3 toSun = -frame.sunDirection.xyz;
    float phase = henyeyGreenstein(dot(dir, toSun), draw.sun.w);
    float3 invSize = 1.0 / draw.boxSize.xyz;
    float3 radiance = float3(0.0, 0.0, 0.0);
    float transmittance = 1.0;
    for (uint k = 0u; k < count; ++k)
    {
        float t = enter + (float(k) + jitter) * stepLength;
        float3 p = camera + dir * t;
        float4 s = volume.SampleLevel(linearClamp, (p - draw.boxMin.xyz) * invSize, 0);
        float smoke = max(s.x, 0.0);
        // Lumps finer than the grid: thinner in the creases, and lit by how much of the lump lies
        // between the sample and the sun (a look-up a third of a lump toward it).
        float lumpLight = 1.0;
        if (draw.shade.y > 0.0 && smoke > 1e-4)
        {
            float3 q = p * draw.shade.z;
            float lump = fireBillows(q, draw.shade.w);
            float towardSun = fireBillows(q + toSun * 0.35, draw.shade.w);
            smoke *= lerp(1.0, saturate(lump * 1.9 - 0.35), draw.shade.y);
            lumpLight = lerp(1.0, saturate(0.75 + (lump - towardSun) * 2.2), draw.shade.y);
        }
        float temperature = max(s.y, 0.0);
        float fuel = max(s.z, 0.0);
        float extinction = smoke * draw.look.w + fuel * draw.smokeColor.w;
        float3 emission = fireBlackbody(draw.look.z + temperature * draw.look.y) * draw.look.x;
        if (extinction <= 1e-5 && all(emission <= float3(1e-6, 1e-6, 1e-6))) continue;
        float segment = exp(-extinction * stepLength);
        // Scattered light of the segment (energy conserving), plus the gas's own glow.
        // Bounced sunlight: isotropic, a share of it reaches the shadowed inside too.
        float bounce = draw.shade.x * 0.0795775 * lerp(0.35, 1.0, s.w);
        float3 scattered = draw.smokeColor.rgb * (draw.sun.rgb * (s.w * phase * lumpLight + bounce) + draw.sky.rgb);
        float3 inScatter = extinction > 1e-5 ? scattered * (1.0 - segment) : float3(0.0, 0.0, 0.0);
        radiance += transmittance * (inScatter + emission * stepLength * (extinction > 1e-5 ? (1.0 - segment) / (extinction * stepLength) : 1.0));
        transmittance *= segment;
        if (transmittance < 0.003) break;
    }
    return float4(radiance, transmittance);
}
