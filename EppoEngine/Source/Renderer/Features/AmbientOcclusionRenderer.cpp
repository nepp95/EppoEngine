#include "pch.h"
#include "Renderer/Features/AmbientOcclusionRenderer.h"

#include "Renderer/Image.h"
#include "Scene/Scene.h"

namespace Eppo
{
    namespace
    {
        constexpr uint32_t s_GroupSize = 8;
        constexpr uint32_t s_ModeLinearize = 0;
        constexpr uint32_t s_ModeDownsample = 1;

        // Relative depth difference at which a denoise tap's weight halves (gtaoDenoise.hlsl).
        constexpr float s_DenoiseDepthSharpness = 40.0f;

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

    AmbientOcclusionRenderer::AmbientOcclusionRenderer(const uint32_t width, const uint32_t height)
    {
        m_DepthPass = RenderUtils::CreateComputePass("GTAO Depth", "gtaoDepth");
        m_MainPass = RenderUtils::CreateComputePass("GTAO", "gtaoMain");
        m_DenoisePass = RenderUtils::CreateComputePass("GTAO Denoise", "gtaoDenoise");

        CreateImages(width, height);
    }

    auto AmbientOcclusionRenderer::Resize(const uint32_t width, const uint32_t height) -> void
    {
        CreateImages(width, height);
    }

    auto AmbientOcclusionRenderer::CreateImages(const uint32_t width, const uint32_t height) -> void
    {
        m_Width = width;
        m_Height = height;

        m_ViewDepth = Image::Create(
            ImageSpecification{
                .ImageFormat = nvrhi::Format::R32_FLOAT,
                .Width = width,
                .Height = height,
                .MipLevels = glm::min(s_DepthMipCount, Image::CalculateMipLevels(width, height)),
                .IsStorage = true,
                .DebugName = "Image GTAO View Depth",
            }
        );

        const ImageSpecification occlusionSpec{
            .ImageFormat = nvrhi::Format::R16_FLOAT,
            .Width = width,
            .Height = height,
            .IsStorage = true,
            .DebugName = "Image GTAO",
        };

        m_RawOcclusion = Image::Create(occlusionSpec);
        m_Occlusion = Image::Create(occlusionSpec);
    }

    auto AmbientOcclusionRenderer::Prepare(const AmbientOcclusionSettings& settings) -> void
    {
        m_Enabled = settings.Enabled && settings.Intensity > 0.0f;
        m_Radius = glm::max(settings.Radius, 0.01f);
        m_Falloff = glm::clamp(settings.Falloff, 0.05f, 1.0f);
        m_Power = glm::max(settings.Power, 0.01f);
        m_Intensity = glm::clamp(settings.Intensity, 0.0f, 1.0f);

        // Slices x steps per side
        constexpr std::array<glm::uvec2, 4> quality{ glm::uvec2(2, 4), glm::uvec2(2, 6), glm::uvec2(3, 8), glm::uvec2(4, 12) };
        const glm::uvec2 counts = quality.at(static_cast<size_t>(settings.Quality));
        m_SliceCount = counts.x;
        m_StepCount = counts.y;
    }

    auto AmbientOcclusionRenderer::RegisterBindlessViews(const Ref<Image>& depth, const Ref<Image>& normals) const -> void
    {
        static_cast<void>(depth->GetBindlessIndex());
        static_cast<void>(normals->GetBindlessIndex());

        for (uint32_t mip = 0; mip < m_ViewDepth->GetMipLevels(); mip++)
        {
            static_cast<void>(m_ViewDepth->GetBindlessIndex(nvrhi::TextureSubresourceSet(mip, 1, 0, 1)));
            static_cast<void>(m_ViewDepth->GetBindlessStorageIndex(mip));
        }

        static_cast<void>(m_ViewDepth->GetBindlessIndex());

        for (const auto& image : { m_RawOcclusion, m_Occlusion })
        {
            static_cast<void>(image->GetBindlessIndex());
            static_cast<void>(image->GetBindlessStorageIndex());
        }
    }

    auto AmbientOcclusionRenderer::Render(const SceneRenderContext& context, const Ref<Image>& depth, const Ref<Image>& normals) -> void
    {
        EP_PROFILE_FN("AmbientOcclusionRenderer::Render");

        const auto& commandBuffer = context.CommandBuffer;
        const ScopedGpuPass scope(commandBuffer, "GTAO");

        if (!m_Enabled)
        {
            commandBuffer->GetCommandList()->clearTextureFloat(m_Occlusion->GetTexture(), nvrhi::AllSubresources, nvrhi::Color(1.0f));
            SetState(commandBuffer, m_Occlusion, nvrhi::ResourceStates::ShaderResource);
            return;
        }

        // The kernels address every image bindlessly, so states are transitioned by hand.
        SetState(commandBuffer, depth, nvrhi::ResourceStates::ShaderResource);
        SetState(commandBuffer, normals, nvrhi::ResourceStates::ShaderResource);

        // 1. View-space depth mips
        {
            struct PushConstants
            {
                uint32_t SourceIndex;
                uint32_t DestinationIndex;
                uint32_t Mode;
                uint32_t Padding;
                glm::uvec2 DestinationSize;
                glm::vec2 DepthToViewZ;
            };

            m_DepthPass->Bake();

            for (uint32_t mip = 0; mip < m_ViewDepth->GetMipLevels(); mip++)
            {
                const bool linearize = mip == 0;
                if (!linearize)
                    SetMipState(commandBuffer, m_ViewDepth, mip - 1, nvrhi::ResourceStates::ShaderResource);

                SetMipState(commandBuffer, m_ViewDepth, mip, nvrhi::ResourceStates::UnorderedAccess);

                const PushConstants pushConstants{
                    .SourceIndex = linearize ? depth->GetBindlessIndex()
                                             : m_ViewDepth->GetBindlessIndex(nvrhi::TextureSubresourceSet(mip - 1, 1, 0, 1)),
                    .DestinationIndex = m_ViewDepth->GetBindlessStorageIndex(mip),
                    .Mode = linearize ? s_ModeLinearize : s_ModeDownsample,
                    .DestinationSize = glm::uvec2(m_ViewDepth->GetMipWidth(mip), m_ViewDepth->GetMipHeight(mip)),
                    .DepthToViewZ = context.DepthToViewZ,
                };

                m_DepthPass->Dispatch(
                    commandBuffer, ComputePass::GetGroupCount(pushConstants.DestinationSize.x, s_GroupSize),
                    ComputePass::GetGroupCount(pushConstants.DestinationSize.y, s_GroupSize), 1, pushConstants
                );
            }

            SetState(commandBuffer, m_ViewDepth, nvrhi::ResourceStates::ShaderResource);
        }

        // 2. Horizon search
        {
            struct PushConstants
            {
                uint32_t DepthIndex;
                uint32_t NormalIndex;
                uint32_t OutputIndex;
                uint32_t SamplerIndex;
                float Radius;
                float FalloffFraction;
                float Power;
                float Intensity;
                uint32_t SliceCount;
                uint32_t StepCount;
                uint32_t FrameIndex;
                uint32_t DepthMipCount;
            } pushConstants{
                .DepthIndex = m_ViewDepth->GetBindlessIndex(),
                .NormalIndex = normals->GetBindlessIndex(),
                .OutputIndex = m_Occlusion->GetBindlessStorageIndex(),
                .SamplerIndex = context.PointClampSampler->GetBindlessIndex(),
                .Radius = m_Radius,
                .FalloffFraction = m_Falloff,
                .Power = m_Power,
                .Intensity = m_Intensity,
                .SliceCount = m_SliceCount,
                .StepCount = m_StepCount,
                .FrameIndex = context.FrameIndex,
                .DepthMipCount = m_ViewDepth->GetMipLevels(),
            };

            m_MainPass->SetInput(0, 1, context.FrameUB);
            m_MainPass->Bake();

            SetState(commandBuffer, m_Occlusion, nvrhi::ResourceStates::UnorderedAccess);

            m_MainPass->Dispatch(
                commandBuffer, ComputePass::GetGroupCount(m_Width, s_GroupSize), ComputePass::GetGroupCount(m_Height, s_GroupSize), 1,
                pushConstants
            );
        }

        // 3. Denoise: occlusion -> raw (horizontal), raw -> occlusion (vertical)
        {
            struct PushConstants
            {
                uint32_t SourceIndex;
                uint32_t DestinationIndex;
                uint32_t DepthIndex;
                uint32_t Vertical;
                glm::uvec2 Size;
                float DepthSharpness;
                float Padding;
            };

            m_DenoisePass->Bake();

            const std::array<std::pair<Ref<Image>, Ref<Image>>, 2> steps{
                std::pair{ m_Occlusion,    m_RawOcclusion },
                std::pair{ m_RawOcclusion, m_Occlusion    },
            };

            for (uint32_t vertical = 0; vertical < 2; vertical++)
            {
                const auto& [source, destination] = steps.at(vertical);
                SetState(commandBuffer, source, nvrhi::ResourceStates::ShaderResource);
                SetState(commandBuffer, destination, nvrhi::ResourceStates::UnorderedAccess);

                const PushConstants pushConstants{
                    .SourceIndex = source->GetBindlessIndex(),
                    .DestinationIndex = destination->GetBindlessStorageIndex(),
                    .DepthIndex = m_ViewDepth->GetBindlessIndex(nvrhi::TextureSubresourceSet(0, 1, 0, 1)),
                    .Vertical = vertical,
                    .Size = glm::uvec2(m_Width, m_Height),
                    .DepthSharpness = s_DenoiseDepthSharpness,
                };

                m_DenoisePass->Dispatch(
                    commandBuffer, ComputePass::GetGroupCount(m_Width, s_GroupSize), ComputePass::GetGroupCount(m_Height, s_GroupSize), 1,
                    pushConstants
                );
            }

            SetState(commandBuffer, m_Occlusion, nvrhi::ResourceStates::ShaderResource);
        }
    }
}
