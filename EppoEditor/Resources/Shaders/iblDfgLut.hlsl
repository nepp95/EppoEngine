#include "Includes/brdf.hlsli"
#include "Includes/fullscreen.hlsli"
#include "Includes/ibl.hlsli"

// Pre-integrated specular terms for the split-sum approximation, indexed by (NoV, perceptual roughness):
//   r = integral of Fc * V * NoL over the GGX lobe, with Fc = (1 - VoH)^5
//   g = integral of      V * NoL over the GGX lobe (directional albedo for F0 = 1)
//   b = directional albedo of the Charlie sheen lobe (uniformly sampled), with roughness read as sheen roughness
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

    // Sheen: uniform hemisphere sampling of H suits the Charlie distribution, which is far from GGX-shaped.
    float sheen = 0.0;

    for (uint k = 0u; k < sampleCount; k++)
    {
        const float2 xi = Hammersley(k, sampleCount);
        const float phi = TWO_PI * xi.x;
        const float cosTheta = 1.0 - xi.y;
        const float sinTheta = sqrt(1.0 - cosTheta * cosTheta);
        const float3 H = float3(sinTheta * cos(phi), sinTheta * sin(phi), cosTheta);
        const float3 L = 2.0 * dot(V, H) * H - V;

        const float NoL = saturate(L.z);
        if (NoL > 0.0)
            sheen += V_Neubelt(NoV, NoL) * D_Charlie(alpha, saturate(H.z)) * NoL * saturate(dot(V, H));
    }

    // pdf of H is 1 / 2pi; the 4 VoH converts the half-vector measure to light directions.
    sheen *= 4.0 * TWO_PI / float(sampleCount);

    return float4(dfg / float(sampleCount), saturate(sheen), 1.0);
}
