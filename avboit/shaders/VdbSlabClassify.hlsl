// SPDX-License-Identifier: MIT
#define SMOKE_MODE 4
#include "LocalVolume.hlsli"
#include "VdbProxyProjection.hlsli"
#include "ResolveData.hlsli"
#include "VolumeTransmittance.hlsli"

cbuffer BrickDraw : register(b4) { uint ActorVertex; };
RWBuffer<uint> DrawArgs : register(u0);
RWBuffer<uint4> BrickList : register(u1);

#include "VdbBrickVisibility.hlsli"

// Eight consecutive lanes negotiate ownership of one aligned 2x2x2 block.
// 0 = individual, 1 = normal slab, 2 = coarse slab. The least occluded brick
// sets the quality of the entire block; empty and near-plane bricks veto merging.
groupshared uint slabLevels[64];
[numthreads(64, 1, 1)]
void main(uint lane : SV_GroupIndex, uint group : SV_GroupID)
{
    uint3 groups = (VdbGrid + 1u) / 2u;
    uint cluster = group * 8u + lane / 8u;
    uint3 base = 2u * uint3(cluster % groups.x, (cluster / groups.x) % groups.y, cluster / (groups.x * groups.y));
    uint3 cell = base + uint3(lane & 1u, (lane >> 1) & 1u, (lane >> 2) & 1u);
    uint brick = cell.x + VdbGrid.x * (cell.y + VdbGrid.y * cell.z);
    uint entry = 0;
    if (all(cell < VdbGrid)) entry = VdbEntry(brick);
    VolumeVaryings actor = LoadVolumeActor(ActorVertex);
    float3 lo, hi, view;
    bool nearPlane = false;
    float t = 0.;
    if (entry) t = BrickVisibility(brick, actor, nearPlane, lo, hi, view);
    bool low = !nearPlane && t > 0. && t <= Camera[14].x;
    slabLevels[lane] = low ? (t <= Camera[14].y ? 2u : 1u) : 0u;
    GroupMemoryBarrierWithGroupSync();
    uint level = 2u;
    [unroll] for (uint i = 0; i < 8; ++i) level = min(level, slabLevels[(lane & ~7u) + i]);
    if (level == 0u)
    {
        if (t > 0.)
        {
            uint slot;
            InterlockedAdd(DrawArgs[1], 1, slot);
            uint flags = uint(low) << 31u;
            BrickList[slot] = uint4(brick | (uint(nearPlane) << 31), entry, 0, flags);
        }
        return;
    }
    if (lane & 7u) return;
    lo = select(base == 0u, 0., float3(base * 4u) + .5);
    hi = min(float3(base * 4u) + 8.5, float3(VdbSize));
    float3 radius;
    VdbViewBounds(actor, lo, hi, view, radius);
    float3 voxelWorld = 2. * actor.extent / VdbSize;
    float dz = (4. * level) * max(voxelWorld.x, max(voxelWorld.y, voxelWorld.z));
    float front = max(Camera[5].z, view.z - radius.z);
    float back = min(Camera[5].w, view.z + radius.z);
    uint first = uint(floor(front / dz));
    uint end = uint(ceil(back / dz));
    uint slot;
    // Even at the maximal diagonal a merged block spans at most five slabs,
    // replacing eight entries. Both lists fit in the original brick allocation.
    InterlockedAdd(DrawArgs[6], end - first, slot);
    uint count = VdbGrid.x * VdbGrid.y * VdbGrid.z;
    for (uint i = first; i < end; ++i)
        BrickList[count - 1u - (slot + i - first)] = uint4(brick, level - 1u, asuint(max(front, i * dz)), asuint(min(back, (i + 1u) * dz)));
}
