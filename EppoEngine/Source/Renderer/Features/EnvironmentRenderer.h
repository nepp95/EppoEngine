#pragma once

#include "Asset/Asset.h"
#include "Renderer/Features/SceneRenderContext.h"

namespace Eppo
{
    struct EnvironmentSettings;

    // Owns the scene's sky and its image based lighting:
    //   environment cube - the sky (HDR skybox or procedural gradient) with a full mip chain
    //   irradiance cube  - cosine-convolved environment for diffuse light
    //   prefilter cube   - GGX-convolved environment, one roughness per mip, for specular light
    //   DFG LUT          - view-independent split-sum terms, baked once
    // The cubes are rebaked when the sky changes, recorded into the frame's command buffer.
    class EnvironmentRenderer
    {
    public:
        explicit EnvironmentRenderer(const Ref<Framebuffer>& sceneColor);

        // Decides on the main thread whether the sky must be rebaked this frame.
        auto Prepare(const EnvironmentSettings& settings) -> void;
        auto Upload(const nvrhi::CommandListHandle& commandList) -> void;
        // Records any pending bakes. Must run before the passes that read the environment.
        auto Bake(const SceneRenderContext& context) -> void;
        // Draws the sky into background pixels of the scene color target.
        auto RenderSky(const SceneRenderContext& context, const Ref<Image>& depth) -> void;

        [[nodiscard]] auto GetEnvironmentBuffer() const -> const Ref<UniformBuffer>& { return m_EnvironmentUB; }
        [[nodiscard]] auto GetSkyPass() const -> const Ref<RenderPass>& { return m_SkyPass; }
        [[nodiscard]] auto GetEnvironmentCube() const -> const Ref<Image>& { return m_EnvironmentCube; }

    private:
        struct SkySource
        {
            AssetHandle SkyboxHandle = 0;
            glm::vec3 ZenithColor{ 0.0f };
            glm::vec3 HorizonColor{ 0.0f };
            glm::vec3 GroundColor{ 0.0f };
            bool ClampSun = false;

            auto operator==(const SkySource&) const -> bool = default;
        };

        auto BakeDfgLut(const SceneRenderContext& context) const -> void;
        auto BakeSky(const SceneRenderContext& context) -> void;

    private:
        // EnvironmentData in environment.hlsli
        struct EnvironmentData
        {
            float Intensity;
            float PrefilterMaxMip;
            uint32_t EnvironmentCubeIndex;
            uint32_t IrradianceCubeIndex;
            uint32_t PrefilterCubeIndex;
            uint32_t DfgLutIndex;
            uint32_t SamplerIndex;
            uint32_t Padding;
        } m_EnvironmentData{};

        Ref<UniformBuffer> m_EnvironmentUB = nullptr;
        Ref<UniformBuffer> m_CubeFacesUB = nullptr;

        Ref<Image> m_EnvironmentCube = nullptr;
        Ref<Image> m_IrradianceCube = nullptr;
        Ref<Image> m_PrefilterCube = nullptr;
        Ref<Image> m_DfgLut = nullptr;

        Ref<RenderPass> m_DfgLutPass = nullptr;
        Ref<RenderPass> m_SkyToCubePass = nullptr;
        Ref<RenderPass> m_EnvironmentMipPass = nullptr;
        Ref<RenderPass> m_IrradiancePass = nullptr;
        Ref<RenderPass> m_PrefilterPass = nullptr;
        Ref<RenderPass> m_SkyPass = nullptr;

        bool m_DfgLutBaked = false;
        bool m_CubeFacesUploaded = false;
        std::optional<SkySource> m_BakedSky;
        std::optional<SkySource> m_PendingSky;
        Ref<Image> m_PendingSkybox = nullptr;
    };
}
