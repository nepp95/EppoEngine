#include "pch.h"
#include "Renderer/Features/AmbientOcclusionRenderer.h"

#include "Renderer/Framebuffer.h"
#include "Renderer/Image.h"
#include "Scene/Scene.h"
#include "Utility/Random.h"

namespace Eppo
{
    AmbientOcclusionRenderer::AmbientOcclusionRenderer(const uint32_t width, const uint32_t height)
    {
        m_EvaluationPass = RenderUtils::CreateFullscreenPass(
            FullscreenPassSpecification{
                .Name = "SSAO Evaluation",
                .ShaderName = "ssao",
                .Width = width,
                .Height = height,
                .Formats = { nvrhi::Format::R8_UNORM },
                .Clear = true,
                .ClearColor = glm::vec4(1.0f),
            }
        );

        m_BlurPass = RenderUtils::CreateFullscreenPass(
            FullscreenPassSpecification{
                .Name = "SSAO Blur",
                .ShaderName = "ssaoBlur",
                .Width = width,
                .Height = height,
                .Formats = { nvrhi::Format::R8_UNORM },
                .Clear = true,
                .ClearColor = glm::vec4(1.0f),
            }
        );

        m_SsaoUB = CreateRef<UniformBuffer>(sizeof(SsaoData), "UniformBuffer SSAO");

        // Hemisphere kernel, denser near the origin.
        for (uint32_t i = 0; i < s_KernelSize; i++)
        {
            glm::vec3 sample = {
                Utils::GenerateRandomFloat(0.0f, 1.0f) * 2.0f - 1.0f,
                Utils::GenerateRandomFloat(0.0f, 1.0f) * 2.0f - 1.0f,
                Utils::GenerateRandomFloat(0.0f, 1.0f),
            };

            sample = glm::normalize(sample) * Utils::GenerateRandomFloat(0.0f, 1.0f);

            const float t = static_cast<float>(i) / static_cast<float>(s_KernelSize - 1);
            sample *= glm::mix(0.1f, 1.0f, t * t);
            m_SsaoData.Kernel[i] = glm::vec4(sample, 0.0f);
        }
    }

    auto AmbientOcclusionRenderer::Resize(const uint32_t width, const uint32_t height) -> void
    {
        m_EvaluationPass->Resize(width, height);
        m_BlurPass->Resize(width, height);
    }

    auto AmbientOcclusionRenderer::Prepare(const SsaoSettings& settings, const uint32_t width, const uint32_t height) -> void
    {
        m_SsaoData.Params = glm::vec4(settings.Radius, settings.Bias, settings.Power, settings.Intensity);
        m_SsaoData.InvSize = glm::vec4(1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height), 0.0f, 0.0f);
    }

    auto AmbientOcclusionRenderer::Upload(const nvrhi::CommandListHandle& commandList) const -> void
    {
        m_SsaoUB->SetData(commandList, &m_SsaoData, sizeof(SsaoData));
    }

    auto AmbientOcclusionRenderer::Render(const SceneRenderContext& context, const Ref<Image>& depth, const Ref<Image>& normals) -> void
    {
        EP_PROFILE_FN("AmbientOcclusionRenderer::Render");

        m_EvaluationPass->SetInput(0, 1, context.FrameUB);
        m_EvaluationPass->SetInput(0, 2, m_SsaoUB);
        m_EvaluationPass->SetInput(0, 0, depth);
        m_EvaluationPass->SetInput(0, 1, normals);
        m_EvaluationPass->SetInput(0, 0, context.LinearClampSampler);
        m_EvaluationPass->Bake();

        m_BlurPass->SetInput(0, 1, context.FrameUB);
        m_BlurPass->SetInput(0, 0, m_EvaluationPass->GetFramebuffer()->GetFinalImage());
        m_BlurPass->SetInput(0, 1, depth);
        m_BlurPass->SetInput(0, 0, context.LinearClampSampler);
        m_BlurPass->Bake();

        RenderUtils::TransitionToShaderResource(context.CommandBuffer, depth);
        RenderUtils::TransitionToShaderResource(context.CommandBuffer, normals);

        {
            const ScopedGpuPass scope(context.CommandBuffer, m_EvaluationPass->GetName());
            RenderUtils::DrawFullscreen(context.CommandBuffer, m_EvaluationPass);
        }

        RenderUtils::TransitionToShaderResource(context.CommandBuffer, m_EvaluationPass->GetFramebuffer()->GetFinalImage());

        {
            const ScopedGpuPass scope(context.CommandBuffer, m_BlurPass->GetName());
            const glm::vec2 inverseSize(1.0f / static_cast<float>(context.Width), 1.0f / static_cast<float>(context.Height));
            RenderUtils::DrawFullscreen(context.CommandBuffer, m_BlurPass, inverseSize);
        }

        RenderUtils::TransitionToShaderResource(context.CommandBuffer, GetOcclusion());
    }

    auto AmbientOcclusionRenderer::GetOcclusion() const -> const Ref<Image>&
    {
        return m_BlurPass->GetFramebuffer()->GetFinalImage();
    }
}
