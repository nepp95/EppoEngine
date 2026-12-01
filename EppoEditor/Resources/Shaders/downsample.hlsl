#include "Includes/fullscreen.hlsli"
#include "Includes/platform.hlsli"

// Copies a texture into the target, filtering 2x2 texels when the target is half the size. Used to build blurred
// mip chains (e.g. the transmission source that rough transmissive surfaces sample).

struct PushConstants
{
    uint SourceIndex; // bindless view of the source mip
    uint SamplerIndex; // linear clamp
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

FullscreenVaryings VSMain(const uint vertexID : SV_VertexID)
{
    return BuildFullscreenTriangleVertex(vertexID);
}

float4 PSMain(const FullscreenVaryings input) : SV_Target
{
    Texture2D source = ResourceDescriptorHeap[uPC.SourceIndex];
    SamplerState sourceSampler = SamplerDescriptorHeap[uPC.SamplerIndex];
    return float4(source.SampleLevel(sourceSampler, input.TexCoord, 0.0).rgb, 1.0);
}
