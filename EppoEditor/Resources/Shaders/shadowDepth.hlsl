#include "Includes/lights.hlsli"
#include "Includes/platform.hlsli"
#include "Includes/scene.hlsli"

// Layered shadow depth pass. Directional cascades and point light cube faces are rendered in one instanced draw:
// the instance index selects both the object instance and the target layer.

static const uint SHADOW_TYPE_DIRECTIONAL = 0;
static const uint SHADOW_TYPE_POINT = 1;

struct PushConstants
{
    uint DrawIndex;
    uint ShadowType;
    uint ProjectionCount; // layers per object instance
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

ConstantBuffer<ShadowData> uShadow : register(b1, space0);
ConstantBuffer<LightData> uLights : register(b2, space0);

StructuredBuffer<float4x4> uInstanceTransforms : register(t0, space0);
StructuredBuffer<DrawData> uDrawData : register(t1, space0);
StructuredBuffer<MaterialData> uMaterialData : register(t2, space0);

struct Varyings
{
    float4 Position : SV_Position;
    float2 TexCoord : TEXCOORD0;
    float3 WorldPosition : POSITION0;
    uint Layer : SV_RenderTargetArrayIndex;
    // Unused by the pixel stage, but they keep every vertex attribute in the reflected input layout. Input layouts
    // are built from reflection, so a stripped attribute would shift the offsets and stride of the ones after it.
    float3 Normal : NORMAL0;
    float4 Tangent : TANGENT0;
};

Varyings VSMain(const MeshVertex input)
{
    const DrawData draw = uDrawData[uPC.DrawIndex];
    const uint layer = input.InstanceID % uPC.ProjectionCount;
    const uint objectInstance = input.InstanceID / uPC.ProjectionCount;

    const float4x4 worldTransform = mul(uInstanceTransforms[draw.InstanceOffset + objectInstance], draw.Transform);
    const float4 worldPosition = mul(worldTransform, float4(input.Position, 1.0));

    const float4x4 lightViewProjection = uPC.ShadowType == SHADOW_TYPE_DIRECTIONAL ? uShadow.Cascades[layer].LightViewProjection
                                                                                   : uShadow.PointLightViewProjections[layer];

    Varyings output;
    output.Position = mul(lightViewProjection, worldPosition);
    output.TexCoord = input.TexCoord;
    output.WorldPosition = worldPosition.xyz;
    output.Layer = layer;
    output.Normal = input.Normal;
    output.Tangent = input.Tangent;
    return output;
}

float PSMain(const Varyings input) : SV_Depth
{
    const MaterialData material = uMaterialData[uDrawData[uPC.DrawIndex].MaterialIndex];
    if ((material.Flags & MATERIAL_ALPHA_MODE_MASK) == MATERIAL_ALPHA_MODE_CUTOFF)
        clip(SampleMaterialAlpha(material, input.TexCoord) - material.AlphaCutoff);

    if (uPC.ShadowType == SHADOW_TYPE_DIRECTIONAL)
        return input.Position.z;

    // Point shadows store linear distance to the light, normalized by its range.
    const PointLight light = uLights.PointLights[input.Layer / 6u];
    return distance(input.WorldPosition, light.Position.xyz) / light.Position.w;
}
