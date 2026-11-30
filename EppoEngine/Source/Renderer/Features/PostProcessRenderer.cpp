#include "pch.h"
#include "Renderer/Features/PostProcessRenderer.h"

#include "Renderer/Features/SceneRenderData.h"
#include "Renderer/Framebuffer.h"
#include "Renderer/Image.h"
#include "Scene/Scene.h"

namespace Eppo
{
    PostProcessRenderer::PostProcessRenderer(const uint32_t width, const uint32_t height)
    {
        EP_PROFILE_FN("PostProcessRenderer::PostProcessRenderer");

        // Exposure
        m_HistogramSB =
            CreateRef<StorageBuffer>(sizeof(uint32_t), sizeof(uint32_t) * s_HistogramBinCount, "StorageBuffer Luminance Histogram", true);
        const std::array<uint32_t, s_HistogramBinCount> zeroes{};
        m_HistogramSB->SetData(zeroes.data(), sizeof(zeroes));

        m_HistogramPass = RenderUtils::CreateComputePass("Exposure Histogram", "exposureHistogram");
        m_AdaptPass = RenderUtils::CreateComputePass("Exposure Adapt", "exposureAdapt");

        // Bloom
        m_BloomPyramid = CreateRef<Framebuffer>(FramebufferSpecification{
            .Width = glm::max(1u, width / 2u),
            .Height = glm::max(1u, height / 2u),
            .Attachments = { { nvrhi::Format::RGBA16_FLOAT, s_MaxBloomMipLevels } },
            .DebugName = "Framebuffer Bloom Pyramid",
        });

        m_BloomMipLevels = glm::min(s_MaxBloomMipLevels, m_BloomPyramid->GetFinalImage()->GetMipLevels());

        m_BloomDownSamplePass = RenderUtils::CreateFullscreenPass(
            FullscreenPassSpecification{
                .Name = "Bloom Downsample",
                .ShaderName = "bloomDownSample",
                .Framebuffer = m_BloomPyramid,
            }
        );

        // Upsampling accumulates each level onto the next larger one.
        nvrhi::BlendState additive{};
        auto& target = additive.targets[0];
        target.blendEnable = true;
        target.srcBlend = nvrhi::BlendFactor::One;
        target.destBlend = nvrhi::BlendFactor::One;
        target.blendOp = nvrhi::BlendOp::Add;
        target.srcBlendAlpha = nvrhi::BlendFactor::One;
        target.destBlendAlpha = nvrhi::BlendFactor::One;
        target.blendOpAlpha = nvrhi::BlendOp::Add;

        m_BloomUpSamplePass = RenderUtils::CreateFullscreenPass(
            FullscreenPassSpecification{
                .Name = "Bloom Upsample",
                .ShaderName = "bloomUpSample",
                .Framebuffer = m_BloomPyramid,
                .BlendState = additive,
            }
        );

        // Tonemap
        m_TonemapPass = RenderUtils::CreateFullscreenPass(
            FullscreenPassSpecification{
                .Name = "Tonemap",
                .ShaderName = "tonemap",
                .Width = width,
                .Height = height,
                .Formats = { nvrhi::Format::RGBA8_UNORM },
            }
        );
    }

    auto PostProcessRenderer::Resize(const uint32_t width, const uint32_t height) -> void
    {
        m_BloomPyramid->Resize(glm::max(1u, width / 2u), glm::max(1u, height / 2u));
        m_BloomMipLevels = glm::min(s_MaxBloomMipLevels, m_BloomPyramid->GetFinalImage()->GetMipLevels());
        m_TonemapPass->Resize(width, height);
    }

    auto PostProcessRenderer::Prepare(const ExposureSettings& exposure, const BloomSettings& bloom, const TonemapSettings& tonemap) -> void
    {
        const uint32_t mode = exposure.Mode == ExposureMode::Automatic ? 1u : 0u;
        if (mode != m_ExposureConstants.Mode)
            m_ResetExposure = true;

        m_ExposureConstants = ExposurePushConstants{
            .Mode = mode,
            .ManualEV100 = exposure.EV100,
            .Compensation = exposure.Compensation,
            .MinEV100 = glm::min(exposure.MinEV100, exposure.MaxEV100),
            .MaxEV100 = glm::max(exposure.MinEV100, exposure.MaxEV100),
            .MinLogLuminance = s_MinLogLuminance,
            .LogLuminanceRange = s_MaxLogLuminance - s_MinLogLuminance,
            .AdaptationSpeedUp = exposure.AdaptationSpeedUp,
            .AdaptationSpeedDown = exposure.AdaptationSpeedDown,
            // Meter between the 50th and 95th percentile: dark corners and the brightest highlights (sun, lamps)
            // should not pull the exposure around.
            .LowPercentile = 0.5f,
            .HighPercentile = 0.95f,
        };

        m_BloomIntensity = bloom.Intensity;
        m_BloomRadius = bloom.Radius;
        m_Tonemapper = static_cast<uint32_t>(tonemap.Operator);
    }

    auto PostProcessRenderer::RegisterBindlessViews(const Ref<Image>& sceneColor, const Ref<Image>& emissive) const -> void
    {
        static_cast<void>(sceneColor->GetBindlessIndex(nvrhi::TextureSubresourceSet(0, 1, 0, 1)));
        static_cast<void>(emissive->GetBindlessIndex());

        const auto& pyramid = m_BloomPyramid->GetFinalImage();

        for (uint32_t mip = 0; mip < m_BloomMipLevels; mip++)
            static_cast<void>(pyramid->GetBindlessIndex(nvrhi::TextureSubresourceSet(mip, 1, 0, 1)));
    }

    auto PostProcessRenderer::RenderExposure(const SceneRenderContext& context, const Ref<Image>& sceneColor, const Ref<Image>& emissive)
        -> void
    {
        EP_PROFILE_FN("PostProcessRenderer::RenderExposure");

        const ScopedGpuPass scope(context.CommandBuffer, "Exposure");

        RenderUtils::TransitionToShaderResource(context.CommandBuffer, sceneColor);
        RenderUtils::TransitionToShaderResource(context.CommandBuffer, emissive);

        struct HistogramPushConstants
        {
            uint32_t SourceIndex;
            uint32_t EmissiveIndex;
            uint32_t Width;
            uint32_t Height;
            float MinLogLuminance;
            float InverseLogLuminanceRange;
        } histogramConstants{
            .SourceIndex = sceneColor->GetBindlessIndex(nvrhi::TextureSubresourceSet(0, 1, 0, 1)),
            .EmissiveIndex = emissive->GetBindlessIndex(),
            .Width = context.Width,
            .Height = context.Height,
            .MinLogLuminance = s_MinLogLuminance,
            .InverseLogLuminanceRange = 1.0f / (s_MaxLogLuminance - s_MinLogLuminance),
        };

        m_HistogramPass->SetInput(0, 0, context.ExposureSB);
        m_HistogramPass->SetStorage(0, 0, m_HistogramSB);
        m_HistogramPass->Bake();

        m_HistogramPass->Dispatch(
            context.CommandBuffer, ComputePass::GetGroupCount(context.Width, 16), ComputePass::GetGroupCount(context.Height, 16), 1,
            histogramConstants
        );

        m_ExposureConstants.DeltaTime = context.DeltaTime;
        m_ExposureConstants.Reset = m_ResetExposure ? 1u : 0u;
        m_ResetExposure = false;

        m_AdaptPass->SetStorage(0, 0, m_HistogramSB);
        m_AdaptPass->SetStorage(0, 1, context.ExposureSB);
        m_AdaptPass->Bake();
        m_AdaptPass->Dispatch(context.CommandBuffer, 1, 1, 1, m_ExposureConstants);
    }

    auto PostProcessRenderer::RenderBloom(const SceneRenderContext& context, const Ref<Image>& sceneColor) -> void
    {
        EP_PROFILE_FN("PostProcessRenderer::RenderBloom");

        struct PushConstants
        {
            glm::vec4 Params;
            glm::uvec4 Indices;
        };

        const auto& commandList = context.CommandBuffer->GetCommandList();
        const auto& pyramid = m_BloomPyramid->GetFinalImage();
        const uint32_t samplerIndex = context.LinearClampSampler->GetBindlessIndex();

        m_BloomDownSamplePass->Bake();
        m_BloomUpSamplePass->Bake();

        {
            const ScopedGpuPass scope(context.CommandBuffer, m_BloomDownSamplePass->GetName());

            // Params: inverse source size; Indices: source image, sampler, first downsample (Karis average)
            for (uint32_t destination = 0; destination < m_BloomMipLevels; destination++)
            {
                const bool first = destination == 0;
                const Ref<Image>& source = first ? sceneColor : pyramid;
                const uint32_t sourceMip = first ? 0u : destination - 1u;
                const nvrhi::TextureSubresourceSet sourceSubresource(sourceMip, 1, 0, 1);

                commandList->setTextureState(source->GetTexture(), sourceSubresource, nvrhi::ResourceStates::ShaderResource);
                m_BloomDownSamplePass->SetSubresources(nvrhi::TextureSubresourceSet(destination, 1, 0, 1));

                const PushConstants pushConstants{
                    .Params = glm::vec4(
                        1.0f / static_cast<float>(source->GetMipWidth(sourceMip)),
                        1.0f / static_cast<float>(source->GetMipHeight(sourceMip)), 0.0f, 0.0f
                    ),
                    .Indices = glm::uvec4(source->GetBindlessIndex(sourceSubresource), samplerIndex, first ? 1u : 0u, 0u),
                };

                RenderUtils::DrawFullscreen(context.CommandBuffer, m_BloomDownSamplePass, pushConstants);
            }
        }

        {
            const ScopedGpuPass scope(context.CommandBuffer, m_BloomUpSamplePass->GetName());

            // Params: inverse source size, radius; Indices: source image, sampler
            for (uint32_t sourceMip = m_BloomMipLevels - 1; sourceMip > 0; sourceMip--)
            {
                const nvrhi::TextureSubresourceSet sourceSubresource(sourceMip, 1, 0, 1);
                commandList->setTextureState(pyramid->GetTexture(), sourceSubresource, nvrhi::ResourceStates::ShaderResource);
                m_BloomUpSamplePass->SetSubresources(nvrhi::TextureSubresourceSet(sourceMip - 1, 1, 0, 1));

                const PushConstants pushConstants{
                    .Params = glm::vec4(
                        1.0f / static_cast<float>(pyramid->GetMipWidth(sourceMip)),
                        1.0f / static_cast<float>(pyramid->GetMipHeight(sourceMip)), m_BloomRadius, 0.0f
                    ),
                    .Indices = glm::uvec4(pyramid->GetBindlessIndex(sourceSubresource), samplerIndex, 0u, 0u),
                };

                RenderUtils::DrawFullscreen(context.CommandBuffer, m_BloomUpSamplePass, pushConstants);
            }
        }

        RenderUtils::TransitionToShaderResource(context.CommandBuffer, pyramid);
    }

    auto PostProcessRenderer::RenderTonemap(const SceneRenderContext& context, const Ref<Image>& sceneColor) -> void
    {
        EP_PROFILE_FN("PostProcessRenderer::RenderTonemap");

        struct PushConstants
        {
            float BloomIntensity;
            float BloomNormalization;
            uint32_t Tonemapper;
            uint32_t FrameIndex;
        } pushConstants{
            .BloomIntensity = m_BloomIntensity,
            .BloomNormalization = 1.0f / static_cast<float>(glm::max(m_BloomMipLevels, 1u)),
            .Tonemapper = m_Tonemapper,
            .FrameIndex = context.FrameIndex,
        };

        m_TonemapPass->SetInput(0, 0, sceneColor);
        m_TonemapPass->SetInput(0, 1, m_BloomPyramid->GetFinalImage());
        m_TonemapPass->SetInput(0, 0, context.LinearClampSampler);
        m_TonemapPass->Bake();

        const ScopedGpuPass scope(context.CommandBuffer, m_TonemapPass->GetName());
        RenderUtils::DrawFullscreen(context.CommandBuffer, m_TonemapPass, pushConstants);
    }

    auto PostProcessRenderer::GetFinalImage() const -> const Ref<Image>&
    {
        return m_TonemapPass->GetFramebuffer()->GetFinalImage();
    }
}
