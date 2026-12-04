#pragma once

#include "Renderer/Features/ColorPyramid.h"
#include "Renderer/Features/SceneRenderContext.h"

namespace Eppo
{
    struct ReflectionSettings;

    // Screen-space reflections (ssrHiZ / ssrTrace compute kernels):
    //   1. a min-depth pyramid (Hi-Z) of the depth buffer
    //   2. a hierarchical ray march per pixel that reads the previous frame's color at the hit, blurred by roughness
    // The lighting pass blends the result over the environment reflection. CaptureHistory stores the frame's final
    // HDR color for the next frame's hits.
    class ReflectionRenderer
    {
    public:
        ReflectionRenderer(uint32_t width, uint32_t height);

        auto Resize(uint32_t width, uint32_t height) -> void;
        auto Prepare(const ReflectionSettings& settings) -> void;
        auto RegisterBindlessViews(const Ref<Image>& depth, const Ref<Image>& normals) const -> void;
        auto Render(const SceneRenderContext& context, const Ref<Image>& depth, const Ref<Image>& normals) -> void;
        // Keeps `color` (the resolved HDR scene color) as the source of the next frame's reflections.
        auto CaptureHistory(const SceneRenderContext& context, const Ref<Image>& color) -> void;

        [[nodiscard]] auto GetReflections() const -> const Ref<Image>& { return m_Reflections; }
        [[nodiscard]] auto GetPasses() const -> std::vector<Ref<ComputePass>> { return { m_HiZPass, m_TracePass }; }
        [[nodiscard]] auto GetHistoryPass() const -> const Ref<RenderPass>& { return m_History->GetPass(); }

    private:
        auto CreateImages(uint32_t width, uint32_t height) -> void;

    private:
        static constexpr uint32_t s_MaxHistoryMips = 8;

        uint32_t m_Width = 0;
        uint32_t m_Height = 0;

        bool m_Enabled = true;
        bool m_HasHistory = false;
        float m_MaxRoughness = 0.6f;
        float m_Thickness = 0.15f;
        uint32_t m_MaxIterations = 96;

        Ref<Image> m_HiZ = nullptr; // R32F, full mip chain of min device depth
        Ref<Image> m_Reflections = nullptr; // RGBA16F
        ScopedPtr<ColorPyramid> m_History;

        Ref<ComputePass> m_HiZPass = nullptr;
        Ref<ComputePass> m_TracePass = nullptr;
    };
}
