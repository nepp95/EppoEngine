#include "Includes/atmosphere.hlsli"
#include "Includes/platform.hlsli"

// Multiple scattering LUT (Hillaire 2020, section 5.5). For every (sun zenith, altitude), second-order scattered
// luminance and the fraction of light the surrounding medium transfers back are integrated over the sphere of
// directions; the infinite series of higher orders then sums to L2 / (1 - transfer). One thread group per texel,
// one thread per direction.

struct PushConstants
{
    uint OutputIndex; // RWTexture2D<float4>
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

ConstantBuffer<AtmosphereData> uAtmosphere : register(b1, space0);

static const uint DIRECTION_COUNT = 64;
static const uint SAMPLE_COUNT = 20;

groupshared float3 s_Luminance[DIRECTION_COUNT];
groupshared float3 s_Transfer[DIRECTION_COUNT];

[numthreads(DIRECTION_COUNT, 1, 1)]
void CSMain(const uint3 groupId : SV_GroupID, const uint threadIndex : SV_GroupIndex)
{
    const float2 uv = (float2(groupId.xy) + 0.5) / float(MULTI_SCATTERING_LUT_SIZE);
    const float sunCosZenith = uv.x * 2.0 - 1.0;
    const float height = lerp(uAtmosphere.BottomRadius, uAtmosphere.TopRadius, uv.y);

    const float3 origin = float3(0.0, height, 0.0);
    const float3 sunDirection = float3(sqrt(saturate(1.0 - sunCosZenith * sunCosZenith)), sunCosZenith, 0.0);

    // Stratified directions over the sphere.
    const float i = float(threadIndex % 8u) + 0.5;
    const float j = float(threadIndex / 8u) + 0.5;
    const float theta = TWO_PI * i / 8.0;
    const float phi = acos(1.0 - 2.0 * j / 8.0);
    const float3 direction = float3(sin(phi) * cos(theta), cos(phi), sin(phi) * sin(theta));

    const ScatteringResult result = IntegrateScattering(uAtmosphere, origin, direction, sunDirection, SAMPLE_COUNT, true, true, 1e9);
    s_Luminance[threadIndex] = result.Luminance;
    s_Transfer[threadIndex] = result.MultiScatteringTransfer;
    GroupMemoryBarrierWithGroupSync();

    if (threadIndex != 0)
        return;

    float3 luminance = 0.0;
    float3 transfer = 0.0;

    for (uint d = 0; d < DIRECTION_COUNT; d++)
    {
        luminance += s_Luminance[d];
        transfer += s_Transfer[d];
    }

    // Average over the sphere with an isotropic phase function.
    const float isotropicPhase = 1.0 / (4.0 * PI);
    luminance *= 4.0 * PI / float(DIRECTION_COUNT) * isotropicPhase;
    transfer *= 4.0 * PI / float(DIRECTION_COUNT) * isotropicPhase;

    RWTexture2D<float4> output = ResourceDescriptorHeap[uPC.OutputIndex];
    output[groupId.xy] = float4(luminance / max(1.0 - transfer, 1e-4), 1.0);
}
