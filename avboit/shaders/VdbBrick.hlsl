// SPDX-License-Identifier: MIT
#define SMOKE_MODE 4
#ifndef BRICK_PIXEL_STRIDE
#define BRICK_PIXEL_STRIDE 1
#endif
#include "LocalVolume.hlsli"
#include "VdbProxyProjection.hlsli"
#include "ResolveData.hlsli"
#include "VolumeTransmittance.hlsli"
#include "VolumeLighting.hlsli"
#include "VolumeBlueNoise.hlsli"

cbuffer BrickDraw : register(b4) { uint ActorVertex; };

#if BRICK_LIGHT_MODE == 3
Texture3D<float4> BrickLightCache : register(t37);
#endif

#if VS_CLASSIFY
#include "VdbBrickVisibility.hlsli"
#elif CLASSIFIED_BRICK
Buffer<uint4> BrickList : register(t39);
#endif

struct Brick
{
    float4 position : SV_Position;
#if BRICK_VERTEX_LIGHT || BRICK_LIGHT_MODE == 2
    nointerpolation float3 cornerLight[8] : BRICKLIGHT;
#endif
#if SLAB_BOUNDARY || VS_CLASSIFY
    nointerpolation uint singleStep : SINGLESTEP;
#endif
    nointerpolation uint record : RECORD;
    nointerpolation uint3 firstCell : CELL;
    nointerpolation float3 densityDecode : DECODE; // density bias, scale and AO extinction-length product
    nointerpolation float3 origin : ORIGIN;
    nointerpolation float3 axisX : AXISX;
    nointerpolation float3 axisY : AXISY;
    nointerpolation float3 axisZ : AXISZ;
    nointerpolation float4 sourceSigma : MATERIAL;
};

Brick brickVertex(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    Brick o = (Brick)0;
    o.position.w = 1.;
#if VS_CLASSIFY
    instance = SmokeBricks[VdbActiveListOffset + instance];
    uint entry = VdbEntry(instance);
    uint actorVertex = ActorVertex;
#elif CLASSIFIED_BRICK
    // The two draws consume opposite ends of the same compact list.
    bool low = (ActorVertex >> 31u) != 0u;
    uint count = VdbGrid.x * VdbGrid.y * VdbGrid.z;
    uint4 item = BrickList[low ? count - 1u - instance : instance];
    instance = item.x & 0x7fffffffu;
    uint entry = item.y;
#if SLAB_BOUNDARY
    o.singleStep = item.w >> 31u;
#endif
    uint actorVertex = ActorVertex & 0x7fffffffu;
#else
    uint entry = VdbEntry(instance);
    if (!entry)
        return o;
    uint actorVertex = ActorVertex;
#endif
    VolumeVaryings actor = LoadVolumeActor(actorVertex);
#if VS_CLASSIFY
    bool nearPlane;
    float3 boundsLo, boundsHi, view;
    float t = BrickVisibility(instance, actor, nearPlane, boundsLo, boundsHi, view);
    if (t == 0.) return o;
    o.singleStep = t <= Camera[14].x;
#endif
    o.firstCell = 4u * uint3(instance % VdbGrid.x, (instance / VdbGrid.x) % VdbGrid.y,
                             instance / (VdbGrid.x * VdbGrid.y));
    float3 lo = select(o.firstCell == 0u, 0., float3(o.firstCell) + .5);
    float3 hi = min(float3(o.firstCell) + 4.5, float3(VdbSize));
    // Both proxy triangles use the same leading corner with indexed drawing.
    const uint cornerOrder[6] = {1, 2, 0, 1, 2, 5};
    bool crossesNearPlane;
    o.position = ProjectVdbBox(cornerOrder[vertex], actor, lo, hi, false, crossesNearPlane);
#if BRICK_VERTEX_LIGHT
    if (vertex == 0 && VolumeLights[4].y > 0.)
    {
        [loop] for (uint i = 0; i < 8; ++i)
        {
            float3 corner = float3(i & 1u, (i >> 1) & 1u, i >> 2);
            float3 uvw = lerp(lo, hi, corner) / VdbSize;
            float3 local = (uvw * 2. - 1.) * actor.extent;
            float3 world = actor.center + local.x * actor.axisX + local.y * actor.axisY +
                           local.z * cross(actor.axisX, actor.axisY);
            float visibility = SampleVdbAmbientVisibility(uvw, VdbExtinctionLength(actor.sigma.r, actor.extent));
            o.cornerLight[i] = EvaluateVolumeLighting(world, visibility);
        }
    }
#endif
    o.record = VdbPayloadOffset + (entry - 1u) * 17u;
    uint range = SmokeBricks[o.record];
    float bias = f16tof32(range & 65535u);
    o.densityDecode = float3(bias, (f16tof32(range >> 16) - bias) / 15., VdbExtinctionLength(actor.sigma.r, actor.extent));
    float3 scale = VdbSize / (2. * actor.extent);
    o.axisX = actor.axisX * scale.x;
    o.axisY = actor.axisY * scale.y;
    o.axisZ = cross(actor.axisX, actor.axisY) * scale.z;
    o.origin = VolumeLocal(actor, Camera[0].xyz - actor.center) * scale + .5 * VdbSize - .5;
    o.sourceSigma = float4(actor.source, actor.sigma.r);
    return o;
}

bool ClipBrick(Brick b, float3 velocity, inout float2 interval)
{
    float3 lo = select(b.firstCell == 0u, -.5, float3(b.firstCell));
    float3 hi = min(float3(b.firstCell + 4u), float3(VdbSize) - .5);
    [unroll] for (uint axis = 0; axis < 3; ++axis)
    {
        float p = b.origin[axis], v = velocity[axis];
        if (v == 0.)
        {
            if (p < lo[axis] || p >= hi[axis])
                return false;
        }
        else
        {
            float2 hit = (float2(lo[axis], hi[axis]) - p) / v;
            interval = float2(max(interval.x, min(hit.x, hit.y)), min(interval.y, max(hit.x, hit.y)));
        }
    }
    return interval.y > interval.x;
}

float BrickDensity(Brick b, float3 voxel)
{
    float3 p = clamp(voxel, 0., float3(VdbSize - 1u));
    float3 local = clamp(p - b.firstCell, 0., 4.);
    uint3 cell = min(uint3(local), 3u);
    float3 f = local - cell;
    uint base = cell.x + 5u * cell.y + 25u * cell.z;
    float value = 0.;
    [unroll] for (uint corner = 0; corner < 8; ++corner)
    {
        uint3 c = uint3(corner & 1u, (corner >> 1) & 1u, corner >> 2);
        float3 w = lerp(1. - f, f, float3(c));
        value += w.x * w.y * w.z * LoadSmokeVoxel(b.record, base + c.x + 5u*c.y + 25u*c.z, false);
    }
    float mask = GameplaySmokeMask.SampleLevel(LinearClamp, (voxel + .5) / VdbSize, 0);
    return (b.densityDecode.x + value * b.densityDecode.y) * mask;
}

#if BRICK_LIGHT_MODE == 3
float3 InterpolateBrickLight(Brick b, float3 f)
{
#if VIEW_BICUBIC_LIGHTING
    if (Camera[14].z > 0.)
    {
        float3 lo = select(b.firstCell == 0u, -.5, float3(b.firstCell));
        float3 hi = min(float3(b.firstCell + 4u), float3(VdbSize) - .5);
        float3 relative = lerp(lo, hi, f) + .5 - .5 * VdbSize;
        // Convert voxel coordinates to the view-aligned cache centred on this actor.
        float3 dx = b.axisX / dot(b.axisX, b.axisX);
        float3 dy = b.axisY / dot(b.axisY, b.axisY);
        float3 dz = b.axisZ / dot(b.axisZ, b.axisZ);
        float3 viewGrid;
        [unroll] for (uint k = 0; k < 3; ++k)
        {
            float3 axis = Camera[1 + k].xyz;
            float3 weights = float3(dot(dx, axis), dot(dy, axis), dot(dz, axis));
            viewGrid[k] = (.5 + dot(relative, weights) / dot(VdbSize, abs(weights))) * VdbGrid[k];
        }
        // Pair the four nonnegative B-spline weights on each axis for hardware linear filtering.
        float2 t = frac(viewGrid.xy), u = 1. - t;
        float2 w0 = u*u*u / 6., w3 = t*t*t / 6.;
        float2 w1 = (4. - 6.*t*t + 3.*t*t*t) / 6.;
        float2 left = w0 + w1, right = 1. - left;
        float2 a = floor(viewGrid.xy) - 1. + w1 / left;
        float2 c = floor(viewGrid.xy) + 1. + w3 / right;
        float3 invSize = rcp(float3(VdbGrid + 1u));
        a = (a + .5) * invSize.xy;
        c = (c + .5) * invSize.xy;
        float z = (viewGrid.z + .5) * invSize.z;
        float3 row0 = lerp(BrickLightCache.SampleLevel(LinearClamp, float3(a.x, a.y, z), 0).rgb,
                           BrickLightCache.SampleLevel(LinearClamp, float3(c.x, a.y, z), 0).rgb, right.x);
        float3 row1 = lerp(BrickLightCache.SampleLevel(LinearClamp, float3(a.x, c.y, z), 0).rgb,
                           BrickLightCache.SampleLevel(LinearClamp, float3(c.x, c.y, z), 0).rgb, right.x);
        return lerp(row0, row1, right.y);
    }
#endif
    float3 uvw = (float3(b.firstCell / 4u) + f + .5) / float3(VdbGrid + 1u);
    return BrickLightCache.SampleLevel(LinearClamp, uvw, 0).rgb;
}
#elif BRICK_LIGHT_MODE >= 2
float3 InterpolateBrickLight(Brick b, float3 f)
{
    float3 nearLight = lerp(lerp(b.cornerLight[0], b.cornerLight[1], f.x),
                            lerp(b.cornerLight[2], b.cornerLight[3], f.x), f.y);
    float3 farLight = lerp(lerp(b.cornerLight[4], b.cornerLight[5], f.x),
                           lerp(b.cornerLight[6], b.cornerLight[7], f.x), f.y);
    return lerp(nearLight, farLight, f.z);
}
#endif

struct BrickTargets
{
    float3 numerator : SV_Target0;
    float3 denominator : SV_Target1;
    float3 totalTau : SV_Target2;
    float3 backNumerator : SV_Target3;
};

#if !CLASSIFIED_LOW
void AddBrickLight(inout BrickTargets o, float3 materialColor, float2 uv, float3 ray, float rayZ,
                   float t, float tau, bool behind, float3 localUV, float extinctionLength)
{
    float3 T = SampleVolumeTransmittance(uv, t * rayZ);
    float3 weight = tau * T;
    float3 source = materialColor;
    if (VolumeLights[4].y > 0.)
    {
        float visibility = SampleVdbAmbientVisibility(localUV, extinctionLength);
#if CLASSIFIED_BRICK
        source *= EvaluateVolumeLighting(Camera[0].xyz + ray * t, visibility);
#else
        source *= max(T.r, max(T.g, T.b)) < .001 ? VolumeLights[40].rgb * visibility :
                  EvaluateVolumeLighting(Camera[0].xyz + ray * t, visibility);
#endif
    }
    float3 light = weight * source;
    o.denominator += weight;
    o.numerator += light;
    if (behind)
        o.backNumerator += light;
}
#endif

#if CLASSIFIED_LOW || SLAB_BOUNDARY || VS_CLASSIFY
BrickTargets MidpointBrick(Brick b, float2 uv, float3 ray, float3 velocity, float2 interval, float rayZ, float interfaceT)
{
    BrickTargets o;
    float t = .5 * (interval.x + interval.y);
    float3 voxel = b.origin + velocity * t;
    float sigma = BrickDensity(b, voxel) * b.sourceSigma.w;
    if (sigma <= 0.)
        discard;
    float lengthInBrick = interval.y - interval.x;
    float3 weightPerMeter = sigma * SampleVolumeTransmittance(uv, t * rayZ);
    float3 source = b.sourceSigma.rgb;
    if (VolumeLights[4].y > 0.)
    {
#if BRICK_LIGHT_MODE >= 2
        float3 lo = select(b.firstCell == 0u, -.5, float3(b.firstCell));
        float3 hi = min(float3(b.firstCell + 4u), float3(VdbSize) - .5);
        float3 f = saturate((voxel - lo) / (hi - lo));
        source *= InterpolateBrickLight(b, f);
#else
        // Decorrelate the single shadow sample between adjacent rays and bricks.
        uint2 phase = (uint2(b.position.xy) + b.firstCell.xy + uint2(5, 13) * b.firstCell.z) & 31u;
        float u = (VolumeBlueNoise[phase.y * 32u + phase.x] + .5) / 1024.;
        if (Camera[9].w > 0.)
            u = frac(u + (Camera[9].w - 1.) * .618033989);
        float lightT = lerp(interval.x, interval.y, u);
        float3 lightVoxel = b.origin + velocity * lightT;
        float visibility = SampleVdbAmbientVisibility((lightVoxel + .5) / VdbSize, b.densityDecode.z);
        source *= EvaluateVolumeLighting(Camera[0].xyz + ray * lightT, visibility);
#endif
    }
    float3 lightPerMeter = weightPerMeter * source;
    o.totalTau = sigma * lengthInBrick;
    o.denominator = weightPerMeter * lengthInBrick;
    o.numerator = lightPerMeter * lengthInBrick;
    // A glass interface can cut this segment even when its midpoint lies in front.
    o.backNumerator = lightPerMeter * (interval.y - clamp(interfaceT, interval.x, interval.y));
    return o;
}
#endif

BrickTargets brickPixel(Brick b)
{
    uint2 rasterPixel = uint2(b.position.xy);
    uint2 pixel = rasterPixel * BRICK_PIXEL_STRIDE + (BRICK_PIXEL_STRIDE - 1);
    float2 uv = (float2(pixel) + .5) / float2(WIDTH, HEIGHT);
    float3 ray = WorldRay(uv);
    float rayZ = dot(ray, Camera[3].xyz);
    float3 velocity = float3(dot(b.axisX, ray), dot(b.axisY, ray), dot(b.axisZ, ray));
    float2 interval = float2(Camera[5].z, min(Camera[5].w, LoadOpaqueViewDepth(pixel))) / rayZ;
    if (!ClipBrick(b, velocity, interval))
        discard;

    float device = InterfaceDepth.Load(int3(pixel, 0));
    float interfaceT = (device > 0. ? ViewDepthFromDevice(device) : Camera[5].w) / rayZ;
    BrickTargets o = (BrickTargets)0;
#if CLASSIFIED_LOW
    return MidpointBrick(b, uv, ray, velocity, interval, rayZ, interfaceT);
#else
#if SLAB_BOUNDARY || VS_CLASSIFY
    [branch] if (b.singleStep)
        return MidpointBrick(b, uv, ray, velocity, interval, rayZ, interfaceT);
#endif
    // Fine-step bricks share the same jittered world-distance lattice along this ray.
    float stepSize = Camera[10].x;
    uint2 noisePixel = rasterPixel & 31u;
    float jitter = (VolumeBlueNoise[noisePixel.y * 32u + noisePixel.x] + .5) / 1024.;
    if (Camera[9].w > 0.)
        jitter = frac(jitter + (Camera[9].w - 1.) * .618033989);
    int first = int(ceil(interval.x / stepSize - jitter));
    int end = int(ceil(interval.y / stepSize - jitter));
#if BRICK_LIGHT_MODE >= 2
    float3 lightLo = select(b.firstCell == 0u, -.5, float3(b.firstCell));
    float3 lightHi = min(float3(b.firstCell + 4u), float3(VdbSize) - .5);
    float3 invLightExtent = rcp(lightHi - lightLo);
#endif
    [loop] for (int k = first; k < end; ++k)
    {
        float t = (k + jitter) * stepSize;
        float tau = BrickDensity(b, b.origin + velocity * t) * (stepSize * b.sourceSigma.w);
        if (tau <= 0.)
            continue;
        o.totalTau += tau;
#if BRICK_LIGHT_MODE >= 2
        float3 f = saturate((b.origin + velocity * t - lightLo) * invLightExtent);
        float3 T = SampleVolumeTransmittance(uv, t * rayZ);
        float3 weight = tau * T;
        float3 incoming = 1.;
        if (VolumeLights[4].y > 0.)
        {
#if CLASSIFIED_BRICK
            incoming = InterpolateBrickLight(b, f);
#else
            incoming = max(T.r, max(T.g, T.b)) < .001 ? VolumeLights[40].rgb *
                SampleVdbAmbientVisibility((b.origin + velocity * t + .5) / VdbSize, b.densityDecode.z) : InterpolateBrickLight(b, f);
#endif
        }
        float3 light = weight * b.sourceSigma.rgb * incoming;
        o.numerator += light;
        o.denominator += weight;
        if (t >= interfaceT)
            o.backNumerator += light;
#else
        AddBrickLight(o, b.sourceSigma.rgb, uv, ray, rayZ, t, tau, t >= interfaceT,
                      (b.origin + velocity * t + .5) / VdbSize, b.densityDecode.z);
#endif
        if (o.totalTau.r >= Camera[13].w)
            break;
    }
    if (o.totalTau.r == 0.)
        discard;
#endif
    return o;
}
