#include "Includes/brdf.hlsli"
#include "Includes/ibl.hlsli"
#include "Includes/platform.hlsli"
#include "Includes/ibl_cube.hlsli"

struct PushConstants
{
    float Roughness;
    float EnvMapSize;
    // Radiance above this luminance is clamped before integration. With a directional light standing in for the
    // sun, this keeps the sun disk of an HDR skybox out of the (unshadowed) image based lighting.
    float MaxLuminance;
    float SourceMipBias; // log2(environment size / target face size)
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

TextureCube uEnvMap : register(t0, space0);
SamplerState uSampler : register(s0, space0);

float3 ClampRadiance(const float3 radiance)
{
    const float luminance = Luminance(radiance);
    return luminance > uPC.MaxLuminance ? radiance * (uPC.MaxLuminance / luminance) : radiance;
}

CubeFaceVaryings VSMain(uint vertexID : SV_VertexID, uint instanceID : SV_InstanceID)
{
    return BuildCubeFaceVertex(vertexID, instanceID);
}

float4 PSMain(const CubeFaceVaryings input) : SV_Target
{
    const float3 N = normalize(input.LocalDir);
    const float3 V = N; // split-sum assumes V = R = N

    // A perfect mirror needs no integration: copy the environment at the mip matching this face size.
    if (uPC.Roughness <= 0.0)
        return float4(ClampRadiance(uEnvMap.SampleLevel(uSampler, N, uPC.SourceMipBias).rgb), 1.0);

    // Filtered importance sampling (pdf-driven source mip) stays noise free with relatively few samples.
    const uint sampleCount = 512u;
    float3 prefiltered = float3(0.0, 0.0, 0.0);
    float totalWeight = 0.0;

    for (uint i = 0u; i < sampleCount; i++)
    {
        const float2 Xi = Hammersley(i, sampleCount);
        const float3 H = ImportanceSampleGGX(Xi, N, uPC.Roughness);
        const float3 L = normalize(2.0 * dot(V, H) * H - V);

        const float dotNL = max(dot(N, L), 0.0);
        if (dotNL > 0.0)
        {
            const float dotNH = max(dot(N, H), 0.0);
            const float dotVH = max(dot(V, H), 0.0);
            const float alpha = uPC.Roughness * uPC.Roughness;
            const float pdf = D_GGX(alpha, dotNH, N, H) * dotNH / max(4.0 * dotVH, 0.000001);
            const float mipLevel = SourceMipLevel(sampleCount, pdf, uPC.EnvMapSize);
            prefiltered += ClampRadiance(uEnvMap.SampleLevel(uSampler, L, mipLevel).rgb) * dotNL;
            totalWeight += dotNL;
        }
    }

    return float4(prefiltered / max(totalWeight, 0.0001), 1.0);
}
