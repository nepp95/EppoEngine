#pragma once

#include "Renderer/Features/SceneRenderContext.h"

namespace Eppo
{
    struct VolumetricFogSettings;

    // Volumetric height fog (volumetricFogInject / volumetricFogIntegrate compute, volumetricFogApply):
    //   1. inject  - medium density and the light it scatters, per froxel of a camera-aligned grid
    //   2. integrate - accumulates in-scattering and transmittance along each froxel column
    //   3. apply   - composites the volume over the opaque scene and sky
    // The forward pass samples the same volume for transparent surfaces.
    class VolumetricFogRenderer
    {
    public:
        VolumetricFogRenderer(uint32_t width, uint32_t height, const Ref<Framebuffer>& sceneColor);

        auto Resize(uint32_t width, uint32_t height) -> void;
        auto Prepare(const VolumetricFogSettings& settings) -> void;
        auto Upload(const nvrhi::CommandListHandle& commandList) -> void;
        auto RegisterBindlessViews() const -> void;
        // Injects, integrates and applies the fog to the scene color. Does nothing while disabled.
        auto Render(
            const SceneRenderContext& context, const Ref<Image>& depth, const Ref<UniformBuffer>& shadowUB,
            const Ref<UniformBuffer>& environmentUB
        ) -> void;

        [[nodiscard]] auto IsEnabled() const -> bool { return m_FogData.Enabled != 0; }
        [[nodiscard]] auto GetFogBuffer() const -> const Ref<UniformBuffer>& { return m_FogUB; }
        [[nodiscard]] auto GetVolume() const -> const Ref<Image>& { return m_Integrated; }
        [[nodiscard]] auto GetPasses() const -> std::vector<Ref<ComputePass>> { return { m_InjectPass, m_IntegratePass }; }
        [[nodiscard]] auto GetApplyPass() const -> const Ref<RenderPass>& { return m_ApplyPass; }

        // FogData in volumetricFog.hlsli
        struct FogData
        {
            glm::vec3 Albedo;
            float Density;
            float HeightFalloff;
            float BaseHeight;
            float Anisotropy;
            float MaxDistance;
            glm::uvec3 GridSize;
            uint32_t Enabled;
        };
        static_assert(sizeof(FogData) == 48, "FogData must match its HLSL layout.");

    private:
        // Screen pixels per froxel and depth slices.
        static constexpr uint32_t s_FroxelTileSize = 16;
        static constexpr uint32_t s_SliceCount = 64;

        FogData m_FogData{};

        Ref<UniformBuffer> m_FogUB = nullptr;
        Ref<Image> m_Scattering = nullptr; // RGBA16F 3D: in-scattering, extinction
        Ref<Image> m_Integrated = nullptr; // RGBA16F 3D: accumulated in-scattering, transmittance

        Ref<ComputePass> m_InjectPass = nullptr;
        Ref<ComputePass> m_IntegratePass = nullptr;
        Ref<RenderPass> m_ApplyPass = nullptr;
    };
}
