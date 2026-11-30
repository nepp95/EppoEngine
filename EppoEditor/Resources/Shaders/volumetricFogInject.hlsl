#include "Includes/common.hlsli"
#include "Includes/environment.hlsli"
#include "Includes/lights.hlsli"
#include "Includes/platform.hlsli"
#include "Includes/volumetricFog.hlsli"

// Fills every froxel with its medium and the light it scatters towards the camera: the sun (shadowed through the
// cascades), the point lights (shadowed through their cubes) and the sky (from the irradiance cube, isotropically).
// Each froxel is sampled at a jittered depth that changes every frame; temporal anti-aliasing averages it.
// Output: rgb = in-scattered radiance per meter (pre-exposed), a = extinction per meter.

struct PushConstants
{
    uint OutputIndex; // RWTexture3D<float4>
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

ConstantBuffer<FrameData> uFrame : register(b1, space0);
ConstantBuffer<LightData> uLights : register(b2, space0);
ConstantBuffer<ShadowData> uShadow : register(b3, space0);
ConstantBuffer<EnvironmentData> uEnvironment : register(b4, space0);
ConstantBuffer<FogData> uFog : register(b5, space0);
StructuredBuffer<ExposureData> uExposure : register(t0, space0);

[numthreads(4, 4, 4)]
void CSMain(const uint3 dispatchId : SV_DispatchThreadID)
{
    if (any(dispatchId >= uFog.GridSize))
        return;

    const float2 uv = (float2(dispatchId.xy) + 0.5) / float2(uFog.GridSize.xy);
    const float jitter = InterleavedGradientNoise(float2(dispatchId.xy) + float(dispatchId.z * 7u + uFrame.FrameIndex % 64u) * float2(5.588238, 3.137201));
    const float distance = FogSliceToDistance(uFog, float(dispatchId.z) + jitter);

    const float3 viewDirection = ViewRayDirection(uv, uFrame.InverseViewProjection);
    const float3 position = uFrame.CameraPosition.xyz + viewDirection * distance;
    const float viewDepth = -mul(uFrame.View, float4(position, 1.0)).z;

    const float extinction = FogDensity(uFog, position);
    const float3 scattering = extinction * uFog.Albedo;

    float3 inScattered = 0.0;

    if (extinction > 0.0)
    {
        if (uLights.HasDirectionalLight != 0u)
        {
            const float3 L = normalize(-uLights.Directional.Direction.xyz);
            const float shadow = DirectionalShadowSingleTap(uShadow, viewDepth, position);
            inScattered += uLights.Directional.Illuminance.rgb * shadow * HenyeyGreensteinPhase(uFog.Anisotropy, dot(L, viewDirection));
        }

        const uint pointLightCount = min(uLights.PointLightCount, MAX_POINT_LIGHTS);

        for (uint i = 0; i < pointLightCount; i++)
        {
            const PointLight light = uLights.PointLights[i];
            const float3 toLight = light.Position.xyz - position;
            const float distanceSquared = dot(toLight, toLight);
            if (distanceSquared >= light.Position.w * light.Position.w)
                continue;

            const float3 L = toLight * rsqrt(max(distanceSquared, 1e-8));
            const float shadow = PointShadowSingleTap(uShadow, light, i, position);
            const float3 illuminance = light.Intensity.rgb * PointLightAttenuation(distanceSquared, light.Position.w) * shadow;
            inScattered += illuminance * HenyeyGreensteinPhase(uFog.Anisotropy, dot(L, viewDirection));
        }

        // Sky light: average radiance over the sphere from the irradiance of both hemispheres, scattered isotropically.
        TextureCube irradianceMap = ResourceDescriptorHeap[uEnvironment.IrradianceCubeIndex];
        const SamplerState environmentSampler = GetEnvironmentSampler(uEnvironment);
        const float3 irradianceUp = irradianceMap.SampleLevel(environmentSampler, float3(0.0, 1.0, 0.0), 0.0).rgb;
        const float3 irradianceDown = irradianceMap.SampleLevel(environmentSampler, float3(0.0, -1.0, 0.0), 0.0).rgb;
        inScattered += (irradianceUp + irradianceDown) * uEnvironment.Intensity / (2.0 * PI);

        inScattered *= scattering * uExposure[0].Exposure;
    }

    RWTexture3D<float4> output = ResourceDescriptorHeap[uPC.OutputIndex];
    output[dispatchId] = float4(min(inScattered, HALF_MAX), extinction);
}
