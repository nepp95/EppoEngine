#include "Includes/platform.hlsli"
#include "Includes/volumetricFog.hlsli"

// Marches every froxel column away from the camera, accumulating in-scattered light and transmittance with the
// energy-conserving analytic integral over each slice (Hillaire 2015).

struct PushConstants
{
    uint InputIndex; // Texture3D: scattering, extinction
    uint OutputIndex; // RWTexture3D<float4>: accumulated in-scattering, transmittance
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

ConstantBuffer<FogData> uFog : register(b1, space0);

[numthreads(8, 8, 1)]
void CSMain(const uint3 dispatchId : SV_DispatchThreadID)
{
    if (any(dispatchId.xy >= uFog.GridSize.xy))
        return;

    Texture3D input = ResourceDescriptorHeap[uPC.InputIndex];
    RWTexture3D<float4> output = ResourceDescriptorHeap[uPC.OutputIndex];

    float3 accumulated = 0.0;
    float transmittance = 1.0;

    for (uint z = 0; z < uFog.GridSize.z; z++)
    {
        const float4 froxel = input.Load(int4(dispatchId.xy, z, 0));
        const float extinction = froxel.a;
        const float thickness = FogSliceToDistance(uFog, float(z + 1)) - FogSliceToDistance(uFog, float(z));

        const float sliceTransmittance = exp(-extinction * thickness);
        const float3 sliceScattering = extinction > 0.0 ? froxel.rgb * (1.0 - sliceTransmittance) / extinction : froxel.rgb * thickness;
        accumulated += transmittance * sliceScattering;
        transmittance *= sliceTransmittance;

        output[uint3(dispatchId.xy, z)] = float4(min(accumulated, HALF_MAX), transmittance);
    }
}
