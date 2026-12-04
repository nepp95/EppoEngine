#pragma once

#include "Renderer/Features/SceneRenderContext.h"

namespace Eppo
{
    struct AmbientOcclusionSettings;

    // Ground truth ambient occlusion (gtaoDepth / gtaoMain / gtaoDenoise compute kernels):
    //   1. view-space depth mip chain from the depth buffer
    //   2. horizon search and cosine-weighted visibility integral per pixel
    //   3. separable depth-aware denoise
    // The result is a full-resolution visibility term the lighting pass applies to indirect light.
    class AmbientOcclusionRenderer
    {
    public:
        AmbientOcclusionRenderer(uint32_t width, uint32_t height);

        auto Resize(uint32_t width, uint32_t height) -> void;
        auto Prepare(const AmbientOcclusionSettings& settings) -> void;
        // Resolves the bindless views the kernels use; call before any pass of the frame binds the heap.
        auto RegisterBindlessViews(const Ref<Image>& depth, const Ref<Image>& normals) const -> void;
        auto Render(const SceneRenderContext& context, const Ref<Image>& depth, const Ref<Image>& normals) -> void;

        [[nodiscard]] auto GetOcclusion() const -> const Ref<Image>& { return m_Occlusion; }
        [[nodiscard]] auto GetPasses() const -> std::vector<Ref<ComputePass>> { return { m_DepthPass, m_MainPass, m_DenoisePass }; }

    private:
        auto CreateImages(uint32_t width, uint32_t height) -> void;

    private:
        static constexpr uint32_t s_DepthMipCount = 5;

        uint32_t m_Width = 0;
        uint32_t m_Height = 0;

        bool m_Enabled = true;
        float m_Radius = 0.75f;
        float m_Falloff = 0.6f;
        float m_Power = 1.5f;
        float m_Intensity = 1.0f;
        uint32_t m_SliceCount = 3;
        uint32_t m_StepCount = 8;

        Ref<Image> m_ViewDepth = nullptr; // R32F, s_DepthMipCount mips
        Ref<Image> m_RawOcclusion = nullptr; // R16F, noisy and blurred horizontally
        Ref<Image> m_Occlusion = nullptr; // R16F, final

        Ref<ComputePass> m_DepthPass = nullptr;
        Ref<ComputePass> m_MainPass = nullptr;
        Ref<ComputePass> m_DenoisePass = nullptr;
    };
}
