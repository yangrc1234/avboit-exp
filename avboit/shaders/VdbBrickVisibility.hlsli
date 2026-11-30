// SPDX-License-Identifier: MIT
float BrickVisibility(uint brick, VolumeVaryings actor, out bool nearPlane, out float3 lo, out float3 hi, out float3 view)
{
    uint3 cell = 4u * uint3(brick % VdbGrid.x, (brick / VdbGrid.x) % VdbGrid.y, brick / (VdbGrid.x * VdbGrid.y));
    lo = select(cell == 0u, 0., float3(cell) + .5);
    hi = min(float3(cell) + 4.5, float3(VdbSize));
    float3 radius;
    nearPlane = false;
    VdbViewBounds(actor, lo, hi, view, radius);
    float nearZ = view.z - radius.z, farZ = view.z + radius.z;
    if (farZ < Camera[5].z || nearZ > Camera[5].w)
        return 0.;
    float2 tangent = .57735027 * float2(float(WIDTH) / HEIGHT, 1.);
    float2 margin = 1. + (2. * abs(Camera[11].xy) + 1.) / Camera[6].xy;
    if (any(abs(view.xy) - radius.xy > farZ * tangent * margin))
        return 0.;

    nearPlane = nearZ <= Camera[5].z;
    // Keep near-plane bricks at full quality. Else, one front-depth query chooses the brick's LOD.
    float maxT = 1.;
    if (!nearPlane)
    {
        float2 uv = .5 + float2(.5, -.5) * view.xy / (view.z * tangent) + Camera[11].xy / Camera[6].xy;
        float3 T = SampleVolumeTransmittance(saturate(uv), nearZ);
        maxT = max(T.r, max(T.g, T.b));
    }
    return maxT;
}
