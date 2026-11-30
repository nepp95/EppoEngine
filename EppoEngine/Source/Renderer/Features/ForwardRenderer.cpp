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
        m_TransmissionSource = CreateScopedPtr<ColorPyramid>("Transmission Source", width, height, s_MaxTransmissionMips);
    }

    auto ForwardRenderer::Resize(const uint32_t width, const uint32_t height) -> void
    {
        m_TransmissionSource->Resize(width, height);

        // The forward target is rebuilt around the resized scene color and depth on the next frame.
        m_TargetColor = nullptr;
        m_TargetDepth = nullptr;
    }

    auto ForwardRenderer::RegisterBindlessViews() const -> void
    {
        m_TransmissionSource->RegisterBindlessViews();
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
        const Ref<UniformBuffer>& shadowUB, const Ref<UniformBuffer>& environmentUB, const Ref<UniformBuffer>& fogUB,
        const Ref<Image>& fogVolume
    ) -> void
    {
        EP_PROFILE_FN("ForwardRenderer::Render");

        const ScopedGpuPass scope(context.CommandBuffer, "Forward");

        if (!drawList.HasTransparent())
            return;

        EnsureForwardTarget(sceneColor, depth);

        if (drawList.HasTransmission())
            m_TransmissionSource->Build(context, sceneColor);

        m_ForwardPass->SetInput(0, 1, context.FrameUB);
        m_ForwardPass->SetInput(0, 2, context.LightsUB);
        m_ForwardPass->SetInput(0, 3, shadowUB);
        m_ForwardPass->SetInput(0, 4, environmentUB);
        m_ForwardPass->SetInput(0, 5, fogUB);
        m_ForwardPass->SetInput(0, 0, drawList.GetInstanceTransformsBuffer());
        m_ForwardPass->SetInput(0, 1, drawList.GetDrawDataBuffer());
        m_ForwardPass->SetInput(0, 2, drawList.GetMaterialDataBuffer());
        m_ForwardPass->SetInput(0, 3, context.ExposureSB);
        m_ForwardPass->SetInput(0, 4, m_TransmissionSource->GetImage());
        m_ForwardPass->SetInput(0, 5, fogVolume);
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
}
