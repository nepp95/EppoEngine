#include "Includes/atmosphere.hlsli"
#include "Includes/platform.hlsli"

// Sky view LUT: in-scattered luminance around the camera for the current sun and camera altitude. Rebuilt every
// frame while the physical sky is active; the sky pass and the environment bake both sample it.

struct PushConstants
{
    uint OutputIndex; // RWTexture2D<float4>
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

ConstantBuffer<AtmosphereData> uAtmosphere : register(b1, space0);

static const uint SAMPLE_COUNT = 32;

[numthreads(8, 8, 1)]
void CSMain(const uint3 dispatchId : SV_DispatchThreadID)
{
    if (any(dispatchId.xy >= uint2(SKY_VIEW_LUT_WIDTH, SKY_VIEW_LUT_HEIGHT)))
        return;

    const float2 uv = (float2(dispatchId.xy) + 0.5) / float2(SKY_VIEW_LUT_WIDTH, SKY_VIEW_LUT_HEIGHT);
    const float height = uAtmosphere.CameraHeight;

    float viewCosZenith;
    float lightViewCosAngle;
    SkyViewLutParameters(uAtmosphere, height, uv, viewCosZenith, lightViewCosAngle);

    // Local frame: y up, the sun in the xy plane.
    const float sunCosZenith = uAtmosphere.SunDirection.y;
    const float3 sunDirection = float3(sqrt(saturate(1.0 - sunCosZenith * sunCosZenith)), sunCosZenith, 0.0);
    const float viewSinZenith = sqrt(saturate(1.0 - viewCosZenith * viewCosZenith));

    const float3 direction = float3(
        viewSinZenith * lightViewCosAngle, viewCosZenith, viewSinZenith * sqrt(saturate(1.0 - lightViewCosAngle * lightViewCosAngle))
    );

    const float3 origin = float3(0.0, height, 0.0);
    const ScatteringResult result = IntegrateScattering(uAtmosphere, origin, direction, sunDirection, SAMPLE_COUNT, false, false, 1e9);

    RWTexture2D<float4> output = ResourceDescriptorHeap[uPC.OutputIndex];
    output[dispatchId.xy] = float4(result.Luminance, 1.0);
}
