#include "Includes/common.hlsli"
#include "Includes/platform.hlsli"

// Separable depth-aware blur of the GTAO term. Run once horizontally and once vertically; taps across depth
// discontinuities are rejected so occlusion does not bleed over silhouettes.

struct PushConstants
{
    uint SourceIndex; // Texture2D<float> visibility
    uint DestinationIndex; // RWTexture2D<float> visibility
    uint DepthIndex; // view-space depth (mip 0 of the GTAO depth chain)
    uint Vertical;
    uint2 Size;
    float DepthSharpness; // relative depth difference at which a tap's weight halves
    float Padding;
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

static const int RADIUS = 4;

[numthreads(8, 8, 1)]
void CSMain(const uint3 dispatchId : SV_DispatchThreadID)
{
    if (any(dispatchId.xy >= uPC.Size))
        return;

    Texture2D<float> source = ResourceDescriptorHeap[uPC.SourceIndex];
    Texture2D<float> depth = ResourceDescriptorHeap[uPC.DepthIndex];
    RWTexture2D<float> destination = ResourceDescriptorHeap[uPC.DestinationIndex];

    const int2 pixel = int2(dispatchId.xy);
    const int2 axis = uPC.Vertical != 0u ? int2(0, 1) : int2(1, 0);
    const float centerDepth = depth.Load(int3(pixel, 0));

    float sum = 0.0;
    float totalWeight = 0.0;

    [unroll]
    for (int i = -RADIUS; i <= RADIUS; i++)
    {
        const int2 tap = clamp(pixel + axis * i, int2(0, 0), int2(uPC.Size) - 1);
        const float tapDepth = depth.Load(int3(tap, 0));

        const float spatial = exp(-float(i * i) / (2.0 * 2.5 * 2.5));
        const float relativeDifference = abs(tapDepth - centerDepth) / max(centerDepth, 1e-4);
        const float weight = spatial / (1.0 + Pow2(relativeDifference * uPC.DepthSharpness));

        sum += source.Load(int3(tap, 0)) * weight;
        totalWeight += weight;
    }

    destination[pixel] = sum / totalWeight;
}
