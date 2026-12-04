#include "Includes/common.hlsli"
#include "Includes/platform.hlsli"

// Builds a 256-bin histogram of log2 scene luminance (cd/m2) for automatic exposure. Bin 0 collects pixels too dark
// to meter (and the sky-less void); bins 1-255 span [MinLogLuminance, MinLogLuminance + range].
// Emission is display-relative and bypasses exposure (see lighting.hlsl), so it is left out of the metering:
// dividing it by the exposure would make it read brighter the darker the exposure gets, and an emissive-heavy view
// would push the exposure up without bound.

static const uint BIN_COUNT = 256;

struct PushConstants
{
    uint SourceIndex; // bindless index of the pre-exposed HDR scene color
    uint EmissiveIndex; // bindless index of G-buffer target 3 (rgb = display-relative emission)
    uint Width;
    uint Height;
    float MinLogLuminance;
    float InverseLogLuminanceRange;
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

StructuredBuffer<ExposureData> uExposure : register(t0, space0);
RWStructuredBuffer<uint> uHistogram : register(u0, space0);

groupshared uint s_Bins[BIN_COUNT];

uint LuminanceToBin(const float luminance)
{
    if (luminance < 1e-5)
        return 0;

    const float logLuminance = saturate((log2(luminance) - uPC.MinLogLuminance) * uPC.InverseLogLuminanceRange);
    return uint(logLuminance * 254.0 + 1.0);
}

[numthreads(16, 16, 1)]
void CSMain(const uint3 dispatchId : SV_DispatchThreadID, const uint groupIndex : SV_GroupIndex)
{
    s_Bins[groupIndex] = 0;
    GroupMemoryBarrierWithGroupSync();

    if (dispatchId.x < uPC.Width && dispatchId.y < uPC.Height)
    {
        Texture2D<float4> source = ResourceDescriptorHeap[uPC.SourceIndex];
        Texture2D<float4> emissive = ResourceDescriptorHeap[uPC.EmissiveIndex];

        // The scene is stored pre-exposed; remove the unexposed emission, then divide the exposure back out to meter
        // absolute luminance.
        const int3 pixel = int3(dispatchId.xy, 0);
        const float3 exposed = max(source.Load(pixel).rgb - emissive.Load(pixel).rgb, 0.0);
        const float3 color = exposed / max(uExposure[0].Exposure, 1e-10);
        InterlockedAdd(s_Bins[LuminanceToBin(Luminance(color))], 1);
    }

    GroupMemoryBarrierWithGroupSync();

    if (s_Bins[groupIndex] > 0)
        InterlockedAdd(uHistogram[groupIndex], s_Bins[groupIndex]);
}
