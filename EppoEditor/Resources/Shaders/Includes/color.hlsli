#ifndef COLOR_HLSLI
#define COLOR_HLSLI

#include "common.hlsli"

// Display transforms. Input is pre-exposed linear Rec.709 scene radiance, output is linear display-referred Rec.709
// in [0, 1]; the caller applies the sRGB transfer function.

static const uint TONEMAPPER_AGX = 0;
static const uint TONEMAPPER_AGX_PUNCHY = 1;
static const uint TONEMAPPER_PBR_NEUTRAL = 2;
static const uint TONEMAPPER_ACES = 3;

// AgX by Troy Sobotka, as fitted by Benjamin Wrensch ("Minimal AgX implementation", 2023). Desaturates highlights
// towards white the way film does instead of skewing hues, so bright saturated lights stay plausible.
float3 AgXDefaultContrastApprox(const float3 x)
{
    const float3 x2 = x * x;
    const float3 x4 = x2 * x2;
    return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}

float3 AgX(float3 color, const bool punchy)
{
    // Rec.709 -> AgX log working space (inset primaries)
    const float3x3 agxTransform = float3x3(
        0.842479062253094, 0.0423282422610123, 0.0423756549057051,
        0.0784335999999992, 0.878468636469772, 0.0784336,
        0.0792237451477643, 0.0791661274605434, 0.879142973793104
    );

    const float minEv = -12.47393;
    const float maxEv = 4.026069;

    color = mul(max(color, 1e-10), agxTransform);
    color = clamp(log2(color), minEv, maxEv);
    color = (color - minEv) / (maxEv - minEv);
    color = AgXDefaultContrastApprox(color);

    if (punchy)
    {
        // "Punchy" look: a little more contrast and saturation, closer to what consumer cameras produce.
        const float luma = dot(color, float3(0.2126, 0.7152, 0.0722));
        color = pow(max(color, 0.0), 1.35);
        color = luma + 1.4 * (color - luma);
    }

    // AgX log space -> Rec.709, then undo the display encoding baked into the curve.
    const float3x3 agxTransformInverse = float3x3(
        1.19687900512017, -0.0528968517574562, -0.0529716355144438,
        -0.0980208811401368, 1.15190312990417, -0.0980434501171241,
        -0.0990297440797205, -0.0989611768448433, 1.15107367264116
    );

    color = mul(color, agxTransformInverse);
    return saturate(pow(max(color, 0.0), 2.2));
}

// Khronos PBR Neutral (2024). Keeps base colors close to their authored values under neutral lighting, which suits
// product and material review; compresses only the top of the range.
float3 PbrNeutral(float3 color)
{
    const float startCompression = 0.8 - 0.04;
    const float desaturation = 0.15;

    const float x = min(color.r, min(color.g, color.b));
    const float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    color -= offset;

    const float peak = max(color.r, max(color.g, color.b));
    if (peak < startCompression)
        return color;

    const float d = 1.0 - startCompression;
    const float newPeak = 1.0 - d * d / (peak + d - startCompression);
    color *= newPeak / peak;

    const float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
    return lerp(color, newPeak, g);
}

// Stephen Hill's fit of the ACES RRT + ODT (sRGB, 100 nits).
float3 AcesFitted(float3 color)
{
    const float3x3 inputMatrix = float3x3(
        0.59719, 0.35458, 0.04823,
        0.07600, 0.90834, 0.01566,
        0.02840, 0.13383, 0.83777
    );

    const float3x3 outputMatrix = float3x3(
        1.60475, -0.53108, -0.07367,
        -0.10208, 1.10813, -0.00605,
        -0.00327, -0.07276, 1.07602
    );

    color = mul(inputMatrix, color);
    const float3 a = color * (color + 0.0245786) - 0.000090537;
    const float3 b = color * (0.983729 * color + 0.4329510) + 0.238081;
    color = a / b;
    return saturate(mul(outputMatrix, color));
}

float3 Tonemap(const float3 color, const uint tonemapper)
{
    switch (tonemapper)
    {
        case TONEMAPPER_AGX_PUNCHY:
            return AgX(color, true);
        case TONEMAPPER_PBR_NEUTRAL:
            return saturate(PbrNeutral(color));
        case TONEMAPPER_ACES:
            return AcesFitted(color);
        default:
            return AgX(color, false);
    }
}

#endif
