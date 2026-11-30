#include "Includes/common.hlsli"
#include "Includes/fullscreen.hlsli"

ConstantBuffer<FrameData> uCamera : register(b1, space0);

static const uint s_KernelSize = 32;
struct Ssao
{
    float4 Kernel[s_KernelSize];
    float4 Params;
    float4 InvSize;
};
ConstantBuffer<Ssao> uSsao : register(b2, space0);

Texture2D uDepth : register(t0, space0);
Texture2D uNormal : register(t1, space0);
SamplerState uSampler : register(s0, space0);

float3 ReconstructSsaoViewPosition(float2 uv, float depth)
{
    const float2 ndcXY = uv * float2(2.0, -2.0) + float2(-1.0, 1.0);
    float4 world = mul(uCamera.InverseViewProjection, float4(ndcXY, depth, 1.0));
    world /= world.w;
    return mul(uCamera.View, world).xyz;
}

FullscreenVaryings VSMain(uint vertexID : SV_VertexID)
{
    return BuildFullscreenTriangleVertex(vertexID);
}

float PSMain(FullscreenVaryings input) : SV_Target
{
    const float depth = uDepth.SampleLevel(uSampler, input.TexCoord, 0).r;
    if (depth >= 1.0)
        return 1.0;

    const float3 viewPos = ReconstructSsaoViewPosition(input.TexCoord, depth);
    const float3 worldNormal = DecodeNormal(uNormal.SampleLevel(uSampler, input.TexCoord, 0).xy);
    const float3 normal = normalize(mul((float3x3) uCamera.View, worldNormal));

    // Stable per pixel rotation from integer pixel coords (interleaved gradient hash)
    const float2 px = input.Position.xy;
    const float angle = frac(52.9829189 * frac(dot(px, float2(0.06711056, 0.00583715)))) * 6.2831853;
    float3 randomVector = float3(cos(angle), sin(angle), 0.0);
    float3 tangent = randomVector - normal * dot(randomVector, normal);

    if (dot(tangent, tangent) < 1e-6)
        tangent = abs(normal.x) < 0.9 ? float3(1, 0, 0) : float3(0, 1, 0);

    tangent = normalize(tangent);
    const float3 bitangent = cross(normal, tangent);
    const float3x3 tbn = float3x3(tangent, bitangent, normal);

    const float radius = uSsao.Params.x;
    const float bias = uSsao.Params.y;

    float occlusion = 0.0;
    float validSamples = 0.0;
    for (uint i = 0; i < s_KernelSize; i++)
    {
        float3 samplePos = viewPos + mul(uSsao.Kernel[i].xyz, tbn) * radius;

        float4 clipped = mul(uCamera.Projection, float4(samplePos, 1.0));
        clipped /= clipped.w;
        const float2 sampleUv = clipped.xy * float2(0.5, -0.5) + 0.5;
        if (any(sampleUv < 0.0) || any(sampleUv > 1.0))
            continue;

        const float sampleDepth = uDepth.SampleLevel(uSampler, sampleUv, 0).r;
        if (sampleDepth >= 1.0)
            continue;
        validSamples += 1.0;

        const float sceneDepth = -ReconstructSsaoViewPosition(sampleUv, sampleDepth).z;
        const float kernelDepth = -samplePos.z;
        const float originDepth = -viewPos.z;

        const float blocked = sceneDepth <= kernelDepth - bias ? 1.0 : 0.0;
        const float rangeWeight = smoothstep(0.0, 1.0, radius / max(abs(originDepth - sceneDepth), 1e-4));
        occlusion += blocked * rangeWeight;
    }

    float ao = 1.0 - occlusion / max(validSamples, 1.0);
    // Intensity fades the effect in; the lighting pass applies the result to indirect light as-is.
    return lerp(1.0, pow(saturate(ao), max(uSsao.Params.z, 0.01)), saturate(uSsao.Params.w));
}
