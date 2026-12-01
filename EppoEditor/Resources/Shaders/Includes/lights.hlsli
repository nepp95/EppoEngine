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
    float DepthRange; // world-space depth covered by the cascade's [0, 1] depth range
};

struct ShadowData
{
    Cascade Cascades[SHADOW_CASCADE_COUNT];
    uint ShadowMapIndex;
    uint PointSamplerIndex; // raw depth reads (blocker search)
    uint ComparisonSamplerIndex; // filtered depth tests
    float DepthBiasTexels;
    float NormalBiasTexels;
    float ShadowDistance;
    float DirectionalInvMapSize;
    float PointInvMapSize;
    float SunTanAngularRadius; // penumbra growth per unit of blocker-receiver distance
    float MaxPenumbraTexels;
    uint2 Padding0;
    float4x4 PointLightViewProjections[POINT_SHADOW_FACE_COUNT];
    uint PointShadowMapIndex;
    uint PointShadowLightCount;
    uint2 Padding1;
};

// Karis 2013, "Real Shading in Unreal Engine 4": inverse square falloff, windowed to reach zero at the range.
float PointLightAttenuation(const float distanceSquared, const float range)
{
    const float factor = distanceSquared / (range * range);
    const float window = saturate(1.0 - factor * factor);
    return window * window / max(distanceSquared, 1e-4);
}

// Chan 2018, "Material Advances in Call of Duty: WWII". Baked material occlusion also hides small crevices from
// direct light, which keeps texture AO from looking painted on in sunlight.
float MicroShadowing(const float NoL, const float materialOcclusion)
{
    const float aperture = 2.0 * materialOcclusion * materialOcclusion;
    return saturate(NoL + aperture - 1.0);
}

// Vogel (golden angle) disk: evenly spread taps for any count; `rotation` decorrelates neighbouring pixels.
float2 VogelDiskSample(const uint index, const uint count, const float rotation)
{
    const float goldenAngle = 2.39996323;
    const float radius = sqrt((float(index) + 0.5) / float(count));
    const float theta = float(index) * goldenAngle + rotation;
    return radius * float2(cos(theta), sin(theta));
}

static const uint SHADOW_BLOCKER_SAMPLES = 16;
static const uint SHADOW_FILTER_SAMPLES = 24;

// Percentage-closer soft shadows (Fernando 2005) for the sun. A blocker search estimates the average occluder depth;
// the penumbra then widens with the occluder-receiver distance times the sun's angular size, so contact points stay
// sharp and distant casters soften like real sunlight. Filtering uses hardware comparison samples.
bool SampleDirectionalCascade(
    const ShadowData shadow, const uint cascade, const float3 worldPosition, const float3 N, const float3 L, const float rotation,
    out float visibility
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

    const float texel = shadow.DirectionalInvMapSize;
    const float2 uv = NdcToUv(lightNdc.xy);
    const float border = texel * (shadow.MaxPenumbraTexels + 1.0);
    if (any(uv < border) || any(uv > 1.0 - border))
        return false;

    Texture2DArray<float> shadowMap = ResourceDescriptorHeap[shadow.ShadowMapIndex];
    SamplerState pointSampler = SamplerDescriptorHeap[shadow.PointSamplerIndex];
    SamplerComparisonState comparisonSampler = SamplerDescriptorHeap[shadow.ComparisonSamplerIndex];

    const float receiverDepth = lightNdc.z - shadow.DepthBiasTexels * texel;
    // Texels of penumbra per unit of normalized depth separation.
    const float penumbraScale = 2.0 * shadow.SunTanAngularRadius * cascadeData.DepthRange / cascadeData.WorldUnitsPerTexel;

    // Blocker search over the largest penumbra a caster between the light and this receiver could produce.
    const float searchRadius = clamp(receiverDepth * penumbraScale, 1.0, shadow.MaxPenumbraTexels);
    float blockerDepthSum = 0.0;
    float blockerCount = 0.0;

    [unroll]
    for (uint i = 0; i < SHADOW_BLOCKER_SAMPLES; i++)
    {
        const float2 offset = VogelDiskSample(i, SHADOW_BLOCKER_SAMPLES, rotation) * searchRadius * texel;
        const float storedDepth = shadowMap.SampleLevel(pointSampler, float3(uv + offset, cascade), 0);
        if (storedDepth < receiverDepth)
        {
            blockerDepthSum += storedDepth;
            blockerCount += 1.0;
        }
    }

    if (blockerCount == 0.0)
        return true;

    const float blockerDepth = blockerDepthSum / blockerCount;
    const float penumbra = clamp((receiverDepth - blockerDepth) * penumbraScale, 1.0, shadow.MaxPenumbraTexels);

    float visible = 0.0;

    [unroll]
    for (uint j = 0; j < SHADOW_FILTER_SAMPLES; j++)
    {
        const float2 offset = VogelDiskSample(j, SHADOW_FILTER_SAMPLES, rotation) * penumbra * texel;
        visible += shadowMap.SampleCmpLevelZero(comparisonSampler, float3(uv + offset, cascade), receiverDepth);
    }

    visibility = visible / float(SHADOW_FILTER_SAMPLES);
    return true;
}

// `rotation` is a per-pixel random angle in [0, 2pi) that rotates the filter disks; temporal anti-aliasing
// resolves the resulting noise.
float DirectionalShadow(
    const ShadowData shadow, const float viewDepth, const float3 worldPosition, const float3 N, const float3 L, const float rotation
)
{
    if (viewDepth <= 0.0 || viewDepth > shadow.ShadowDistance)
        return 1.0;

    uint cascade = 0;

    while (cascade + 1 < SHADOW_CASCADE_COUNT && viewDepth > shadow.Cascades[cascade].SplitDistance)
        cascade++;

    float visibility = 1.0;
    bool valid = SampleDirectionalCascade(shadow, cascade, worldPosition, N, L, rotation, visibility);

    while (!valid && cascade + 1 < SHADOW_CASCADE_COUNT)
    {
        cascade++;
        valid = SampleDirectionalCascade(shadow, cascade, worldPosition, N, L, rotation, visibility);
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
            if (SampleDirectionalCascade(shadow, cascade + 1, worldPosition, N, L, rotation, nextVisibility))
            {
                const float range = max(cascadeData.SplitDistance - cascadeData.TransitionStart, 1e-4);
                visibility = lerp(visibility, nextVisibility, saturate((viewDepth - cascadeData.TransitionStart) / range));
            }
        }
    }

    return visibility;
}

static const uint POINT_SHADOW_SAMPLES = 12;

// Filtered cube shadow: comparison taps on a disk perpendicular to the light direction.
float PointShadow(
    const ShadowData shadow, const PointLight light, const uint index, const float3 worldPosition, const float3 N, const float3 L,
    const float rotation
)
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
    SamplerComparisonState comparisonSampler = SamplerDescriptorHeap[shadow.ComparisonSamplerIndex];

    // Basis of the disk around the lookup direction.
    const float3 direction = normalize(fragmentToLight);
    const float3 up = abs(direction.y) < 0.99 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    const float3 tangent = normalize(cross(up, direction));
    const float3 bitangent = cross(direction, tangent);
    const float filterRadius = 1.5 * texelWorldSize;

    float visible = 0.0;

    [unroll]
    for (uint tap = 0; tap < POINT_SHADOW_SAMPLES; tap++)
    {
        const float2 disk = VogelDiskSample(tap, POINT_SHADOW_SAMPLES, rotation) * filterRadius;
        const float3 tapDirection = fragmentToLight + tangent * disk.x + bitangent * disk.y;
        visible += shadowMap.SampleCmpLevelZero(comparisonSampler, float4(tapDirection, index), compareDepth);
    }

    return visible / float(POINT_SHADOW_SAMPLES);
}

// Single filtered taps for volumetric lighting, where the many samples along each ray average out the edges.
float DirectionalShadowSingleTap(const ShadowData shadow, const float viewDepth, const float3 worldPosition)
{
    if (viewDepth <= 0.0 || viewDepth > shadow.ShadowDistance)
        return 1.0;

    uint cascade = 0;

    while (cascade + 1 < SHADOW_CASCADE_COUNT && viewDepth > shadow.Cascades[cascade].SplitDistance)
        cascade++;

    const float4 lightClip = mul(shadow.Cascades[cascade].LightViewProjection, float4(worldPosition, 1.0));
    const float3 lightNdc = lightClip.xyz / lightClip.w;
    const float2 uv = NdcToUv(lightNdc.xy);
    if (lightClip.w <= 0.0 || any(uv < 0.0) || any(uv > 1.0) || lightNdc.z < 0.0 || lightNdc.z > 1.0)
        return 1.0;

    Texture2DArray<float> shadowMap = ResourceDescriptorHeap[shadow.ShadowMapIndex];
    SamplerComparisonState comparisonSampler = SamplerDescriptorHeap[shadow.ComparisonSamplerIndex];
    const float receiverDepth = lightNdc.z - shadow.DepthBiasTexels * shadow.DirectionalInvMapSize;
    return shadowMap.SampleCmpLevelZero(comparisonSampler, float3(uv, cascade), receiverDepth);
}

float PointShadowSingleTap(const ShadowData shadow, const PointLight light, const uint index, const float3 worldPosition)
{
    if (index >= shadow.PointShadowLightCount)
        return 1.0;

    const float3 lightToPoint = worldPosition - light.Position.xyz;
    const float range = light.Position.w;
    const float distanceToPoint = length(lightToPoint);
    if (distanceToPoint >= range)
        return 1.0;

    const float texelWorldSize = 2.0 * distanceToPoint * shadow.PointInvMapSize;
    const float compareDepth = (distanceToPoint - shadow.DepthBiasTexels * texelWorldSize) / range;

    TextureCubeArray<float> shadowMap = ResourceDescriptorHeap[shadow.PointShadowMapIndex];
    SamplerComparisonState comparisonSampler = SamplerDescriptorHeap[shadow.ComparisonSamplerIndex];
    return shadowMap.SampleCmpLevelZero(comparisonSampler, float4(lightToPoint, index), compareDepth);
}

#endif
