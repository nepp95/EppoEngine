#ifndef COMMON_HLSLI
#define COMMON_HLSLI

// Shared constants, per-frame data and small helpers. Struct layouts here mirror their C++ counterparts in
// SceneRenderer.h; keep both in sync (16-byte packing rules apply to constant buffers).

static const float PI = 3.14159265359;
static const float TWO_PI = 6.28318530718;
static const float HALF_PI = 1.57079632679;
static const float INV_PI = 0.31830988618;
static const float HALF_MAX = 65504.0;

// Lower bound for perceptual roughness. Smaller values break the GGX distribution in half precision and
// produce single-pixel highlights that alias badly.
static const float MIN_PERCEPTUAL_ROUGHNESS = 0.045;

struct FrameData
{
    float4x4 View;
    float4x4 Projection; // jittered when temporal anti-aliasing is active
    float4x4 ViewProjection;
    float4x4 InverseView;
    float4x4 InverseProjection;
    float4x4 InverseViewProjection;
    float4x4 UnjitteredViewProjection;
    float4x4 PreviousViewProjection; // unjittered, previous frame
    float4 CameraPosition; // xyz = world position
    float4 ViewportSize; // xy = size in pixels, zw = 1 / size
    float2 Jitter; // current sub-pixel jitter in NDC units
    float NearClip;
    float FarClip;
    float Time;
    float DeltaTime;
    uint FrameIndex;
    uint Padding;
};

// Written by the exposure pass, read by every pass that outputs scene radiance. Lighting is pre-exposed: radiance
// is multiplied by Exposure before it is stored, keeping physically based values (sunlight is ~100,000 lux) inside
// half-float range.
struct ExposureData
{
    float Exposure; // multiplier applied to scene radiance, 1 / (1.2 * 2^EV100)
    float EV100; // exposure value the multiplier was derived from
    float AverageLuminance; // metered scene luminance in cd/m2
    float PreviousExposure; // the multiplier the previous frame was exposed with (history buffers hold that scale)
};

float Pow2(const float x)
{
    return x * x;
}

float Pow5(const float x)
{
    const float x2 = x * x;
    return x2 * x2 * x;
}

float Luminance(const float3 linearRgb)
{
    return dot(linearRgb, float3(0.2126, 0.7152, 0.0722));
}

float3 LinearToSrgb(const float3 linearRgb)
{
    const float3 low = linearRgb * 12.92;
    const float3 high = 1.055 * pow(max(linearRgb, 0.0), 1.0 / 2.4) - 0.055;
    return select(linearRgb <= 0.0031308, low, high);
}

float3 SrgbToLinear(const float3 srgb)
{
    const float3 low = srgb / 12.92;
    const float3 high = pow((max(srgb, 0.0) + 0.055) / 1.055, 2.4);
    return select(srgb <= 0.04045, low, high);
}

// Jimenez 2014, "Next Generation Post Processing in Call of Duty: Advanced Warfare". Stable per-pixel noise in
// [0, 1); offsetting the pixel by the frame index decorrelates it over time for temporal accumulation.
float InterleavedGradientNoise(const float2 pixel)
{
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

// Octahedral normal encoding (Cigolle et al. 2014). Two components, no singularities, near-uniform precision.
float2 OctWrap(const float2 v)
{
    return (1.0 - abs(v.yx)) * select(v.xy >= 0.0, 1.0, -1.0);
}

float2 EncodeNormal(float3 n)
{
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    n.xy = n.z >= 0.0 ? n.xy : OctWrap(n.xy);
    return n.xy * 0.5 + 0.5;
}

float3 DecodeNormal(float2 encoded)
{
    encoded = encoded * 2.0 - 1.0;
    float3 n = float3(encoded.x, encoded.y, 1.0 - abs(encoded.x) - abs(encoded.y));
    const float t = saturate(-n.z);
    n.xy += select(n.xy >= 0.0, -t, t);
    return normalize(n);
}

// Eppo uses a zero-to-one depth range and a top-left texture origin, so NDC y is flipped relative to uv.
float2 UvToNdc(const float2 uv)
{
    return uv * float2(2.0, -2.0) + float2(-1.0, 1.0);
}

float2 NdcToUv(const float2 ndc)
{
    return ndc * float2(0.5, -0.5) + 0.5;
}

float3 ReconstructWorldPosition(const float2 uv, const float depth, const float4x4 inverseViewProjection)
{
    const float4 world = mul(inverseViewProjection, float4(UvToNdc(uv), depth, 1.0));
    return world.xyz / world.w;
}

float3 ReconstructViewPosition(const float2 uv, const float depth, const float4x4 inverseProjection)
{
    const float4 view = mul(inverseProjection, float4(UvToNdc(uv), depth, 1.0));
    return view.xyz / view.w;
}

// World-space direction of the view ray through a pixel.
float3 ViewRayDirection(const float2 uv, const float4x4 inverseViewProjection)
{
    const float2 ndc = UvToNdc(uv);
    const float4 nearPoint = mul(inverseViewProjection, float4(ndc, 0.0, 1.0));
    const float4 farPoint = mul(inverseViewProjection, float4(ndc, 1.0, 1.0));
    return normalize(farPoint.xyz / farPoint.w - nearPoint.xyz / nearPoint.w);
}

// Correct transform for normals under non-uniform scale (adjugate method). Orthonormal inputs pass through unchanged.
float3x3 InverseTranspose3x3(const float3x3 m)
{
    const float3 c0 = float3(m[0].x, m[1].x, m[2].x);
    const float3 c1 = float3(m[0].y, m[1].y, m[2].y);
    const float3 c2 = float3(m[0].z, m[1].z, m[2].z);

    const float3 r0 = cross(c1, c2);
    const float3 r1 = cross(c2, c0);
    const float3 r2 = cross(c0, c1);

    const float invDet = 1.0 / dot(c0, r0);
    return transpose(float3x3(r0, r1, r2)) * invDet;
}

#endif
