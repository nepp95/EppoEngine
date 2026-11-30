#include "Includes/brdf.hlsli"
#include "Includes/common.hlsli"
#include "Includes/gbuffer.hlsli"
#include "Includes/platform.hlsli"
#include "Includes/scene.hlsli"

// Deferred geometry pass: evaluates every material input once per pixel and writes the G-buffer.

struct PushConstants
{
    uint DrawIndex;
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

ConstantBuffer<FrameData> uFrame : register(b1, space0);

StructuredBuffer<float4x4> uInstanceTransforms : register(t0, space0);
StructuredBuffer<DrawData> uDrawData : register(t1, space0);
StructuredBuffer<MaterialData> uMaterialData : register(t2, space0);

struct Varyings
{
    float4 Position : SV_Position;
    float3 WorldPosition : POSITION0;
    float3 Normal : NORMAL0;
    float2 TexCoord : TEXCOORD0;
    float4 Tangent : TANGENT0;
};

Varyings VSMain(const MeshVertex input)
{
    const DrawData draw = uDrawData[uPC.DrawIndex];
    const float4x4 instanceTransform = uInstanceTransforms[draw.InstanceOffset + input.InstanceID];
    const float4x4 worldTransform = mul(instanceTransform, draw.Transform);

    Varyings output;
    output.WorldPosition = mul(worldTransform, float4(input.Position, 1.0)).xyz;
    output.Position = mul(uFrame.ViewProjection, float4(output.WorldPosition, 1.0));
    output.Normal = mul(InverseTranspose3x3((float3x3)worldTransform), input.Normal);
    output.TexCoord = input.TexCoord;
    output.Tangent = float4(mul((float3x3)worldTransform, input.Tangent.xyz), input.Tangent.w);
    return output;
}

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

GBufferTargets PSMain(const Varyings input, const bool isFrontFace : SV_IsFrontFace)
{
    const DrawData draw = uDrawData[uPC.DrawIndex];
    const MaterialData material = uMaterialData[draw.MaterialIndex];
    const float2 uv = input.TexCoord;

    // Base color and alpha test
    float4 baseColor = material.BaseColor;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_BASE_COLOR))
        baseColor *= SampleMaterialTexture(material, MATERIAL_TEXTURE_BASE_COLOR, uv);

    if ((material.Flags & MATERIAL_ALPHA_MODE_MASK) == MATERIAL_ALPHA_MODE_CUTOFF)
        clip(baseColor.a - material.AlphaCutoff);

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
    float3 geometricNormal = normalize(input.Normal);

    if (flip)
        geometricNormal = -geometricNormal;

    float3 N = geometricNormal;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_NORMAL))
    {
        float3 tangentNormal = SampleMaterialTexture(material, MATERIAL_TEXTURE_NORMAL, uv).rgb * 2.0 - 1.0;
        tangentNormal.xy *= material.NormalScale;

        float3 T = input.Tangent.xyz;
        T = normalize(T - geometricNormal * dot(geometricNormal, T));
        const float3 B = cross(geometricNormal, T) * input.Tangent.w * (flip ? -1.0 : 1.0);
        N = normalize(mul(normalize(tangentNormal), float3x3(T, B, geometricNormal)));
    }

    // Occlusion
    float occlusion = 1.0;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_OCCLUSION))
        occlusion = lerp(1.0, SampleMaterialTexture(material, MATERIAL_TEXTURE_OCCLUSION, uv).r, material.OcclusionStrength);

    // Emission (pre-exposed: authored emissive values are display-relative, see lighting.hlsl)
    float3 emissive = material.Emissive;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_EMISSIVE))
        emissive *= SampleMaterialTexture(material, MATERIAL_TEXTURE_EMISSIVE, uv).rgb;

    // Dielectric reflectance from KHR_materials_ior and KHR_materials_specular
    float specular = material.Specular;
    float3 specularColor = material.SpecularColor;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_SPECULAR))
        specular *= SampleMaterialTexture(material, MATERIAL_TEXTURE_SPECULAR, uv).a;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_SPECULAR_COLOR))
        specularColor *= SampleMaterialTexture(material, MATERIAL_TEXTURE_SPECULAR_COLOR, uv).rgb;

    const float3 dielectricF0 = min(IorToF0(material.Ior) * specularColor, 1.0) * specular;

    // Clearcoat
    float clearcoat = material.Clearcoat;
    float clearcoatRoughness = material.ClearcoatRoughness;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_CLEARCOAT))
        clearcoat *= SampleMaterialTexture(material, MATERIAL_TEXTURE_CLEARCOAT, uv).r;

    if (HasMaterialTexture(material, MATERIAL_TEXTURE_CLEARCOAT_ROUGHNESS))
        clearcoatRoughness *= SampleMaterialTexture(material, MATERIAL_TEXTURE_CLEARCOAT_ROUGHNESS, uv).g;

    GBufferData data;
    data.BaseColor = baseColor.rgb;
    data.AmbientOcclusion = saturate(occlusion);
    data.Normal = N;
    data.PerceptualRoughness = SpecularAntiAliasing(N, saturate(roughness));
    data.Metallic = saturate(metallic);
    data.DielectricF0 = dielectricF0;
    data.Clearcoat = saturate(clearcoat);
    data.ClearcoatPerceptualRoughness = SpecularAntiAliasing(geometricNormal, saturate(clearcoatRoughness));
    data.Emissive = emissive;
    return EncodeGBuffer(data);
}
