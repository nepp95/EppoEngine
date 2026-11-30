#include "pch.h"
#include "Renderer/ComputePass.h"

#include "Renderer/DeviceManager.h"
#include "Renderer/RenderCommandBuffer.h"
#include "Renderer/Shader.h"

namespace Eppo
{
    ComputePass::ComputePass(ComputePassSpecification spec)
        : m_Specification(std::move(spec))
    {
        const auto& shader = m_Specification.Shader;
        EP_ASSERT(shader && shader->IsCompute(), "A compute pass needs a compute shader.");

        nvrhi::ComputePipelineDesc desc{};
        desc.CS = shader->GetShaderHandle(nvrhi::ShaderType::Compute);

        uint32_t expectedSet = 0;

        for (const auto& [set, layout] : shader->GetBindingLayouts())
        {
            EP_ASSERT(set == expectedSet);
            ++expectedSet;

            if (layout)
                desc.addBindingLayout(layout);
        }

        m_Pipeline = DeviceManager::Get()->GetDevice()->createComputePipeline(desc);
        EP_ASSERT(m_Pipeline);
    }

    auto ComputePass::SetInput(
        const uint32_t set, const uint32_t binding, const Ref<Image>& image, const nvrhi::TextureSubresourceSet& subresources
    ) -> void
    {
        m_Inputs.Set(set, binding, image, subresources);
    }

    auto ComputePass::SetInput(const uint32_t set, const uint32_t binding, const Ref<Sampler>& sampler) -> void
    {
        m_Inputs.Set(set, binding, sampler);
    }

    auto ComputePass::SetInput(const uint32_t set, const uint32_t binding, const Ref<StorageBuffer>& buffer) -> void
    {
        m_Inputs.Set(set, binding, buffer);
    }

    auto ComputePass::SetInput(const uint32_t set, const uint32_t binding, const Ref<UniformBuffer>& buffer) -> void
    {
        m_Inputs.Set(set, binding, buffer);
    }

    auto ComputePass::SetStorage(const uint32_t set, const uint32_t binding, const Ref<Image>& image, const uint32_t mipLevel) -> void
    {
        m_Inputs.SetStorage(set, binding, image, mipLevel);
    }

    auto ComputePass::SetStorage(const uint32_t set, const uint32_t binding, const Ref<StorageBuffer>& buffer) -> void
    {
        m_Inputs.SetStorage(set, binding, buffer);
    }

    auto ComputePass::Bake() -> void
    {
        m_Inputs.Bake(m_Specification.Shader, m_Specification.Name);
    }

    auto ComputePass::Dispatch(
        const Ref<RenderCommandBuffer>& commandBuffer, const uint32_t groupsX, const uint32_t groupsY, const uint32_t groupsZ,
        const void* pushConstants, const uint32_t pushConstantsSize
    ) -> void
    {
        const auto& cmdList = commandBuffer->GetCommandList();

        nvrhi::ComputeState state{};
        state.pipeline = m_Pipeline;
        state.bindings = m_Inputs.GetBindingSets();
        EP_ASSERT(state.bindings.size() == m_Pipeline->getDesc().bindingLayouts.size(), "Compute pass was not baked.");
        cmdList->setComputeState(state);

        if (pushConstants)
        {
            EP_ASSERT(pushConstantsSize == m_Specification.Shader->GetPushConstants().Size, "Push constant size mismatch.");
            cmdList->setPushConstants(pushConstants, pushConstantsSize);
        }

        cmdList->dispatch(groupsX, groupsY, groupsZ);
        m_Statistics.Dispatches++;
    }
}
