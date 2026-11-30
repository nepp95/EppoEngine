#ifndef ATMOSPHERE_HLSLI
#define ATMOSPHERE_HLSLI

#include "common.hlsli"

// Physically based sky (Hillaire 2020, "A Scalable and Production Ready Sky and Atmosphere Rendering Technique").
// The planet is a sphere of radius BottomRadius with an atmosphere up to TopRadius; distances are in kilometers.
// Air (Rayleigh) and aerosols (Mie) scatter and thin out exponentially with altitude; ozone absorbs in a layer
// around 25 km. Three lookup tables make it cheap:
//   transmittance LUT     - transmittance to the top of the atmosphere for (altitude, view zenith)
//   multiple scattering   - isotropic multiple-scattered luminance for (altitude, sun zenith), per unit illuminance
//   sky view LUT          - in-scattered luminance around the camera, per frame, latitude/azimuth parameterized
// Luminance values are relative: they are per unit of sun illuminance (lux) outside the atmosphere, tinted by
// SunColor. Multiply by SunIlluminance for cd/m2. AtmosphereData mirrors EnvironmentRenderer::AtmosphereData.

static const uint TRANSMITTANCE_LUT_WIDTH = 256;
static const uint TRANSMITTANCE_LUT_HEIGHT = 64;
static const uint MULTI_SCATTERING_LUT_SIZE = 32;
static const uint SKY_VIEW_LUT_WIDTH = 192;
static const uint SKY_VIEW_LUT_HEIGHT = 108;

struct AtmosphereData
{
    float3 RayleighScattering; // per km at sea level
    float BottomRadius; // km
    float3 MieScattering;
    float TopRadius;
    float3 MieExtinction;
    float RayleighDensityScale; // -1 / scale height (per km)
    float3 OzoneAbsorption;
    float MieDensityScale;
    float3 GroundAlbedo;
    float MieAnisotropy;
    float3 SunDirection; // towards the sun
    float SunIlluminance; // lux, outside the atmosphere
    float3 SunColor;
    float SunCosAngularRadius;
    float CameraHeight; // km from the planet center
    float OzoneCenter; // km
    float OzoneHalfWidth; // km
    uint TransmittanceIndex;
    uint MultiScatteringIndex;
    uint SkyViewIndex;
    uint SamplerIndex; // linear clamp
    uint Enabled;
};

struct MediumSample
{
    float3 Scattering;
    float3 RayleighScattering;
    float3 MieScattering;
    float3 Extinction;
};

MediumSample SampleMedium(const AtmosphereData atmosphere, const float3 position)
{
    const float altitude = max(length(position) - atmosphere.BottomRadius, 0.0);
    const float rayleighDensity = exp(atmosphere.RayleighDensityScale * altitude);
    const float mieDensity = exp(atmosphere.MieDensityScale * altitude);
    const float ozoneDensity = saturate(1.0 - abs(altitude - atmosphere.OzoneCenter) / atmosphere.OzoneHalfWidth);

    MediumSample medium;
    medium.RayleighScattering = atmosphere.RayleighScattering * rayleighDensity;
    medium.MieScattering = atmosphere.MieScattering * mieDensity;
    medium.Scattering = medium.RayleighScattering + medium.MieScattering;
    medium.Extinction = medium.RayleighScattering + atmosphere.MieExtinction * mieDensity + atmosphere.OzoneAbsorption * ozoneDensity;
    return medium;
}

// Distance along the ray to the nearest intersection with a sphere at the origin, or -1.
float RaySphereIntersectNearest(const float3 origin, const float3 direction, const float radius)
{
    const float b = dot(origin, direction);
    const float c = dot(origin, origin) - radius * radius;
    const float discriminant = b * b - c;
    if (discriminant < 0.0)
        return -1.0;

    const float root = sqrt(discriminant);
    const float near = -b - root;
    const float far = -b + root;
    if (near < 0.0 && far < 0.0)
        return -1.0;

    return near < 0.0 ? far : near;
}

float RayleighPhase(const float cosTheta)
{
    return 3.0 / (16.0 * PI) * (1.0 + cosTheta * cosTheta);
}

// Cornette-Shanks: Henyey-Greenstein with a better fit to Mie scattering in the forward peak.
float MiePhase(const float g, const float cosTheta)
{
    const float g2 = g * g;
    const float numerator = 3.0 * (1.0 - g2) * (1.0 + cosTheta * cosTheta);
    const float denominator = 8.0 * PI * (2.0 + g2) * pow(max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4), 1.5);
    return numerator / denominator;
}

// Bruneton 2017 transmittance LUT parameterization: x = distance to the top boundary, y = altitude.
float2 TransmittanceLutUv(const AtmosphereData atmosphere, const float height, const float cosZenith)
{
    const float H = sqrt(max(atmosphere.TopRadius * atmosphere.TopRadius - atmosphere.BottomRadius * atmosphere.BottomRadius, 0.0));
    const float rho = sqrt(max(height * height - atmosphere.BottomRadius * atmosphere.BottomRadius, 0.0));
    const float discriminant = height * height * (cosZenith * cosZenith - 1.0) + atmosphere.TopRadius * atmosphere.TopRadius;
    const float distance = max(-height * cosZenith + sqrt(max(discriminant, 0.0)), 0.0);
    const float distanceMin = atmosphere.TopRadius - height;
    const float distanceMax = rho + H;
    return float2((distance - distanceMin) / (distanceMax - distanceMin), rho / H);
}

void TransmittanceLutParameters(const AtmosphereData atmosphere, const float2 uv, out float height, out float cosZenith)
{
    const float H = sqrt(max(atmosphere.TopRadius * atmosphere.TopRadius - atmosphere.BottomRadius * atmosphere.BottomRadius, 0.0));
    const float rho = H * uv.y;
    height = sqrt(rho * rho + atmosphere.BottomRadius * atmosphere.BottomRadius);
    const float distanceMin = atmosphere.TopRadius - height;
    const float distanceMax = rho + H;
    const float distance = distanceMin + uv.x * (distanceMax - distanceMin);
    cosZenith = distance == 0.0 ? 1.0 : (H * H - rho * rho - distance * distance) / (2.0 * height * distance);
    cosZenith = clamp(cosZenith, -1.0, 1.0);
}

float3 SampleTransmittance(const AtmosphereData atmosphere, const float height, const float cosZenith)
{
    Texture2D lut = ResourceDescriptorHeap[atmosphere.TransmittanceIndex];
    SamplerState lutSampler = SamplerDescriptorHeap[atmosphere.SamplerIndex];
    return lut.SampleLevel(lutSampler, TransmittanceLutUv(atmosphere, height, cosZenith), 0.0).rgb;
}

float3 SampleMultiScattering(const AtmosphereData atmosphere, const float height, const float sunCosZenith)
{
    Texture2D lut = ResourceDescriptorHeap[atmosphere.MultiScatteringIndex];
    SamplerState lutSampler = SamplerDescriptorHeap[atmosphere.SamplerIndex];
    float2 uv = saturate(float2(sunCosZenith * 0.5 + 0.5, (height - atmosphere.BottomRadius) / (atmosphere.TopRadius - atmosphere.BottomRadius)));
    // Keep lookups inside texel centers.
    uv = (uv * (MULTI_SCATTERING_LUT_SIZE - 1) + 0.5) / MULTI_SCATTERING_LUT_SIZE;
    return lut.SampleLevel(lutSampler, uv, 0.0).rgb;
}

struct ScatteringResult
{
    float3 Luminance;
    float3 Transmittance;
    float3 MultiScatteringTransfer; // only computed for the multiple scattering LUT
};

// Integrates in-scattered luminance along a ray, per unit of white sun illuminance. With `uniformPhase` the sun
// scatters isotropically and multiple scattering is left out (the multiple scattering LUT is built that way).
ScatteringResult IntegrateScattering(
    const AtmosphereData atmosphere, const float3 origin, const float3 direction, const float3 sunDirection, const uint sampleCount,
    const bool uniformPhase, const bool includeGround, const float maxDistance
)
{
    ScatteringResult result;
    result.Luminance = 0.0;
    result.Transmittance = 1.0;
    result.MultiScatteringTransfer = 0.0;

    const float groundDistance = RaySphereIntersectNearest(origin, direction, atmosphere.BottomRadius);
    const float topDistance = RaySphereIntersectNearest(origin, direction, atmosphere.TopRadius);
    float distance = topDistance;

    if (groundDistance > 0.0)
        distance = min(distance, groundDistance);

    distance = min(distance, maxDistance);
    if (distance <= 0.0)
        return result;

    const float cosTheta = dot(direction, sunDirection);
    const float rayleighPhase = uniformPhase ? 1.0 / (4.0 * PI) : RayleighPhase(cosTheta);
    const float miePhase = uniformPhase ? 1.0 / (4.0 * PI) : MiePhase(atmosphere.MieAnisotropy, cosTheta);

    float t = 0.0;

    for (uint i = 0; i < sampleCount; i++)
    {
        // Midpoint sampling with steps that grow quadratically towards the far end, where the air is thin.
        const float t0 = distance * Pow2(float(i) / float(sampleCount));
        const float t1 = distance * Pow2(float(i + 1) / float(sampleCount));
        const float dt = t1 - t0;
        t = t0 + dt * 0.3;

        const float3 position = origin + direction * t;
        const float height = length(position);
        const float3 up = position / height;
        const float sunCosZenith = dot(up, sunDirection);

        const MediumSample medium = SampleMedium(atmosphere, position);
        const float3 sunTransmittance = SampleTransmittance(atmosphere, height, sunCosZenith);
        // The planet shadows points on its night side.
        const float planetShadow = RaySphereIntersectNearest(position, sunDirection, atmosphere.BottomRadius) >= 0.0 ? 0.0 : 1.0;

        // The multiple scattering LUT is being built when the phase is uniform; it must not be read then.
        float3 multiScattering = 0.0;

        if (!uniformPhase)
            multiScattering = SampleMultiScattering(atmosphere, height, sunCosZenith);

        const float3 phaseScattering = medium.RayleighScattering * rayleighPhase + medium.MieScattering * miePhase;
        const float3 inScattered = phaseScattering * sunTransmittance * planetShadow + multiScattering * medium.Scattering;

        // Analytic integration over the step (Hillaire 2015) keeps dense media energy conserving.
        const float3 stepTransmittance = exp(-medium.Extinction * dt);
        const float3 safeExtinction = max(medium.Extinction, 1e-8);
        result.Luminance += result.Transmittance * (inScattered - inScattered * stepTransmittance) / safeExtinction;
        result.MultiScatteringTransfer += result.Transmittance * (medium.Scattering - medium.Scattering * stepTransmittance) / safeExtinction;
        result.Transmittance *= stepTransmittance;
    }

    // Light reflected by the ground, assumed Lambertian.
    if (includeGround && groundDistance > 0.0 && groundDistance <= distance)
    {
        const float3 position = origin + direction * groundDistance;
        const float3 up = normalize(position);
        const float sunCosZenith = dot(up, sunDirection);
        const float3 sunTransmittance = SampleTransmittance(atmosphere, atmosphere.BottomRadius, sunCosZenith);
        result.Luminance += result.Transmittance * sunTransmittance * saturate(sunCosZenith) * atmosphere.GroundAlbedo * INV_PI;
    }

    return result;
}

float SkyViewSubUvToUnit(const float u, const float resolution)
{
    return (u - 0.5 / resolution) * (resolution / (resolution - 1.0));
}

float SkyViewUnitToSubUv(const float u, const float resolution)
{
    return (u + 0.5 / resolution) * (resolution / (resolution + 1.0));
}

// Sky view LUT parameterization: v puts the horizon in the middle with extra resolution around it, u is the azimuth
// relative to the sun (the sky is symmetric about the sun's vertical plane).
void SkyViewLutParameters(const AtmosphereData atmosphere, const float height, float2 uv, out float viewCosZenith, out float lightViewCosAngle)
{
    uv = float2(SkyViewSubUvToUnit(uv.x, SKY_VIEW_LUT_WIDTH), SkyViewSubUvToUnit(uv.y, SKY_VIEW_LUT_HEIGHT));

    const float horizonDistance = sqrt(max(height * height - atmosphere.BottomRadius * atmosphere.BottomRadius, 0.0));
    const float beta = acos(horizonDistance / height);
    const float zenithHorizonAngle = PI - beta;

    if (uv.y < 0.5)
    {
        float coord = 1.0 - 2.0 * uv.y;
        coord = 1.0 - coord * coord;
        viewCosZenith = cos(zenithHorizonAngle * coord);
    }
    else
    {
        float coord = uv.y * 2.0 - 1.0;
        coord *= coord;
        viewCosZenith = cos(zenithHorizonAngle + beta * coord);
    }

    const float coord = uv.x * uv.x;
    lightViewCosAngle = -(coord * 2.0 - 1.0);
}

float2 SkyViewLutUv(const AtmosphereData atmosphere, const bool intersectsGround, const float viewCosZenith, const float lightViewCosAngle,
                    const float height)
{
    const float horizonDistance = sqrt(max(height * height - atmosphere.BottomRadius * atmosphere.BottomRadius, 0.0));
    const float beta = acos(horizonDistance / height);
    const float zenithHorizonAngle = PI - beta;

    float2 uv;

    if (!intersectsGround)
    {
        float coord = acos(viewCosZenith) / zenithHorizonAngle;
        coord = 1.0 - sqrt(saturate(1.0 - coord));
        uv.y = coord * 0.5;
    }
    else
    {
        const float coord = (acos(viewCosZenith) - zenithHorizonAngle) / beta;
        uv.y = sqrt(saturate(coord)) * 0.5 + 0.5;
    }

    uv.x = sqrt(saturate(-lightViewCosAngle * 0.5 + 0.5));
    return float2(SkyViewUnitToSubUv(uv.x, SKY_VIEW_LUT_WIDTH), SkyViewUnitToSubUv(uv.y, SKY_VIEW_LUT_HEIGHT));
}

// Relative sky luminance (per unit of sun illuminance, tinted by SunColor) seen from the camera in a world direction
// (y up), without the sun disk. Below the horizon it includes the lit ground.
float3 SampleSkyLuminance(const AtmosphereData atmosphere, const float3 direction)
{
    const float height = atmosphere.CameraHeight;
    const float3 origin = float3(0.0, height, 0.0);
    const float viewCosZenith = direction.y;

    // Azimuth of the sun relative to the view direction, in the horizontal plane.
    float2 viewOnPlane = direction.xz;
    float2 sunOnPlane = atmosphere.SunDirection.xz;
    const float viewLength = length(viewOnPlane);
    const float sunLength = length(sunOnPlane);
    const float lightViewCosAngle = viewLength > 1e-5 && sunLength > 1e-5 ? dot(viewOnPlane / viewLength, sunOnPlane / sunLength) : 1.0;

    const bool intersectsGround = RaySphereIntersectNearest(origin, direction, atmosphere.BottomRadius) >= 0.0;
    Texture2D skyView = ResourceDescriptorHeap[atmosphere.SkyViewIndex];
    SamplerState lutSampler = SamplerDescriptorHeap[atmosphere.SamplerIndex];
    float3 luminance = skyView.SampleLevel(lutSampler, SkyViewLutUv(atmosphere, intersectsGround, viewCosZenith, lightViewCosAngle, height), 0.0).rgb;

    if (intersectsGround)
    {
        // Lit ground, seen through the air between it and the camera. The transmittance of that segment is the ratio
        // of two LUT lookups along the reversed ray (Bruneton 2017): ground to top over camera to top.
        const float groundDistance = RaySphereIntersectNearest(origin, direction, atmosphere.BottomRadius);
        const float3 groundPosition = origin + direction * groundDistance;
        const float3 groundUp = normalize(groundPosition);

        const float3 viewTransmittance = saturate(
            SampleTransmittance(atmosphere, atmosphere.BottomRadius, dot(groundUp, -direction)) /
            max(SampleTransmittance(atmosphere, height, -viewCosZenith), 1e-6)
        );

        const float sunCosZenith = dot(groundUp, atmosphere.SunDirection);
        const float3 sunTransmittance = SampleTransmittance(atmosphere, atmosphere.BottomRadius, sunCosZenith);
        // Skylight on the ground, approximated as a uniform sky as bright as the zenith (irradiance pi * L).
        const float2 zenithUv = SkyViewLutUv(atmosphere, false, 1.0, 1.0, height);
        const float3 zenithLuminance = skyView.SampleLevel(lutSampler, zenithUv, 0.0).rgb;
        luminance += viewTransmittance * atmosphere.GroundAlbedo * (sunTransmittance * saturate(sunCosZenith) * INV_PI + zenithLuminance);
    }

    return luminance * atmosphere.SunColor;
}

// Relative luminance of the sun disk in a direction (zero outside it), attenuated by the atmosphere, with limb
// darkening. Integrated over the disk it gives the transmitted sun illuminance.
float3 SampleSunDisk(const AtmosphereData atmosphere, const float3 direction)
{
    const float cosAngle = dot(direction, atmosphere.SunDirection);
    if (cosAngle < atmosphere.SunCosAngularRadius)
        return 0.0;

    const float3 origin = float3(0.0, atmosphere.CameraHeight, 0.0);
    if (RaySphereIntersectNearest(origin, direction, atmosphere.BottomRadius) >= 0.0)
        return 0.0;

    const float solidAngle = TWO_PI * (1.0 - atmosphere.SunCosAngularRadius);
    // Neckel & Labs style limb darkening, normalized so the disk's average is 1.
    const float sinRadius = sqrt(max(1.0 - Pow2(atmosphere.SunCosAngularRadius), 1e-8));
    const float r = saturate(sqrt(max(1.0 - cosAngle * cosAngle, 0.0)) / sinRadius);
    const float mu = sqrt(max(1.0 - r * r, 0.0));
    const float limb = (1.0 - 0.6 * (1.0 - mu)) / 0.8;

    const float3 transmittance = SampleTransmittance(atmosphere, atmosphere.CameraHeight, direction.y);
    return transmittance * atmosphere.SunColor * limb / solidAngle;
}

#endif
