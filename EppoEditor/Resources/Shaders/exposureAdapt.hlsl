#include "Includes/common.hlsli"
#include "Includes/platform.hlsli"

// Resolves the luminance histogram into this frame's exposure and clears the histogram for the next frame.
//   Automatic: meters the average log luminance between two percentiles (ignoring the darkest and brightest
//              pixels), converts it to EV100 with the reflected-light meter equation and adapts towards it over time.
//   Manual:    uses the authored EV100 as-is.
// Exposure = 1 / (1.2 * 2^EV100) maps the saturation luminance of a camera at that EV100 to 1.0
// (Lagarde & de Rousiers 2014, "Moving Frostbite to PBR").

static const uint BIN_COUNT = 256;
static const uint EXPOSURE_MODE_MANUAL = 0;
static const uint EXPOSURE_MODE_AUTOMATIC = 1;

struct PushConstants
{
    uint Mode;
    float ManualEV100;
    float Compensation; // EV; positive brightens the image
    float MinEV100;
    float MaxEV100;
    float MinLogLuminance;
    float LogLuminanceRange;
    float DeltaTime;
    float AdaptationSpeedUp; // 1/s, towards a brighter scene
    float AdaptationSpeedDown; // 1/s, towards a darker scene
    float LowPercentile;
    float HighPercentile;
    uint Reset; // jump straight to the target instead of adapting
};
PUSH_CONSTANTS
ConstantBuffer<PushConstants> uPC : register(b0, space0);

RWStructuredBuffer<uint> uHistogram : register(u0, space0);
RWStructuredBuffer<ExposureData> uExposure : register(u1, space0);

groupshared float s_Counts[BIN_COUNT];

float BinToLogLuminance(const uint bin)
{
    return uPC.MinLogLuminance + (float(bin) - 0.5) / 254.0 * uPC.LogLuminanceRange;
}

float EV100FromLuminance(const float luminance)
{
    // Reflected-light meter calibration, K = 12.5, ISO 100.
    return log2(max(luminance, 1e-6) * 100.0 / 12.5);
}

[numthreads(BIN_COUNT, 1, 1)]
void CSMain(const uint groupIndex : SV_GroupIndex)
{
    s_Counts[groupIndex] = float(uHistogram[groupIndex]);
    uHistogram[groupIndex] = 0;
    GroupMemoryBarrierWithGroupSync();

    if (groupIndex != 0)
        return;

    const ExposureData previous = uExposure[0];
    float ev100 = uPC.ManualEV100;
    float averageLuminance = previous.AverageLuminance;

    if (uPC.Mode == EXPOSURE_MODE_AUTOMATIC)
    {
        // Bin 0 holds unmeterable black pixels and is left out entirely.
        float total = 0.0;

        for (uint bin = 1; bin < BIN_COUNT; bin++)
            total += s_Counts[bin];

        if (total > 0.0)
        {
            const float low = total * uPC.LowPercentile;
            const float high = total * uPC.HighPercentile;

            float cumulative = 0.0;
            float weightedLog = 0.0;
            float weight = 0.0;

            for (uint bin = 1; bin < BIN_COUNT; bin++)
            {
                // Portion of this bin that falls inside the [low, high] percentile window.
                const float count = s_Counts[bin];
                const float inside = max(min(cumulative + count, high) - max(cumulative, low), 0.0);
                weightedLog += BinToLogLuminance(bin) * inside;
                weight += inside;
                cumulative += count;
            }

            if (weight > 0.0)
                averageLuminance = exp2(weightedLog / weight);
        }

        const float target = clamp(EV100FromLuminance(averageLuminance) - uPC.Compensation, uPC.MinEV100, uPC.MaxEV100);
        const bool hasHistory = uPC.Reset == 0u && previous.Exposure > 0.0 && !isnan(previous.EV100) && !isinf(previous.EV100);

        if (hasHistory)
        {
            const float speed = target > previous.EV100 ? uPC.AdaptationSpeedUp : uPC.AdaptationSpeedDown;
            ev100 = previous.EV100 + (target - previous.EV100) * (1.0 - exp(-uPC.DeltaTime * speed));
        }
        else
        {
            ev100 = target;
        }
    }

    ExposureData result;
    result.EV100 = ev100;
    result.Exposure = 1.0 / (1.2 * exp2(ev100));
    result.AverageLuminance = averageLuminance;
    // The frame just rendered was exposed with the previous value; temporal passes rescale their history by the ratio.
    result.PreviousExposure = previous.Exposure > 0.0 && !isinf(previous.Exposure) ? previous.Exposure : result.Exposure;
    uExposure[0] = result;
}
