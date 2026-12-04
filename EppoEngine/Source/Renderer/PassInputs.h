#pragma once

#include <nvrhi/nvrhi.h>

namespace Eppo
{
    class Image;
    class Sampler;
    class Shader;
    class StorageBuffer;
    class UniformBuffer;

    // The resources a render or compute pass binds through its static (non-bindless) descriptor sets. Inputs retain
    // their resources and resolve the current GPU handles whenever the pass bakes, so a resized framebuffer
    // attachment only needs to be set again, not re-wired.
    class PassInputs
    {
    public:
        // Read-only inputs
        auto
        Set(uint32_t set, uint32_t binding, const Ref<Image>& image,
            const nvrhi::TextureSubresourceSet& subresources = nvrhi::AllSubresources) -> void;
        auto Set(uint32_t set, uint32_t binding, const Ref<Sampler>& sampler) -> void;
        auto Set(uint32_t set, uint32_t binding, const Ref<StorageBuffer>& buffer) -> void;
        auto Set(uint32_t set, uint32_t binding, const Ref<UniformBuffer>& buffer) -> void;

        // Read-write inputs (UAVs): one mip of a storage image, or a writable storage buffer
        auto SetStorage(uint32_t set, uint32_t binding, const Ref<Image>& image, uint32_t mipLevel = 0) -> void;
        auto SetStorage(uint32_t set, uint32_t binding, const Ref<StorageBuffer>& buffer) -> void;

        auto Invalidate() -> void { m_Invalidated = true; }

        // Rebuilds the binding sets for the shader's layouts when an input changed. The bindless heap sets (1 and 2)
        // resolve to the shared descriptor tables. Returns false if the inputs do not match the shader's layout.
        auto Bake(const Ref<Shader>& shader, const std::string& debugName) -> bool;

        [[nodiscard]] auto GetBindingSets() const -> const nvrhi::BindingSetVector& { return m_BindingSets; }

    private:
        auto SetInternal(
            uint32_t set, uint32_t binding, nvrhi::ResourceType type, const Ref<void>& resource,
            const nvrhi::TextureSubresourceSet& subresources = nvrhi::AllSubresources
        ) -> void;

    private:
        struct Input
        {
            uint32_t Binding = 0;
            nvrhi::ResourceType Type = nvrhi::ResourceType::None;
            Ref<void> Owner = nullptr;
            nvrhi::TextureSubresourceSet Subresources = nvrhi::AllSubresources;
        };

        std::unordered_map<uint32_t, std::vector<Input>> m_Inputs;
        std::unordered_map<uint32_t, nvrhi::BindingSetDesc> m_BakedBindingSetDescs;
        bool m_Invalidated = true;

        std::vector<nvrhi::BindingSetHandle> m_OwnedBindingSets;
        nvrhi::BindingSetVector m_BindingSets;
    };
}
