// Volumetric fog, step 1 (Wronski 2014, Hillaire 2015): per froxel (16 x 16 pixels x 64
// exponential depth slices), the medium's scattering and extinction and the light it
// scatters toward the camera: the sun through the cascaded shadow map (light shafts), the
// sky (irradiance cube) and the punctual lights, with a Henyey-Greenstein phase function.
// The sample position is jittered along the froxel every frame and the result is blended
// with last frame's volume, reprojected (temporal accumulation removes the jitter noise and
// shadow-map aliasing). Output: rgb in-scattered radiance per metre, a extinction per metre.
// Bindings: b0 FrameData, b1 FogData, t0 cascaded shadow map, t1 irradiance cube,
// t2 last frame's volume, t4 cloud shadow map, s0 linear clamp, s1 shadow comparison sampler,
// u3 output, buffer 8 the fog cover's values.
// Fog cover (README "Fog cover"): a dense mist where a world grid of 0..1 values says, up to a
// height, broken up by a drifting value noise that also moves its edges.

#include "include/common.slang"
#include "include/cloud_shadow.slang"

struct FogData
{
    float4x4 invViewProj;
    float4x4 prevViewProj;
    float4x4 view;
    float4x4 prevView;
    float4 grid;        // xyz froxels, w frame index
    float4 depth;       // x first slice depth, y last, z log(y / x), w history weight (0 = none)
    float4 medium;      // x density (1/m), y anisotropy g, z height falloff (1/m), w base height (m)
    float4 albedo;      // rgb scattering albedo, w ambient scale
    float4 jitter;      // xyz sample offset in the froxel, w atmosphere medium on
    float4 atmosphere;  // rgb Rayleigh scattering at the ground (1/m), w Mie scattering (1/m)
    float4 cover0;      // xy world x, z of the first value, zw 1 / cell size
    float4 cover1;      // xy values along x and z, z top height (m), w softness (m)
    float4 cover2;      // rgb albedo, w density (1/m); 0 = no cover
    float4 cover3;      // x edge noise (m), y anisotropy g, z drift (m)
};

[[vk::binding(0)]] ConstantBuffer<FrameData> frame : register(b0);
[[vk::binding(1)]] ConstantBuffer<FogData> fog : register(b1);
[[vk::binding(16)]] Texture2DArray<float> shadowMap : register(t0);
[[vk::binding(17)]] TextureCube irradianceMap : register(t1);
[[vk::binding(18)]] Texture3D<float4> history : register(t2);
[[vk::binding(20)]] Texture2D<float> cloudShadowMap : register(t4);
[[vk::binding(32)]] SamplerState linearClamp : register(s0);
[[vk::binding(33)]] SamplerComparisonState shadowSampler : register(s1);
[[vk::binding(51)]] RWTexture3D<float4> output : register(u3);
[[vk::binding(72)]] StructuredBuffer<uint> coverValues : register(t8, space1);

float phaseHG(float cosTheta, float g)
{
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * PI * pow(max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4), 1.5));
}

float sunVisibility(float3 p, float viewDepth)
{
    if (frame.shadowParams.w == 0.0) return 1.0;
    uint cascade = kCascadeCount;
    for (uint c = 0; c < kCascadeCount; ++c)
    {
        if (viewDepth < frame.cascadeSplits[c]) { cascade = c; break; }
    }
    if (cascade >= kCascadeCount) return 1.0;
    float4 clip = mul(frame.cascadeViewProj[cascade], float4(p, 1.0));
    float2 uv = clip.xy * float2(0.5, -0.5) + 0.5;
    if (any(uv < 0.0) || any(uv > 1.0) || clip.z < 0.0 || clip.z > 1.0) return 1.0;
    return shadowMap.SampleCmpLevelZero(shadowSampler, float3(uv, float(cascade)), clip.z);
}

// Value noise in 3D, 0..1.
float hash3(float3 p)
{
    p = frac(p * 0.3183099 + 0.1);
    p *= 17.0;
    return frac(p.x * p.y * p.z * (p.x + p.y + p.z));
}

float valueNoise(float3 p)
{
    float3 i = floor(p);
    float3 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(lerp(hash3(i), hash3(i + float3(1, 0, 0)), f.x),
                     lerp(hash3(i + float3(0, 1, 0)), hash3(i + float3(1, 1, 0)), f.x), f.y),
                lerp(lerp(hash3(i + float3(0, 0, 1)), hash3(i + float3(1, 0, 1)), f.x),
                     lerp(hash3(i + float3(0, 1, 1)), hash3(i + float3(1, 1, 1)), f.x), f.y), f.z);
}

float coverValue(int2 c)
{
    int2 size = int2(fog.cover1.xy);
    c = clamp(c, int2(0, 0), size - 1);
    uint i = uint(c.y * size.x + c.x);
    return float((coverValues[i >> 2] >> ((i & 3u) * 8u)) & 0xFFu) / 255.0;
}

// The cover's extinction (1/m) at p.
float coverDensity(float3 p)
{
    if (fog.cover2.w <= 0.0) return 0.0;
    float softness = max(fog.cover1.w, 0.01);
    float height = 1.0 - smoothstep(fog.cover1.z - softness, fog.cover1.z + softness, p.y);
    if (height <= 0.0) return 0.0;
    // Noise drifting along +x and slowly rising: billows inside, ragged edges.
    float3 q = p * 0.045 + float3(fog.cover3.z * 0.045, fog.cover3.z * 0.01, fog.cover3.z * 0.02);
    float n = valueNoise(q) * 0.6 + valueNoise(q * 2.3 + 11.7) * 0.4;
    float2 warp = (float2(valueNoise(q * 0.7 + 3.1), valueNoise(q * 0.7 + 7.9)) - 0.5) * 2.0 * fog.cover3.x;
    float2 g = (p.xz + warp - fog.cover0.xy) * fog.cover0.zw;
    int2 c = int2(floor(g));
    float2 f = g - float2(c);
    float v = lerp(lerp(coverValue(c), coverValue(c + int2(1, 0)), f.x),
                   lerp(coverValue(c + int2(0, 1)), coverValue(c + int2(1, 1)), f.x), f.y);
    // Thin where the value is partial (an edge or a fading cell), full inside.
    float body = saturate(v * 1.6 - (1.0 - n) * 0.6);
    // The top of the bank is lumpy.
    height *= saturate(0.55 + n * 0.9);
    return fog.cover2.w * body * height;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    uint3 grid = uint3(fog.grid.xyz);
    if (any(id >= grid)) return;
    float3 cell = float3(id) + fog.jitter.xyz;
    float2 uv = cell.xy / float2(grid.xy);
    float zFrac = cell.z / float(grid.z);
    float viewDepth = fog.depth.x * exp(zFrac * fog.depth.z);

    // View ray through the froxel (unjittered), and the point at that view depth.
    float3 camera = frame.cameraPosition.xyz;
    float4 nearPoint = mul(fog.invViewProj, float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 1.0, 1.0));
    float3 dir = normalize(nearPoint.xyz / nearPoint.w - camera);
    float depthPerMetre = -mul(fog.view, float4(camera + dir, 1.0)).z;
    float3 p = camera + dir * (viewDepth / max(depthPerMetre, 1e-4));

    // Fog cover (README "Fog cover"). It is dense and changes fast with height (its top, the
    // canopy's shadows inside it), so one jittered sample per froxel flickers: it is averaged
    // over four fixed depths across the froxel's slice instead. Where there is some, the whole
    // froxel is then evaluated at the slice's middle (no jitter) and takes no history (below):
    // blended, it would drag behind a moving camera.
    float cover = 0.0;
    float coverSun = 1.0;
    if (fog.cover2.w > 0.0)
    {
        float z0 = float(id.z) / float(grid.z), z1 = float(id.z + 1) / float(grid.z);
        float perDepth = 1.0 / max(depthPerMetre, 1e-4);
        // Four samples spread across the froxel (a rotated grid in x, y and depth strata):
        // the cover's edges are sharper than a froxel is wide.
        const float2 spread[4] = { float2(-0.375, -0.125), float2(0.125, -0.375),
                                   float2(0.375, 0.125), float2(-0.125, 0.375) };
        for (uint k = 0; k < 4; ++k)
        {
            float2 suv = (float2(id.xy) + 0.5 + spread[k]) / float2(grid.xy);
            float4 sp = mul(fog.invViewProj, float4(suv.x * 2.0 - 1.0, 1.0 - suv.y * 2.0, 1.0, 1.0));
            float3 sdir = normalize(sp.xyz / sp.w - camera);
            float sPerDepth = 1.0 / max(-mul(fog.view, float4(camera + sdir, 1.0)).z, 1e-4);
            float d = fog.depth.x * exp(lerp(z0, z1, (float(k) + 0.5) * 0.25) * fog.depth.z);
            cover += coverDensity(camera + sdir * (d * sPerDepth));
        }
        cover *= 0.25;
        if (cover > 0.0)
        {
            viewDepth = fog.depth.x * exp(lerp(z0, z1, 0.5) * fog.depth.z);
            p = camera + dir * (viewDepth * perDepth);
            // Four taps 3 m apart: the canopy's shadows inside the mist sway in the wind.
            coverSun = 0.25 * (sunVisibility(p + float3(1.5, 0.0, 1.5), viewDepth) +
                               sunVisibility(p + float3(-1.5, 0.0, 1.5), viewDepth) +
                               sunVisibility(p + float3(1.5, 0.0, -1.5), viewDepth) +
                               sunVisibility(p + float3(-1.5, 0.0, -1.5), viewDepth)) *
                       cloudShadow(frame, cloudShadowMap, linearClamp, p);
        }
    }

    // Medium: height fog, plus the atmosphere's own air (aerial perspective) in sky mode.
    float density = fog.medium.x * exp(-fog.medium.z * max(p.y - fog.medium.w, 0.0));
    float3 scattering = density * fog.albedo.rgb;
    float extinction = density;
    float3 coverScattering = cover * fog.cover2.rgb;
    extinction += cover;
    float3 toSun = -frame.sunDirection.xyz;
    float cosSun = dot(toSun, dir);
    // Cloud shadows too: shafts of light between the clouds.
    float visibility = sunVisibility(p, viewDepth) * cloudShadow(frame, cloudShadowMap, linearClamp, p);
    float3 sunLight = frame.sunColor.rgb * visibility;
    // Sky light: the irradiance cube stores E / pi, the radiance of a uniform sky; the
    // average of the upper and lower hemispheres stands for the light arriving from all
    // directions (an isotropic phase function integrates it to its mean).
    float3 ambient = 0.5 * (irradianceMap.SampleLevel(linearClamp, float3(0.0, 1.0, 0.0), 0).rgb +
                            irradianceMap.SampleLevel(linearClamp, float3(0.0, -1.0, 0.0), 0).rgb) *
                     frame.iblParams.x * fog.albedo.w;
    float3 inscatter = scattering * (sunLight * phaseHG(cosSun, fog.medium.y) + ambient) +
                       coverScattering * (frame.sunColor.rgb * coverSun * phaseHG(cosSun, fog.cover3.y) + ambient);

    // Punctual lights (unshadowed).
    uint count = min(frame.debug.z, kMaxLights);
    for (uint i = 0; i < count; ++i)
    {
        Light light = frame.lights[i];
        float3 toLight = light.positionRange.xyz - p;
        float d2 = max(dot(toLight, toLight), 1e-2);
        float3 L = toLight * rsqrt(d2);
        float attenuation = 1.0 / d2;
        float range = light.positionRange.w;
        if (range > 0.0)
        {
            float r = d2 / (range * range);
            float w = saturate(1.0 - r * r);
            attenuation *= w * w;
        }
        if (light.directionType.w > 0.5)
        {
            float a = saturate(dot(light.directionType.xyz, -L) * light.spot.x + light.spot.y);
            attenuation *= a * a;
        }
        inscatter += (scattering * phaseHG(dot(L, dir), fog.medium.y) +
                      coverScattering * phaseHG(dot(L, dir), fog.cover3.y)) * light.color.rgb * attenuation;
    }

    if (fog.jitter.w != 0.0)
    {
        // Air: Rayleigh (phase 3/16pi (1 + c^2)) and Mie (g 0.8), ground-level density.
        float3 rayleigh = fog.atmosphere.rgb;
        float mie = fog.atmosphere.w;
        float phaseR = 3.0 / (16.0 * PI) * (1.0 + cosSun * cosSun);
        inscatter += (rayleigh * phaseR + mie * phaseHG(cosSun, 0.8)) * sunLight + (rayleigh + mie) * ambient;
        extinction += dot(rayleigh, float3(0.3333, 0.3333, 0.3333)) + mie * 1.1;
    }
    float4 current = float4(inscatter, extinction);

    // Temporal accumulation: last frame's value at this point.
    if (fog.depth.w > 0.0)
    {
        float4 prevClip = mul(fog.prevViewProj, float4(p, 1.0));
        float prevDepth = -mul(fog.prevView, float4(p, 1.0)).z;
        if (prevClip.w > 0.0 && prevDepth > 0.0)
        {
            float2 prevUv = prevClip.xy / prevClip.w * float2(0.5, -0.5) + 0.5;
            float prevZ = log(max(prevDepth, fog.depth.x) / fog.depth.x) / fog.depth.z;
            float3 uvw = float3(prevUv, prevZ);
            if (all(uvw >= 0.0) && all(uvw <= 1.0))
            {
                float4 previous = history.SampleLevel(linearClamp, uvw, 0);
                // With a fog cover there is no jitter and no history (the renderer sets
                // depth.w to 0, README "Fog cover").
                current = lerp(previous, current, fog.depth.w);
            }
        }
    }
    output[id] = current;
}
