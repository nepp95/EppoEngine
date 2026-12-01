#pragma once

#include "Renderer/Buffer/StorageBuffer.h"
#include "Renderer/Buffer/UniformBuffer.h"
#include "Renderer/Camera/EditorCamera.h"
#include "Renderer/Camera/SceneCamera.h"
#include "Renderer/Features/AmbientOcclusionRenderer.h"
#include "Renderer/Features/DrawList.h"
#include "Renderer/Features/EnvironmentRenderer.h"
#include "Renderer/Features/ForwardRenderer.h"
#include "Renderer/Features/PostProcessRenderer.h"
#include "Renderer/Features/ReflectionRenderer.h"
#include "Renderer/Features/SceneRenderContext.h"
#include "Renderer/Features/SceneRenderData.h"
#include "Renderer/Features/ShadowRenderer.h"
#include "Renderer/Features/TemporalAntiAliasingRenderer.h"
#include "Renderer/Features/VolumetricFogRenderer.h"
#include "Renderer/Mesh.h"
#include "Renderer/RenderCommandBuffer.h"
#include "Renderer/RenderPass.h"
#include "Scene/Entity.h"
#include "Scene/Scene.h"

#include <chrono>

namespace Eppo
{
    struct SceneRendererSpecification
    {
        uint32_t Width = 0;
        uint32_t Height = 0;
        bool EnableDebugRendering = false;
    };

    // Physically based deferred scene renderer. Per frame:
    //   environment bake (when the sky changed) -> shadow maps -> G-buffer -> contact shadows, ambient occlusion
    //   -> deferred lighting -> sky -> forward transparency -> exposure metering -> bloom -> tonemap -> debug wireframes
    // Lighting uses photometric units (lux, lumens, cd/m2) and is pre-exposed by the camera exposure, see
    // Includes/common.hlsli. The individual stages live in Renderer/Features.
    class SceneRenderer
    {
    public:
        explicit SceneRenderer(const Ref<Scene>& scene, const SceneRendererSpecification& specification);

        auto RenderGui() const -> void;

        auto BeginScene(const EditorCamera& camera) -> void;
        auto BeginScene(const SceneCamera& camera, const glm::mat4& transform) -> void;
        auto EndScene() -> void;

        [[nodiscard]] auto GetFinalImage() const -> const Ref<Image>&;

        auto SubmitMesh(AssetHandle meshHandle, const glm::mat4& transform) -> void;
        // illuminance in lux, angular diameter of the light source in degrees (the sun is ~0.53)
        auto SubmitDirectionalLight(const glm::vec3& direction, const glm::vec3& color, float illuminance, float angularDiameter = 0.53f)
            -> void;
        // luminous power in lumens, range in meters
        auto SubmitPointLight(const glm::vec3& position, const glm::vec3& color, float luminousPower, float range) -> void;

        auto Resize(uint32_t width, uint32_t height) -> void;

        auto SetDebugRenderingEnabled(const bool enabled) -> void { m_DebugRenderingEnabled = enabled; }
        [[nodiscard]] auto IsDebugRenderingEnabled() const -> bool { return m_DebugRenderingEnabled; }

        auto SetShowColliders(const bool enabled) -> void { m_ShowColliders = enabled; }
        [[nodiscard]] auto IsShowColliders() const -> bool { return m_ShowColliders; }

        auto SetShowWireframes(const bool enabled) -> void { m_ShowWireframes = enabled; }
        [[nodiscard]] auto IsShowWireframes() const -> bool { return m_ShowWireframes; }

        auto SetHighlightedEntity(const Entity entity) -> void { m_HighlightedEntity = entity; }

        // Keep the renderer's scene reference in sync with the editor's active scene.
        // m_Scene is set once at construction and goes stale across play/stop (the
        // editor swaps m_ActiveScene to a runtime copy); call this every frame.
        auto SetScene(const Ref<Scene>& scene) -> void { m_Scene = scene; }

    private:
        auto
        BeginSceneInternal(const glm::mat4& view, const glm::mat4& projection, const glm::vec3& position, float nearClip, float farClip)
            -> void;
        auto EnsureDebugMeshes() -> void;
        auto GatherWireframes() -> void;
        auto PrepareRenderData() -> void;

        // Render thread
        auto RecordFrame() -> void;
        auto UploadRenderData() -> void;
        auto GeometryPass() -> void;
        auto LightingPass() -> void;
        auto WireframePass() -> void;

    private:
        Ref<Scene> m_Scene = nullptr;
        SceneRenderContext m_Context;

        bool m_DebugRenderingEnabled = false;
        bool m_ShowColliders = false;
        bool m_ShowWireframes = false;
        Entity m_HighlightedEntity;

        std::chrono::steady_clock::time_point m_LastFrameTime;
        float m_Time = 0.0f;
        bool m_HasPreviousFrame = false;

        // Features
        ScopedPtr<ShadowRenderer> m_ShadowRenderer;
        ScopedPtr<AmbientOcclusionRenderer> m_AmbientOcclusionRenderer;
        ScopedPtr<EnvironmentRenderer> m_EnvironmentRenderer;
        ScopedPtr<ReflectionRenderer> m_ReflectionRenderer;
        ScopedPtr<VolumetricFogRenderer> m_VolumetricFogRenderer;
        ScopedPtr<ForwardRenderer> m_ForwardRenderer;
        ScopedPtr<TemporalAntiAliasingRenderer> m_TemporalAntiAliasingRenderer;
        ScopedPtr<PostProcessRenderer> m_PostProcessRenderer;

        // Passes owned directly
        Ref<RenderPass> m_GeometryPass = nullptr;
        Ref<Pipeline> m_GeometryDoubleSidedPipeline = nullptr;
        Ref<RenderPass> m_LightingPass = nullptr;
        Ref<RenderPass> m_WireframePass = nullptr;

        // Frame data
        FrameData m_FrameData{};
        LightData m_LightData{};
        std::vector<PointLightData> m_PointLights;
        DrawList m_DrawList;

        // Debug wireframes (colliders, light gizmos, selection bounds)
        struct WireframeCommand
        {
            Ref<Mesh> Mesh = nullptr;
            std::vector<glm::mat4> Transforms;
            uint32_t InstanceOffset = 0;
            glm::vec4 Color = glm::vec4(1.0f);
        };

        std::vector<WireframeCommand> m_WireframeCommands;
        std::vector<glm::mat4> m_WireframeTransforms;
        Ref<StorageBuffer> m_WireframeInstanceSB = nullptr;

        Ref<Mesh> m_BoxMesh = nullptr;
        Ref<Mesh> m_SphereMesh = nullptr;
        Ref<Mesh> m_CapsuleMesh = nullptr;
        Ref<Mesh> m_CylinderMesh = nullptr;
        Ref<Mesh> m_ConeMesh = nullptr;
    };
}
