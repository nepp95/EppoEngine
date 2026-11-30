#include "Includes/common.hlsli"
#include "Includes/platform.hlsli"

// Ground Truth Ambient Occlusion (Jimenez et al. 2016, "Practical Realtime Strategies for Accurate Indirect
// Occlusion"), structured after Intel's XeGTAO. For a few screen-space slices through the pixel, find the highest
// occluding horizon on each side and integrate the cosine-weighted visible arc analytically against the projected
// normal. Unlike sampling-based SSAO this converges to the true occlusion of the depth buffer.
//
// Work happens in a view space with x right, y down and z forward (a rotation of the engine's view space), so
// screen directions map directly onto view directions.

struct PushConstants
{
    uint DepthIndex; // view-space depth mip chain (gtaoDepth.hlsl)
    uint NormalIndex; // G-buffer GB1 (octahedral world normal)
    uint OutputIndex; // RWTexture2D<float> visibility
    uint SamplerIndex; // point clamp
    float Radius; // world-space effect radius
    float FalloffFraction; // fraction of the radius over which occluders fade out
    float Power; // contrast of the final term
    float Intensity; // blend towards no occlusion
    uint SliceCount;
    uint StepCount; // per side of each slice
    uint FrameIndex;
    uint DepthMipCount;
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

ConstantBuffer<FrameData> uFrame : register(b1, space0);

float3 ViewPosition(const float2 uv, const float viewDepth)
{
    // From ndc = projection * view and UvToNdc; see common.hlsli.
    const float2 scale = float2(uFrame.Projection[0][0], uFrame.Projection[1][1]);
    return float3((uv * 2.0 - 1.0) * viewDepth / scale, viewDepth);
}

// Lagarde's fast acos approximation, accurate to ~1e-4 rad: plenty for horizon angles.
float FastAcos(const float x)
{
    const float absX = abs(x);
    float result = -0.156583 * absX + HALF_PI;
    result *= sqrt(1.0 - absX);
    return x >= 0.0 ? result : PI - result;
}

[numthreads(8, 8, 1)]
void CSMain(const uint3 dispatchId : SV_DispatchThreadID)
{
    const uint2 size = uint2(uFrame.ViewportSize.xy);
    if (any(dispatchId.xy >= size))
        return;

    Texture2D<float> depthMips = ResourceDescriptorHeap[uPC.DepthIndex];
    Texture2D<float4> normals = ResourceDescriptorHeap[uPC.NormalIndex];
    RWTexture2D<float> output = ResourceDescriptorHeap[uPC.OutputIndex];
    SamplerState pointSampler = SamplerDescriptorHeap[uPC.SamplerIndex];

    const int2 pixel = int2(dispatchId.xy);
    const float2 uv = (float2(pixel) + 0.5) * uFrame.ViewportSize.zw;
    const float viewDepth = depthMips.Load(int3(pixel, 0));
    if (viewDepth >= 1e5)
    {
        output[pixel] = 1.0;
        return;
    }

    const float3 P = ViewPosition(uv, viewDepth);
    const float3 V = normalize(-P);

    const float3 worldNormal = DecodeNormal(normals.Load(int3(pixel, 0)).rg);
    float3 N = mul((float3x3)uFrame.View, worldNormal);
    N = normalize(float3(N.x, -N.y, -N.z));

    // Radius in pixels at this depth; skip pixels where the effect would be sub-pixel.
    const float pixelsPerUnit = abs(uFrame.Projection[1][1]) * uFrame.ViewportSize.y * 0.5 / viewDepth;
    const float screenRadius = min(uPC.Radius * pixelsPerUnit, 256.0);
    if (screenRadius < 1.0)
    {
        output[pixel] = 1.0;
        return;
    }

    const float falloffRange = uPC.FalloffFraction * uPC.Radius;
    const float falloffFrom = uPC.Radius - falloffRange;
    const float falloffMul = -1.0 / falloffRange;
    const float falloffAdd = falloffFrom / falloffRange + 1.0;

    // Spatio-temporal noise: slice rotation and step jitter change every frame and are resolved by the denoiser
    // and temporal anti-aliasing.
    const float2 noisePixel = float2(pixel) + float(uPC.FrameIndex % 64u) * float2(5.588238, 3.137201);
    const float noiseSlice = InterleavedGradientNoise(noisePixel);
    const float noiseSample = InterleavedGradientNoise(noisePixel + float2(17.0, 31.0));

    float visibility = 0.0;

    for (uint slice = 0; slice < uPC.SliceCount; slice++)
    {
        const float phi = (float(slice) + noiseSlice) * PI / float(uPC.SliceCount);
        const float2 omega = float2(cos(phi), sin(phi));

        // Slice plane through the view vector and the screen direction.
        const float3 direction = float3(omega, 0.0);
        const float3 orthoDirection = direction - dot(direction, V) * V;
        const float3 axis = normalize(cross(orthoDirection, V));
        const float3 projectedNormal = N - axis * dot(N, axis);
        const float projectedNormalLength = length(projectedNormal);

        const float signNormal = sign(dot(orthoDirection, projectedNormal));
        const float cosNormal = saturate(dot(projectedNormal, V) / max(projectedNormalLength, 1e-5));
        const float n = signNormal * FastAcos(cosNormal);

        // Horizons start at the tangent plane (no occlusion) and rise towards the view vector.
        const float lowHorizonCos0 = cos(n + HALF_PI);
        const float lowHorizonCos1 = cos(n - HALF_PI);
        float horizonCos0 = lowHorizonCos0;
        float horizonCos1 = lowHorizonCos1;

        for (uint step = 0; step < uPC.StepCount; step++)
        {
            // Quadratic step distribution: dense near the pixel where occlusion matters most.
            float s = (float(step) + noiseSample) / float(uPC.StepCount);
            s *= s;

            const float2 offset = s * omega * screenRadius;
            const float offsetLength = length(offset);
            if (offsetLength < 1.0)
                continue;

            const float mip = clamp(log2(offsetLength) - 3.3, 0.0, float(uPC.DepthMipCount - 1));
            const float2 offsetUv = offset * uFrame.ViewportSize.zw;

            const float2 uv0 = uv + offsetUv;
            const float2 uv1 = uv - offsetUv;
            const float3 delta0 = ViewPosition(uv0, depthMips.SampleLevel(pointSampler, uv0, mip)) - P;
            const float3 delta1 = ViewPosition(uv1, depthMips.SampleLevel(pointSampler, uv1, mip)) - P;
            const float distance0 = length(delta0);
            const float distance1 = length(delta1);

            // Occluders fade out towards the radius so the effect has no hard boundary.
            const float weight0 = saturate(distance0 * falloffMul + falloffAdd);
            const float weight1 = saturate(distance1 * falloffMul + falloffAdd);
            const float sampleCos0 = lerp(lowHorizonCos0, dot(delta0 / max(distance0, 1e-5), V), weight0);
            const float sampleCos1 = lerp(lowHorizonCos1, dot(delta1 / max(distance1, 1e-5), V), weight1);

            horizonCos0 = max(horizonCos0, sampleCos0);
            horizonCos1 = max(horizonCos1, sampleCos1);
        }

        // Horizon angles relative to the view vector, clamped to the hemisphere around the projected normal.
        float h0 = -FastAcos(horizonCos1);
        float h1 = FastAcos(horizonCos0);
        h0 = n + clamp(h0 - n, -HALF_PI, HALF_PI);
        h1 = n + clamp(h1 - n, -HALF_PI, HALF_PI);

        // Cosine-weighted visible arc between the two horizons.
        const float sinN = sin(n);
        const float arc0 = (cosNormal + 2.0 * h0 * sinN - cos(2.0 * h0 - n)) / 4.0;
        const float arc1 = (cosNormal + 2.0 * h1 * sinN - cos(2.0 * h1 - n)) / 4.0;
        visibility += projectedNormalLength * (arc0 + arc1);
    }

    visibility = saturate(visibility / float(uPC.SliceCount));
    visibility = pow(visibility, uPC.Power);
    output[pixel] = lerp(1.0, visibility, saturate(uPC.Intensity));
}
