#include "Includes/common.hlsli"
#include "Includes/environment.hlsli"
#include "Includes/gbuffer.hlsli"
#include "Includes/platform.hlsli"

// Screen-space reflections. Each pixel traces its reflection ray through the hierarchical depth buffer (Uludag 2014,
// "Hi-Z Screen-Space Cone-Traced Reflections"; traversal structured after AMD FidelityFX SSSR). A hit reads the
// previous frame's color at the reprojected hit point from a mip chain, at a mip that matches the width of the
// roughness lobe at the hit distance. Rough surfaces trace the dominant specular direction instead of the mirror
// direction.
// Output: rgb = reflected radiance pre-exposed with this frame's exposure, a = confidence. The lighting pass blends
// it over the environment reflection by confidence.

struct PushConstants
{
    uint DepthIndex;
    uint HiZIndex;
    uint NormalIndex; // GB1
    uint ColorIndex; // previous frame's color mip chain
    uint OutputIndex; // RWTexture2D<float4>
    uint LinearSamplerIndex;
    uint HiZMipCount;
    uint ColorMipCount;
    uint MaxIterations;
    float MaxRoughness;
    float Thickness; // meters
    uint Padding;
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

ConstantBuffer<FrameData> uFrame : register(b1, space0);
StructuredBuffer<ExposureData> uExposure : register(t0, space0);

static const float FLT_MAX = 3.402823466e+38;

float LinearDepth(const float deviceDepth)
{
    return -ReconstructViewPosition(float2(0.5, 0.5), deviceDepth, uFrame.InverseProjection).z;
}

float2 MipResolution(const uint mip)
{
    return float2(max(uint2(uFrame.ViewportSize.xy) >> mip, 1u));
}

// Advances the ray to the boundary of the texel it is in (or onto the depth surface when it is in front of it).
// Returns true when the ray left the texel without touching the surface, i.e. the texel was empty.
bool AdvanceRay(const float3 origin, const float3 direction, const float3 invDirection, const float2 mipPosition,
                const float2 invMipResolution, const float2 floorOffset, const float2 uvOffset, const float surfaceZ,
                inout float3 position, inout float t)
{
    float2 planes = floor(mipPosition) + floorOffset;
    planes = planes * invMipResolution + uvOffset;
    float3 tPlanes = (float3(planes, surfaceZ) - origin) * invDirection;
    // The depth plane only stops rays travelling away from the camera.
    tPlanes.z = direction.z > 0.0 ? tPlanes.z : FLT_MAX;

    const float tMin = min(min(tPlanes.x, tPlanes.y), tPlanes.z);
    const bool aboveSurface = surfaceZ > position.z;
    const bool skippedTile = asuint(tMin) != asuint(tPlanes.z) && aboveSurface;
    t = aboveSurface ? tMin : t;
    position = origin + t * direction;
    return skippedTile;
}

// Marches from `origin` (uv, device depth) along `direction`; returns the hit position and whether it converged.
float3 HierarchicalRaymarch(const Texture2D<float> hiZ, const float3 origin, const float3 direction, out bool converged)
{
    const float3 invDirection = select(direction != 0.0, 1.0 / direction, FLT_MAX);

    int mip = 0;
    float2 mipResolution = MipResolution(0);
    float2 invMipResolution = rcp(mipResolution);

    // Nudge plane intersections into the next texel so the ray never stalls on a boundary.
    float2 uvOffset = 0.005 * uFrame.ViewportSize.zw;
    uvOffset = select(direction.xy < 0.0, -uvOffset, uvOffset);
    const float2 floorOffset = select(direction.xy < 0.0, 0.0, 1.0);

    // Step out of the starting texel first so the ray does not hit its own surface.
    float2 planes = floor(mipResolution * origin.xy) + floorOffset;
    planes = planes * invMipResolution + uvOffset;
    const float2 tStart = (planes - origin.xy) * invDirection.xy;
    float t = min(tStart.x, tStart.y);
    float3 position = origin + t * direction;

    const int maxMip = int(uPC.HiZMipCount) - 1;
    uint i = 0;
    while (i < uPC.MaxIterations && mip >= 0)
    {
        if (any(position.xy < 0.0) || any(position.xy > 1.0) || position.z <= 0.0 || position.z >= 1.0)
            break;

        const float2 mipPosition = mipResolution * position.xy;
        const float surfaceZ = hiZ.Load(int3(mipPosition, mip));
        const bool skippedTile = AdvanceRay(origin, direction, invDirection, mipPosition, invMipResolution, floorOffset, uvOffset,
                                            surfaceZ, position, t);

        // Empty texels let the ray climb to coarser mips; a touched surface sends it back down for precision.
        const bool climb = skippedTile && mip < maxMip;
        mip += climb ? 1 : (skippedTile ? 0 : -1);
        mipResolution = MipResolution(uint(max(mip, 0)));
        invMipResolution = rcp(mipResolution);
        i++;
    }

    converged = mip < 0;
    return position;
}

[numthreads(8, 8, 1)]
void CSMain(const uint3 dispatchId : SV_DispatchThreadID)
{
    const int2 pixel = int2(dispatchId.xy);
    if (any(pixel >= int2(uFrame.ViewportSize.xy)))
        return;

    RWTexture2D<float4> output = ResourceDescriptorHeap[uPC.OutputIndex];
    Texture2D<float> depthTexture = ResourceDescriptorHeap[uPC.DepthIndex];
    Texture2D normalTexture = ResourceDescriptorHeap[uPC.NormalIndex];

    const float depth = depthTexture.Load(int3(pixel, 0));
    const float4 gb1 = normalTexture.Load(int3(pixel, 0));
    const float perceptualRoughness = gb1.b;
    if (depth >= 1.0 || perceptualRoughness > uPC.MaxRoughness)
    {
        output[pixel] = 0.0;
        return;
    }

    const float2 uv = (float2(pixel) + 0.5) * uFrame.ViewportSize.zw;
    const float3 viewPosition = ReconstructViewPosition(uv, depth, uFrame.InverseProjection);
    const float3 viewNormal = normalize(mul((float3x3)uFrame.View, DecodeNormal(gb1.rg)));
    const float3 V = normalize(-viewPosition);
    const float alpha = perceptualRoughness * perceptualRoughness;
    const float3 R = DominantSpecularDirection(viewNormal, reflect(-V, viewNormal), alpha);

    // Rays towards the camera rarely find anything on screen; fade them out rather than tracing behind the near plane.
    const float towardsCamera = saturate(R.z * 2.0);
    if (towardsCamera >= 1.0)
    {
        output[pixel] = 0.0;
        return;
    }

    // Screen-space ray: project a second point along the ray, kept in front of the near plane.
    const float viewDepth = -viewPosition.z;
    const float rayLength = R.z > 0.0 ? min(viewDepth, (viewDepth - uFrame.NearClip) * 0.9 / R.z) : viewDepth;
    const float4 endClip = mul(uFrame.Projection, float4(viewPosition + R * rayLength, 1.0));
    const float3 origin = float3(uv, depth);
    const float3 end = float3(NdcToUv(endClip.xy / endClip.w), endClip.z / endClip.w);
    const float3 direction = end - origin;

    Texture2D<float> hiZ = ResourceDescriptorHeap[uPC.HiZIndex];
    bool converged;
    const float3 hit = HierarchicalRaymarch(hiZ, origin, direction, converged);

    float confidence = converged ? 1.0 : 0.0;
    confidence *= all(hit.xy >= 0.0) && all(hit.xy <= 1.0) ? 1.0 : 0.0;

    // Reject hits that passed behind a surface (thicker than assumed) or landed on the sky or a back face.
    const int2 hitPixel = int2(hit.xy * uFrame.ViewportSize.xy);
    const float hitSurfaceDepth = depthTexture.Load(int3(hitPixel, 0));
    confidence *= hitSurfaceDepth < 1.0 ? 1.0 : 0.0;
    confidence *= LinearDepth(hit.z) - LinearDepth(hitSurfaceDepth) <= uPC.Thickness ? 1.0 : 0.0;
    const float3 hitNormal = normalize(mul((float3x3)uFrame.View, DecodeNormal(normalTexture.Load(int3(hitPixel, 0)).rg)));
    confidence *= dot(hitNormal, R) <= 0.0 ? 1.0 : 0.0;

    // Fade out near the screen edges, towards the camera, and as roughness approaches the limit.
    const float2 edge = saturate(min(hit.xy, 1.0 - hit.xy) * 10.0);
    confidence *= edge.x * edge.y;
    confidence *= 1.0 - towardsCamera;
    confidence *= 1.0 - smoothstep(uPC.MaxRoughness * 0.7, uPC.MaxRoughness, perceptualRoughness);

    if (confidence <= 0.0)
    {
        output[pixel] = 0.0;
        return;
    }

    // The color pyramid holds the previous frame, which was rendered from the previous camera.
    const float3 hitWorld = ReconstructWorldPosition(hit.xy, hitSurfaceDepth, uFrame.InverseViewProjection);
    const float4 previousClip = mul(uFrame.PreviousViewProjection, float4(hitWorld, 1.0));
    const float2 previousUv = NdcToUv(previousClip.xy / previousClip.w);
    if (previousClip.w <= 0.0 || any(previousUv < 0.0) || any(previousUv > 1.0))
    {
        output[pixel] = 0.0;
        return;
    }

    // Cone footprint: the lobe widens with roughness and with the distance travelled to the hit.
    const float hitDistancePixels = length((hit.xy - uv) * uFrame.ViewportSize.xy);
    const float lod = clamp(log2(max(hitDistancePixels * alpha, 1.0)), 0.0, float(uPC.ColorMipCount - 1));

    Texture2D colorTexture = ResourceDescriptorHeap[uPC.ColorIndex];
    SamplerState linearSampler = SamplerDescriptorHeap[uPC.LinearSamplerIndex];
    const ExposureData exposure = uExposure[0];
    const float exposureRatio = exposure.Exposure / max(exposure.PreviousExposure, 1e-12);
    const float3 radiance = colorTexture.SampleLevel(linearSampler, previousUv, lod).rgb * exposureRatio;

    output[pixel] = float4(min(radiance, HALF_MAX), confidence);
}
