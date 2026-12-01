#include "pch.h"
#include "Renderer/Features/ReflectionRenderer.h"

#include "Renderer/Image.h"
#include "Scene/Scene.h"

namespace Eppo
{
    namespace
    {
        constexpr uint32_t s_GroupSize = 8;

        auto SetState(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<Image>& image, const nvrhi::ResourceStates state) -> void
        {
            commandBuffer->GetCommandList()->setTextureState(image->GetTexture(), nvrhi::AllSubresources, state);
        }

        auto SetMipState(
            const Ref<RenderCommandBuffer>& commandBuffer, const Ref<Image>& image, const uint32_t mip, const nvrhi::ResourceStates state
        ) -> void
        {
            commandBuffer->GetCommandList()->setTextureState(image->GetTexture(), nvrhi::TextureSubresourceSet(mip, 1, 0, 1), state);
        }
    }

    ReflectionRenderer::ReflectionRenderer(const uint32_t width, const uint32_t height)
    {
        m_HiZPass = RenderUtils::CreateComputePass("SSR Hi-Z", "ssrHiZ");
        m_TracePass = RenderUtils::CreateComputePass("SSR", "ssrTrace");
        m_History = CreateScopedPtr<ColorPyramid>("SSR History", width, height, s_MaxHistoryMips);

        CreateImages(width, height);
    }

    auto ReflectionRenderer::Resize(const uint32_t width, const uint32_t height) -> void
    {
        m_History->Resize(width, height);
        CreateImages(width, height);
    }

    auto ReflectionRenderer::CreateImages(const uint32_t width, const uint32_t height) -> void
    {
        m_Width = width;
        m_Height = height;
        m_HasHistory = false;

        m_HiZ = Image::Create(
            ImageSpecification{
                .ImageFormat = nvrhi::Format::R32_FLOAT,
                .Width = width,
                .Height = height,
                .MipLevels = Image::CalculateMipLevels(width, height),
                .IsStorage = true,
                .DebugName = "Image SSR Hi-Z",
            }
        );

        m_Reflections = Image::Create(
            ImageSpecification{
                .ImageFormat = nvrhi::Format::RGBA16_FLOAT,
                .Width = width,
                .Height = height,
                .IsStorage = true,
                .DebugName = "Image SSR",
            }
        );
    }

    auto ReflectionRenderer::Prepare(const ReflectionSettings& settings) -> void
    {
        m_Enabled = settings.Enabled && settings.MaxRoughness > 0.0f;
        m_MaxRoughness = glm::clamp(settings.MaxRoughness, 0.0f, 1.0f);
        m_Thickness = glm::max(settings.Thickness, 0.001f);

        constexpr std::array<uint32_t, 4> iterations{ 32, 64, 96, 160 };
        m_MaxIterations = iterations.at(static_cast<size_t>(settings.Quality));
    }

    auto ReflectionRenderer::RegisterBindlessViews(const Ref<Image>& depth, const Ref<Image>& normals) const -> void
    {
        static_cast<void>(depth->GetBindlessIndex());
        static_cast<void>(normals->GetBindlessIndex());

        for (uint32_t mip = 0; mip < m_HiZ->GetMipLevels(); mip++)
        {
            static_cast<void>(m_HiZ->GetBindlessIndex(nvrhi::TextureSubresourceSet(mip, 1, 0, 1)));
            static_cast<void>(m_HiZ->GetBindlessStorageIndex(mip));
        }

        static_cast<void>(m_HiZ->GetBindlessIndex());

        static_cast<void>(m_Reflections->GetBindlessStorageIndex());
        m_History->RegisterBindlessViews();
    }

    auto ReflectionRenderer::Render(const SceneRenderContext& context, const Ref<Image>& depth, const Ref<Image>& normals) -> void
    {
        EP_PROFILE_FN("ReflectionRenderer::Render");

        const auto& commandBuffer = context.CommandBuffer;
        const ScopedGpuPass scope(commandBuffer, "SSR");

        // Without a previous frame there is nothing to reflect yet; the lighting pass falls back to the environment.
        if (!m_Enabled || !m_HasHistory)
        {
            commandBuffer->GetCommandList()->clearTextureFloat(m_Reflections->GetTexture(), nvrhi::AllSubresources, nvrhi::Color(0.0f));
            SetState(commandBuffer, m_Reflections, nvrhi::ResourceStates::ShaderResource);
            return;
        }

        // The kernels address every image bindlessly, so states are transitioned by hand.
        SetState(commandBuffer, depth, nvrhi::ResourceStates::ShaderResource);
        SetState(commandBuffer, normals, nvrhi::ResourceStates::ShaderResource);

        // 1. Hi-Z
        {
            struct PushConstants
            {
                uint32_t SourceIndex;
                uint32_t DestinationIndex;
                glm::uvec2 SourceSize;
                glm::uvec2 DestinationSize;
                uint32_t CopySource;
                uint32_t Padding;
            };

            m_HiZPass->Bake();

            for (uint32_t mip = 0; mip < m_HiZ->GetMipLevels(); mip++)
            {
                const bool copy = mip == 0;
                if (!copy)
                    SetMipState(commandBuffer, m_HiZ, mip - 1, nvrhi::ResourceStates::ShaderResource);

                SetMipState(commandBuffer, m_HiZ, mip, nvrhi::ResourceStates::UnorderedAccess);

                const PushConstants pushConstants{
                    .SourceIndex =
                        copy ? depth->GetBindlessIndex() : m_HiZ->GetBindlessIndex(nvrhi::TextureSubresourceSet(mip - 1, 1, 0, 1)),
                    .DestinationIndex = m_HiZ->GetBindlessStorageIndex(mip),
                    .SourceSize =
                        copy ? glm::uvec2(m_Width, m_Height) : glm::uvec2(m_HiZ->GetMipWidth(mip - 1), m_HiZ->GetMipHeight(mip - 1)),
                    .DestinationSize = glm::uvec2(m_HiZ->GetMipWidth(mip), m_HiZ->GetMipHeight(mip)),
                    .CopySource = copy ? 1u : 0u,
                };

                m_HiZPass->Dispatch(
                    commandBuffer, ComputePass::GetGroupCount(pushConstants.DestinationSize.x, s_GroupSize),
                    ComputePass::GetGroupCount(pushConstants.DestinationSize.y, s_GroupSize), 1, pushConstants
                );
            }

            SetState(commandBuffer, m_HiZ, nvrhi::ResourceStates::ShaderResource);
        }

        // 2. Trace
        {
            struct PushConstants
            {
                uint32_t DepthIndex;
                uint32_t HiZIndex;
                uint32_t NormalIndex;
                uint32_t ColorIndex;
                uint32_t OutputIndex;
                uint32_t LinearSamplerIndex;
                uint32_t HiZMipCount;
                uint32_t ColorMipCount;
                uint32_t MaxIterations;
                float MaxRoughness;
                float Thickness;
                uint32_t Padding;
            } pushConstants{
                .DepthIndex = depth->GetBindlessIndex(),
                .HiZIndex = m_HiZ->GetBindlessIndex(),
                .NormalIndex = normals->GetBindlessIndex(),
                .ColorIndex = m_History->GetImage()->GetBindlessIndex(),
                .OutputIndex = m_Reflections->GetBindlessStorageIndex(),
                .LinearSamplerIndex = context.LinearClampSampler->GetBindlessIndex(),
                .HiZMipCount = m_HiZ->GetMipLevels(),
                .ColorMipCount = m_History->GetImage()->GetMipLevels(),
                .MaxIterations = m_MaxIterations,
                .MaxRoughness = m_MaxRoughness,
                .Thickness = m_Thickness,
            };

            m_TracePass->SetInput(0, 1, context.FrameUB);
            m_TracePass->SetInput(0, 0, context.ExposureSB);
            m_TracePass->Bake();

            SetState(commandBuffer, m_History->GetImage(), nvrhi::ResourceStates::ShaderResource);
            SetState(commandBuffer, m_Reflections, nvrhi::ResourceStates::UnorderedAccess);

            m_TracePass->Dispatch(
                commandBuffer, ComputePass::GetGroupCount(m_Width, s_GroupSize), ComputePass::GetGroupCount(m_Height, s_GroupSize), 1,
                pushConstants
            );

            SetState(commandBuffer, m_Reflections, nvrhi::ResourceStates::ShaderResource);
        }
    }

    auto ReflectionRenderer::CaptureHistory(const SceneRenderContext& context, const Ref<Image>& color) -> void
    {
        EP_PROFILE_FN("ReflectionRenderer::CaptureHistory");

        if (!m_Enabled)
        {
            m_HasHistory = false;
            return;
        }

        const ScopedGpuPass scope(context.CommandBuffer, "SSR History");
        m_History->Build(context, color);
        m_HasHistory = true;
    }
}
