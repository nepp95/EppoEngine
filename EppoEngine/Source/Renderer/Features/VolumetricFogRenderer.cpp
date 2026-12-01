#include "pch.h"
#include "Renderer/Features/VolumetricFogRenderer.h"

#include "Renderer/Image.h"
#include "Scene/Scene.h"

namespace Eppo
{
    namespace
    {
        constexpr uint32_t s_InjectGroupSize = 4;
        constexpr uint32_t s_IntegrateGroupSize = 8;

        auto SetState(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<Image>& image, const nvrhi::ResourceStates state) -> void
        {
            commandBuffer->GetCommandList()->setTextureState(image->GetTexture(), nvrhi::AllSubresources, state);
        }
    }

    VolumetricFogRenderer::VolumetricFogRenderer(const uint32_t width, const uint32_t height, const Ref<Framebuffer>& sceneColor)
    {
        m_InjectPass = RenderUtils::CreateComputePass("Fog Inject", "volumetricFogInject");
        m_IntegratePass = RenderUtils::CreateComputePass("Fog Integrate", "volumetricFogIntegrate");

        // color * transmittance + in-scattering
        nvrhi::BlendState blendState{};
        auto& target = blendState.targets[0];
        target.blendEnable = true;
        target.srcBlend = nvrhi::BlendFactor::One;
        target.destBlend = nvrhi::BlendFactor::SrcAlpha;
        target.blendOp = nvrhi::BlendOp::Add;
        target.srcBlendAlpha = nvrhi::BlendFactor::Zero;
        target.destBlendAlpha = nvrhi::BlendFactor::One;
        target.blendOpAlpha = nvrhi::BlendOp::Add;

        m_ApplyPass = RenderUtils::CreateFullscreenPass(
            FullscreenPassSpecification{
                .Name = "Fog Apply",
                .ShaderName = "volumetricFogApply",
                .Framebuffer = sceneColor,
                .BlendState = blendState,
            }
        );

        m_FogUB = CreateRef<UniformBuffer>(sizeof(FogData), "UniformBuffer Fog");
        Resize(width, height);
    }

    auto VolumetricFogRenderer::Resize(const uint32_t width, const uint32_t height) -> void
    {
        m_FogData.GridSize = glm::uvec3(
            ComputePass::GetGroupCount(width, s_FroxelTileSize), ComputePass::GetGroupCount(height, s_FroxelTileSize), s_SliceCount
        );

        ImageSpecification spec{
            .ImageFormat = nvrhi::Format::RGBA16_FLOAT,
            .Width = m_FogData.GridSize.x,
            .Height = m_FogData.GridSize.y,
            .Depth = m_FogData.GridSize.z,
            .IsStorage = true,
            .DebugName = "Image Fog Scattering",
        };

        m_Scattering = Image::Create(spec);

        spec.DebugName = "Image Fog Volume";
        m_Integrated = Image::Create(spec);
    }

    auto VolumetricFogRenderer::Prepare(const VolumetricFogSettings& settings) -> void
    {
        m_FogData.Albedo = glm::clamp(settings.Albedo, glm::vec3(0.0f), glm::vec3(1.0f));
        m_FogData.Density = glm::max(settings.Density, 0.0f);
        m_FogData.HeightFalloff = glm::max(settings.HeightFalloff, 0.0f);
        m_FogData.BaseHeight = settings.BaseHeight;
        m_FogData.Anisotropy = glm::clamp(settings.Anisotropy, -0.95f, 0.95f);
        m_FogData.MaxDistance = glm::max(settings.MaxDistance, 1.0f);
        m_FogData.Enabled = settings.Enabled && settings.Density > 0.0f ? 1u : 0u;
    }

    auto VolumetricFogRenderer::Upload(const nvrhi::CommandListHandle& commandList) -> void
    {
        m_FogUB->SetData(commandList, &m_FogData, sizeof(FogData));
    }

    auto VolumetricFogRenderer::RegisterBindlessViews() const -> void
    {
        static_cast<void>(m_Scattering->GetBindlessIndex());
        static_cast<void>(m_Scattering->GetBindlessStorageIndex());
        static_cast<void>(m_Integrated->GetBindlessStorageIndex());
    }

    auto VolumetricFogRenderer::Render(
        const SceneRenderContext& context, const Ref<Image>& depth, const Ref<UniformBuffer>& shadowUB,
        const Ref<UniformBuffer>& environmentUB
    ) -> void
    {
        EP_PROFILE_FN("VolumetricFogRenderer::Render");

        if (!IsEnabled())
            return;

        const auto& commandBuffer = context.CommandBuffer;
        const ScopedGpuPass scope(commandBuffer, "Volumetric Fog");
        const glm::uvec3 grid = m_FogData.GridSize;

        // 1. Inject
        {
            struct PushConstants
            {
                uint32_t OutputIndex;
            } pushConstants{ .OutputIndex = m_Scattering->GetBindlessStorageIndex() };

            m_InjectPass->SetInput(0, 1, context.FrameUB);
            m_InjectPass->SetInput(0, 2, context.LightsUB);
            m_InjectPass->SetInput(0, 3, shadowUB);
            m_InjectPass->SetInput(0, 4, environmentUB);
            m_InjectPass->SetInput(0, 5, m_FogUB);
            m_InjectPass->SetInput(0, 0, context.ExposureSB);
            m_InjectPass->Bake();

            SetState(commandBuffer, m_Scattering, nvrhi::ResourceStates::UnorderedAccess);

            m_InjectPass->Dispatch(
                commandBuffer, ComputePass::GetGroupCount(grid.x, s_InjectGroupSize), ComputePass::GetGroupCount(grid.y, s_InjectGroupSize),
                ComputePass::GetGroupCount(grid.z, s_InjectGroupSize), pushConstants
            );
        }

        // 2. Integrate
        {
            struct PushConstants
            {
                uint32_t InputIndex;
                uint32_t OutputIndex;
            } pushConstants{
                .InputIndex = m_Scattering->GetBindlessIndex(),
                .OutputIndex = m_Integrated->GetBindlessStorageIndex(),
            };

            m_IntegratePass->SetInput(0, 1, m_FogUB);
            m_IntegratePass->Bake();

            SetState(commandBuffer, m_Scattering, nvrhi::ResourceStates::ShaderResource);
            SetState(commandBuffer, m_Integrated, nvrhi::ResourceStates::UnorderedAccess);

            m_IntegratePass->Dispatch(
                commandBuffer, ComputePass::GetGroupCount(grid.x, s_IntegrateGroupSize),
                ComputePass::GetGroupCount(grid.y, s_IntegrateGroupSize), 1, pushConstants
            );

            SetState(commandBuffer, m_Integrated, nvrhi::ResourceStates::ShaderResource);
        }

        // 3. Apply
        RenderUtils::TransitionToShaderResource(commandBuffer, depth);
        m_ApplyPass->SetInput(0, 1, context.FrameUB);
        m_ApplyPass->SetInput(0, 2, m_FogUB);
        m_ApplyPass->SetInput(0, 0, depth);
        m_ApplyPass->SetInput(0, 1, m_Integrated);
        m_ApplyPass->SetInput(0, 0, context.LinearClampSampler);
        m_ApplyPass->Bake();
        RenderUtils::DrawFullscreen(commandBuffer, m_ApplyPass);
    }
}
