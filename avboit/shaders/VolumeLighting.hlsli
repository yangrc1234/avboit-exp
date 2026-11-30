// SPDX-License-Identifier: MIT
#ifndef AVBOIT_VOLUME_LIGHTING
#define AVBOIT_VOLUME_LIGHTING
#include "VolumeMomentEncoding.hlsli"
#ifndef VOLUME_LIGHT_SPACE
#define VOLUME_LIGHT_SPACE space0
#endif
cbuffer VolumeLightConstants : register(b2, VOLUME_LIGHT_SPACE)
{
    float4 VolumeLights[44]; // 40..43: world-space incident radiance SH in the [1,x,y,z] basis
};
SamplerComparisonState VolumeShadowComparison : register(s4, VOLUME_LIGHT_SPACE);
Texture2DArray<float> RegularLightDepth : register(t28, VOLUME_LIGHT_SPACE);
Texture2DArray<float4> LightMoments : register(t29, VOLUME_LIGHT_SPACE);
Texture2DArray<float> LightOpticalDepth : register(t31, VOLUME_LIGHT_SPACE);

float4 LightTransform(float4 p, uint base)
{
    return p.x * VolumeLights[base] + p.y * VolumeLights[base + 1] + p.z * VolumeLights[base + 2] +
           p.w * VolumeLights[base + 3];
}
float MomentDepth(float deviceZ, uint slice)
{
    // Spot moments use linear light distance rather than hyperbolic device Z.
    float d = slice == 2 ? ((2.5 / (24.9 * deviceZ + .1)) - .1) / 24.9 : 1. - deviceZ;
    return saturate(d) * 2. - 1.;
}
// Three-node quadrature with the receiver as one node. The other two nodes
// bound the CDF compatible with four power moments (MBOIT, 2018).
float MomentCdf(float4 b, float z)
{
    b = lerp(b, float4(0., 1. / 3., 0., 1. / 5.), .0005);
    float d1 = max(b.y - b.x * b.x, 1e-7);
    float l21 = (b.z - b.x * b.y) / d1;
    float d2 = max(b.w - b.y * b.y - l21 * l21 * d1, 1e-7);
    float3 c = float3(1., z - b.x, z * z - b.y - l21 * (z - b.x));
    c.y /= d1;
    c.z /= d2;
    c.y -= l21 * c.z;
    c.x -= b.x * c.y + b.y * c.z;
    if (abs(c.z) < 1e-6)
        return z > b.x ? 1. : 0.;
    float p = c.y / c.z, q = c.x / c.z;
    float root = sqrt(max(p * p * .25 - q, 1e-8));
    float a = -p * .5 - root, d = -p * .5 + root;
    // Lagrange basis integrated against moments yields each quadrature weight.
    float w0 = (b.y - (a + d) * b.x + a * d) / ((z - a) * (z - d));
    float w1 = (b.y - (z + d) * b.x + z * d) / ((a - z) * (a - d));
    float w2 = 1. - w0 - w1;
    float cdf = (a < z ? w1 : 0.) + (d < z ? w2 : 0.) + .5 * w0;
    return isfinite(cdf) ? saturate(cdf) : (z > b.x ? 1. : 0.);
}
float SampleVolumeOpticalDepth(float3 world, uint slice)
{
#if defined(ACCUMULATION_AUDIT) && (ACCUMULATION_AUDIT & 2)
    return 0.;
#endif
    if (VolumeLights[37][slice] == 0.)
        return 0.;
    float4 projected = LightTransform(float4(world, 1), 13 + slice * 4);
    if (projected.w <= 0.)
        return 0.;
    float3 uvz = projected.xyz / projected.w;
    if (any(uvz < 0.) || any(uvz > 1.))
        return 0.;
    float tau = LightOpticalDepth.SampleLevel(LinearClamp, float3(uvz.xy, slice), 0);
    if (tau < 1e-5)
        return 0.;
    // One hardware bilinear sample for normalized encoded moments, one for tau.
    float4 b = DecodeVolumeMoments(LightMoments.SampleLevel(LinearClamp, float3(uvz.xy, slice), 0));
#if defined(ACCUMULATION_AUDIT) && (ACCUMULATION_AUDIT & 256)
    // Diagnostic only: retain both filtered texture reads and their dependency,
    // replace the four-moment solve with a cheap first-moment approximation.
    return tau * saturate(.5 * (MomentDepth(uvz.z, slice) - b.x) + .5);
#else
    return tau * MomentCdf(b, MomentDepth(uvz.z, slice));
#endif
}
// Physical visibility stays single-scattering for shadows on opaque surfaces.
float SampleVolumeShadow(float3 world, uint slice)
{
    return exp(-SampleVolumeOpticalDepth(world, slice));
}
float VolumeLightResponse(float tau, bool multipleScattering)
{
    float response = exp(-tau);
    if (multipleScattering)
    {
        float weight = 1., attenuation = 1.;
        uint octaves = min(uint(VolumeLights[39].x), 3u);
        [loop] for (uint octave = 0; octave < octaves; ++octave)
        {
            weight *= VolumeLights[39].y;
            attenuation *= VolumeLights[39].z;
            response += weight * exp(-tau * attenuation);
        }
    }
    // Radiance response may exceed one: this is not visibility/transmittance.
    return response;
}
float SampleVolumeLightResponse(float3 world, uint slice, bool multipleScattering)
{
    return VolumeLightResponse(SampleVolumeOpticalDepth(world, slice), multipleScattering);
}
float SunVolumeLightResponse(float3 world, bool multipleScattering)
{
    float4 p = LightTransform(float4(world, 1), 13);
    float3 uvz = p.xyz / p.w;
    float edge = min(min(uvz.x, 1. - uvz.x), min(uvz.y, 1. - uvz.y));
    if (edge <= 0. || uvz.z < 0. || uvz.z > 1.)
        return SampleVolumeLightResponse(world, 1, multipleScattering);
    float nearT = SampleVolumeLightResponse(world, 0, multipleScattering);
    if (edge >= .05)
        return nearT;
    return lerp(SampleVolumeLightResponse(world, 1, multipleScattering), nearT, edge * 20.);
}
float SunVolumeShadow(float3 world)
{
    return SunVolumeLightResponse(world, false);
}
float OpaqueLightVisibility(float3 world, uint light)
{
#if defined(ACCUMULATION_AUDIT) && (ACCUMULATION_AUDIT & 4)
    return 1.;
#endif
    float4 p = LightTransform(float4(world, 1), 5 + light * 4);
    float3 uvz = p.xyz / max(p.w, 1e-6);
    if (p.w <= 0. || any(uvz < 0.) || any(uvz > 1.))
        return 1.;
    // NVRHI's comparison sampler uses LESS. Its complement is the original
    // reversed-Z >= test, including equality, with hardware bilinear PCF.
    return 1. - RegularLightDepth.SampleCmpLevelZero(VolumeShadowComparison, float3(uvz.xy, light), uvz.z + .0002);
}
#if SPECIALIZED_VDB
Texture3D<float> VdbAmbientColumn : register(t38);
float VdbExtinctionLength(float extinction, float3 extent)
{
    return extinction * (2. * max(extent.x, max(extent.y, extent.z)));
}
float SampleVdbAmbientVisibility(float3 localUV, float extinctionLength)
{
    if (VdbAmbientColumnScale <= 0.)
        return 1.;
    float column = VdbAmbientColumn.SampleLevel(LinearClamp, localUV, 0) * VdbAmbientColumnScale;
    return exp(-extinctionLength * column);
}
#endif

float3 EvaluateVolumeDirectLighting(float3 world, float2 bakedTau = -1.)
{
    float sunVisibility = VolumeLights[0].w > 0. ? OpaqueLightVisibility(world, 0) : 0.;
    float3 sun = 0.;
    if (sunVisibility > 0.)
        sun = VolumeLights[0].www * sunVisibility * (bakedTau.x >= 0. ? VolumeLightResponse(bakedTau.x, true) : SunVolumeLightResponse(world, true));
#if defined(ACCUMULATION_AUDIT) && (ACCUMULATION_AUDIT & 128)
    // Exact for the benchmark's zero-intensity spotlight only.
    return sun / (4. * 3.14159265);
#endif
    float3 fromLight = world - VolumeLights[1].xyz;
    float distance2 = max(dot(fromLight, fromLight), .01);
    float cone =
        smoothstep(VolumeLights[2].w, VolumeLights[3].w, dot(fromLight * rsqrt(distance2), VolumeLights[2].xyz));
    float rangeFade = pow(saturate(1. - pow(sqrt(distance2) / 25., 4.)), 2.);
    float3 spot = 0.;
    float strength = VolumeLights[1].w * cone * rangeFade / distance2;
    if (strength > 0.)
    {
        float visibility = OpaqueLightVisibility(world, 1);
        if (visibility > 0.)
            spot = VolumeLights[3].rgb * strength * visibility * (bakedTau.y >= 0. ? VolumeLightResponse(bakedTau.y, true) : SampleVolumeLightResponse(world, 2, true));
    }
    // Isotropic phase for all octaves. Source color remains the artistic scattering tint.
    return (sun + spot) / (4. * 3.14159265);
}

float3 EvaluateVolumeLighting(float3 world, float ambientVisibility = 1.)
{
    // With isotropic scattering and scalar visibility only the band-zero mean survives.
    return VolumeLights[40].rgb * ambientVisibility + EvaluateVolumeDirectLighting(world);
}
#endif
