#include "Includes/atmosphere.hlsli"
#include "Includes/common.hlsli"
#include "Includes/ibl_cube.hlsli"
#include "Includes/platform.hlsli"

// Renders the scene's sky into the environment cube: an equirectangular HDR skybox, the procedural
// zenith/horizon/ground gradient, or the physical atmosphere (relative luminance, without the sun disk, which the
// directional light stands in for). Every lighting pass then reads the same cube.

static const uint SKY_SOURCE_EQUIRECTANGULAR = 0;
static const uint SKY_SOURCE_GRADIENT = 1;
static const uint SKY_SOURCE_PHYSICAL = 2;

struct PushConstants
{
    uint Source;
    uint EquirectIndex; // bindless index of the equirectangular image
    uint SamplerIndex; // wraps horizontally so the longitude seam filters cleanly
    uint Padding;
    float4 ZenithColor;
    float4 HorizonColor;
    float4 GroundColor;
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

ConstantBuffer<AtmosphereData> uAtmosphere : register(b2, space0);

CubeFaceVaryings VSMain(const uint vertexID : SV_VertexID, const uint instanceID : SV_InstanceID)
{
    return BuildCubeFaceVertex(vertexID, instanceID);
}

float3 GradientSky(const float3 direction)
{
    const float height = direction.y;
    if (height > 0.0)
        return lerp(uPC.HorizonColor.rgb, uPC.ZenithColor.rgb, sqrt(height));

    return lerp(uPC.HorizonColor.rgb, uPC.GroundColor.rgb, sqrt(-height));
}

float4 PSMain(const CubeFaceVaryings input) : SV_Target
{
    const float3 direction = normalize(input.LocalDir);

    if (uPC.Source == SKY_SOURCE_GRADIENT)
        return float4(GradientSky(direction), 1.0);

    if (uPC.Source == SKY_SOURCE_PHYSICAL)
        return float4(SampleSkyLuminance(uAtmosphere, direction), 1.0);

    Texture2D equirect = ResourceDescriptorHeap[uPC.EquirectIndex];
    SamplerState equirectSampler = SamplerDescriptorHeap[uPC.SamplerIndex];

    float2 uv;
    uv.x = atan2(direction.z, direction.x) / TWO_PI + 0.5;
    uv.y = 0.5 - asin(clamp(direction.y, -1.0, 1.0)) / PI;
    return float4(min(equirect.SampleLevel(equirectSampler, uv, 0.0).rgb, HALF_MAX), 1.0);
}
