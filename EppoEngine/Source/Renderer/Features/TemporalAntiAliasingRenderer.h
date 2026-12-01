#pragma once

#include "Renderer/Features/SceneRenderContext.h"

namespace Eppo
{
    struct AntiAliasingSettings;

    // Temporal anti-aliasing (taaResolve compute kernel). SceneRenderer jitters the projection by GetJitter every
    // frame; Render blends the jittered scene color into a history reprojected with the camera motion. Also resolves
    // the per-pixel noise of the shadow filters and GTAO. Motion is reconstructed from depth, so moving objects rely
    // on history clipping instead of motion vectors.
    class TemporalAntiAliasingRenderer
    {
    public:
        TemporalAntiAliasingRenderer(uint32_t width, uint32_t height);

        auto Resize(uint32_t width, uint32_t height) -> void;
        auto Prepare(const AntiAliasingSettings& settings) -> void;
        auto RegisterBindlessViews(const Ref<Image>& sceneColor, const Ref<Image>& depth) const -> void;
        // Resolves `sceneColor` into the output image. Does nothing while disabled.
        auto Render(const SceneRenderContext& context, const Ref<Image>& sceneColor, const Ref<Image>& depth) -> void;

        // Sub-pixel projection offset for a frame, in NDC units: a Halton (2, 3) sequence over s_JitterPhaseCount frames.
        [[nodiscard]] static auto GetJitter(uint32_t frameIndex, uint32_t width, uint32_t height) -> glm::vec2;

        [[nodiscard]] auto IsEnabled() const -> bool { return m_Enabled; }
        [[nodiscard]] auto GetOutput() const -> const Ref<Image>& { return m_Output; }
        [[nodiscard]] auto GetPass() const -> const Ref<ComputePass>& { return m_ResolvePass; }

    private:
        static constexpr uint32_t s_JitterPhaseCount = 8;
        // Weight of the current frame once history is established: roughly the last 10 frames contribute.
        static constexpr float s_CurrentWeight = 0.1f;

        uint32_t m_Width = 0;
        uint32_t m_Height = 0;
        bool m_Enabled = true;
        bool m_HasHistory = false;

        Ref<Image> m_History = nullptr; // previous output
        Ref<Image> m_Output = nullptr;
        Ref<ComputePass> m_ResolvePass = nullptr;
    };
}
