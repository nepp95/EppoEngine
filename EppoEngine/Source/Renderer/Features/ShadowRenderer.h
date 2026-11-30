#pragma once

#include "Renderer/Features/DrawList.h"
#include "Renderer/Features/SceneRenderContext.h"
#include "Renderer/Features/SceneRenderData.h"

namespace Eppo
{
    struct ShadowSettings;

    // Directional light cascaded shadow maps (PCSS-filtered), point light cube shadow maps and screen-space contact
    // shadows. Both are rendered in a single layered
    // draw per primitive (shadowDepth.hlsl); the lighting pass samples them through the ShadowData buffer.
    class ShadowRenderer
    {
    public:
        static constexpr uint32_t s_CascadeCount = 4;
        static constexpr uint32_t s_PointShadowFaceCount = s_MaxPointLights * 6;

        ShadowRenderer(uint32_t width, uint32_t height);

        // Fits the cascades to the camera frustum and the point light cube faces to their lights (CPU side).
        auto Prepare(const FrameData& frame, const LightData& lights, const DrawList& drawList, const ShadowSettings& settings) -> void;
        auto Upload(const nvrhi::CommandListHandle& commandList) -> void;
        auto Render(const SceneRenderContext& context, const DrawList& drawList, const LightData& lights) -> void;
        // Screen-space contact shadows from the G-buffer depth; run after the geometry pass.
        auto RenderContactShadows(const SceneRenderContext& context, const Ref<Image>& depth) -> void;

        auto Resize(uint32_t width, uint32_t height) -> void;
        auto RegisterBindlessViews(const Ref<Image>& depth) const -> void;

        [[nodiscard]] auto GetContactShadows() const -> const Ref<Image>& { return m_ContactShadows; }
        [[nodiscard]] auto GetContactShadowPass() const -> const Ref<ComputePass>& { return m_ContactShadowPass; }

        [[nodiscard]] auto GetShadowBuffer() const -> const Ref<UniformBuffer>& { return m_ShadowUB; }
        [[nodiscard]] auto GetDirectionalPass() const -> const Ref<RenderPass>& { return m_DirectionalPass; }
        [[nodiscard]] auto GetPointPass() const -> const Ref<RenderPass>& { return m_PointPass; }

    private:
        auto FitCascades(const FrameData& frame, const glm::vec3& lightDirection, const DrawList& drawList) -> void;
        auto FitPointLightFaces(const LightData& lights) -> void;
        auto RenderLayered(
            const SceneRenderContext& context, const DrawList& drawList, const Ref<RenderPass>& pass,
            const Ref<Pipeline>& doubleSidedPipeline, uint32_t shadowType, uint32_t layerCount
        ) const -> void;

    private:
        struct Cascade
        {
            glm::mat4 LightViewProjection;
            float SplitDistance; // view-space far depth of this cascade
            float WorldUnitsPerTexel;
            float TransitionStart;
            float DepthRange; // world-space depth covered by the cascade's [0, 1] depth range
        };

        // ShadowData in lights.hlsli
        struct ShadowData
        {
            std::array<Cascade, s_CascadeCount> Cascades;
            uint32_t ShadowMapIndex;
            uint32_t PointSamplerIndex;
            uint32_t ComparisonSamplerIndex;
            float DepthBiasTexels;
            float NormalBiasTexels;
            float ShadowDistance;
            float DirectionalInvMapSize;
            float PointInvMapSize;
            float SunTanAngularRadius;
            float MaxPenumbraTexels;
            uint32_t Padding0[2];
            std::array<glm::mat4, s_PointShadowFaceCount> PointLightViewProjections;
            uint32_t PointShadowMapIndex;
            uint32_t PointShadowLightCount;
            uint32_t Padding1[2];
        } m_ShadowData{};
        static_assert(sizeof(ShadowData) % 16 == 0);

        Ref<UniformBuffer> m_ShadowUB = nullptr;
        Ref<RenderPass> m_DirectionalPass = nullptr;
        Ref<RenderPass> m_PointPass = nullptr;
        Ref<Pipeline> m_DirectionalDoubleSidedPipeline = nullptr;
        Ref<Pipeline> m_PointDoubleSidedPipeline = nullptr;
        Ref<Sampler> m_PointSampler = nullptr;
        Ref<Sampler> m_ComparisonSampler = nullptr;

        bool m_ContactShadowsEnabled = true;
        float m_ContactShadowLength = 0.3f;
        Ref<Image> m_ContactShadows = nullptr; // R16F light visibility
        Ref<ComputePass> m_ContactShadowPass = nullptr;
    };
}
