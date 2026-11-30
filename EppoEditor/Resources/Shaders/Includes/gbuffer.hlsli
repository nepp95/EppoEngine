#ifndef GBUFFER_HLSLI
#define GBUFFER_HLSLI

#include "common.hlsli"

// G-buffer layout (formats are set in SceneRenderer.cpp):
//   GB0  SRGBA8_UNORM   rgb = base color                      a = material ambient occlusion
//   GB1  RGBA16_FLOAT   rg  = octahedral normal               b = perceptual roughness   a = metallic
//   GB2  RGBA8_UNORM    rgb = sqrt(dielectric F0)             a = clearcoat
//   GB3  RGBA16_FLOAT   rgb = emissive (display-relative)     a = clearcoat perceptual roughness
//   GB4  RGBA8_UNORM    rgb = sqrt(sheen color)               a = sheen perceptual roughness
//   Depth D32
// Dielectric F0 carries KHR_materials_ior and KHR_materials_specular; the square root spends the 8 bits where
// common dielectrics (F0 around 0.02 - 0.08) live.

struct GBufferData
{
    float3 BaseColor;
    float AmbientOcclusion;
    float3 Normal;
    float PerceptualRoughness;
    float Metallic;
    float3 DielectricF0;
    float Clearcoat;
    float ClearcoatPerceptualRoughness;
    float3 Emissive;
    float3 SheenColor;
    float SheenPerceptualRoughness;
};

struct GBufferTargets
{
    float4 GB0 : SV_Target0;
    float4 GB1 : SV_Target1;
    float4 GB2 : SV_Target2;
    float4 GB3 : SV_Target3;
    float4 GB4 : SV_Target4;
};

GBufferTargets EncodeGBuffer(const GBufferData data)
{
    GBufferTargets targets;
    targets.GB0 = float4(data.BaseColor, data.AmbientOcclusion);
    targets.GB1 = float4(EncodeNormal(data.Normal), data.PerceptualRoughness, data.Metallic);
    targets.GB2 = float4(sqrt(saturate(data.DielectricF0)), data.Clearcoat);
    targets.GB3 = float4(min(data.Emissive, HALF_MAX), data.ClearcoatPerceptualRoughness);
    targets.GB4 = float4(sqrt(saturate(data.SheenColor)), data.SheenPerceptualRoughness);
    return targets;
}

GBufferData DecodeGBuffer(const float4 gb0, const float4 gb1, const float4 gb2, const float4 gb3, const float4 gb4)
{
    GBufferData data;
    data.BaseColor = gb0.rgb;
    data.AmbientOcclusion = gb0.a;
    data.Normal = DecodeNormal(gb1.rg);
    data.PerceptualRoughness = gb1.b;
    data.Metallic = gb1.a;
    data.DielectricF0 = gb2.rgb * gb2.rgb;
    data.Clearcoat = gb2.a;
    data.ClearcoatPerceptualRoughness = gb3.a;
    data.Emissive = gb3.rgb;
    data.SheenColor = gb4.rgb * gb4.rgb;
    data.SheenPerceptualRoughness = gb4.a;
    return data;
}

#endif
