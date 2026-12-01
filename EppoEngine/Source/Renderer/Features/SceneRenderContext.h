#pragma once

#include "Renderer/Buffer/StorageBuffer.h"
#include "Renderer/Buffer/UniformBuffer.h"
#include "Renderer/ComputePass.h"
#include "Renderer/RenderCommandBuffer.h"
#include "Renderer/RenderPass.h"
#include "Renderer/Sampler.h"

namespace Eppo
{
    class Image;
    class Shader;

    // Frame-wide resources shared by the scene render features. Owned and filled by SceneRenderer; features read
    // them while recording their passes.
    struct SceneRenderContext
    {
        Ref<RenderCommandBuffer> CommandBuffer = nullptr;
        uint32_t Width = 0;
        uint32_t Height = 0;
        float DeltaTime = 0.0f;
        uint32_t FrameIndex = 0;
        // Projection terms that linearize device depth: view depth = y / (depth + x) (zero-to-one perspective).
        glm::vec2 DepthToViewZ = glm::vec2(0.0f);

        Ref<UniformBuffer> FrameUB = nullptr; // FrameData (common.hlsli)
        Ref<UniformBuffer> LightsUB = nullptr; // LightData (lights.hlsli)
        Ref<StorageBuffer> ExposureSB = nullptr; // ExposureData (common.hlsli), written by PostProcessRenderer

        Ref<Sampler> LinearClampSampler = nullptr;
        Ref<Sampler> PointClampSampler = nullptr;
        Ref<Sampler> LinearWrapClampSampler = nullptr; // wraps U only (equirectangular longitude)
    };

    struct FullscreenPassSpecification
    {
        std::string Name;
        std::string ShaderName;
        uint32_t Width = 0;
        uint32_t Height = 0;
        std::vector<nvrhi::Format> Formats; // owned attachments; ignored when Framebuffer is set
        Ref<Framebuffer> Framebuffer = nullptr; // render into an existing framebuffer instead
        nvrhi::BlendState BlendState{};
        bool Clear = false;
        glm::vec4 ClearColor = glm::vec4(0.0f);
    };

    namespace RenderUtils
    {
        // A pass that draws one full-screen triangle with no vertex input.
        [[nodiscard]] auto CreateFullscreenPass(const FullscreenPassSpecification& specification) -> Ref<RenderPass>;
        [[nodiscard]] auto CreateComputePass(const std::string& name, const std::string& shaderName) -> Ref<ComputePass>;

        // Begins the pass, draws the full-screen triangle (once per instance) and ends the pass.
        auto DrawFullscreen(
            const Ref<RenderCommandBuffer>& commandBuffer, const Ref<RenderPass>& pass, const void* pushConstants = nullptr,
            uint32_t pushConstantsSize = 0, uint32_t instanceCount = 1
        ) -> void;

        template<typename T>
        auto DrawFullscreen(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<RenderPass>& pass, const T& pushConstants) -> void
        {
            DrawFullscreen(commandBuffer, pass, &pushConstants, sizeof(T));
        }

        auto TransitionToShaderResource(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<Image>& image) -> void;
    }

    // Brackets GPU work with a debug marker, a named timer query (shown in the Scene Renderer panel) and a profiler
    // zone. Zones do not nest; use one scope per top-level feature step.
    class ScopedGpuPass
    {
    public:
        ScopedGpuPass(const Ref<RenderCommandBuffer>& commandBuffer, const std::string& name);
        ~ScopedGpuPass();

        ScopedGpuPass(const ScopedGpuPass&) = delete;
        auto operator=(const ScopedGpuPass&) -> ScopedGpuPass& = delete;

    private:
        Ref<RenderCommandBuffer> m_CommandBuffer;
        std::string m_Name;
    };
}
