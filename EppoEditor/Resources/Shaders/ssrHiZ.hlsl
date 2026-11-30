#include "Includes/platform.hlsli"

// Builds the hierarchical depth buffer screen-space reflections trace against: mip 0 copies the depth buffer and
// every further mip keeps the closest (minimum) device depth of the texels it covers. A coarse texel covers exactly
// the uv range of the finer texels it is built from, including the extra row and column of odd-sized mips, so an
// empty coarse texel guarantees that nothing finer in its footprint is closer.

struct PushConstants
{
    uint SourceIndex; // depth buffer (first mip) or the previous mip
    uint DestinationIndex; // RWTexture2D<float> of the mip being written
    uint2 SourceSize;
    uint2 DestinationSize;
    uint CopySource; // 1 for mip 0
    uint Padding;
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

[numthreads(8, 8, 1)]
void CSMain(const uint3 dispatchId : SV_DispatchThreadID)
{
    if (any(dispatchId.xy >= uPC.DestinationSize))
        return;

    Texture2D<float> source = ResourceDescriptorHeap[uPC.SourceIndex];
    RWTexture2D<float> destination = ResourceDescriptorHeap[uPC.DestinationIndex];

    if (uPC.CopySource != 0u)
    {
        destination[dispatchId.xy] = source.Load(int3(dispatchId.xy, 0));
        return;
    }

    // Source texels [first, last) whose uv range this texel covers (at most 3 per axis).
    const uint2 first = (dispatchId.xy * uPC.SourceSize) / uPC.DestinationSize;
    const uint2 last = min(((dispatchId.xy + 1) * uPC.SourceSize + uPC.DestinationSize - 1) / uPC.DestinationSize, uPC.SourceSize);

    float closest = 1.0;

    for (uint y = first.y; y < last.y; y++)
    {
        for (uint x = first.x; x < last.x; x++)
            closest = min(closest, source.Load(int3(x, y, 0)));
    }

    destination[dispatchId.xy] = closest;
}
