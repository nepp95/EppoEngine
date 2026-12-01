#pragma once

#include "Renderer/Features/DrawList.h"
#include "Renderer/Features/SceneRenderContext.h"

namespace Eppo
{
    // Forward pass for transparent surfaces (alpha blending and KHR_materials_transmission), drawn into the lit scene
    // color after the sky, back to front and depth-tested against the opaque depth. Transmissive surfaces sample a
    // mip-mapped copy of the opaque scene so rough glass blurs what is behind it.
    class ForwardRenderer
    {
    public:
        ForwardRenderer(uint32_t width, uint32_t height);

        auto Resize(uint32_t width, uint32_t height) -> void;
        auto RegisterBindlessViews(const Ref<Image>& sceneColor) const -> void;
        auto Render(
            const SceneRenderContext& context, const DrawList& drawList, const Ref<Image>& sceneColor, const Ref<Image>& depth,
            const Ref<UniformBuffer>& shadowUB, const Ref<UniformBuffer>& environmentUB
        ) -> void;

        [[nodiscard]] auto GetPasses() const -> std::vector<Ref<RenderPass>> { return { m_TransmissionPass, m_ForwardPass }; }

    private:
        auto EnsureForwardTarget(const Ref<Image>& sceneColor, const Ref<Image>& depth) -> void;
        auto RenderTransmissionSource(const SceneRenderContext& context, const Ref<Image>& sceneColor) -> void;

    private:
        static constexpr uint32_t s_MaxTransmissionMips = 8;

        Ref<Image> m_TransmissionSource = nullptr;
        Ref<RenderPass> m_TransmissionPass = nullptr;

        Ref<RenderPass> m_ForwardPass = nullptr;
        Ref<Pipeline> m_DoubleSidedPipeline = nullptr;
        Ref<Image> m_TargetColor = nullptr;
        Ref<Image> m_TargetDepth = nullptr;
    };
}
