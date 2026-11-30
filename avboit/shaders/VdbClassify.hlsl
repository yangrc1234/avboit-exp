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

[numthreads(64, 1, 1)]
void main(uint brick : SV_DispatchThreadID)
{
    uint count = VdbGrid.x * VdbGrid.y * VdbGrid.z;
    if (brick >= count) return;
    uint entry = VdbEntry(brick);
    if (!entry) return;
    VolumeVaryings actor = LoadVolumeActor(ActorVertex);
    float3 lo, hi, view;
    bool nearPlane;
    float maxT = BrickVisibility(brick, actor, nearPlane, lo, hi, view);
    if (maxT == 0.) return;
    bool singleStep = !nearPlane && maxT <= Camera[14].x; // Host-selected boundary between the two draws.
    uint slot;
    InterlockedAdd(DrawArgs[singleStep ? 6 : 1], 1, slot);
    BrickList[singleStep ? count - 1 - slot : slot] = uint4(brick | (uint(nearPlane) << 31), entry, 0, 0);
}
