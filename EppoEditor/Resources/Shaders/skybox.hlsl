#include "Includes/atmosphere.hlsli"
#include "Includes/common.hlsli"
#include "Includes/environment.hlsli"
#include "Includes/fullscreen.hlsli"

// Fills background pixels with the environment (HDR skybox or the baked procedural sky), pre-exposed like the
// lit scene so both share one exposure. The physical sky is evaluated per pixel from the sky view LUT instead of
// the baked cube, and adds the sun disk.

ConstantBuffer<FrameData> uFrame : register(b1, space0);
ConstantBuffer<EnvironmentData> uEnvironment : register(b2, space0);
ConstantBuffer<AtmosphereData> uAtmosphere : register(b3, space0);

Texture2D<float> uDepth : register(t0, space0);
StructuredBuffer<ExposureData> uExposure : register(t1, space0);

FullscreenVaryings VSMain(const uint vertexID : SV_VertexID)
{
    return BuildFullscreenTriangleVertex(vertexID);
}

float4 PSMain(const FullscreenVaryings input) : SV_Target
{
    if (uDepth.Load(int3(input.Position.xy, 0)) < 1.0)
        discard;

    const float3 direction = ViewRayDirection(input.TexCoord, uFrame.InverseViewProjection);

    float3 radiance;

    if (uEnvironment.PhysicalSky != 0u)
    {
        radiance = SampleSkyLuminance(uAtmosphere, direction) + SampleSunDisk(uAtmosphere, direction);
    }
    else
    {
        TextureCube environmentMap = ResourceDescriptorHeap[uEnvironment.EnvironmentCubeIndex];
        radiance = environmentMap.SampleLevel(GetEnvironmentSampler(uEnvironment), direction, 0.0).rgb;
    }

    return float4(min(radiance * uEnvironment.Intensity * uExposure[0].Exposure, HALF_MAX), 1.0);
}
