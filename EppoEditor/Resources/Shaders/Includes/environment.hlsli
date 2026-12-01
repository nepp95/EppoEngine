#ifndef ENVIRONMENT_HLSLI
#define ENVIRONMENT_HLSLI

#include "brdf.hlsli"

// Image based lighting from the baked environment (an HDR skybox, or the procedural sky baked into the same cube).
// Environment maps store relative radiance; Intensity converts it to luminance in cd/m2.

struct EnvironmentData
{
    float Intensity; // cd/m2 per unit of environment map value
    float PrefilterMaxMip; // mip of the prefiltered cube that holds perceptual roughness 1
    uint EnvironmentCubeIndex;
    uint IrradianceCubeIndex;
    uint PrefilterCubeIndex;
    uint DfgLutIndex;
    uint SamplerIndex; // linear clamp
    uint PhysicalSky; // the environment is the simulated atmosphere (atmosphere.hlsli); Intensity is the sun's lux
};

Texture2D GetDfgLut(const EnvironmentData environment)
{
    return ResourceDescriptorHeap[environment.DfgLutIndex];
}

SamplerState GetEnvironmentSampler(const EnvironmentData environment)
{
    return SamplerDescriptorHeap[environment.SamplerIndex];
}

// Lagarde & de Rousiers 2014: rough lobes are centered between the mirror direction and the normal.
float3 DominantSpecularDirection(const float3 N, const float3 R, const float alpha)
{
    const float smoothness = saturate(1.0 - alpha);
    return normalize(lerp(N, R, smoothness * (sqrt(smoothness) + alpha)));
}

float3 SamplePrefiltered(const EnvironmentData environment, const float3 direction, const float perceptualRoughness)
{
    TextureCube prefilterMap = ResourceDescriptorHeap[environment.PrefilterCubeIndex];
    const float lod = perceptualRoughness * environment.PrefilterMaxMip;
    return prefilterMap.SampleLevel(GetEnvironmentSampler(environment), direction, lod).rgb;
}

// Indirect radiance (luminance units, not yet exposed). diffuseOcclusion combines material and screen-space AO.
// reflection: rgb = screen-space reflected radiance (luminance units), a = its confidence. Where it is confident it
// replaces the prefiltered environment for the base specular lobe; it already contains its own occlusion.
float3 EvaluateImageBasedLighting(
    const EnvironmentData environment, const Surface surface, const float diffuseOcclusion, const float4 reflection
)
{
    const SamplerState environmentSampler = GetEnvironmentSampler(environment);
    TextureCube irradianceMap = ResourceDescriptorHeap[environment.IrradianceCubeIndex];

    const float3 R = reflect(-surface.V, surface.N);
    const float3 E = SpecularDFG(surface);

    const float3 irradiance = irradianceMap.SampleLevel(environmentSampler, surface.N, 0.0).rgb * environment.Intensity;
    float3 diffuse = surface.DiffuseColor * irradiance * (1.0 - E);
    diffuse *= MultiBounceAO(diffuseOcclusion, surface.DiffuseColor);

    const float3 environmentRadiance =
        SamplePrefiltered(environment, DominantSpecularDirection(surface.N, R, surface.Alpha), surface.PerceptualRoughness) * environment.Intensity;
    const float environmentOcclusion = SpecularOcclusion(surface.NoV, diffuseOcclusion, surface.Alpha);
    const float3 radiance = lerp(environmentRadiance * environmentOcclusion, reflection.rgb, saturate(reflection.a));
    float3 specular = E * radiance * surface.EnergyCompensation;

    if (any(surface.SheenColor > 0.0))
    {
        // The GGX-prefiltered environment stands in for a Charlie-prefiltered one; at sheen roughnesses the two are
        // both close to the irradiance-like low mips.
        const float3 sheen = SamplePrefiltered(environment, surface.N, surface.SheenPerceptualRoughness) * environment.Intensity *
            surface.SheenColor * surface.SheenAlbedo;
        diffuse *= surface.SheenScaling;
        specular = specular * surface.SheenScaling + sheen * SpecularOcclusion(surface.NoV, diffuseOcclusion, surface.SheenAlpha);
    }

    if (surface.Clearcoat > 0.0)
    {
        // The coat reflects the environment on top and attenuates everything underneath.
        const float Fc = F_Schlick(0.04, 1.0, surface.NoV) * surface.Clearcoat;

        const float3 coat = SamplePrefiltered(
                                environment, DominantSpecularDirection(surface.N, R, surface.ClearcoatAlpha), surface.ClearcoatPerceptualRoughness
                            ) *
            environment.Intensity;

        diffuse *= 1.0 - Fc;
        specular = specular * (1.0 - Fc) + coat * Fc * SpecularOcclusion(surface.NoV, diffuseOcclusion, surface.ClearcoatAlpha);
    }

    return diffuse + specular;
}

float3 EvaluateImageBasedLighting(const EnvironmentData environment, const Surface surface, const float diffuseOcclusion)
{
    return EvaluateImageBasedLighting(environment, surface, diffuseOcclusion, float4(0.0, 0.0, 0.0, 0.0));
}

#endif
