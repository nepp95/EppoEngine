#ifndef MATERIAL_HLSLI
#define MATERIAL_HLSLI

#include "brdf.hlsli"
#include "scene.hlsli"

// Evaluates every material input (factors times textures) for a surface point. Shared by the deferred geometry pass
// and the forward pass so both shade the same material identically.

struct MaterialInputs
{
    float4 BaseColor; // a = alpha
    float3 Normal; // shading normal, world space
    float3 GeometricNormal;
    float PerceptualRoughness;
    float Metallic;
    float Occlusion;
    float3 Emissive;
    float3 DielectricF0;
    float Clearcoat;
    float ClearcoatPerceptualRoughness;
    float3 SheenColor;
    float SheenPerceptualRoughness;
    float Transmission;
};

// Tokuyoshi & Kaplanyan 2019, "Improved Geometric Specular Antialiasing". Widens the specular lobe where the normal
// varies quickly across a pixel, so dense normal maps and curved edges do not sparkle as they shrink on screen.
float SpecularAntiAliasing(const float3 N, const float perceptualRoughness)
{
    const float3 du = ddx(N);
    const float3 dv = ddy(N);
    const float variance = 0.25 * (dot(du, du) + dot(dv, dv));
    const float kernelRoughness = min(2.0 * variance, 0.18);
    const float alpha = perceptualRoughness * perceptualRoughness;
    const float squareRoughness = saturate(alpha * alpha + kernelRoughness);
    return sqrt(sqrt(squareRoughness));
}

MaterialInputs EvaluateMaterial(
    const MaterialData material, const float2 uv, const float3 vertexNormal, const float4 vertexTangent, const bool isFrontFace
)
{
    MaterialInputs inputs;

    inputs.BaseColor = material.BaseColor;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_BASE_COLOR))
        inputs.BaseColor *= SampleMaterialTexture(material, MATERIAL_TEXTURE_BASE_COLOR, uv);

    // Metallic-roughness (glTF packs roughness in G and metallic in B)
    float metallic = material.Metallic;
    float roughness = material.Roughness;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_METALLIC_ROUGHNESS))
    {
        const float4 metallicRoughness = SampleMaterialTexture(material, MATERIAL_TEXTURE_METALLIC_ROUGHNESS, uv);
        roughness *= metallicRoughness.g;
        metallic *= metallicRoughness.b;
    }

    // Normal
    const bool flip = (material.Flags & MATERIAL_FLAG_DOUBLE_SIDED) != 0u && !isFrontFace;
    float3 geometricNormal = normalize(vertexNormal);

    if (flip)
        geometricNormal = -geometricNormal;

    float3 N = geometricNormal;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_NORMAL))
    {
        // Only X/Y are read (BC5 stores two channels); Z is rebuilt from the unit-length constraint.
        const float2 tangentXY = SampleMaterialTexture(material, MATERIAL_TEXTURE_NORMAL, uv).rg * 2.0 - 1.0;
        float3 tangentNormal = float3(tangentXY, sqrt(saturate(1.0 - dot(tangentXY, tangentXY))));
        tangentNormal.xy *= material.NormalScale;

        float3 T = vertexTangent.xyz;
        T = normalize(T - geometricNormal * dot(geometricNormal, T));
        const float3 B = cross(geometricNormal, T) * vertexTangent.w * (flip ? -1.0 : 1.0);
        N = normalize(mul(normalize(tangentNormal), float3x3(T, B, geometricNormal)));
    }

    inputs.Normal = N;
    inputs.GeometricNormal = geometricNormal;
    inputs.PerceptualRoughness = SpecularAntiAliasing(N, saturate(roughness));
    inputs.Metallic = saturate(metallic);

    // Occlusion
    inputs.Occlusion = 1.0;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_OCCLUSION))
        inputs.Occlusion = lerp(1.0, SampleMaterialTexture(material, MATERIAL_TEXTURE_OCCLUSION, uv).r, material.OcclusionStrength);

    // Emission (display-relative, see lighting.hlsl)
    inputs.Emissive = material.Emissive;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_EMISSIVE))
        inputs.Emissive *= SampleMaterialTexture(material, MATERIAL_TEXTURE_EMISSIVE, uv).rgb;

    // Dielectric reflectance from KHR_materials_ior and KHR_materials_specular
    float specular = material.Specular;
    float3 specularColor = material.SpecularColor;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_SPECULAR))
        specular *= SampleMaterialTexture(material, MATERIAL_TEXTURE_SPECULAR, uv).a;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_SPECULAR_COLOR))
        specularColor *= SampleMaterialTexture(material, MATERIAL_TEXTURE_SPECULAR_COLOR, uv).rgb;

    inputs.DielectricF0 = min(IorToF0(material.Ior) * specularColor, 1.0) * specular;

    // Clearcoat
    float clearcoat = material.Clearcoat;
    float clearcoatRoughness = material.ClearcoatRoughness;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_CLEARCOAT))
        clearcoat *= SampleMaterialTexture(material, MATERIAL_TEXTURE_CLEARCOAT, uv).r;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_CLEARCOAT_ROUGHNESS))
        clearcoatRoughness *= SampleMaterialTexture(material, MATERIAL_TEXTURE_CLEARCOAT_ROUGHNESS, uv).g;

    inputs.Clearcoat = saturate(clearcoat);
    inputs.ClearcoatPerceptualRoughness = SpecularAntiAliasing(geometricNormal, saturate(clearcoatRoughness));

    // Sheen
    inputs.SheenColor = material.SheenColor;
    inputs.SheenPerceptualRoughness = material.SheenRoughness;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_SHEEN_COLOR))
        inputs.SheenColor *= SampleMaterialTexture(material, MATERIAL_TEXTURE_SHEEN_COLOR, uv).rgb;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_SHEEN_ROUGHNESS))
        inputs.SheenPerceptualRoughness *= SampleMaterialTexture(material, MATERIAL_TEXTURE_SHEEN_ROUGHNESS, uv).a;

    // Transmission
    inputs.Transmission = material.Transmission;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_TRANSMISSION))
        inputs.Transmission *= SampleMaterialTexture(material, MATERIAL_TEXTURE_TRANSMISSION, uv).r;

    inputs.Transmission = saturate(inputs.Transmission);

    return inputs;
}

#endif
