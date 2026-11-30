// SPDX-License-Identifier: MIT
#define VDB_RAY_HULL 1
#include "LocalVolume.hlsli"
Buffer<uint> DepthWarp : register(t1);
Texture2D<float4> Opaque : register(t3);
#include "OpaqueDepth.hlsli"
RWBuffer<uint> Extinction : register(u0);
RWBuffer<uint> FirstOverflow : register(u1);
#include "PackedExtinction.hlsli"
#if SPECIALIZED_VDB
VolumeVaryings VdbSupport(VolumeVaryings actor)
{
    float3 shift = (VdbAxisLo.xyz + VdbAxisHi.xyz - 1.) * actor.extent;
    actor.center += actor.axisX * shift.x + actor.axisY * shift.y + cross(actor.axisX, actor.axisY) * shift.z;
    actor.extent *= VdbAxisHi.xyz - VdbAxisLo.xyz;
    return actor;
}
VolumeVaryings vdbSplatVertex(uint id : SV_VertexID)
{
    VolumeVaryings actor = LoadVolumeActor(id);
    actor.position = VdbAxisLo.x <= VdbAxisHi.x ? ProjectVolumeBounds(VdbSupport(actor), id) : 0.;
    return actor;
}
#endif
void InjectVolume(VolumeVaryings i, bool textured)
{
    uint2 pixel = uint2(i.position.xy);
    float2 uv = (float2(pixel) + .5) / float2(VOLUME_WIDTH, VOLUME_HEIGHT);
    float2 interval;
    float rayZ;
    if (!VolumeInterval(i, uv, LoadOpaqueViewDepth(uint2(uv * float2(WIDTH, HEIGHT))), interval, rayZ))
        return;
    uint count = DepthWarp[0], ray = pixel.y * VOLUME_WIDTH + pixel.x;
    uint2 range = VolumeVirtualRange(interval, count);
#if SPECIALIZED_VDB
    float2 support;
    if (!VolumeInterval(VdbSupport(i), uv, interval.y, support, rayZ))
        return;
    range = VolumeVirtualRange(support, count);
#endif
    // Quantize cumulative tau and difference adjacent endpoints. Rounding every
    // tiny segment independently would erase low-density media at high Z budgets.
    LocalOpticalDepth sigma = LocalExtinction(i.sigma);
    LocalOpticalDepth cumulative = 0;
    LocalExtinctionCode previous = 0;
    float emptyUntil = -1.;
    float occupiedUntil = -1.;
    for (uint cell = range.x; cell < range.y; ++cell)
    {
        float2 segment = VolumeSegment(cell, count, interval);
        float sampleZ = (segment.x + segment.y) * .5;
        if (textured && sampleZ >= emptyUntil && sampleZ >= occupiedUntil)
        {
#if SPECIALIZED_VDB
            float recheck;
            emptyUntil = sampleZ + VolumeEmptyRun(i, uv, sampleZ, rayZ, recheck);
            occupiedUntil = sampleZ + recheck;
            if (sampleZ < emptyUntil)
            {
                // Recheck the bin containing the next occupied brick's entry.
                // Keep cumulative optical depth across empty bricks for packed quantization.
                uint next = uint(NormalizedLogDepth(emptyUntil, 80., 1.) * count);
                cell = max(cell, max(1u, next) - 1u);
                continue;
            }
#else
            emptyUntil = sampleZ + VolumeEmptyRun(i, uv, sampleZ, rayZ);
#endif
        }
        if (textured && sampleZ < emptyUntil)
            continue;
        float density = textured ? SampleVolumeData(i, uv, (segment.x + segment.y) * .5, rayZ).r : 1.;
        cumulative += sigma * density * max(segment.y - segment.x, 0.) / rayZ;
        LocalExtinctionCode code = (LocalExtinctionCode)(floor(cumulative * (255. / ExtinctionTauMax) + .5));
        uint entry = DepthWarp[2 + cell], slice = entry >> 3;
        if ((entry & 1u) && slice < SLICE_COUNT)
#if SPECIALIZED_VDB
            AddScalar(ray, slice, min(code - previous, 255u));
#else
            AddRgb(ray, slice, min(code - previous, 255u));
#endif
        previous = code;
    }
}

void volumeExtinction(VolumeVaryings i)
{
    InjectVolume(i, false);
}
void texturedExtinction(VolumeVaryings i)
{
    InjectVolume(i, true);
}
