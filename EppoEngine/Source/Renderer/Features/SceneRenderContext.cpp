#include "pch.h"
#include "Renderer/Features/SceneRenderContext.h"

#include "Renderer/DeviceManager.h"
#include "Renderer/Framebuffer.h"
#include "Renderer/GpuProfiler.h"
#include "Renderer/Image.h"
#include "Renderer/Renderer.h"

namespace Eppo
{
    namespace RenderUtils
    {
        auto CreateFullscreenPass(const FullscreenPassSpecification& specification) -> Ref<RenderPass>
        {
            const auto& renderer = DeviceManager::Get()->GetRenderer();

            Ref<Framebuffer> framebuffer = specification.Framebuffer;
            const bool ownsFramebuffer = framebuffer == nullptr;
            if (ownsFramebuffer)
            {
                FramebufferSpecification framebufferSpec{
                    .Width = specification.Width,
                    .Height = specification.Height,
                    .DebugName = std::format("Framebuffer {}", specification.Name),
                };

                for (const nvrhi::Format format : specification.Formats)
                    framebufferSpec.Attachments.Attachments.emplace_back(format);

                framebuffer = CreateRef<Framebuffer>(framebufferSpec);
            }

            const PipelineSpecification pipelineSpec{
                .Shader = renderer->GetShader(specification.ShaderName),
                .CullMode = nvrhi::RasterCullMode::None,
                .BlendState = specification.BlendState,
            };

            return CreateRef<RenderPass>(RenderPassSpecification{
                .Name = specification.Name,
                .Pipeline = CreateRef<Pipeline>(pipelineSpec, framebuffer->GetFramebuffer()->getFramebufferInfo()),
                .Framebuffer = framebuffer,
                .OwnsFramebuffer = ownsFramebuffer,
                .ClearColorOnLoad = specification.Clear,
                .ClearColor = specification.ClearColor,
            });
        }

        auto CreateComputePass(const std::string& name, const std::string& shaderName) -> Ref<ComputePass>
        {
            return CreateRef<ComputePass>(ComputePassSpecification{
                .Name = name,
                .Shader = DeviceManager::Get()->GetRenderer()->GetShader(shaderName),
            });
        }

        auto DrawFullscreen(
            const Ref<RenderCommandBuffer>& commandBuffer, const Ref<RenderPass>& pass, const void* pushConstants,
            const uint32_t pushConstantsSize, const uint32_t instanceCount
        ) -> void
        {
            Renderer::BeginRenderPass(commandBuffer, pass);

            if (pushConstants)
                commandBuffer->GetCommandList()->setPushConstants(pushConstants, pushConstantsSize);

            const nvrhi::DrawArguments drawArgs{
                .vertexCount = 3,
                .instanceCount = instanceCount,
            };

            commandBuffer->GetCommandList()->draw(drawArgs);

            auto& statistics = pass->GetStatistics();
            statistics.DrawCalls++;
            statistics.Vertices += drawArgs.vertexCount * instanceCount;

            Renderer::EndRenderPass(commandBuffer);
        }

        auto TransitionToShaderResource(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<Image>& image) -> void
        {
            commandBuffer->GetCommandList()->setTextureState(
                image->GetTexture(), nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource
            );
        }
    }

    ScopedGpuPass::ScopedGpuPass(const Ref<RenderCommandBuffer>& commandBuffer, const std::string& name)
        : m_CommandBuffer(commandBuffer), m_Name(name)
    {
        EP_GPU_ZONE(m_CommandBuffer, m_Name.c_str())
        m_CommandBuffer->BeginTimerQuery(m_Name);
        m_CommandBuffer->BeginMarker(m_Name);
    }

    ScopedGpuPass::~ScopedGpuPass()
    {
        m_CommandBuffer->EndMarker();
        m_CommandBuffer->EndTimerQuery(m_Name);
        EP_GPU_ZONE_END()
    }
}
