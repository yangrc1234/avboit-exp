// SPDX-License-Identifier: MIT
#define SMOKE_MODE 4
#include "LocalVolume.hlsli"
#include "VolumeLighting.hlsli"

RWTexture3D<float4> CornerLight : register(u0);
cbuffer BrickDraw : register(b4) { uint ActorVertex; };

#if VDB_DIRECTIONAL_COLUMNS
Texture3D<float> DirectionalColumn : register(t41);
struct AxisDepths
{
    float3 positive, negative;
};

AxisDepths LoadAxisDepths(float3 uv, float3 extent, float extinction)
{
    uv = clamp(uv, .5 / 8., 1. - .5 / 8.);
    AxisDepths depths;
    [unroll] for (uint k = 0; k < 3; ++k)
    {
        float scale = 2. * extent[k] * extinction * VdbColumnScale;
        depths.positive[k] = scale * DirectionalColumn.SampleLevel(LinearClamp, float3(uv.xy, (uv.z + 2*k) / 6.), 0);
        depths.negative[k] = scale * DirectionalColumn.SampleLevel(LinearClamp, float3(uv.xy, (uv.z + 2*k+1) / 6.), 0);
    }
    return depths;
}

float BakedOpticalDepth(AxisDepths depths, float3 localToLight)
{
    float3 d = localToLight * rsqrt(max(dot(localToLight, localToLight), 1e-10));
    return dot(d*d, select(d >= 0., depths.positive, depths.negative));
}

float3 SampleDirectionalGi(AxisDepths depths, VolumeVaryings actor)
{
    float3 pos = exp(-depths.positive), neg = exp(-depths.negative);
    float mean = dot(pos + neg, 1./6.);
    float3 localMoment = (pos - neg) / 6.;
    float3 moment = actor.axisX * localMoment.x + actor.axisY * localMoment.y +
                    cross(actor.axisX, actor.axisY) * localMoment.z;
    return max(0., VolumeLights[40].rgb * mean + VolumeLights[41].rgb * moment.x +
                   VolumeLights[42].rgb * moment.y + VolumeLights[43].rgb * moment.z);
}
#endif

[numthreads(4, 4, 4)]
void main(uint3 corner : SV_DispatchThreadID)
{
    if (any(corner > VdbGrid) || VolumeLights[4].y <= 0.)
        return;

    // A corner is required by up to eight incident bricks, including apron-only bricks.
    if (Camera[14].z == 0.)
    {
        bool used = false;
        [unroll] for (uint i = 0; i < 8; ++i)
        {
            uint3 cell = corner - uint3(i & 1, (i >> 1) & 1, i >> 2);
            if (all(cell < VdbGrid))
                used |= VdbEntry(cell.x + VdbGrid.x * (cell.y + VdbGrid.y * cell.z)) != 0;
        }
        if (!used)
            return;
    }

    VolumeVaryings actor = LoadVolumeActor(ActorVertex);
    float3 texel = select(corner == 0, 0., min(float3(corner * 4) + .5, float3(VdbSize)));
    float3 local = (texel / VdbSize * 2. - 1.) * actor.extent;
    float3 world = actor.center + local.x * actor.axisX + local.y * actor.axisY +
                   local.z * cross(actor.axisX, actor.axisY);
    if (Camera[14].z > 0.)
    {
        float3 view = 2. * corner / float3(VdbGrid) - 1.;
        world = actor.center;
        [unroll] for (uint k = 0; k < 3; ++k)
        {
            float3 axis = Camera[1 + k].xyz;
            float radius = dot(abs(VolumeLocal(actor, axis)), actor.extent);
            world += axis * (radius * view[k]);
        }
        float3 uv = .5 + VolumeLocal(actor, world - actor.center) / (2. * actor.extent);
        texel = saturate(uv) * VdbSize;
    }
    float3 uvw = texel / VdbSize;
    float2 tau = -1.;
    float3 indirect;
#if VDB_DIRECTIONAL_COLUMNS
    AxisDepths depths = LoadAxisDepths(uvw, actor.extent, actor.sigma.r);
    if (VdbDirectionalDirect)
    {
        tau.x = BakedOpticalDepth(depths, VolumeLocal(actor, -VolumeLights[0].xyz));
        tau.y = BakedOpticalDepth(depths, VolumeLocal(actor, VolumeLights[1].xyz - world));
    }
    if (VdbDirectionalGi)
        indirect = SampleDirectionalGi(depths, actor);
    else
#endif
        indirect = VolumeLights[40].rgb * SampleVdbAmbientVisibility(uvw, VdbExtinctionLength(actor.sigma.r, actor.extent));
    CornerLight[corner] = float4(indirect + EvaluateVolumeDirectLighting(world, tau), 0.);
}
