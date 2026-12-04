#pragma once

#include "Renderer/Features/DrawList.h"
#include "Renderer/Features/SceneRenderContext.h"
#include "Renderer/Features/SceneRenderData.h"

namespace Eppo
{
    struct ShadowSettings;

    // Directional light cascaded shadow maps (PCSS-filtered), point light cube shadow maps and screen-space contact
    // shadows. The shadow maps are rendered in a single layered draw per primitive (shadowDepth.hlsl); the lighting pass
    // samples them through the ShadowData buffer.
    // Casters are culled on the CPU per layer (cascade or cube face): each draw only gets the (instance, layer) pairs
    // whose bounds overlap that layer's frustum, and the faces of point lights that cannot reach the view get none.
    class ShadowRenderer
    {
    public:
        static constexpr uint32_t s_CascadeCount = 4;
        static constexpr uint32_t s_PointShadowFaceCount = s_MaxPointLights * 6;

        ShadowRenderer(uint32_t width, uint32_t height);

        // Fits the cascades to the camera frustum and the point light cube faces to their lights, and culls the casters
        // of every layer (CPU side).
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
        // (instance, layer) pairs that survived culling in the last Prepare.
        [[nodiscard]] auto GetDirectionalCasterCount() const -> uint32_t { return m_DirectionalCasterCount; }
        [[nodiscard]] auto GetPointCasterCount() const -> uint32_t { return m_PointCasterCount; }

    private:
        auto FitCascades(const FrameData& frame, const glm::vec3& lightDirection, const DrawList& drawList) -> void;
        auto FitPointLightFaces(const LightData& lights) -> void;
        auto CullCasters(const FrameData& frame, const LightData& lights, const DrawList& drawList) -> void;

        struct InstanceRange
        {
            uint32_t Offset = 0; // into m_CasterInstances
            uint32_t Count = 0;
        };

        auto RenderLayered(
            const SceneRenderContext& context, const DrawList& drawList, const Ref<RenderPass>& pass,
            const Ref<Pipeline>& doubleSidedPipeline, uint32_t shadowType, const std::vector<InstanceRange>& ranges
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

        bool m_HasCascades = false;
        uint32_t m_DirectionalCasterCount = 0;
        uint32_t m_PointCasterCount = 0;

        // Visible (instance, layer) pairs, packed as (object instance << 8) | layer, and each draw's range of them.
        std::vector<uint32_t> m_CasterInstances;
        std::vector<InstanceRange> m_DirectionalRanges;
        std::vector<InstanceRange> m_PointRanges;

        Ref<UniformBuffer> m_ShadowUB = nullptr;
        Ref<StorageBuffer> m_CasterInstancesSB = nullptr;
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
