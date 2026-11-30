// SPDX-License-Identifier: MIT
#define SMOKE_MODE 4
#include "VdbSlabGrid.h"
#include "LocalVolume.hlsli"
#include "VdbProxyProjection.hlsli"
#include "ResolveData.hlsli"
#include "VolumeTransmittance.hlsli"
#include "VolumeLighting.hlsli"

Buffer<uint4> BrickList : register(t39);
Texture3D<float4> CornerLight : register(t37);
cbuffer SlabDraw : register(b4) { uint ActorVertex; };

struct Vertex
{
    float4 position : SV_Position;
    float3 localPerZ : LOCALDIR;
    nointerpolation float3 localEye : EYE;
    nointerpolation float3 boxLo : BOXLO;
    nointerpolation float3 boxHi : BOXHI;
    nointerpolation float2 slab : SLAB;
    float sigma : SIGMA;
    float3 weight : WEIGHT;
    float3 light : LIGHT;
};

float2 ClipSegment(float2 z, float3 eye, float3 dir, float3 lo, float3 hi)
{
    [unroll] for (uint axis = 0; axis < 3; ++axis)
    {
        if (abs(dir[axis]) < 1e-8)
        {
            if (eye[axis] < lo[axis] || eye[axis] >= hi[axis]) return 0.;
        }
        else
        {
            float2 t = (float2(lo[axis], hi[axis]) - eye[axis]) / dir[axis];
            z = float2(max(z.x, min(t.x, t.y)), min(z.y, max(t.x, t.y)));
        }
    }
    return z;
}

Vertex slabVertex(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    Vertex o;
    uint4 record = BrickList[VdbGrid.x * VdbGrid.y * VdbGrid.z - 1u - instance];
    VolumeVaryings actor = LoadVolumeActor(ActorVertex & 0x7fffffffu);
    uint3 first = 4u * uint3(record.x % VdbGrid.x, (record.x / VdbGrid.x) % VdbGrid.y, record.x / (VdbGrid.x * VdbGrid.y));
    float3 lo = select(first == 0u, 0., float3(first) + .5);
    float3 hi = min(float3(first) + 8.5, float3(VdbSize));
    o.slab = asfloat(record.zw);
    float3 center, radius;
    VdbViewBounds(actor, lo, hi, center, radius);
    float2 a = center.xy - radius.xy, b = center.xy + radius.xy;
    float2 tangent = .57735027 * float2(float(WIDTH) / HEIGHT, 1.);
    float2 ndcLo = min(a / o.slab.x, a / o.slab.y) / tangent;
    float2 ndcHi = max(b / o.slab.x, b / o.slab.y) / tangent;
    const uint row = VDB_SLAB_QUADS + 1;
    float2 ndc = lerp(ndcLo, ndcHi, float2(vertex % row, vertex / row) / VDB_SLAB_QUADS);
    float2 jitter = Camera[11].xy / Camera[6].xy;
    float2 uv = ndc * float2(.5, -.5) + .5 + jitter;
    o.position = float4(ndc + float2(2., -2.) * (jitter - .5 * (BRICK_PIXEL_STRIDE - 1) / Camera[6].xy), 0., 1.);
    float3 worldPerZ = Camera[3].xyz + Camera[1].xyz * (ndc.x * tangent.x) + Camera[2].xyz * (ndc.y * tangent.y);
    o.localPerZ = VolumeLocal(actor, worldPerZ);
    o.localEye = VolumeLocal(actor, Camera[0].xyz - actor.center);
    o.boxLo = (lo / VdbSize * 2. - 1.) * actor.extent;
    o.boxHi = (hi / VdbSize * 2. - 1.) * actor.extent;
    float2 segment = ClipSegment(o.slab, o.localEye, o.localPerZ, o.boxLo, o.boxHi);
    float z = segment.y > segment.x ? dot(segment, .5) : dot(o.slab, .5);
    float3 local = clamp(o.localEye + o.localPerZ * z, o.boxLo, o.boxHi);
    float3 uvw = saturate(local / (2. * actor.extent) + .5);
    // Sample just inside the owner at the high face so Q4 selects its apron.
    uvw = min(uvw, (hi - .001) / VdbSize);
    o.sigma = SampleSmokeDensity(uvw, 0.).x * actor.sigma.r;
    o.weight = o.sigma * SampleVolumeTransmittance(saturate(uv), z);
    float3 voxel = clamp(uvw * VdbSize - .5, 0., float3(VdbSize - 1u));
    uint3 cell = uint3(voxel) / 4u;
    float3 cellLo = select(cell == 0u, -.5, float3(cell * 4u));
    float3 cellHi = min(float3(cell * 4u + 4u), float3(VdbSize) - .5);
    float3 f = saturate((uvw * VdbSize - .5 - cellLo) / (cellHi - cellLo));
    float3 lighting = 1.;
    if (VolumeLights[4].y > 0.)
        lighting = CornerLight.SampleLevel(LinearClamp, (cell + f + .5) / (VdbGrid + 1u), 0).rgb;
    o.light = o.weight * actor.source * lighting;
    return o;
}

struct Targets
{
    float3 numerator : SV_Target0;
    float3 denominator : SV_Target1;
    float3 totalTau : SV_Target2;
    float3 backNumerator : SV_Target3;
};

Targets slabPixel(Vertex i)
{
    uint2 pixel = uint2(i.position.xy) * BRICK_PIXEL_STRIDE + (BRICK_PIXEL_STRIDE - 1);
    float2 z = ClipSegment(i.slab, i.localEye, i.localPerZ, i.boxLo, i.boxHi);
    z.y = min(z.y, LoadOpaqueViewDepth(pixel));
    if (z.y <= z.x) discard;
    float dsPerZ = length(i.localPerZ);
    float ds = (z.y - z.x) * dsPerZ;
    float device = InterfaceDepth.Load(int3(pixel, 0));
    float behind = device > 0. ? max(0., z.y - max(z.x, ViewDepthFromDevice(device))) : 0.;
    Targets o;
    o.totalTau = i.sigma * ds;
    o.denominator = i.weight * ds;
    o.numerator = i.light * ds;
    o.backNumerator = i.light * (behind * dsPerZ);
    return o;
}
