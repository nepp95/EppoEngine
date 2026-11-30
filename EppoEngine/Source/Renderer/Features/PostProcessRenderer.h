#pragma once

#include "Renderer/Features/SceneRenderContext.h"

namespace Eppo
{
    struct BloomSettings;
    struct ExposureSettings;
    struct TonemapSettings;

    // Camera and display stages applied to the lit HDR scene:
    //   exposure - meters the scene (histogram, compute) and resolves the exposure used to pre-expose the next frame
    //   bloom    - energy-conserving lens scatter from a downsampled mip pyramid
    //   tonemap  - display transform to the final 8-bit sRGB image
    class PostProcessRenderer
    {
    public:
        PostProcessRenderer(uint32_t width, uint32_t height);

        auto Resize(uint32_t width, uint32_t height) -> void;
        auto Prepare(const ExposureSettings& exposure, const BloomSettings& bloom, const TonemapSettings& tonemap) -> void;
        // Resolves every bindless view the post-processing passes use. Call at the start of recording, before any
        // pass binds the descriptor heap: registering a view can grow the heap, which invalidates bound sets.
        auto RegisterBindlessViews(const Ref<Image>& sceneColor, const Ref<Image>& emissive) const -> void;

        // Meters `sceneColor` and writes the exposure buffer (context.ExposureSB). `emissive` is the G-buffer target holding
        // display-relative emission, which is excluded from metering.
        auto RenderExposure(const SceneRenderContext& context, const Ref<Image>& sceneColor, const Ref<Image>& emissive) -> void;
        auto RenderBloom(const SceneRenderContext& context, const Ref<Image>& sceneColor) -> void;
        auto RenderTonemap(const SceneRenderContext& context, const Ref<Image>& sceneColor) -> void;

        // Forces automatic exposure to jump to its target on the next frame instead of adapting.
        auto ResetExposure() -> void { m_ResetExposure = true; }

        [[nodiscard]] auto GetFinalImage() const -> const Ref<Image>&;
        [[nodiscard]] auto GetTonemapPass() const -> const Ref<RenderPass>& { return m_TonemapPass; }
        [[nodiscard]] auto GetBloomPasses() const -> std::vector<Ref<RenderPass>> { return { m_BloomDownSamplePass, m_BloomUpSamplePass }; }
        [[nodiscard]] auto GetExposurePasses() const -> std::vector<Ref<ComputePass>> { return { m_HistogramPass, m_AdaptPass }; }

    private:
        // Histogram range in log2 luminance (cd/m2): starlight to well beyond direct sunlight.
        static constexpr float s_MinLogLuminance = -10.0f;
        static constexpr float s_MaxLogLuminance = 20.0f;
        static constexpr uint32_t s_HistogramBinCount = 256;
        static constexpr uint32_t s_MaxBloomMipLevels = 6;

        struct ExposurePushConstants
        {
            uint32_t Mode;
            float ManualEV100;
            float Compensation;
            float MinEV100;
            float MaxEV100;
            float MinLogLuminance;
            float LogLuminanceRange;
            float DeltaTime;
            float AdaptationSpeedUp;
            float AdaptationSpeedDown;
            float LowPercentile;
            float HighPercentile;
            uint32_t Reset;
        } m_ExposureConstants{};

        float m_BloomIntensity = 0.0f;
        float m_BloomRadius = 1.0f;
        uint32_t m_Tonemapper = 0;
        bool m_ResetExposure = true; // the first frame jumps straight to the metered exposure

        Ref<StorageBuffer> m_HistogramSB = nullptr;
        Ref<ComputePass> m_HistogramPass = nullptr;
        Ref<ComputePass> m_AdaptPass = nullptr;

        uint32_t m_BloomMipLevels = 0;
        Ref<Framebuffer> m_BloomPyramid = nullptr;
        Ref<RenderPass> m_BloomDownSamplePass = nullptr;
        Ref<RenderPass> m_BloomUpSamplePass = nullptr;

        Ref<RenderPass> m_TonemapPass = nullptr;
    };
}
