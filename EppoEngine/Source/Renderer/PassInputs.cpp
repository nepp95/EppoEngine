#include "pch.h"
#include "Renderer/PassInputs.h"

#include "Renderer/Buffer/StorageBuffer.h"
#include "Renderer/Buffer/UniformBuffer.h"
#include "Renderer/DescriptorManager.h"
#include "Renderer/DeviceManager.h"
#include "Renderer/Image.h"
#include "Renderer/Renderer.h"
#include "Renderer/Sampler.h"
#include "Renderer/Shader.h"

namespace Eppo
{
    auto
    PassInputs::Set(const uint32_t set, const uint32_t binding, const Ref<Image>& image, const nvrhi::TextureSubresourceSet& subresources)
        -> void
    {
        SetInternal(set, binding, nvrhi::ResourceType::Texture_SRV, image, subresources);
    }

    auto PassInputs::Set(const uint32_t set, const uint32_t binding, const Ref<Sampler>& sampler) -> void
    {
        SetInternal(set, binding, nvrhi::ResourceType::Sampler, sampler);
    }

    auto PassInputs::Set(const uint32_t set, const uint32_t binding, const Ref<StorageBuffer>& buffer) -> void
    {
        SetInternal(set, binding, nvrhi::ResourceType::StructuredBuffer_SRV, buffer);
    }

    auto PassInputs::Set(const uint32_t set, const uint32_t binding, const Ref<UniformBuffer>& buffer) -> void
    {
        SetInternal(set, binding, nvrhi::ResourceType::ConstantBuffer, buffer);
    }

    auto PassInputs::SetStorage(const uint32_t set, const uint32_t binding, const Ref<Image>& image, const uint32_t mipLevel) -> void
    {
        EP_ASSERT(image == nullptr || image->IsStorage(), "Image bound as storage was not created with IsStorage.");

        SetInternal(
            set, binding, nvrhi::ResourceType::Texture_UAV, image,
            nvrhi::TextureSubresourceSet(mipLevel, 1, 0, nvrhi::TextureSubresourceSet::AllArraySlices)
        );
    }

    auto PassInputs::SetStorage(const uint32_t set, const uint32_t binding, const Ref<StorageBuffer>& buffer) -> void
    {
        EP_ASSERT(buffer == nullptr || buffer->IsWritable(), "Storage buffer bound for writing was not created writable.");
        SetInternal(set, binding, nvrhi::ResourceType::StructuredBuffer_UAV, buffer);
    }

    auto PassInputs::Bake(const Ref<Shader>& shader, const std::string& debugName) -> bool
    {
        const auto& dm = DeviceManager::Get();
        const auto device = dm->GetDevice();
        const auto& descriptorManager = dm->GetRenderer()->GetDescriptorManager();
        const auto& layouts = shader->GetBindingLayouts();

        std::unordered_map<uint32_t, nvrhi::BindingSetDesc> bindingSetDescs;

        for (const auto& [set, layout] : layouts)
        {
            if (layout->getBindlessDesc())
                continue;

            nvrhi::BindingSetDesc desc{};

            if (const auto& pc = shader->GetPushConstants(); set == 0 && pc.Size > 0)
                desc.bindings.push_back(nvrhi::BindingSetItem::PushConstants(pc.Binding, pc.Size));

            if (const auto inputIt = m_Inputs.find(set); inputIt != m_Inputs.end())
            {
                for (const auto& input : inputIt->second)
                {
                    switch (input.Type)
                    {
                        case nvrhi::ResourceType::Texture_SRV:
                        {
                            const auto* image = static_cast<const Image*>(input.Owner.get());

                            desc.bindings.push_back(
                                nvrhi::BindingSetItem::Texture_SRV(
                                    input.Binding, image->GetTexture(), image->GetFormat(), input.Subresources
                                )
                            );

                            break;
                        }
                        case nvrhi::ResourceType::Texture_UAV:
                        {
                            const auto* image = static_cast<const Image*>(input.Owner.get());

                            desc.bindings.push_back(
                                nvrhi::BindingSetItem::Texture_UAV(
                                    input.Binding, image->GetTexture(), image->GetFormat(), input.Subresources, image->GetStorageDimension()
                                )
                            );

                            break;
                        }
                        case nvrhi::ResourceType::Sampler:
                        {
                            const auto* sampler = static_cast<const Sampler*>(input.Owner.get());
                            desc.bindings.push_back(nvrhi::BindingSetItem::Sampler(input.Binding, sampler->GetSampler()));
                            break;
                        }
                        case nvrhi::ResourceType::StructuredBuffer_SRV:
                        {
                            const auto* buffer = static_cast<const StorageBuffer*>(input.Owner.get());
                            desc.bindings.push_back(nvrhi::BindingSetItem::StructuredBuffer_SRV(input.Binding, buffer->GetBuffer()));
                            break;
                        }
                        case nvrhi::ResourceType::StructuredBuffer_UAV:
                        {
                            const auto* buffer = static_cast<const StorageBuffer*>(input.Owner.get());
                            desc.bindings.push_back(nvrhi::BindingSetItem::StructuredBuffer_UAV(input.Binding, buffer->GetBuffer()));
                            break;
                        }
                        case nvrhi::ResourceType::ConstantBuffer:
                        {
                            const auto* buffer = static_cast<const UniformBuffer*>(input.Owner.get());
                            desc.bindings.push_back(nvrhi::BindingSetItem::ConstantBuffer(input.Binding, buffer->GetBuffer()));
                            break;
                        }
                        default:
                            EP_ASSERT(false, "Unsupported pass input type.");
                            break;
                    }
                }
            }

            bindingSetDescs.emplace(set, std::move(desc));
        }

        if (!m_Invalidated && bindingSetDescs == m_BakedBindingSetDescs)
            return true;

        std::vector<nvrhi::BindingSetHandle> ownedBindingSets;
        nvrhi::BindingSetVector bindingSets;

        uint32_t expectedSet = 0;

        for (const auto& [set, layout] : layouts)
        {
            EP_ASSERT(set == expectedSet);
            ++expectedSet;

            if (const auto* bindlessDesc = layout->getBindlessDesc())
            {
                if (bindlessDesc->layoutType == nvrhi::BindlessLayoutDesc::LayoutType::MutableSrvUavCbv)
                    bindingSets.push_back(descriptorManager->GetResourceDT());
                else if (bindlessDesc->layoutType == nvrhi::BindlessLayoutDesc::LayoutType::MutableSampler)
                    bindingSets.push_back(descriptorManager->GetSamplerDT());
                else
                    EP_ASSERT(false);

                continue;
            }

            auto bindingSet = device->createBindingSet(bindingSetDescs.at(set), layout);
            if (!bindingSet)
            {
                Log::Error("Failed to create binding set for pass '{}' at set {}.", debugName, set);
                EP_ASSERT(false, "Pass inputs do not match the shader's binding layout.");
                return false;
            }

            bindingSets.push_back(bindingSet.Get());
            ownedBindingSets.push_back(std::move(bindingSet));
        }

        m_OwnedBindingSets = std::move(ownedBindingSets);
        m_BindingSets = std::move(bindingSets);
        m_BakedBindingSetDescs = std::move(bindingSetDescs);
        m_Invalidated = false;
        return true;
    }

    auto PassInputs::SetInternal(
        const uint32_t set, const uint32_t binding, const nvrhi::ResourceType type, const Ref<void>& resource,
        const nvrhi::TextureSubresourceSet& subresources
    ) -> void
    {
        EP_ASSERT(resource != nullptr, "Cannot bind a null resource to a pass.");
        if (!resource)
            return;

        auto& inputs = m_Inputs[set];

        for (auto& input : inputs)
        {
            if (input.Binding != binding || input.Type != type)
                continue;

            if (input.Owner.get() == resource.get() && input.Subresources == subresources)
                return;

            input.Owner = resource;
            input.Subresources = subresources;
            Invalidate();
            return;
        }

        inputs.push_back(
            {
                .Binding = binding,
                .Type = type,
                .Owner = resource,
                .Subresources = subresources,
            }
        );

        Invalidate();
    }
}
