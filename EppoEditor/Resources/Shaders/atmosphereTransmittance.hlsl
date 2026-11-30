#include "Includes/atmosphere.hlsli"
#include "Includes/platform.hlsli"

// Transmittance from a point in the atmosphere to its top boundary, for every (altitude, view zenith). Rebuilt when
// the atmosphere's parameters change.

struct PushConstants
{
    uint OutputIndex; // RWTexture2D<float4>
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

ConstantBuffer<AtmosphereData> uAtmosphere : register(b1, space0);

static const uint SAMPLE_COUNT = 40;

[numthreads(8, 8, 1)]
void CSMain(const uint3 dispatchId : SV_DispatchThreadID)
{
    if (any(dispatchId.xy >= uint2(TRANSMITTANCE_LUT_WIDTH, TRANSMITTANCE_LUT_HEIGHT)))
        return;

    const float2 uv = (float2(dispatchId.xy) + 0.5) / float2(TRANSMITTANCE_LUT_WIDTH, TRANSMITTANCE_LUT_HEIGHT);
    float height;
    float cosZenith;
    TransmittanceLutParameters(uAtmosphere, uv, height, cosZenith);

    const float3 origin = float3(0.0, height, 0.0);
    const float3 direction = float3(sqrt(max(1.0 - cosZenith * cosZenith, 0.0)), cosZenith, 0.0);
    const float distance = RaySphereIntersectNearest(origin, direction, uAtmosphere.TopRadius);

    float3 opticalDepth = 0.0;
    const float dt = max(distance, 0.0) / float(SAMPLE_COUNT);

    for (uint i = 0; i < SAMPLE_COUNT; i++)
        opticalDepth += SampleMedium(uAtmosphere, origin + direction * (float(i) + 0.5) * dt).Extinction * dt;

    RWTexture2D<float4> output = ResourceDescriptorHeap[uPC.OutputIndex];
    output[dispatchId.xy] = float4(exp(-opticalDepth), 1.0);
}
