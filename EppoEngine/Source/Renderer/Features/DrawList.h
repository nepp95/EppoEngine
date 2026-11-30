#pragma once

#include "Renderer/Buffer/StorageBuffer.h"
#include "Renderer/Mesh.h"
#include "Renderer/RenderCommandBuffer.h"
#include "Renderer/RenderPass.h"

#include <functional>
#include <ranges>

namespace Eppo
{
    // The meshes submitted for a frame, grouped by asset so every mesh is drawn once with all of its instances.
    // Prepare() flattens them into the GPU buffers the geometry and shadow shaders index (scene.hlsli):
    //   instance transforms - one world matrix per instance
    //   draw data           - one entry per primitive: submesh transform, first instance, material
    //   material data       - one entry per primitive
    class DrawList
    {
    public:
        struct Command
        {
            Ref<Mesh> Mesh = nullptr;
            std::vector<glm::mat4> Transforms;
            uint32_t InstanceOffset = 0;
        };

        // Chooses the pipeline a primitive is drawn with, or nullptr to skip it.
        using PipelineSelector = std::function<nvrhi::IGraphicsPipeline*(const Material& material)>;
        // Sets the push constants for a primitive; receives its draw index.
        using PushConstantWriter = std::function<void(const nvrhi::CommandListHandle& commandList, uint32_t drawIndex)>;
        // Same, for transparent primitives drawn one instance at a time.
        using InstancePushConstantWriter =
            std::function<void(const nvrhi::CommandListHandle& commandList, uint32_t drawIndex, uint32_t instanceIndex)>;

    public:
        DrawList();

        auto Clear() -> void;
        auto Submit(AssetHandle meshHandle, const Ref<Mesh>& mesh, const glm::mat4& transform) -> void;

        // Builds the CPU side of the instance, draw and material buffers and sorts transparent primitives back to front
        // from the camera position. Call once per frame after all submits.
        auto Prepare(const glm::vec3& cameraPosition) -> void;
        // Copies the prepared data to the GPU. Call on the render thread before any pass draws.
        auto Upload(const nvrhi::CommandListHandle& commandList) const -> void;

        // Records one instanced draw per primitive of every command. The bound pass determines the target; this only
        // sets vertex/index buffers, pipelines and push constants. instanceMultiplier repeats each instance (layered
        // rendering, e.g. one copy per shadow cascade).
        auto Draw(
            const Ref<RenderCommandBuffer>& commandBuffer, PassStatistics& statistics, const PipelineSelector& selectPipeline,
            const PushConstantWriter& writePushConstants, uint32_t instanceMultiplier = 1
        ) const -> void;

        // Records one draw per instance of every transparent primitive (Material::IsTransparent), back to front.
        auto DrawTransparent(
            const Ref<RenderCommandBuffer>& commandBuffer, PassStatistics& statistics, const PipelineSelector& selectPipeline,
            const InstancePushConstantWriter& writePushConstants
        ) const -> void;

        [[nodiscard]] auto HasTransparent() const -> bool { return !m_TransparentDraws.empty(); }
        [[nodiscard]] auto HasTransmission() const -> bool { return m_HasTransmission; }

        [[nodiscard]] auto GetCommands() const -> const std::map<AssetHandle, Command>& { return m_Commands; }
        [[nodiscard]] auto IsEmpty() const -> bool { return m_Commands.empty(); }

        [[nodiscard]] auto GetInstanceTransformsBuffer() const -> const Ref<StorageBuffer>& { return m_InstanceTransformsSB; }
        [[nodiscard]] auto GetDrawDataBuffer() const -> const Ref<StorageBuffer>& { return m_DrawDataSB; }
        [[nodiscard]] auto GetMaterialDataBuffer() const -> const Ref<StorageBuffer>& { return m_MaterialDataSB; }

    private:
        struct DrawData
        {
            glm::mat4 Transform;
            uint32_t InstanceOffset;
            uint32_t MaterialIndex;
            uint32_t Padding[2];
        };

        struct MaterialTextureRef
        {
            int32_t ImageIndex;
            uint32_t SamplerIndex;
        };

        // Matches MaterialData in scene.hlsli.
        struct MaterialData
        {
            std::array<MaterialTextureRef, static_cast<size_t>(MaterialTextureSlot::Count)> Textures;
            glm::vec4 BaseColor;
            glm::vec3 Emissive;
            float Metallic;
            float Roughness;
            float NormalScale;
            float OcclusionStrength;
            float AlphaCutoff;
            glm::vec3 SpecularColor;
            float Specular;
            float Ior;
            float Clearcoat;
            float ClearcoatRoughness;
            uint32_t Flags;
            glm::vec3 SheenColor;
            float SheenRoughness;
            float Transmission;
            float Padding0[3];
        };
        static_assert(sizeof(MaterialData) == 208, "MaterialData must match its HLSL layout.");
        static_assert(sizeof(DrawData) == 80, "DrawData must match its HLSL layout.");

        [[nodiscard]] static auto PackMaterial(const Material& material) -> MaterialData;

    private:
        struct TransparentDraw
        {
            float DistanceSquared = 0.0f;
            const Submesh* Submesh = nullptr;
            const Primitive* Primitive = nullptr;
            uint32_t DrawIndex = 0;
            uint32_t InstanceIndex = 0;
        };

        std::map<AssetHandle, Command> m_Commands;
        std::vector<TransparentDraw> m_TransparentDraws;
        bool m_HasTransmission = false;

        std::vector<glm::mat4> m_InstanceTransforms;
        std::vector<DrawData> m_DrawData;
        std::vector<MaterialData> m_MaterialData;

        Ref<StorageBuffer> m_InstanceTransformsSB = nullptr;
        Ref<StorageBuffer> m_DrawDataSB = nullptr;
        Ref<StorageBuffer> m_MaterialDataSB = nullptr;
    };
}
