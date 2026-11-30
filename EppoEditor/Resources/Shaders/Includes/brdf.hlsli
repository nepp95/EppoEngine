#ifndef BRDF_HLSLI
#define BRDF_HLSLI

#include "common.hlsli"

// Physically based shading model, following the glTF 2.0 metallic-roughness model and Filament's formulation:
//   specular: GGX distribution, height-correlated Smith visibility, Schlick Fresnel, multiple-scattering compensation
//   diffuse:  Lambert
//   clearcoat: isotropic GGX lobe with Kelemen visibility and a fixed IOR of 1.5
//   sheen:     Charlie distribution with Neubelt visibility (KHR_materials_sheen), for cloth-like retroreflection
// Roughness is "perceptual" (as authored) everywhere outside this file; Alpha = perceptual^2 is used inside it.

// Walter et al. 2007, "Microfacet Models for Refraction through Rough Surfaces". Written in the form that stays
// accurate in half precision near NoH = 1.
float D_GGX(const float alpha, const float NoH, const float3 N, const float3 H)
{
    const float3 NxH = cross(N, H);
    const float a = NoH * alpha;
    const float k = alpha / max(dot(NxH, NxH) + a * a, 1e-7);
    return k * k * INV_PI;
}

// Heitz 2014, "Understanding the Masking-Shadowing Function in Microfacet-Based BRDFs". Includes the
// 1 / (4 NoL NoV) denominator of the specular microfacet BRDF.
float V_SmithGGXCorrelated(const float alpha, const float NoV, const float NoL)
{
    const float a2 = alpha * alpha;
    const float lambdaV = NoL * sqrt((NoV - a2 * NoV) * NoV + a2);
    const float lambdaL = NoV * sqrt((NoL - a2 * NoL) * NoL + a2);
    return 0.5 / max(lambdaV + lambdaL, 1e-7);
}

// Kelemen 2001, "A Microfacet Based Coupled Specular-Matte BRDF Model with Importance Sampling". Cheap visibility
// for the clearcoat layer.
float V_Kelemen(const float LoH)
{
    return 0.25 / max(LoH * LoH, 1e-5);
}

float3 F_Schlick(const float3 f0, const float f90, const float VoH)
{
    return f0 + (f90 - f0) * Pow5(1.0 - VoH);
}

float F_Schlick(const float f0, const float f90, const float VoH)
{
    return f0 + (f90 - f0) * Pow5(1.0 - VoH);
}

// Estevez & Kulla 2017, "Production Friendly Microfacet Sheen BRDF".
float D_Charlie(const float alpha, const float NoH)
{
    const float invAlpha = 1.0 / alpha;
    const float sin2h = max(1.0 - NoH * NoH, 0.0078125); // keeps the power finite in half precision
    return (2.0 + invAlpha) * pow(sin2h, invAlpha * 0.5) / TWO_PI;
}

// Neubelt & Pettineo 2013, "Crafting a Next-Gen Material Pipeline for The Order: 1886".
float V_Neubelt(const float NoV, const float NoL)
{
    return saturate(1.0 / (4.0 * (NoL + NoV - NoL * NoV)));
}

float Fd_Lambert()
{
    return INV_PI;
}

// Reflectance at normal incidence for a dielectric with the given index of refraction (1.5 -> 0.04).
float IorToF0(const float ior)
{
    return Pow2((ior - 1.0) / (ior + 1.0));
}

// Lagarde & de Rousiers 2014, "Moving Frostbite to PBR". Derives specular occlusion from ambient occlusion.
float SpecularOcclusion(const float NoV, const float ao, const float alpha)
{
    return saturate(pow(NoV + ao, exp2(-16.0 * alpha - 1.0)) - 1.0 + ao);
}

// Jimenez et al. 2016, "Practical Realtime Strategies for Accurate Indirect Occlusion". Approximates the light that
// bounces back into occluded areas from surfaces of the given albedo.
float3 MultiBounceAO(const float ao, const float3 albedo)
{
    const float3 a = 2.0404 * albedo - 0.3324;
    const float3 b = -4.7951 * albedo + 0.6417;
    const float3 c = 2.7552 * albedo + 0.6903;
    return max(ao, ((ao * a + b) * ao + c) * ao);
}

// Everything the lighting code needs to know about a shaded point.
struct Surface
{
    float3 Position;
    float3 N;
    float3 V;
    float NoV;

    float3 BaseColor;
    float3 DiffuseColor;
    float3 F0;
    float F90;
    float PerceptualRoughness;
    float Alpha;
    float Metallic;
    float AmbientOcclusion;

    float Clearcoat;
    float ClearcoatPerceptualRoughness;
    float ClearcoatAlpha;

    float3 SheenColor; // zero disables the sheen lobe
    float SheenPerceptualRoughness;
    float SheenAlpha;
    float SheenAlbedo; // directional albedo of the sheen lobe at this NoV and sheen roughness
    float SheenScaling; // energy left for the layers below the sheen

    float2 DFG; // pre-integrated specular terms, see iblDfgLut.hlsl
    float3 EnergyCompensation;
};

// Fills in the derived terms once the authored material inputs are set.
void FinalizeSurface(inout Surface surface, const Texture2D dfgLut, const SamplerState dfgSampler)
{
    surface.NoV = max(dot(surface.N, surface.V), 1e-4);
    surface.PerceptualRoughness = clamp(surface.PerceptualRoughness, MIN_PERCEPTUAL_ROUGHNESS, 1.0);
    surface.Alpha = surface.PerceptualRoughness * surface.PerceptualRoughness;
    surface.ClearcoatPerceptualRoughness = clamp(surface.ClearcoatPerceptualRoughness, MIN_PERCEPTUAL_ROUGHNESS, 1.0);
    surface.ClearcoatAlpha = surface.ClearcoatPerceptualRoughness * surface.ClearcoatPerceptualRoughness;
    surface.DiffuseColor = surface.BaseColor * (1.0 - surface.Metallic);

    // Kulla & Conty 2017 / Fdez-Aguera 2019: single-scattering GGX loses energy at high roughness. DFG.y is the
    // directional albedo of the single-scattering lobe for F0 = 1, so 1 / DFG.y scales the lost energy back in.
    surface.DFG = dfgLut.SampleLevel(dfgSampler, float2(surface.NoV, surface.PerceptualRoughness), 0.0).rg;
    surface.EnergyCompensation = 1.0 + surface.F0 * (1.0 / max(surface.DFG.y, 1e-4) - 1.0);

    // Sheen sits on top of the base: whatever it reflects is not available to the layers below (Conty & Kulla 2017).
    surface.SheenPerceptualRoughness = clamp(surface.SheenPerceptualRoughness, MIN_PERCEPTUAL_ROUGHNESS, 1.0);
    surface.SheenAlpha = surface.SheenPerceptualRoughness * surface.SheenPerceptualRoughness;
    surface.SheenAlbedo = 0.0;
    surface.SheenScaling = 1.0;

    if (any(surface.SheenColor > 0.0))
    {
        surface.SheenAlbedo = dfgLut.SampleLevel(dfgSampler, float2(surface.NoV, surface.SheenPerceptualRoughness), 0.0).b;
        surface.SheenScaling = 1.0 - max(surface.SheenColor.r, max(surface.SheenColor.g, surface.SheenColor.b)) * surface.SheenAlbedo;
    }
}

// Directional albedo of the specular lobe for this surface; used for image based lighting.
float3 SpecularDFG(const Surface surface)
{
    return lerp(surface.DFG.xxx, surface.DFG.yyy, surface.F0);
}

// Outgoing radiance for light arriving from direction L with the given illuminance (lux, already including
// attenuation and shadowing). NoL is applied here.
float3 EvaluateBRDF(const Surface surface, const float3 L, const float3 illuminance)
{
    const float NoL = saturate(dot(surface.N, L));
    if (NoL <= 0.0)
        return 0.0;

    const float3 H = normalize(surface.V + L);
    const float NoH = saturate(dot(surface.N, H));
    const float LoH = saturate(dot(L, H));

    const float D = D_GGX(surface.Alpha, NoH, surface.N, H);
    const float V = V_SmithGGXCorrelated(surface.Alpha, surface.NoV, NoL);
    const float3 F = F_Schlick(surface.F0, surface.F90, LoH);

    const float3 specular = (D * V) * F * surface.EnergyCompensation;
    const float3 diffuse = surface.DiffuseColor * Fd_Lambert();
    float3 color = diffuse + specular;

    if (any(surface.SheenColor > 0.0))
    {
        const float3 sheen = D_Charlie(surface.SheenAlpha, NoH) * V_Neubelt(surface.NoV, NoL) * surface.SheenColor;
        color = color * surface.SheenScaling + sheen;
    }

    if (surface.Clearcoat > 0.0)
    {
        const float Dc = D_GGX(surface.ClearcoatAlpha, NoH, surface.N, H);
        const float Vc = V_Kelemen(LoH);
        const float Fc = F_Schlick(0.04, 1.0, LoH) * surface.Clearcoat;

        // Energy reflected by the coat never reaches the base layer.
        color = color * (1.0 - Fc) + Dc * Vc * Fc;
    }

    return color * illuminance * NoL;
}

#endif
