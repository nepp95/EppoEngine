#include "Includes/brdf.hlsli"
#include "Includes/common.hlsli"
#include "Includes/gbuffer.hlsli"
#include "Includes/material.hlsli"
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

GBufferTargets PSMain(const Varyings input, const bool isFrontFace : SV_IsFrontFace)
{
    const MaterialData material = uMaterialData[uDrawData[uPC.DrawIndex].MaterialIndex];
    const MaterialInputs inputs = EvaluateMaterial(material, input.TexCoord, input.Normal, input.Tangent, isFrontFace);

    if ((material.Flags & MATERIAL_ALPHA_MODE_MASK) == MATERIAL_ALPHA_MODE_CUTOFF)
        clip(inputs.BaseColor.a - material.AlphaCutoff);

    GBufferData data;
    data.BaseColor = inputs.BaseColor.rgb;
    data.AmbientOcclusion = inputs.Occlusion;
    data.Normal = inputs.Normal;
    data.PerceptualRoughness = inputs.PerceptualRoughness;
    data.Metallic = inputs.Metallic;
    data.DielectricF0 = inputs.DielectricF0;
    data.Clearcoat = inputs.Clearcoat;
    data.ClearcoatPerceptualRoughness = inputs.ClearcoatPerceptualRoughness;
    data.Emissive = inputs.Emissive;
    data.SheenColor = inputs.SheenColor;
    data.SheenPerceptualRoughness = inputs.SheenPerceptualRoughness;
    return EncodeGBuffer(data);
}
