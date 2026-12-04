#include "pch.h"
#include "Renderer/RenderPass.h"

namespace Eppo
{
    RenderPass::RenderPass(RenderPassSpecification spec)
        : m_Specification(std::move(spec))
    {}

    auto RenderPass::Resize(const uint32_t width, const uint32_t height) const -> void
    {
        if (m_Specification.OwnsFramebuffer)
            m_Specification.Framebuffer->Resize(width, height);
    }

    auto RenderPass::SetFramebuffer(const Ref<Framebuffer>& framebuffer) -> void
    {
        const bool compatible = m_Specification.Pipeline->IsCompatible(framebuffer);
        EP_ASSERT(compatible);
        m_Specification.Framebuffer = framebuffer;
    }

    auto RenderPass::SetInput(const uint32_t set, const uint32_t binding, const Ref<Image>& resource) -> void
    {
        m_Inputs.Set(set, binding, resource);
    }

    auto RenderPass::SetInput(
        const uint32_t set, const uint32_t binding, const Ref<Image>& resource, const nvrhi::TextureSubresourceSet& subresources
    ) -> void
    {
        m_Inputs.Set(set, binding, resource, subresources);
    }

    auto RenderPass::SetInput(const uint32_t set, const uint32_t binding, const Ref<Sampler>& resource) -> void
    {
        m_Inputs.Set(set, binding, resource);
    }

    auto RenderPass::SetInput(const uint32_t set, const uint32_t binding, const Ref<StorageBuffer>& resource) -> void
    {
        m_Inputs.Set(set, binding, resource);
    }

    auto RenderPass::SetInput(const uint32_t set, const uint32_t binding, const Ref<UniformBuffer>& resource) -> void
    {
        m_Inputs.Set(set, binding, resource);
    }

    auto RenderPass::Invalidate() -> void
    {
        m_Inputs.Invalidate();
    }

    auto RenderPass::Bake() -> void
    {
        if (!m_Specification.Pipeline)
        {
            Log::Warn("RenderPass::Bake failed because it has no pipeline!");
            return;
        }

        m_Inputs.Bake(m_Specification.Pipeline->GetSpecification().Shader, m_Specification.Name);
    }

    auto RenderPass::IsValid() const -> bool
    {
        if (!m_Specification.Pipeline || !m_Specification.Framebuffer)
            return false;

        return m_Specification.Pipeline->IsCompatible(m_Specification.Framebuffer);
    }
}
