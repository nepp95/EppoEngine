#pragma once

#include "Renderer/Features/SceneRenderContext.h"

namespace Eppo
{
    struct SsaoSettings;

    // Screen-space ambient occlusion from the G-buffer depth and normals. Produces a full-resolution occlusion term
    // the lighting pass applies to indirect light.
    class AmbientOcclusionRenderer
    {
    public:
        AmbientOcclusionRenderer(uint32_t width, uint32_t height);

        auto Resize(uint32_t width, uint32_t height) -> void;
        auto Prepare(const SsaoSettings& settings, uint32_t width, uint32_t height) -> void;
        auto Upload(const nvrhi::CommandListHandle& commandList) const -> void;
        auto Render(const SceneRenderContext& context, const Ref<Image>& depth, const Ref<Image>& normals) -> void;

        [[nodiscard]] auto GetOcclusion() const -> const Ref<Image>&;
        [[nodiscard]] auto GetPasses() const -> std::vector<Ref<RenderPass>> { return { m_EvaluationPass, m_BlurPass }; }

    private:
        static constexpr uint32_t s_KernelSize = 32;

        struct SsaoData
        {
            std::array<glm::vec4, s_KernelSize> Kernel;
            glm::vec4 Params; // radius, bias, power, intensity
            glm::vec4 InvSize;
        } m_SsaoData{};

        Ref<UniformBuffer> m_SsaoUB = nullptr;
        Ref<RenderPass> m_EvaluationPass = nullptr;
        Ref<RenderPass> m_BlurPass = nullptr;
    };
}
