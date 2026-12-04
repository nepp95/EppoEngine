#pragma once

#include "Renderer/PassInputs.h"
#include "Renderer/RenderPass.h"

#include <nvrhi/nvrhi.h>

namespace Eppo
{
    class RenderCommandBuffer;
    class Shader;

    struct ComputePassSpecification
    {
        std::string Name;
        Ref<Shader> Shader = nullptr; // must define CSMain
    };

    // A compute kernel together with the resources it binds. Like RenderPass, inputs are set once and re-resolved
    // on Bake; Dispatch records the work into a command buffer.
    class ComputePass
    {
    public:
        explicit ComputePass(ComputePassSpecification spec);

        auto SetInput(
            uint32_t set, uint32_t binding, const Ref<Image>& image,
            const nvrhi::TextureSubresourceSet& subresources = nvrhi::AllSubresources
        ) -> void;
        auto SetInput(uint32_t set, uint32_t binding, const Ref<Sampler>& sampler) -> void;
        auto SetInput(uint32_t set, uint32_t binding, const Ref<StorageBuffer>& buffer) -> void;
        auto SetInput(uint32_t set, uint32_t binding, const Ref<UniformBuffer>& buffer) -> void;
        auto SetStorage(uint32_t set, uint32_t binding, const Ref<Image>& image, uint32_t mipLevel = 0) -> void;
        auto SetStorage(uint32_t set, uint32_t binding, const Ref<StorageBuffer>& buffer) -> void;

        auto Bake() -> void;

        // Records one dispatch. The push constant block, when given, must be exactly the size the shader declares.
        auto Dispatch(
            const Ref<RenderCommandBuffer>& commandBuffer, uint32_t groupsX, uint32_t groupsY = 1, uint32_t groupsZ = 1,
            const void* pushConstants = nullptr, uint32_t pushConstantsSize = 0
        ) -> void;

        template<typename T>
        auto Dispatch(
            const Ref<RenderCommandBuffer>& commandBuffer, const uint32_t groupsX, const uint32_t groupsY, const uint32_t groupsZ,
            const T& pushConstants
        ) -> void
        {
            Dispatch(commandBuffer, groupsX, groupsY, groupsZ, &pushConstants, sizeof(T));
        }

        [[nodiscard]] auto GetName() const -> const std::string& { return m_Specification.Name; }
        [[nodiscard]] auto GetShader() const -> const Ref<Shader>& { return m_Specification.Shader; }
        [[nodiscard]] auto GetPipeline() const -> nvrhi::ComputePipelineHandle { return m_Pipeline; }
        [[nodiscard]] auto GetStatistics() -> PassStatistics& { return m_Statistics; }
        [[nodiscard]] auto GetStatistics() const -> const PassStatistics& { return m_Statistics; }

        // Number of thread groups needed to cover `size` items with groups of `groupSize`.
        [[nodiscard]] static constexpr auto GetGroupCount(const uint32_t size, const uint32_t groupSize) -> uint32_t
        {
            return (size + groupSize - 1) / groupSize;
        }

    private:
        ComputePassSpecification m_Specification;
        nvrhi::ComputePipelineHandle m_Pipeline = nullptr;
        PassInputs m_Inputs;
        PassStatistics m_Statistics;
    };
}
