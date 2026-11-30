#include "pch.h"
#include "Renderer/Features/ForwardRenderer.h"

#include "Renderer/DeviceManager.h"
#include "Renderer/Framebuffer.h"
#include "Renderer/Image.h"
#include "Renderer/Renderer.h"

namespace Eppo
{
    ForwardRenderer::ForwardRenderer(const uint32_t width, const uint32_t height)
    {
        Resize(width, height);
    }

    auto ForwardRenderer::Resize(const uint32_t width, const uint32_t height) -> void
    {
        m_TransmissionSource = Image::Create(
            ImageSpecification{
                .ImageFormat = nvrhi::Format::RGBA16_FLOAT,
                .Width = width,
                .Height = height,
                .MipLevels = glm::min(s_MaxTransmissionMips, Image::CalculateMipLevels(width, height)),
                .IsRenderTarget = true,
                .DebugName = "Image Transmission Source",
            }
        );

        m_TransmissionPass = RenderUtils::CreateFullscreenPass(
            FullscreenPassSpecification{
                .Name = "Transmission Source",
                .ShaderName = "downsample",
                .Framebuffer = CreateRef<Framebuffer>(FramebufferSpecification{
                    .Width = width,
                    .Height = height,
                    .Attachments = { FramebufferTextureSpecification(m_TransmissionSource) },
                    .DebugName = "Framebuffer Transmission Source",
                }),
            }
        );

        // The forward target is rebuilt around the resized scene color and depth on the next frame.
        m_TargetColor = nullptr;
        m_TargetDepth = nullptr;
    }

    auto ForwardRenderer::RegisterBindlessViews(const Ref<Image>& sceneColor) const -> void
    {
        static_cast<void>(sceneColor->GetBindlessIndex(nvrhi::TextureSubresourceSet(0, 1, 0, 1)));

        for (uint32_t mip = 0; mip < m_TransmissionSource->GetMipLevels(); mip++)
            static_cast<void>(m_TransmissionSource->GetBindlessIndex(nvrhi::TextureSubresourceSet(mip, 1, 0, 1)));
    }

    auto ForwardRenderer::EnsureForwardTarget(const Ref<Image>& sceneColor, const Ref<Image>& depth) -> void
    {
        if (m_ForwardPass && m_TargetColor == sceneColor && m_TargetDepth == depth)
            return;

        const auto framebuffer = CreateRef<Framebuffer>(FramebufferSpecification{
            .Width = sceneColor->GetWidth(),
            .Height = sceneColor->GetHeight(),
            .Attachments = { FramebufferTextureSpecification(sceneColor), FramebufferTextureSpecification(depth) },
            .DebugName = "Framebuffer Forward",
        });

        const auto framebufferInfo = framebuffer->GetFramebuffer()->getFramebufferInfo();

        // Premultiplied alpha: the shader scales its output by coverage.
        nvrhi::BlendState blendState{};
        auto& target = blendState.targets[0];
        target.blendEnable = true;
        target.srcBlend = nvrhi::BlendFactor::One;
        target.destBlend = nvrhi::BlendFactor::InvSrcAlpha;
        target.blendOp = nvrhi::BlendOp::Add;
        target.srcBlendAlpha = nvrhi::BlendFactor::One;
        target.destBlendAlpha = nvrhi::BlendFactor::InvSrcAlpha;
        target.blendOpAlpha = nvrhi::BlendOp::Add;

        // Depth-tested against the opaque scene but not written: transparent surfaces must not hide each other.
        PipelineSpecification pipelineSpec{
            .Shader = DeviceManager::Get()->GetRenderer()->GetShader("forward"),
            .CullMode = nvrhi::RasterCullMode::Front,
            .DepthTestEnable = true,
            .DepthWriteEnable = false,
            .DepthFunc = nvrhi::ComparisonFunc::LessOrEqual,
            .BlendState = blendState,
        };

        m_ForwardPass = CreateRef<RenderPass>(RenderPassSpecification{
            .Name = "Forward",
            .Pipeline = CreateRef<Pipeline>(pipelineSpec, framebufferInfo),
            .Framebuffer = framebuffer,
            .OwnsFramebuffer = false,
        });

        pipelineSpec.CullMode = nvrhi::RasterCullMode::None;
        m_DoubleSidedPipeline = CreateRef<Pipeline>(pipelineSpec, framebufferInfo);

        m_TargetColor = sceneColor;
        m_TargetDepth = depth;
    }

    auto ForwardRenderer::Render(
        const SceneRenderContext& context, const DrawList& drawList, const Ref<Image>& sceneColor, const Ref<Image>& depth,
        const Ref<UniformBuffer>& shadowUB, const Ref<UniformBuffer>& environmentUB
    ) -> void
    {
        EP_PROFILE_FN("ForwardRenderer::Render");

        const ScopedGpuPass scope(context.CommandBuffer, "Forward");

        if (!drawList.HasTransparent())
            return;

        EnsureForwardTarget(sceneColor, depth);

        if (drawList.HasTransmission())
            RenderTransmissionSource(context, sceneColor);

        m_ForwardPass->SetInput(0, 1, context.FrameUB);
        m_ForwardPass->SetInput(0, 2, context.LightsUB);
        m_ForwardPass->SetInput(0, 3, shadowUB);
        m_ForwardPass->SetInput(0, 4, environmentUB);
        m_ForwardPass->SetInput(0, 0, drawList.GetInstanceTransformsBuffer());
        m_ForwardPass->SetInput(0, 1, drawList.GetDrawDataBuffer());
        m_ForwardPass->SetInput(0, 2, drawList.GetMaterialDataBuffer());
        m_ForwardPass->SetInput(0, 3, context.ExposureSB);
        m_ForwardPass->SetInput(0, 4, m_TransmissionSource);
        m_ForwardPass->SetInput(0, 0, context.LinearClampSampler);
        m_ForwardPass->Bake();

        struct PushConstants
        {
            uint32_t DrawIndex;
            uint32_t InstanceIndex;
        };

        Renderer::BeginRenderPass(context.CommandBuffer, m_ForwardPass);

        drawList.DrawTransparent(
            context.CommandBuffer, m_ForwardPass->GetStatistics(),
            [this](const Material& material) -> nvrhi::IGraphicsPipeline*
            {
                return material.DoubleSided ? m_DoubleSidedPipeline->GetPipeline() : m_ForwardPass->GetPipeline()->GetPipeline();
            },
            [](const nvrhi::CommandListHandle& commandList, const uint32_t drawIndex, const uint32_t instanceIndex)
            {
                const PushConstants pushConstants{ .DrawIndex = drawIndex, .InstanceIndex = instanceIndex };
                commandList->setPushConstants(&pushConstants, sizeof(PushConstants));
            }
        );

        Renderer::EndRenderPass(context.CommandBuffer);
    }

    auto ForwardRenderer::RenderTransmissionSource(const SceneRenderContext& context, const Ref<Image>& sceneColor) -> void
    {
        struct PushConstants
        {
            uint32_t SourceIndex;
            uint32_t SamplerIndex;
        };

        const auto& commandList = context.CommandBuffer->GetCommandList();
        m_TransmissionPass->Bake();

        // Mip 0 copies the opaque scene; every further mip halves the previous one.
        for (uint32_t mip = 0; mip < m_TransmissionSource->GetMipLevels(); mip++)
        {
            const Ref<Image>& source = mip == 0 ? sceneColor : m_TransmissionSource;
            const nvrhi::TextureSubresourceSet sourceSubresource(mip == 0 ? 0 : mip - 1, 1, 0, 1);
            commandList->setTextureState(source->GetTexture(), sourceSubresource, nvrhi::ResourceStates::ShaderResource);

            m_TransmissionPass->SetSubresources(nvrhi::TextureSubresourceSet(mip, 1, 0, 1));

            const PushConstants pushConstants{
                .SourceIndex = source->GetBindlessIndex(sourceSubresource),
                .SamplerIndex = context.LinearClampSampler->GetBindlessIndex(),
            };

            RenderUtils::DrawFullscreen(context.CommandBuffer, m_TransmissionPass, pushConstants);
        }

        RenderUtils::TransitionToShaderResource(context.CommandBuffer, m_TransmissionSource);
    }
}
