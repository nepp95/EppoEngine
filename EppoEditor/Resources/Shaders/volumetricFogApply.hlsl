#include "Includes/common.hlsli"
#include "Includes/fullscreen.hlsli"
#include "Includes/volumetricFog.hlsli"

// Composites the integrated fog over the opaque scene and the sky: color * transmittance + in-scattering, through
// the blend state (source one, destination source alpha). Transparent surfaces fog themselves in the forward pass.

ConstantBuffer<FrameData> uFrame : register(b1, space0);
ConstantBuffer<FogData> uFog : register(b2, space0);

Texture2D<float> uDepth : register(t0, space0);
Texture3D uFogVolume : register(t1, space0);
SamplerState uLinearSampler : register(s0, space0);

FullscreenVaryings VSMain(const uint vertexID : SV_VertexID)
{
    return BuildFullscreenTriangleVertex(vertexID);
}

float4 PSMain(const FullscreenVaryings input) : SV_Target
{
    const float depth = uDepth.Load(int3(input.Position.xy, 0));

    // The sky lies beyond the volume: it receives all of it.
    float distance = uFog.MaxDistance;

    if (depth < 1.0)
        distance = length(ReconstructWorldPosition(input.TexCoord, depth, uFrame.InverseViewProjection) - uFrame.CameraPosition.xyz);

    return SampleFogVolume(uFog, uFogVolume, uLinearSampler, input.TexCoord, distance);
}
