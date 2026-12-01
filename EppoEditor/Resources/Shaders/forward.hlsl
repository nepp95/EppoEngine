#include "Includes/brdf.hlsli"
#include "Includes/common.hlsli"
#include "Includes/environment.hlsli"
#include "Includes/lights.hlsli"
#include "Includes/material.hlsli"
#include "Includes/platform.hlsli"
#include "Includes/scene.hlsli"
#include "Includes/volumetricFog.hlsli"

// Forward shading for surfaces the G-buffer cannot hold: alpha blended materials (alpha is coverage, per glTF) and
// transmissive materials (KHR_materials_transmission, thin-walled). Drawn per instance, back to front, after the
// opaque scene and sky; the output is premultiplied, pre-exposed radiance.

struct PushConstants
{
    uint DrawIndex;
    uint InstanceIndex; // instances are drawn one at a time so they can be sorted
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

ConstantBuffer<FrameData> uFrame : register(b1, space0);
ConstantBuffer<LightData> uLights : register(b2, space0);
ConstantBuffer<ShadowData> uShadow : register(b3, space0);
ConstantBuffer<EnvironmentData> uEnvironment : register(b4, space0);
ConstantBuffer<FogData> uFog : register(b5, space0);

StructuredBuffer<float4x4> uInstanceTransforms : register(t0, space0);
StructuredBuffer<DrawData> uDrawData : register(t1, space0);
StructuredBuffer<MaterialData> uMaterialData : register(t2, space0);
StructuredBuffer<ExposureData> uExposure : register(t3, space0);
Texture2D uTransmissionSource : register(t4, space0); // opaque scene color with a mip chain
Texture3D uFogVolume : register(t5, space0);
SamplerState uLinearSampler : register(s0, space0);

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
    const float4x4 instanceTransform = uInstanceTransforms[draw.InstanceOffset + uPC.InstanceIndex + input.InstanceID];
    const float4x4 worldTransform = mul(instanceTransform, draw.Transform);

    Varyings output;
    output.WorldPosition = mul(worldTransform, float4(input.Position, 1.0)).xyz;
    output.Position = mul(uFrame.ViewProjection, float4(output.WorldPosition, 1.0));
    output.Normal = mul(InverseTranspose3x3((float3x3)worldTransform), input.Normal);
    output.TexCoord = input.TexCoord;
    output.Tangent = float4(mul((float3x3)worldTransform, input.Tangent.xyz), input.Tangent.w);
    return output;
}

float4 PSMain(const Varyings input, const bool isFrontFace : SV_IsFrontFace) : SV_Target
{
    const MaterialData material = uMaterialData[uDrawData[uPC.DrawIndex].MaterialIndex];
    const MaterialInputs inputs = EvaluateMaterial(material, input.TexCoord, input.Normal, input.Tangent, isFrontFace);

    const uint alphaMode = material.Flags & MATERIAL_ALPHA_MODE_MASK;
    if (alphaMode == MATERIAL_ALPHA_MODE_CUTOFF)
        clip(inputs.BaseColor.a - material.AlphaCutoff);

    const float alpha = alphaMode == MATERIAL_ALPHA_MODE_BLEND ? inputs.BaseColor.a : 1.0;

    Surface surface;
    surface.Position = input.WorldPosition;
    surface.N = inputs.Normal;
    surface.V = normalize(uFrame.CameraPosition.xyz - surface.Position);
    surface.BaseColor = inputs.BaseColor.rgb;
    surface.Metallic = inputs.Metallic;
    surface.PerceptualRoughness = inputs.PerceptualRoughness;
    surface.AmbientOcclusion = inputs.Occlusion;
    surface.F0 = lerp(inputs.DielectricF0, inputs.BaseColor.rgb, inputs.Metallic);
    surface.F90 = saturate(dot(surface.F0, 50.0 * 0.33));
    surface.Clearcoat = inputs.Clearcoat;
    surface.ClearcoatPerceptualRoughness = inputs.ClearcoatPerceptualRoughness;
    surface.SheenColor = inputs.SheenColor;
    surface.SheenPerceptualRoughness = inputs.SheenPerceptualRoughness;
    FinalizeSurface(surface, GetDfgLut(uEnvironment), GetEnvironmentSampler(uEnvironment));

    // Light that is transmitted is not diffusely reflected; metals transmit nothing.
    const float transmission = inputs.Transmission * (1.0 - inputs.Metallic);
    surface.DiffuseColor *= 1.0 - transmission;

    const int2 pixel = int2(input.Position.xy);
    const float2 noisePixel = input.Position.xy + float(uFrame.FrameIndex % 64u) * float2(5.588238, 3.137201);
    const float filterRotation = InterleavedGradientNoise(noisePixel) * TWO_PI;
    const float viewDepth = -mul(uFrame.View, float4(surface.Position, 1.0)).z;

    // Direct lighting
    float3 direct = 0.0;

    if (uLights.HasDirectionalLight != 0u)
    {
        const float3 L = normalize(-uLights.Directional.Direction.xyz);
        const float shadow = DirectionalShadow(uShadow, viewDepth, surface.Position, surface.N, L, filterRotation);
        direct += EvaluateBRDF(surface, L, uLights.Directional.Illuminance.rgb * shadow);
    }

    const uint pointLightCount = min(uLights.PointLightCount, MAX_POINT_LIGHTS);

    for (uint i = 0; i < pointLightCount; i++)
    {
        const PointLight light = uLights.PointLights[i];
        const float3 toLight = light.Position.xyz - surface.Position;
        const float distanceSquared = dot(toLight, toLight);
        if (distanceSquared >= light.Position.w * light.Position.w)
            continue;

        const float3 L = toLight * rsqrt(max(distanceSquared, 1e-8));
        const float shadow = PointShadow(uShadow, light, i, surface.Position, surface.N, L, filterRotation);
        direct += EvaluateBRDF(surface, L, light.Intensity.rgb * PointLightAttenuation(distanceSquared, light.Position.w) * shadow);
    }

    const float3 indirect = EvaluateImageBasedLighting(uEnvironment, surface, surface.AmbientOcclusion);
    float3 color = (direct + indirect) * uExposure[0].Exposure;

    // Thin-walled transmission: the opaque scene behind, blurred by roughness (stronger for denser media) and
    // tinted by the base color. It is already pre-exposed. What the surface reflects specularly is not transmitted.
    if (transmission > 0.0)
    {
        uint width, height, mipCount;
        uTransmissionSource.GetDimensions(0, width, height, mipCount);
        const float iorBlur = saturate(material.Ior * 2.0 - 2.0);
        const float lod = log2(float(width)) * surface.PerceptualRoughness * iorBlur;
        const float2 uv = input.Position.xy * uFrame.ViewportSize.zw;
        const float3 behind = uTransmissionSource.SampleLevel(uLinearSampler, uv, min(lod, float(mipCount - 1))).rgb;
        color += behind * surface.BaseColor * transmission * (1.0 - SpecularDFG(surface));
    }

    color += inputs.Emissive;

    // Fog between the camera and this surface (the opaque scene behind was fogged up to its own depth).
    const float4 fog = SampleFogVolume(
        uFog, uFogVolume, uLinearSampler, input.Position.xy * uFrame.ViewportSize.zw, length(surface.Position - uFrame.CameraPosition.xyz)
    );

    color = color * fog.a + fog.rgb;

    return float4(min(color, HALF_MAX) * alpha, alpha);
}
