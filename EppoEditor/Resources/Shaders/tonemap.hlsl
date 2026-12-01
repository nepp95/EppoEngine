#include "Includes/color.hlsli"
#include "Includes/common.hlsli"
#include "Includes/fullscreen.hlsli"
#include "Includes/platform.hlsli"

// Final display transform: composites bloom, applies the tonemapper and encodes for an sRGB display. The scene is
// already pre-exposed, so no exposure is applied here.

struct PushConstants
{
    float BloomIntensity; // fraction of the image replaced by its blurred copy
    float BloomNormalization; // 1 / number of pyramid levels summed into the bloom texture
    uint Tonemapper;
    uint FrameIndex;
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

Texture2D uScene : register(t0, space0);
Texture2D uBloom : register(t1, space0);
SamplerState uSampler : register(s0, space0);

FullscreenVaryings VSMain(const uint vertexID : SV_VertexID)
{
    return BuildFullscreenTriangleVertex(vertexID);
}

float4 PSMain(const FullscreenVaryings input) : SV_Target
{
    const float3 scene = uScene.Load(int3(input.Position.xy, 0)).rgb;
    const float3 bloom = uBloom.SampleLevel(uSampler, input.TexCoord, 0.0).rgb * uPC.BloomNormalization;

    // Energy conserving: bloom redistributes light instead of adding it, so it never brightens the image overall.
    const float3 hdr = lerp(scene, bloom, saturate(uPC.BloomIntensity));

    float3 color = LinearToSrgb(Tonemap(hdr, uPC.Tonemapper));

    // Half an 8-bit step of triangular noise breaks up banding in smooth gradients (skies, fog, vignetting).
    const float2 pixel = input.Position.xy + float(uPC.FrameIndex % 64u) * float2(5.588238, 3.137201);
    const float noise = InterleavedGradientNoise(pixel) + InterleavedGradientNoise(pixel + 17.0) - 1.0;
    color += noise / 255.0;

    return float4(saturate(color), 1.0);
}
