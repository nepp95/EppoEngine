#pragma once

#include "Renderer/Features/DrawList.h"
#include "Renderer/Features/SceneRenderContext.h"
#include "Renderer/Features/SceneRenderData.h"

namespace Eppo
{
    // Directional light cascaded shadow maps and point light cube shadow maps. Both are rendered in a single layered
    // draw per primitive (shadowDepth.hlsl); the lighting pass samples them through the ShadowData buffer.
    class ShadowRenderer
    {
    public:
        static constexpr uint32_t s_CascadeCount = 4;
        static constexpr uint32_t s_PointShadowFaceCount = s_MaxPointLights * 6;

        ShadowRenderer();

        // Fits the cascades to the camera frustum and the point light cube faces to their lights (CPU side).
        auto Prepare(const FrameData& frame, const LightData& lights, const DrawList& drawList) -> void;
        auto Upload(const nvrhi::CommandListHandle& commandList) -> void;
        auto Render(const SceneRenderContext& context, const DrawList& drawList, const LightData& lights) -> void;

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
            float Padding;
        };

        // ShadowData in lights.hlsli
        struct ShadowData
        {
            std::array<Cascade, s_CascadeCount> Cascades;
            uint32_t ShadowMapIndex;
            uint32_t ShadowSamplerIndex;
            float DepthBiasTexels;
            float NormalBiasTexels;
            float ShadowDistance;
            float DirectionalInvMapSize;
            float PointInvMapSize;
            uint32_t Padding0;
            std::array<glm::mat4, s_PointShadowFaceCount> PointLightViewProjections;
            uint32_t PointShadowMapIndex;
            uint32_t PointShadowSamplerIndex;
            uint32_t PointShadowLightCount;
            uint32_t Padding1;
        } m_ShadowData{};
        static_assert(sizeof(ShadowData) % 16 == 0);

        Ref<UniformBuffer> m_ShadowUB = nullptr;
        Ref<RenderPass> m_DirectionalPass = nullptr;
        Ref<RenderPass> m_PointPass = nullptr;
        Ref<Pipeline> m_DirectionalDoubleSidedPipeline = nullptr;
        Ref<Pipeline> m_PointDoubleSidedPipeline = nullptr;
        Ref<Sampler> m_ShadowSampler = nullptr;
    };
}
