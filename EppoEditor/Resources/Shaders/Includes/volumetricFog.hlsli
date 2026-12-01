#ifndef VOLUMETRIC_FOG_HLSLI
#define VOLUMETRIC_FOG_HLSLI

#include "common.hlsli"

// Volumetric fog in a camera-aligned froxel grid: x and y follow the screen, z slices the distance along each view
// ray quadratically (finer near the camera) up to MaxDistance. The integrated volume stores, at the far end of every
// slice, the in-scattered radiance accumulated from the camera (pre-exposed) and the transmittance.
// FogData mirrors VolumetricFogRenderer::FogData.

struct FogData
{
    float3 Albedo;
    float Density; // extinction per meter at BaseHeight
    float HeightFalloff; // per meter
    float BaseHeight;
    float Anisotropy;
    float MaxDistance; // meters
    uint3 GridSize;
    uint Enabled;
};

// Distance along the view ray of a (fractional) slice coordinate in [0, GridSize.z].
float FogSliceToDistance(const FogData fog, const float slice)
{
    return fog.MaxDistance * Pow2(slice / float(fog.GridSize.z));
}

float FogDistanceToSlice(const FogData fog, const float distance)
{
    return sqrt(saturate(distance / fog.MaxDistance)) * float(fog.GridSize.z);
}

float FogDensity(const FogData fog, const float3 worldPosition)
{
    return fog.Density * exp(-fog.HeightFalloff * max(worldPosition.y - fog.BaseHeight, 0.0));
}

float HenyeyGreensteinPhase(const float g, const float cosTheta)
{
    const float g2 = g * g;
    return (1.0 - g2) / (4.0 * PI * pow(max(1.0 + g2 - 2.0 * g * cosTheta, 1e-4), 1.5));
}

// In-scattered radiance (rgb) and transmittance (a) between the camera and `distance` along the ray through `uv`.
float4 SampleFogVolume(const FogData fog, const Texture3D volume, const SamplerState linearSampler, const float2 uv, const float distance)
{
    if (fog.Enabled == 0u)
        return float4(0.0, 0.0, 0.0, 1.0);

    // Texel z holds the value at the far end of slice z, so slice coordinate s maps to texel s - 1 (center s - 0.5).
    const float slice = FogDistanceToSlice(fog, distance);
    const float w = (max(slice, 1.0) - 0.5) / float(fog.GridSize.z);
    const float4 value = volume.SampleLevel(linearSampler, float3(uv, w), 0.0);
    // Inside the first slice, fade from no fog at the camera.
    return lerp(float4(0.0, 0.0, 0.0, 1.0), value, saturate(slice));
}

#endif
