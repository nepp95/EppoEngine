#include "Includes/brdf.hlsli"
#include "Includes/fullscreen.hlsli"
#include "Includes/ibl.hlsli"

// Pre-integrated specular terms for the split-sum approximation, indexed by (NoV, perceptual roughness):
//   r = integral of Fc * V * NoL over the GGX lobe, with Fc = (1 - VoH)^5
//   g = integral of      V * NoL over the GGX lobe (directional albedo for F0 = 1)
// Specular reflectance is then lerp(r, g, F0), and 1 / g scales in the energy single scattering loses
// (see SpecularDFG and FinalizeSurface in brdf.hlsli).

FullscreenVaryings VSMain(const uint vertexID : SV_VertexID)
{
    return BuildFullscreenTriangleVertex(vertexID);
}

float4 PSMain(const FullscreenVaryings input) : SV_Target
{
    const float NoV = max(input.TexCoord.x, 1e-4);
    const float perceptualRoughness = max(input.TexCoord.y, MIN_PERCEPTUAL_ROUGHNESS);
    const float alpha = perceptualRoughness * perceptualRoughness;

    const float3 V = float3(sqrt(1.0 - NoV * NoV), 0.0, NoV);
    const float3 N = float3(0.0, 0.0, 1.0);

    float2 dfg = 0.0;
    const uint sampleCount = 2048u;

    for (uint i = 0u; i < sampleCount; i++)
    {
        const float3 H = ImportanceSampleGGX(Hammersley(i, sampleCount), N, perceptualRoughness);
        const float3 L = 2.0 * dot(V, H) * H - V;

        const float NoL = saturate(L.z);
        const float NoH = saturate(H.z);
        const float VoH = saturate(dot(V, H));

        if (NoL > 0.0)
        {
            // pdf = D * NoH / (4 * VoH); the BRDF D * V * NoL divided by the pdf leaves V * NoL * 4 * VoH / NoH.
            const float visibility = V_SmithGGXCorrelated(alpha, NoV, NoL) * NoL * 4.0 * VoH / max(NoH, 1e-5);
            const float Fc = Pow5(1.0 - VoH);
            dfg.x += visibility * Fc;
            dfg.y += visibility;
        }
    }

    return float4(dfg / float(sampleCount), 0.0, 1.0);
}
