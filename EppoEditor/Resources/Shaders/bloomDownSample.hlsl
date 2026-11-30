#include "Includes/common.hlsli"
#include "Includes/fullscreen.hlsli"
#include "Includes/platform.hlsli"

// Jimenez 2014, "Next Generation Post Processing in Call of Duty: Advanced Warfare". 13-tap downsample of the
// bloom pyramid. There is no threshold: bloom is energy conserving (see tonemap.hlsl), so every pixel scatters a
// little light, as a real lens does. The first downsample weights its taps by inverse luminance (Karis average)
// so isolated very bright pixels cannot turn into flickering blobs.

struct PushConstants
{
    float4 Params; // xy = inverse source size
    uint4 Indices; // x = source image, y = sampler, z = first downsample (Karis average)
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

FullscreenVaryings VSMain(uint vertexID : SV_VertexID)
{
    return BuildFullscreenTriangleVertex(vertexID);
}

float4 PSMain(FullscreenVaryings input) : SV_Target
{
    Texture2D source = ResourceDescriptorHeap[NonUniformResourceIndex(uPC.Indices.x)];
    SamplerState sourceSampler = SamplerDescriptorHeap[NonUniformResourceIndex(uPC.Indices.y)];

    const float2 texelSize = uPC.Params.xy;
    const float2 uv = input.TexCoord;

    // 13-tap filter
    float3 a = source.SampleLevel(sourceSampler, uv + float2(-2, -2) * texelSize, 0.0).rgb;
    float3 b = source.SampleLevel(sourceSampler, uv + float2(0, -2) * texelSize, 0.0).rgb;
    float3 c = source.SampleLevel(sourceSampler, uv + float2(2, -2) * texelSize, 0.0).rgb;
    float3 d = source.SampleLevel(sourceSampler, uv + float2(-2, 0) * texelSize, 0.0).rgb;
    float3 e = source.SampleLevel(sourceSampler, uv + float2(0, 0) * texelSize, 0.0).rgb;
    float3 f = source.SampleLevel(sourceSampler, uv + float2(2, 0) * texelSize, 0.0).rgb;
    float3 g = source.SampleLevel(sourceSampler, uv + float2(-2, 2) * texelSize, 0.0).rgb;
    float3 h = source.SampleLevel(sourceSampler, uv + float2(0, 2) * texelSize, 0.0).rgb;
    float3 i = source.SampleLevel(sourceSampler, uv + float2(2, 2) * texelSize, 0.0).rgb;
    float3 j = source.SampleLevel(sourceSampler, uv + float2(-1, -1) * texelSize, 0.0).rgb;
    float3 k = source.SampleLevel(sourceSampler, uv + float2(1, -1) * texelSize, 0.0).rgb;
    float3 l = source.SampleLevel(sourceSampler, uv + float2(-1, 1) * texelSize, 0.0).rgb;
    float3 m = source.SampleLevel(sourceSampler, uv + float2(1, 1) * texelSize, 0.0).rgb;

    if (uPC.Indices.z != 0u)
    {
        // Partial averages of the five overlapping 2x2 boxes, each weighted by 1 / (1 + luminance).
        const float3 groups[5] = {
            (j + k + l + m) * 0.25,
            (a + b + d + e) * 0.25,
            (b + c + e + f) * 0.25,
            (d + e + g + h) * 0.25,
            (e + f + h + i) * 0.25,
        };

        const float boxWeights[5] = { 0.5, 0.125, 0.125, 0.125, 0.125 };

        float3 result = 0.0;
        float totalWeight = 0.0;

        [unroll]
        for (uint index = 0; index < 5; index++)
        {
            const float weight = boxWeights[index] / (1.0 + Luminance(groups[index]));
            result += groups[index] * weight;
            totalWeight += weight;
        }

        return float4(result / totalWeight, 1.0);
    }

    float3 result = e * 0.125;
    result += (a + c + g + i) * 0.03125;
    result += (b + d + f + h) * 0.0625;
    result += (j + k + l + m) * 0.125;

    return float4(result, 1.0);
}
