// SPDX-License-Identifier: MIT
#ifndef AVBOIT_BAKED_SMOKE
#define AVBOIT_BAKED_SMOKE
Texture3D<float2> VolumeDensity : register(t26);
Buffer<uint> SmokeBricks : register(t33);

// Camera and shadow rays share the DDS and Q4 density samplers.
// Mode 0 keeps runtime dispatch for the offline accumulation audit.
#ifndef SMOKE_MODE
#define SMOKE_MODE 0
#endif
#define SPECIALIZED_VDB (SMOKE_MODE == 4)
#if SPECIALIZED_VDB
cbuffer VdbSamplingConstants : register(b3)
{
    uint3 VdbSize;
    uint VdbPayloadOffset;
    uint3 VdbGrid;
    uint VdbActiveListOffset;
    float VdbAmbientColumnScale;
#if VDB_RAY_HULL || VDB_DIRECTIONAL_COLUMNS
    float4 VdbAxisLo, VdbAxisHi, VdbDiagonalLo, VdbDiagonalHi;
#endif
#if VDB_DIRECTIONAL_COLUMNS
    float VdbColumnScale;
    uint VdbDirectionalGi, VdbDirectionalDirect;
#endif
};
#endif

uint3 SmokeVoxelSize()
{
#if SPECIALIZED_VDB
    return VdbSize;
#else
    return uint3(SmokeBricks[1], SmokeBricks[2], SmokeBricks[3]);
#endif
}
uint3 VdbBrickGrid()
{
#if SPECIALIZED_VDB
    return VdbGrid;
#else
    return (SmokeVoxelSize() + 3) / 4;
#endif
}
uint VdbGroupHeader(uint3 brick, out uint slot)
{
    uint3 group = brick >> 2u, groups = (VdbBrickGrid() + 3u) >> 2u;
    uint3 local = brick & 3u;
    slot = local.x + 4u * local.y + 16u * local.z;
    return 8u + 3u * (group.x + groups.x * (group.y + groups.y * group.z));
}
bool SmokeBrickPresent(uint3 brick)
{
    uint slot;
    uint header = VdbGroupHeader(brick, slot);
    return (SmokeBricks[header + 1u + (slot >> 5u)] & (1u << (slot & 31u))) != 0u;
}
uint VdbEntryAt(uint3 brick)
{
    uint slot;
    uint header = VdbGroupHeader(brick, slot);
    uint halfIndex = slot >> 5u, bit = 1u << (slot & 31u);
    uint mask = SmokeBricks[header + 1u + halfIndex];
    if (!(mask & bit)) return 0u;
    uint rank = countbits(mask & (bit - 1u));
    if (halfIndex) rank += countbits(SmokeBricks[header + 1u]);
    return 1u + SmokeBricks[header] + rank;
}
uint VdbEntry(uint index)
{
    uint3 grid = VdbBrickGrid();
    return VdbEntryAt(uint3(index % grid.x, index / grid.x % grid.y, index / (grid.x * grid.y)));
}
uint SmokeStorageKind()
{
#if SMOKE_MODE == 1
    return 0; // Static DDS.
#elif SMOKE_MODE == 4
    return 1; // Quantized bricks.
#else
    return SmokeBricks[0];
#endif
}
float LoadSmokeVoxel(uint record, uint voxel)
{
    return float((SmokeBricks[record + 1 + voxel / 8] >> ((voxel % 8) * 4)) & 15u);
}
float SampleSmokeFrame(uint3 brick, uint localVoxel, float3 f, float3 filterRandom)
{
    uint entry = VdbEntryAt(brick);
    if (entry == 0)
        return 0.;
#if SPECIALIZED_VDB
    uint payload = VdbPayloadOffset;
#else
    uint payload = SmokeBricks[5];
#endif
    uint record = payload + (entry - 1) * 17;
    float value = 0.;
#if SMOKE_STOCHASTIC
    {
        uint3 corner = uint3(filterRandom < f);
        value = LoadSmokeVoxel(record, localVoxel + corner.x + 5 * corner.y + 25 * corner.z);
    }
#else
    {
        [unroll] for (uint z = 0; z < 2; ++z)[unroll] for (uint y = 0; y < 2; ++y)[unroll] for (uint x = 0; x < 2; ++x)
        {
            float3 w = lerp(1. - f, f, float3(x, y, z));
            value += w.x * w.y * w.z * LoadSmokeVoxel(record, localVoxel + x + 5 * y + 25 * z);
        }
    }
#endif
    // The interpolation border shares this brick's affine quantization range.
    uint packedRange = SmokeBricks[record];
    return lerp(f16tof32(packedRange & 65535), f16tof32(packedRange >> 16), value * (1. / 15.));
}
float2 SampleSmokeDensity(float3 uv, float3 filterRandom = 0)
{
    if (SmokeStorageKind() == 0)
        return VolumeDensity.SampleLevel(LinearClamp, uv, 0);
    if (any(uv < 0.) || any(uv > 1.))
        return 0.;
    uint3 size = SmokeVoxelSize();
    float3 p = clamp(uv * size - .5, 0., float3(size - 1));
    uint3 cell = uint3(p), brick = cell / 4, local = cell % 4;
    uint localVoxel = local.x + 5 * local.y + 25 * local.z;
    float3 f = frac(p);
    float value = SampleSmokeFrame(brick, localVoxel, f, filterRandom);
    return float2(value, 0.);
}
// UV direction is per caller's distance unit (view depth or world metres).
// Brick support includes the positive
// interpolation border, so no nonzero filtering taps are discarded.
float SmokeEmptyRun(float3 uv, float3 direction, out float recheckDistance)
{
    recheckDistance = 0.;
    if (SmokeStorageKind() == 0)
        return 0.;
    float3 size = SmokeVoxelSize();
    float3 p = clamp(uv * size - .5, 0., size - 1.), d = direction * size;
    const int brickSize = 4;
    int3 cell = int3(floor(p / float(brickSize))), grid = int3(VdbBrickGrid());
    int3 step = int3(d.x >= 0 ? 1 : -1, d.y >= 0 ? 1 : -1, d.z >= 0 ? 1 : -1);
    float distance = 0.;
    [loop] for (uint n = 0; n < 64; ++n)
    {
        if (any(cell < 0) || any(cell >= grid))
            return distance;
        // Account for clamped half-texel fringe at the volume boundary.
        float3 boundary = float3(cell * brickSize) +
                          float3(step.x > 0 ? brickSize : 0, step.y > 0 ? brickSize : 0, step.z > 0 ? brickSize : 0);
        float3 origin = uv * size - .5;
        float3 t = float3(abs(d.x) > 1e-10 ? (boundary.x - origin.x) / d.x : 1e30,
                          abs(d.y) > 1e-10 ? (boundary.y - origin.y) / d.y : 1e30,
                          abs(d.z) > 1e-10 ? (boundary.z - origin.z) / d.z : 1e30);
        float exitDistance = max(distance, min(t.x, min(t.y, t.z)));
        if (SmokeBrickPresent(uint3(cell)))
        {
            // A nonempty brick stays nonempty until its exit. Cache only the
            // classification, never density or lighting. After an empty run,
            // recheck at the first occupied brick so no boundary is skipped.
            recheckDistance = distance > 0. ? distance : exitDistance;
            return distance;
        }
        distance = exitDistance;
        if (t.x <= distance)
            cell.x += step.x;
        if (t.y <= distance)
            cell.y += step.y;
        if (t.z <= distance)
            cell.z += step.z;
    }
    return distance; // Only the traversed, proven-empty prefix is skipped.
}
float SmokeEmptyRun(float3 uv, float3 direction)
{
    float unused;
    return SmokeEmptyRun(uv, direction, unused);
}
#endif
