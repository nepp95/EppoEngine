#include "pch.h"
#include "Renderer/Features/TemporalAntiAliasingRenderer.h"

#include "Renderer/Image.h"
#include "Scene/Scene.h"

namespace Eppo
{
    namespace
    {
        constexpr uint32_t s_GroupSize = 8;

        auto Halton(uint32_t index, const uint32_t base) -> float
        {
            float result = 0.0f;
            float fraction = 1.0f;

            while (index > 0)
            {
                fraction /= static_cast<float>(base);
                result += fraction * static_cast<float>(index % base);
                index /= base;
            }

            return result;
        }
    }

    TemporalAntiAliasingRenderer::TemporalAntiAliasingRenderer(const uint32_t width, const uint32_t height)
    {
        m_ResolvePass = RenderUtils::CreateComputePass("TAA", "taaResolve");
        Resize(width, height);
    }

    auto TemporalAntiAliasingRenderer::Resize(const uint32_t width, const uint32_t height) -> void
    {
        m_Width = width;
        m_Height = height;
        m_HasHistory = false;

        ImageSpecification spec{
            .ImageFormat = nvrhi::Format::RGBA16_FLOAT,
            .Width = width,
            .Height = height,
            .IsStorage = true,
            .DebugName = "Image TAA History",
        };

        m_History = Image::Create(spec);

        spec.DebugName = "Image TAA Output";
        m_Output = Image::Create(spec);
    }

    auto TemporalAntiAliasingRenderer::Prepare(const AntiAliasingSettings& settings) -> void
    {
        const bool enabled = settings.Mode == AntiAliasingMode::Temporal;
        // History from before TAA was switched off would be stale.
        if (!enabled)
            m_HasHistory = false;

        m_Enabled = enabled;
    }

    auto TemporalAntiAliasingRenderer::GetJitter(const uint32_t frameIndex, const uint32_t width, const uint32_t height) -> glm::vec2
    {
        // Halton index 0 is (0, 0); start at 1 so every phase is off-center.
        const uint32_t index = frameIndex % s_JitterPhaseCount + 1;
        const glm::vec2 pixels(Halton(index, 2) - 0.5f, Halton(index, 3) - 0.5f);
        return pixels * 2.0f / glm::vec2(static_cast<float>(width), static_cast<float>(height));
    }

    auto TemporalAntiAliasingRenderer::RegisterBindlessViews(const Ref<Image>& sceneColor, const Ref<Image>& depth) const -> void
    {
        static_cast<void>(sceneColor->GetBindlessIndex(nvrhi::TextureSubresourceSet(0, 1, 0, 1)));
        static_cast<void>(depth->GetBindlessIndex());
        static_cast<void>(m_History->GetBindlessIndex());
        static_cast<void>(m_Output->GetBindlessStorageIndex());
    }

    auto TemporalAntiAliasingRenderer::Render(const SceneRenderContext& context, const Ref<Image>& sceneColor, const Ref<Image>& depth)
        -> void
    {
        EP_PROFILE_FN("TemporalAntiAliasingRenderer::Render");

        if (!m_Enabled)
            return;

        const auto& commandBuffer = context.CommandBuffer;
        const auto& commandList = commandBuffer->GetCommandList();
        const ScopedGpuPass scope(commandBuffer, "TAA");

        struct PushConstants
        {
            uint32_t ColorIndex;
            uint32_t DepthIndex;
            uint32_t HistoryIndex;
            uint32_t OutputIndex;
            uint32_t LinearSamplerIndex;
            uint32_t HasHistory;
            float CurrentWeight;
            float Padding;
        } pushConstants{
            .ColorIndex = sceneColor->GetBindlessIndex(nvrhi::TextureSubresourceSet(0, 1, 0, 1)),
            .DepthIndex = depth->GetBindlessIndex(),
            .HistoryIndex = m_History->GetBindlessIndex(),
            .OutputIndex = m_Output->GetBindlessStorageIndex(),
            .LinearSamplerIndex = context.LinearClampSampler->GetBindlessIndex(),
            .HasHistory = m_HasHistory ? 1u : 0u,
            .CurrentWeight = s_CurrentWeight,
        };

        // Everything is addressed bindlessly, so states are set by hand.
        commandList->setTextureState(sceneColor->GetTexture(), nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
        commandList->setTextureState(depth->GetTexture(), nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
        commandList->setTextureState(m_History->GetTexture(), nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
        commandList->setTextureState(m_Output->GetTexture(), nvrhi::AllSubresources, nvrhi::ResourceStates::UnorderedAccess);

        m_ResolvePass->SetInput(0, 1, context.FrameUB);
        m_ResolvePass->SetInput(0, 0, context.ExposureSB);
        m_ResolvePass->Bake();

        m_ResolvePass->Dispatch(
            commandBuffer, ComputePass::GetGroupCount(m_Width, s_GroupSize), ComputePass::GetGroupCount(m_Height, s_GroupSize), 1,
            pushConstants
        );

        // The output becomes next frame's history.
        commandList->copyTexture(m_History->GetTexture(), nvrhi::TextureSlice(), m_Output->GetTexture(), nvrhi::TextureSlice());
        RenderUtils::TransitionToShaderResource(commandBuffer, m_History);
        RenderUtils::TransitionToShaderResource(commandBuffer, m_Output);
        m_HasHistory = true;
    }
}
