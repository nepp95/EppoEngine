#include "Includes/common.hlsli"
#include "Includes/lights.hlsli"
#include "Includes/platform.hlsli"

// Screen-space contact shadows for the directional light: a short ray march towards the light through the depth
// buffer. It recovers the small-scale occlusion shadow maps are too coarse for (where objects meet the ground,
// creases, fine geometry) and is applied on top of the cascaded shadow.

struct PushConstants
{
    uint DepthIndex; // device depth
    uint OutputIndex; // RWTexture2D<float> light visibility
    uint StepCount;
    uint FrameIndex;
    float Length; // world-space march distance
    float Thickness; // world-space depth an occluder is assumed to have
    float2 Padding;
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

ConstantBuffer<FrameData> uFrame : register(b1, space0);
ConstantBuffer<LightData> uLights : register(b2, space0);

float LinearViewDepth(const float deviceDepth)
{
    return -ReconstructViewPosition(float2(0.5, 0.5), deviceDepth, uFrame.InverseProjection).z;
}

[numthreads(8, 8, 1)]
void CSMain(const uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 size = uint2(uFrame.ViewportSize.xy);
    if (any(dispatchId.xy >= size))
        return;

    Texture2D<float> depth = ResourceDescriptorHeap[uPC.DepthIndex];
    RWTexture2D<float> output = ResourceDescriptorHeap[uPC.OutputIndex];

    const int2 pixel = int2(dispatchId.xy);
    const float deviceDepth = depth.Load(int3(pixel, 0));
    if (uLights.HasDirectionalLight == 0u || deviceDepth >= 1.0)
    {
        output[pixel] = 1.0;
        return;
    }

    const float2 uv = (float2(pixel) + 0.5) * uFrame.ViewportSize.zw;
    const float3 origin = ReconstructViewPosition(uv, deviceDepth, uFrame.InverseProjection);
    const float3 toLight = normalize(mul((float3x3)uFrame.View, -uLights.Directional.Direction.xyz));

    // Scale the march with distance so its screen-space length stays roughly constant, and start slightly off the
    // surface to avoid self-occlusion.
    const float stepLength = uPC.Length * (1.0 + -origin.z * 0.02) / float(uPC.StepCount);
    const float jitter = InterleavedGradientNoise(float2(pixel) + float(uPC.FrameIndex % 64u) * float2(5.588238, 3.137201));
    float3 position = origin + toLight * stepLength * (0.5 + jitter);

    float occlusion = 0.0;

    for (uint step = 0; step < uPC.StepCount; step++)
    {
        const float4 clip = mul(uFrame.Projection, float4(position, 1.0));
        if (clip.w <= 0.0)
            break;

        const float2 sampleUv = NdcToUv(clip.xy / clip.w);
        if (any(sampleUv < 0.0) || any(sampleUv > 1.0))
            break;

        const int2 samplePixel = min(int2(sampleUv * uFrame.ViewportSize.xy), int2(size) - 1);
        const float sceneDepth = LinearViewDepth(depth.Load(int3(samplePixel, 0)));
        const float rayDepth = -position.z;
        const float difference = rayDepth - sceneDepth;

        // Behind the depth buffer, but not so far that the occluder is a separate surface in front of it. Hits are
        // weighted down towards the thickness limit: a ray barely grazing behind a surface (passing under or
        // behind an object) is the depth buffer's blind spot, and a hard cut there produces speckles.
        const float bias = 0.002 * rayDepth;
        if (difference > bias && difference < uPC.Thickness)
        {
            // Fade out towards the screen border, where the depth buffer has no information.
            const float2 edge = min(sampleUv, 1.0 - sampleUv);
            const float confidence = 1.0 - smoothstep(0.25 * uPC.Thickness, uPC.Thickness, difference);
            occlusion = max(occlusion, confidence * saturate(min(edge.x, edge.y) * 20.0));
            if (occlusion >= 0.99)
                break;
        }

        position += toLight * stepLength;
    }

    output[pixel] = 1.0 - occlusion;
}
