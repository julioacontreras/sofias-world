// Hair-card shading (engine/rendering/README.md "Hair"). Included by pbr.slang after
// pbr_lighting.slang; used by materials with the glTF extra engine_hair, through entry points of their own.
//
// Hair is a bundle of cylinders, so it is shaded from the strand direction T instead of a surface
// normal: light reflected by a fibre leaves on a cone around it, which puts the highlight in a
// band across the strands. The terms follow the paths of Marschner et al. 2003 ("Light scattering
// from human hair fibers"), with cheap fits for their azimuthal parts:
//   R    reflection at the fibre's surface: white, tilted toward the root by the cuticle scales;
//   TRT  in, reflected at the back, out again: tinted by the hair colour, wider, toward the tip;
//   TT   straight through: tinted, only with the light behind the hair (the transmission);
//   plus a wrapped diffuse for the light that scatters between many fibres.
// N is the card's normal bent to the head's volume: it is never flipped for back faces (a card
// has no inside) and only says which side of the head the hair is on.
#pragma once

struct HairSurface
{
    float3 color;     // linear albedo of the hair
    float3 T;         // strand direction, root to tip
    float3 N;         // volume normal
    float3 V;
    float sinV;       // dot(T, V)
    float shift;      // of this strand (sine units)
    float width1;     // longitudinal width (standard deviation, sine units) of R
    float width2;     // of TRT
    float transmission;  // times how thin the hair is here
    float3 tint0;     // of the surface reflection: white with a hint of the hair's hue
    float3 tint1;     // colour of one pass through the fibre (TT)
    float3 tint2;     // of two (TRT)
};

// How far (m) toward the light the shadow lookup of hair starts: light gets through a few
// millimetres of loose strands, and without it each card is black in the shadow of the next.
static const float kHairShadowOffset = 0.006;

// The alpha test's threshold ranges over cutoff +- this much with temporal anti-aliasing, so the
// edge of a strand is kept in a share of the frames (its coverage) and resolves to a soft edge;
// texels above cutoff + kHairDitherBand (the core of a lock) are always there.
static const float kHairDitherBand = 0.25;

// Interleaved gradient noise (Jimenez 2014) plus a golden-ratio step per frame, so the thresholds of
// a pixel cover the range evenly over any few frames. `phase`: frame.ssrParams.w.
float hairAlphaThreshold(float cutoff, float2 pixel, float phase)
{
    float noise = frac(52.9829189 * frac(dot(floor(pixel), float2(0.06711056, 0.00583715))) + 0.61803399 * phase);
    return max(cutoff + (noise * 2.0 - 1.0) * kHairDitherBand, 1.0 / 255.0);
}

float hairGaussian(float x, float width)
{
    float t = x / width;
    return exp(-0.5 * t * t) * (0.39894228 / width);
}

HairSurface makeHair(float3 color, float3 strand, float3 N, float3 V, float roughness, float4 params, float id)
{
    HairSurface h;
    h.color = color;
    h.T = strand;
    h.N = N;
    h.V = V;
    h.sinV = dot(strand, V);
    // Every strand has its own tilt: the band breaks up into fine threads. The id averages out in
    // the texture's mips, so far away the band is smooth and does not sparkle.
    h.shift = params.x + (id - 0.5) * 0.2;
    h.width1 = max(roughness * roughness * 0.7, 0.05);
    h.width2 = max(params.y * params.y, 0.04);
    // Light only gets through where the hair is thin along the view: at the head's outline and in
    // loose locks, where the volume normal turns away from the viewer.
    float facing = abs(dot(N, V));
    h.transmission = params.z * lerp(1.0, 0.15, smoothstep(0.1, 0.7, facing));
    float3 c = max(color, 1e-3);
    h.tint0 = lerp(1.0, c / max(c.r, max(c.g, c.b)), 0.6) * (0.4 + 0.8 * id);
    h.tint1 = pow(c, 0.7);
    h.tint2 = pow(c, 0.6);
    return h;
}

// Scattered radiance per unit of incoming illuminance from direction L (pi-normalized: a white
// diffuse surface facing the light gives 1 / pi). `lit`: the light's visibility.
float3 hairScatter(HairSurface h, float3 L, float diffuseWeight)
{
    float sinL = dot(h.T, L);
    float cosL = sqrt(saturate(1.0 - sinL * sinL));
    float cosV = sqrt(saturate(1.0 - h.sinV * h.sinV));
    float VoL = dot(h.V, L);
    // Azimuth between light and view around the strand: 1 = same side, -1 = opposite sides.
    float cosPhi = clamp((VoL - sinL * h.sinV) / max(cosL * cosV, 1e-3), -1.0, 1.0);
    float cosHalfPhi = sqrt(0.5 + 0.5 * cosPhi);
    float NoL = dot(h.N, L);
    float side = smoothstep(-0.1, 0.6, NoL);  // highlights only on the light's side of the head
    float s = sinL + h.sinV;

    // R: Fresnel of keratin (F0 0.0465) at the half angle.
    // Held below 0.2 at grazing angles: there a full-strength white rim would turn dark hair grey.
    float fresnel = min(0.0465 + 0.9535 * pow(1.0 - sqrt(saturate(0.5 + 0.5 * VoL)), 5.0), 0.2);
    float3 specular = h.tint0 * (hairGaussian(s + h.shift, h.width1) * 0.35 * cosHalfPhi * fresnel * side);
    // TRT: brightest with light and view on the same side.
    specular += h.tint2 * (hairGaussian(s - 1.5 * h.shift, h.width2) * 0.08 * exp(2.5 * (cosPhi - 1.0)) * side);
    // TT: a forward lobe, seen against the light.
    specular += h.tint1 * (hairGaussian(s, 0.35) * 1.4 * exp(-3.65 * (cosPhi + 1.0)) * h.transmission);
    // Many fibres: wrapped around the volume, weaker along the strand's own direction.
    float wrapped = saturate((NoL + 0.4) / 1.96);
    float3 diffuse = h.color * (diffuseWeight / PI * wrapped * (0.4 + 0.6 * cosL));
    return diffuse + specular * cosL;
}

// The light's visibility: the lookup starts toward the light, whatever side the card faces.
float hairSunShadow(HairSurface h, float3 worldPosition, float3 L, float viewDepth, out uint cascade)
{
    return sunShadow(worldPosition + L * kHairShadowOffset, L, 1.0, viewDepth, cascade);
}

// The punctual lights (pbr_lighting.slang punctualLights) with the hair's scattering: no early out
// for lights behind the surface, which are the ones that shine through.
float3 hairPunctualLights(HairSurface h, float3 worldPosition, float diffuseWeight)
{
    float3 sum = 0.0;
    uint count = min(frame.debug.z, kMaxLights);
    for (uint i = 0; i < count; ++i)
    {
        Light light = frame.lights[i];
        float3 toLight = light.positionRange.xyz - worldPosition;
        float d2 = max(dot(toLight, toLight), 1e-4);
        float3 L = toLight * rsqrt(d2);
        float attenuation = punctualAttenuation(light, L, d2);
        if (attenuation <= 0.0) continue;
        attenuation *= localLightShadow(i, worldPosition + L * kHairShadowOffset, toLight, L, 1.0, shadowSampler);
        sum += hairScatter(h, L, diffuseWeight) * light.color.rgb * attenuation;
    }
    return sum;
}

// Ambient light: the irradiance on the volume, wrapped by the scattering between fibres, plus a
// soft sheen of the surroundings in the hair's own colour. The mirror-like environment reflection
// of the standard material (which turns dark hair grey) is not used.
float3 hairAmbient(HairSurface h, float3 irradiance, float3 environment, float ao)
{
    float3 sheen = lerp(h.tint2, 1.0, 0.15) * (0.06 * saturate(1.0 - h.sinV * h.sinV));
    return h.color * irradiance * multiBounceAO(ao, h.color) + environment * sheen * (ao * ao);
}

// Reflection direction of the strand facing the viewer (its normal is the part of the volume
// normal that is perpendicular to it).
float3 hairReflection(HairSurface h)
{
    float3 n = h.N - h.T * dot(h.T, h.N);
    float len = length(n);
    n = len > 1e-3 ? n / len : h.N;
    return reflect(-h.V, n);
}
