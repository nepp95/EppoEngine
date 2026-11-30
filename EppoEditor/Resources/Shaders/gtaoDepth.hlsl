#include "Includes/common.hlsli"
#include "Includes/platform.hlsli"

// Builds the view-space depth mip chain GTAO samples from. Mode 0 linearizes the depth buffer into mip 0; mode 1
// averages a mip down into the next. Distant horizon samples read coarser mips, which keeps the search cache
// friendly at large radii.

static const uint MODE_LINEARIZE = 0;
static const uint MODE_DOWNSAMPLE = 1;

struct PushConstants
{
    uint SourceIndex; // depth buffer (mode 0) or the previous mip (mode 1)
    uint DestinationIndex; // RWTexture2D<float> of the mip being written
    uint Mode;
    uint Padding;
    uint2 DestinationSize;
    float2 DepthToViewZ; // projection terms: view depth = y / (device depth + x)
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

    if (uPC.Mode == MODE_LINEARIZE)
    {
        const float deviceDepth = source.Load(int3(dispatchId.xy, 0));
        // Background stays at a large finite depth so it never occludes anything.
        destination[dispatchId.xy] = deviceDepth >= 1.0 ? 1e6 : uPC.DepthToViewZ.y / (deviceDepth + uPC.DepthToViewZ.x);
        return;
    }

    const int2 sourcePixel = int2(dispatchId.xy) * 2;

    const float4 depths = float4(
        source.Load(int3(sourcePixel, 0)), source.Load(int3(sourcePixel + int2(1, 0), 0)), source.Load(int3(sourcePixel + int2(0, 1), 0)),
        source.Load(int3(sourcePixel + int2(1, 1), 0))
    );

    // Average the samples near the closest depth so silhouettes do not blur into the background behind them.
    const float closest = min(min(depths.x, depths.y), min(depths.z, depths.w));
    const float4 weights = saturate(1.0 - (depths - closest) / max(closest * 0.1, 1e-3));
    destination[dispatchId.xy] = dot(depths, weights) / dot(weights, 1.0);
}
