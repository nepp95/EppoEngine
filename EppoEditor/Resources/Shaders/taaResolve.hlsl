#include "Includes/common.hlsli"
#include "Includes/platform.hlsli"

// Temporal anti-aliasing. The projection is jittered by a sub-pixel Halton offset every frame; this kernel blends
// the jittered frame into an accumulated history that is reprojected with the camera motion. Output is pre-exposed
// HDR radiance, like its input.
//   - Reprojection is reconstructed from depth (camera motion only), using the closest depth in a 3x3 neighborhood so
//     silhouettes move with the foreground.
//   - The current sample is a Blackman-Harris weighted 3x3 filter centered on the unjittered pixel.
//   - History is sampled with a 5-tap Catmull-Rom filter (Jimenez 2016), which keeps it from softening over time.
//   - History is clipped to the variance box of the current neighborhood in YCoCg (Salvi 2016), which rejects stale
//     samples from moving objects and disocclusions.
//   - Colors are blended in a luminance-weighted space (Karis 2014) so bright pixels do not flicker.

struct PushConstants
{
    uint ColorIndex; // current scene color
    uint DepthIndex;
    uint HistoryIndex; // previous output
    uint OutputIndex; // RWTexture2D<float4>
    uint LinearSamplerIndex;
    uint HasHistory;
    float CurrentWeight; // blend weight of the current frame once history is established
    float Padding;
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

ConstantBuffer<FrameData> uFrame : register(b1, space0);
StructuredBuffer<ExposureData> uExposure : register(t0, space0);

float3 RgbToYCoCg(const float3 c)
{
    return float3(0.25 * c.r + 0.5 * c.g + 0.25 * c.b, 0.5 * c.r - 0.5 * c.b, -0.25 * c.r + 0.5 * c.g - 0.25 * c.b);
}

float3 YCoCgToRgb(const float3 c)
{
    return float3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

// Reversible luminance compression: neighborhood statistics and blending happen in this space so a few very bright
// samples do not dominate (and the result does not flicker as they come and go).
float3 Compress(const float3 c)
{
    return c * rcp(1.0 + Luminance(c));
}

float3 Decompress(const float3 c)
{
    return c * rcp(max(1.0 - Luminance(c), 1e-4));
}

// Jimenez 2016, "Filmic SMAA": Catmull-Rom with 5 bilinear taps (the corner taps are dropped).
float3 SampleHistoryCatmullRom(const Texture2D history, const SamplerState linearSampler, const float2 uv, const float2 size,
                               const float2 invSize)
{
    const float2 position = uv * size;
    const float2 center = floor(position - 0.5) + 0.5;
    const float2 f = position - center;
    const float2 f2 = f * f;
    const float2 f3 = f2 * f;

    const float sharpness = 0.5;
    const float2 w0 = -sharpness * f3 + 2.0 * sharpness * f2 - sharpness * f;
    const float2 w1 = (2.0 - sharpness) * f3 - (3.0 - sharpness) * f2 + 1.0;
    const float2 w2 = -(2.0 - sharpness) * f3 + (3.0 - 2.0 * sharpness) * f2 + sharpness * f;
    const float2 w3 = sharpness * f3 - sharpness * f2;
    const float2 w12 = w1 + w2;

    const float2 tc0 = (center - 1.0) * invSize;
    const float2 tc12 = (center + w2 / w12) * invSize;
    const float2 tc3 = (center + 2.0) * invSize;

    float4 result = float4(history.SampleLevel(linearSampler, float2(tc12.x, tc0.y), 0.0).rgb, 1.0) * (w12.x * w0.y);
    result += float4(history.SampleLevel(linearSampler, float2(tc0.x, tc12.y), 0.0).rgb, 1.0) * (w0.x * w12.y);
    result += float4(history.SampleLevel(linearSampler, float2(tc12.x, tc12.y), 0.0).rgb, 1.0) * (w12.x * w12.y);
    result += float4(history.SampleLevel(linearSampler, float2(tc3.x, tc12.y), 0.0).rgb, 1.0) * (w3.x * w12.y);
    result += float4(history.SampleLevel(linearSampler, float2(tc12.x, tc3.y), 0.0).rgb, 1.0) * (w12.x * w3.y);
    return max(result.rgb / result.a, 0.0);
}

// Moves `history` towards the box center until it lies inside the box (clipping keeps its hue, unlike clamping).
float3 ClipToBox(const float3 history, const float3 boxMin, const float3 boxMax)
{
    const float3 center = 0.5 * (boxMax + boxMin);
    const float3 extents = 0.5 * (boxMax - boxMin) + 1e-5;
    const float3 offset = history - center;
    const float3 units = abs(offset / extents);
    const float maxUnit = max(units.x, max(units.y, units.z));
    return maxUnit > 1.0 ? center + offset / maxUnit : history;
}

[numthreads(8, 8, 1)]
void CSMain(const uint3 dispatchId : SV_DispatchThreadID)
{
    const int2 pixel = int2(dispatchId.xy);
    const int2 size = int2(uFrame.ViewportSize.xy);
    if (any(pixel >= size))
        return;

    Texture2D color = ResourceDescriptorHeap[uPC.ColorIndex];
    Texture2D<float> depth = ResourceDescriptorHeap[uPC.DepthIndex];
    RWTexture2D<float4> output = ResourceDescriptorHeap[uPC.OutputIndex];

    const float3 centerColor = color.Load(int3(pixel, 0)).rgb;

    if (uPC.HasHistory == 0u)
    {
        output[pixel] = float4(centerColor, 1.0);
        return;
    }

    // Jitter in pixels, with y pointing down like the pixel grid.
    const float2 jitterPixels = uFrame.Jitter * float2(0.5, -0.5) * uFrame.ViewportSize.xy;

    float3 filtered = 0.0;
    float filterWeight = 0.0;
    float3 moment1 = 0.0;
    float3 moment2 = 0.0;
    float closestDepth = 1.0;
    int2 closestOffset = 0;

    [unroll]
    for (int y = -1; y <= 1; y++)
    {
        [unroll]
        for (int x = -1; x <= 1; x++)
        {
            const int2 offset = int2(x, y);
            const int2 samplePixel = clamp(pixel + offset, 0, size - 1);
            const float3 sampleColor = Compress(color.Load(int3(samplePixel, 0)).rgb);

            // The neighbor's sample lies at its pixel center minus the jitter, relative to this unjittered pixel.
            const float2 distance = float2(offset) - jitterPixels;
            const float weight = exp(-2.29 * dot(distance, distance)); // Blackman-Harris approximation
            filtered += sampleColor * weight;
            filterWeight += weight;

            const float3 ycocg = RgbToYCoCg(sampleColor);
            moment1 += ycocg;
            moment2 += ycocg * ycocg;

            const float sampleDepth = depth.Load(int3(samplePixel, 0));
            if (sampleDepth < closestDepth)
            {
                closestDepth = sampleDepth;
                closestOffset = offset;
            }
        }
    }

    filtered /= filterWeight;

    // Camera reprojection of the closest neighbor. The jittered inverse matches the depth buffer; adding the jitter
    // back lands on the position in the (unjittered) history that lines up with this pixel.
    const float2 invSize = uFrame.ViewportSize.zw;
    const float2 uv = (float2(pixel) + 0.5) * invSize;
    const float2 closestUv = (float2(clamp(pixel + closestOffset, 0, size - 1)) + 0.5) * invSize;
    const float3 world = ReconstructWorldPosition(closestUv, closestDepth, uFrame.InverseViewProjection);
    const float4 previousClip = mul(uFrame.PreviousViewProjection, float4(world, 1.0));
    const float2 previousUv = NdcToUv(previousClip.xy / previousClip.w + uFrame.Jitter);
    const float2 historyUv = uv + (previousUv - closestUv);

    if (previousClip.w <= 0.0 || any(historyUv < 0.0) || any(historyUv > 1.0))
    {
        output[pixel] = float4(Decompress(filtered), 1.0);
        return;
    }

    Texture2D historyTexture = ResourceDescriptorHeap[uPC.HistoryIndex];
    SamplerState linearSampler = SamplerDescriptorHeap[uPC.LinearSamplerIndex];

    // History was exposed with the previous frame's exposure.
    const ExposureData exposure = uExposure[0];
    const float exposureRatio = exposure.Exposure / max(exposure.PreviousExposure, 1e-12);
    float3 history = SampleHistoryCatmullRom(historyTexture, linearSampler, historyUv, uFrame.ViewportSize.xy, invSize) * exposureRatio;
    history = Compress(min(history, HALF_MAX));

    // Variance clipping
    const float3 mean = moment1 / 9.0;
    const float3 sigma = sqrt(max(moment2 / 9.0 - mean * mean, 0.0));
    const float gamma = 1.0;
    history = YCoCgToRgb(ClipToBox(RgbToYCoCg(history), mean - gamma * sigma, mean + gamma * sigma));

    // Blend; both inputs are already luminance-compressed, so a plain lerp is the Karis-weighted average.
    float3 result = lerp(history, filtered, uPC.CurrentWeight);
    result = Decompress(result);

    if (any(isnan(result)) || any(isinf(result)))
        result = centerColor;

    output[pixel] = float4(min(result, HALF_MAX), 1.0);
}
