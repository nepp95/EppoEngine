#ifndef LIGHTS_HLSLI
#define LIGHTS_HLSLI

#include "common.hlsli"

// Punctual light data and shadow lookups. Units are photometric:
//   directional light: illuminance in lux (sunlight ~100,000 lx, overcast ~1,000 lx)
//   point light:       luminous intensity in candela (the editor exposes luminous power in lumens; cd = lm / 4pi)

static const uint MAX_POINT_LIGHTS = 16;
static const uint SHADOW_CASCADE_COUNT = 4;
static const uint POINT_SHADOW_FACE_COUNT = MAX_POINT_LIGHTS * 6;

struct DirectionalLight
{
    float4 Direction; // xyz = direction the light travels in
    float4 Illuminance; // rgb = color * lux
};

struct PointLight
{
    float4 Position; // xyz = world position, w = range
    float4 Intensity; // rgb = color * candela
};

struct LightData
{
    DirectionalLight Directional;
    PointLight PointLights[MAX_POINT_LIGHTS];
    uint PointLightCount;
    uint HasDirectionalLight;
    uint2 Padding;
};

struct Cascade
{
    float4x4 LightViewProjection;
    float SplitDistance; // view-space far depth of this cascade
    float WorldUnitsPerTexel;
    float TransitionStart;
    float Padding;
};

struct ShadowData
{
    Cascade Cascades[SHADOW_CASCADE_COUNT];
    uint ShadowMapIndex;
    uint ShadowSamplerIndex;
    float DepthBiasTexels;
    float NormalBiasTexels;
    float ShadowDistance;
    float DirectionalInvMapSize;
    float PointInvMapSize;
    uint Padding0;
    float4x4 PointLightViewProjections[POINT_SHADOW_FACE_COUNT];
    uint PointShadowMapIndex;
    uint PointShadowSamplerIndex;
    uint PointShadowLightCount;
    uint Padding1;
};

// Karis 2013, "Real Shading in Unreal Engine 4": inverse square falloff, windowed to reach zero at the range.
float PointLightAttenuation(const float distanceSquared, const float range)
{
    const float factor = distanceSquared / (range * range);
    const float window = saturate(1.0 - factor * factor);
    return window * window / max(distanceSquared, 1e-4);
}

bool SampleDirectionalCascade(
    const ShadowData shadow, const uint cascade, const float3 worldPosition, const float3 N, const float3 L, out float visibility
)
{
    visibility = 1.0;

    const Cascade cascadeData = shadow.Cascades[cascade];
    const float slope = 1.0 - saturate(dot(N, L));
    const float normalOffset = cascadeData.WorldUnitsPerTexel * shadow.NormalBiasTexels * slope;
    const float4 lightClip = mul(cascadeData.LightViewProjection, float4(worldPosition + N * normalOffset, 1.0));
    if (lightClip.w <= 0.0)
        return false;

    const float3 lightNdc = lightClip.xyz / lightClip.w;
    if (lightNdc.z < 0.0 || lightNdc.z > 1.0)
        return false;

    const float2 uv = NdcToUv(lightNdc.xy);
    const float border = shadow.DirectionalInvMapSize * 1.5;
    if (any(uv < border) || any(uv > 1.0 - border))
        return false;

    Texture2DArray<float> shadowMap = ResourceDescriptorHeap[shadow.ShadowMapIndex];
    SamplerState shadowSampler = SamplerDescriptorHeap[shadow.ShadowSamplerIndex];

    const float compareDepth = lightNdc.z - shadow.DepthBiasTexels * shadow.DirectionalInvMapSize;
    float visibleSamples = 0.0;

    [unroll]
    for (int y = -1; y <= 1; y++)
    {
        [unroll]
        for (int x = -1; x <= 1; x++)
        {
            const float3 sampleUv = float3(uv + float2(x, y) * shadow.DirectionalInvMapSize, cascade);
            const float storedDepth = shadowMap.SampleLevel(shadowSampler, sampleUv, 0);
            visibleSamples += compareDepth <= storedDepth ? 1.0 : 0.0;
        }
    }

    visibility = visibleSamples / 9.0;
    return true;
}

float DirectionalShadow(const ShadowData shadow, const float viewDepth, const float3 worldPosition, const float3 N, const float3 L)
{
    if (viewDepth <= 0.0 || viewDepth > shadow.ShadowDistance)
        return 1.0;

    uint cascade = 0;

    while (cascade + 1 < SHADOW_CASCADE_COUNT && viewDepth > shadow.Cascades[cascade].SplitDistance)
        cascade++;

    float visibility = 1.0;
    bool valid = SampleDirectionalCascade(shadow, cascade, worldPosition, N, L, visibility);

    while (!valid && cascade + 1 < SHADOW_CASCADE_COUNT)
    {
        cascade++;
        valid = SampleDirectionalCascade(shadow, cascade, worldPosition, N, L, visibility);
    }

    if (!valid)
        return 1.0;

    // Blend into the next cascade near the split so the resolution change is not visible as a seam.
    if (cascade + 1 < SHADOW_CASCADE_COUNT)
    {
        const Cascade cascadeData = shadow.Cascades[cascade];
        if (viewDepth >= cascadeData.TransitionStart)
        {
            float nextVisibility = 1.0;
            if (SampleDirectionalCascade(shadow, cascade + 1, worldPosition, N, L, nextVisibility))
            {
                const float range = max(cascadeData.SplitDistance - cascadeData.TransitionStart, 1e-4);
                visibility = lerp(visibility, nextVisibility, saturate((viewDepth - cascadeData.TransitionStart) / range));
            }
        }
    }

    return visibility;
}

static const float3 s_PointShadowOffsets[8] = {
    float3(1.0, 1.0, 1.0),  float3(1.0, -1.0, -1.0), float3(-1.0, 1.0, -1.0), float3(-1.0, -1.0, 1.0),
    float3(1.0, 1.0, -1.0), float3(1.0, -1.0, 1.0),  float3(-1.0, 1.0, 1.0),  float3(-1.0, -1.0, -1.0),
};

float PointShadow(const ShadowData shadow, const PointLight light, const uint index, const float3 worldPosition, const float3 N, const float3 L)
{
    if (index >= shadow.PointShadowLightCount)
        return 1.0;

    const float range = light.Position.w;
    const float distanceToFragment = length(worldPosition - light.Position.xyz);
    if (distanceToFragment >= range)
        return 1.0;

    const float texelWorldSize = 2.0 * distanceToFragment * shadow.PointInvMapSize;
    const float slope = 1.0 - saturate(dot(N, L));
    const float3 samplePosition = worldPosition + N * texelWorldSize * shadow.NormalBiasTexels * slope;
    const float3 fragmentToLight = samplePosition - light.Position.xyz;
    const float compareDepth = length(fragmentToLight) / range - shadow.DepthBiasTexels * texelWorldSize / range;

    TextureCubeArray<float> shadowMap = ResourceDescriptorHeap[shadow.PointShadowMapIndex];
    SamplerState shadowSampler = SamplerDescriptorHeap[shadow.PointShadowSamplerIndex];

    float visibleSamples = 0.0;

    [unroll]
    for (uint tap = 0; tap < 8; tap++)
    {
        const float3 tapDirection = fragmentToLight + s_PointShadowOffsets[tap] * texelWorldSize;
        const float storedDepth = shadowMap.SampleLevel(shadowSampler, float4(tapDirection, index), 0);
        visibleSamples += compareDepth <= storedDepth ? 1.0 : 0.0;
    }

    return visibleSamples / 8.0;
}

#endif
