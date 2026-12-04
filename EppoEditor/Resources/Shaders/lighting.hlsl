#include "Includes/brdf.hlsli"
#include "Includes/common.hlsli"
#include "Includes/environment.hlsli"
#include "Includes/fullscreen.hlsli"
#include "Includes/gbuffer.hlsli"
#include "Includes/lights.hlsli"

// Deferred lighting: reconstructs each surface from the G-buffer and accumulates direct (punctual) and indirect
// (image based) light. Output is pre-exposed HDR radiance; see FrameData/ExposureData in common.hlsli.

ConstantBuffer<FrameData> uFrame : register(b1, space0);
ConstantBuffer<LightData> uLights : register(b2, space0);
ConstantBuffer<ShadowData> uShadow : register(b3, space0);
ConstantBuffer<EnvironmentData> uEnvironment : register(b4, space0);

Texture2D uGBuffer0 : register(t0, space0);
Texture2D uGBuffer1 : register(t1, space0);
Texture2D uGBuffer2 : register(t2, space0);
Texture2D uGBuffer3 : register(t3, space0);
Texture2D<float> uDepth : register(t4, space0);
Texture2D<float> uAmbientOcclusion : register(t5, space0);
StructuredBuffer<ExposureData> uExposure : register(t6, space0);
Texture2D<float> uContactShadows : register(t7, space0);
Texture2D uGBuffer4 : register(t8, space0);
Texture2D uReflections : register(t9, space0); // screen-space reflections: rgb pre-exposed radiance, a confidence

FullscreenVaryings VSMain(const uint vertexID : SV_VertexID)
{
    return BuildFullscreenTriangleVertex(vertexID);
}

float4 PSMain(const FullscreenVaryings input) : SV_Target
{
    const int3 pixel = int3(input.Position.xy, 0);
    const float depth = uDepth.Load(pixel);

    // Background pixels are filled by the sky pass.
    if (depth >= 1.0)
        return float4(0.0, 0.0, 0.0, 1.0);

    const GBufferData gbuffer =
        DecodeGBuffer(uGBuffer0.Load(pixel), uGBuffer1.Load(pixel), uGBuffer2.Load(pixel), uGBuffer3.Load(pixel), uGBuffer4.Load(pixel));

    Surface surface;
    surface.Position = ReconstructWorldPosition(input.TexCoord, depth, uFrame.InverseViewProjection);
    surface.N = gbuffer.Normal;
    surface.V = normalize(uFrame.CameraPosition.xyz - surface.Position);
    surface.BaseColor = gbuffer.BaseColor;
    surface.Metallic = gbuffer.Metallic;
    surface.PerceptualRoughness = gbuffer.PerceptualRoughness;
    surface.AmbientOcclusion = gbuffer.AmbientOcclusion;
    surface.F0 = lerp(gbuffer.DielectricF0, gbuffer.BaseColor, gbuffer.Metallic);
    // A dielectric with zero reflectance (KHR_materials_specular = 0) has no grazing-angle reflection either.
    surface.F90 = saturate(dot(surface.F0, 50.0 * 0.33));
    surface.Clearcoat = gbuffer.Clearcoat;
    surface.ClearcoatPerceptualRoughness = gbuffer.ClearcoatPerceptualRoughness;
    surface.SheenColor = gbuffer.SheenColor;
    surface.SheenPerceptualRoughness = gbuffer.SheenPerceptualRoughness;
    FinalizeSurface(surface, GetDfgLut(uEnvironment), GetEnvironmentSampler(uEnvironment));

    const float viewDepth = -mul(uFrame.View, float4(surface.Position, 1.0)).z;

    // Per-pixel rotation of the shadow filter disks, varied over frames for temporal anti-aliasing to resolve.
    const float2 noisePixel = input.Position.xy + float(uFrame.FrameIndex % 64u) * float2(5.588238, 3.137201);
    const float filterRotation = InterleavedGradientNoise(noisePixel) * TWO_PI;

    // Direct lighting
    float3 direct = 0.0;

    if (uLights.HasDirectionalLight != 0u)
    {
        const float3 L = normalize(-uLights.Directional.Direction.xyz);
        float shadow = DirectionalShadow(uShadow, viewDepth, surface.Position, surface.N, L, filterRotation);
        shadow *= uContactShadows.Load(pixel);
        shadow *= MicroShadowing(saturate(dot(surface.N, L)), surface.AmbientOcclusion);
        direct += EvaluateBRDF(surface, L, uLights.Directional.Illuminance.rgb * shadow);
    }

    const uint pointLightCount = min(uLights.PointLightCount, MAX_POINT_LIGHTS);

    for (uint i = 0; i < pointLightCount; i++)
    {
        const PointLight light = uLights.PointLights[i];
        const float3 toLight = light.Position.xyz - surface.Position;
        const float distanceSquared = dot(toLight, toLight);
        const float range = light.Position.w;
        if (distanceSquared >= range * range)
            continue;

        const float3 L = toLight * rsqrt(max(distanceSquared, 1e-8));
        float shadow = PointShadow(uShadow, light, i, surface.Position, surface.N, L, filterRotation);
        shadow *= MicroShadowing(saturate(dot(surface.N, L)), surface.AmbientOcclusion);
        // Luminous intensity (cd) over squared distance gives illuminance (lx) at the surface.
        const float3 illuminance = light.Intensity.rgb * PointLightAttenuation(distanceSquared, range) * shadow;
        direct += EvaluateBRDF(surface, L, illuminance);
    }

    // Indirect lighting
    const float exposure = uExposure[0].Exposure;
    const float occlusion = min(surface.AmbientOcclusion, uAmbientOcclusion.Load(pixel));
    const float4 reflection = uReflections.Load(pixel);
    const float3 indirect = EvaluateImageBasedLighting(uEnvironment, surface, occlusion, float4(reflection.rgb / exposure, reflection.a));

    // Emission is authored display-relative (glTF has no emissive units), so it bypasses exposure.
    const float3 color = (direct + indirect) * exposure + gbuffer.Emissive;
    return float4(min(color, HALF_MAX), 1.0);
}
