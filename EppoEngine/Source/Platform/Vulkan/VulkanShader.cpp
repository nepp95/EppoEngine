#include "pch.h"
#include "Platform/Vulkan/VulkanShader.h"

#include <nvrhi/utils.h>
#include <spirv_cross/spirv_cross.hpp>

namespace Eppo
{
    namespace
    {
        auto SpirvTypeToNvrhiType(const std::string& semantic, const spirv_cross::SPIRType& type) -> nvrhi::Format
        {
            using spirv_cross::SPIRType;

            bool packed = semantic.substr(0, 5) == "COLOR";

            switch (type.basetype)
            {
                case SPIRType::BaseType::Float:
                {
                    if (type.vecsize == 1)
                        return packed ? nvrhi::Format::R8_UNORM : nvrhi::Format::R32_FLOAT;
                    if (type.vecsize == 2)
                        return packed ? nvrhi::Format::RG8_UNORM : nvrhi::Format::RG32_FLOAT;
                    if (type.vecsize == 3)
                        return nvrhi::Format::RGB32_FLOAT;
                    if (type.vecsize == 4)
                        return packed ? nvrhi::Format::RGBA8_UNORM : nvrhi::Format::RGBA32_FLOAT;

                    EP_ASSERT(false);
                    return nvrhi::Format::UNKNOWN;
                }

                case SPIRType::BaseType::UInt:
                    return nvrhi::Format::R32_UINT;

                case SPIRType::BaseType::Boolean:
                    return nvrhi::Format::R8_UINT;

                default:
                {
                    EP_ASSERT(false);
                    return nvrhi::Format::UNKNOWN;
                }
            }
        }
    }

    VulkanShader::VulkanShader(ShaderSpecification spec)
        : Shader(std::move(spec))
    {
        if (!CompileOrGetCache())
        {
            Log::Error("Shader '{}' could not be compiled!", m_Specification.Name);
            EP_ASSERT(false, "Shader compilation failed!");
            return;
        }

        CreateShaderHandles();

        Log::Info("==================================");
        Log::Info("===== Shader Reflection Data =====");
        Log::Info("==================================");
        Log::Info("Name: {}", m_Specification.Name);

        for (const auto& [type, bytes] : m_ShaderBytes)
            Reflect(type);

        if (m_ShaderBytes.contains(nvrhi::ShaderType::Vertex))
            CreateInputLayout();

        Log::Info("==================================");

        CreateBindingLayout();

        m_IsLoaded.store(true, std::memory_order_release);
    }

    auto VulkanShader::Reflect(nvrhi::ShaderType type) -> void
    {
        const spirv_cross::Compiler compiler(reinterpret_cast<uint32_t*>(m_ShaderBytes.at(type).data()), m_ShaderBytes.at(type).size() / 4);
        const spirv_cross::ShaderResources resources = compiler.get_shader_resources();
        static constexpr nvrhi::VulkanBindingOffsets vulkanOffsets{};

        Log::Info("Stage: {}", nvrhi::utils::ShaderStageToString(type));

        if (!resources.stage_inputs.empty() && type == nvrhi::ShaderType::Vertex)
        {
            Log::Info("\tInputs:");

            for (const auto& resource : resources.stage_inputs)
            {
                const auto& bufferType = compiler.get_type(resource.base_type_id);
                const uint32_t location = compiler.get_decoration(resource.id, spv::DecorationLocation);
                const auto& semantic = compiler.get_decoration_string(resource.id, spv::DecorationHlslSemanticGOOGLE);

                auto& input = m_ShaderInputs.emplace_back();
                input.Name = resource.name;
                input.Location = location;
                input.Type = SpirvTypeToNvrhiType(semantic, bufferType);
                input.Offset = m_InputAttributeStride;

                m_InputAttributeStride += Utils::NvrhiFormatSize(input.Type);

                Log::Info("\t\tName: {}", input.Name);
                Log::Info("\t\tLocation: {}", input.Location);
                Log::Info("\t\tType: {}", nvrhi::utils::FormatToString(input.Type));
            }

            // Sort inputs by location
            std::ranges::sort(
                m_ShaderInputs, std::ranges::less{},
                [](const ShaderInputAttribute& input)
                {
                    return input.Location;
                }
            );
        }

        if (!resources.push_constant_buffers.empty())
        {
            const auto& resource = resources.push_constant_buffers[0];
            const auto& bufferType = compiler.get_type(resource.base_type_id);
            const size_t bufferSize = compiler.get_declared_struct_size(bufferType);
            const auto pushConstantSize = static_cast<uint32_t>(bufferSize);

            m_PushConstants.Binding = 0;
            if (pushConstantSize > m_PushConstants.Size)
                m_PushConstants.Size = pushConstantSize;
            m_PushConstants.Stage = m_HasPushConstants ? nvrhi::ShaderType::All : type;
            m_HasPushConstants = true;
        }

        const auto addResource = [this, &compiler, type](const spirv_cross::Resource& resource, nvrhi::ResourceType resourceType) -> void
        {
            const uint32_t set = compiler.get_decoration(resource.id, spv::DecorationDescriptorSet);
            uint32_t binding = compiler.get_decoration(resource.id, spv::DecorationBinding);

            // Sets 1 and 2 are the global bindless heaps. DXC emits one variable per resource type a shader pulls
            // from ResourceDescriptorHeap (textures, storage images, buffers), all aliasing binding 0, so each heap
            // is recorded once under its canonical type; Shader::CreateBindingLayout swaps in the shared layouts.
            if (set == 1 || set == 2)
            {
                auto& heapResources = m_ShaderResources[set];
                if (heapResources.empty())
                {
                    heapResources.push_back(
                        ShaderResourceBinding{
                            .Name = resource.name,
                            .Binding = 0,
                            .Stage = type,
                            .Type = set == 1 ? nvrhi::ResourceType::Texture_SRV : nvrhi::ResourceType::Sampler,
                        }
                    );
                }
                else
                {
                    heapResources.front().Stage = heapResources.front().Stage | type;
                }

                return;
            }

            // DXC shifts each HLSL register class into its own binding range (see Shader::Compile). Read-write
            // structured buffers land in the UAV range, which is how they are told apart from read-only ones.
            if (resourceType == nvrhi::ResourceType::StructuredBuffer_SRV && binding >= vulkanOffsets.unorderedAccess)
                resourceType = nvrhi::ResourceType::StructuredBuffer_UAV;

            // Texel buffers (Buffer<T> / RWBuffer<T>) are reflected alongside images; give them their buffer types.
            const auto& spirvType = compiler.get_type(resource.type_id);
            if (spirvType.basetype == spirv_cross::SPIRType::Image && spirvType.image.dim == spv::DimBuffer)
            {
                if (resourceType == nvrhi::ResourceType::Texture_UAV)
                    resourceType = nvrhi::ResourceType::TypedBuffer_UAV;
                else if (resourceType == nvrhi::ResourceType::Texture_SRV)
                    resourceType = nvrhi::ResourceType::TypedBuffer_SRV;
            }

            switch (resourceType)
            {
                case nvrhi::ResourceType::ConstantBuffer:
                    binding -= vulkanOffsets.constantBuffer;
                    break;
                case nvrhi::ResourceType::Sampler:
                    binding -= vulkanOffsets.sampler;
                    break;
                case nvrhi::ResourceType::Texture_UAV:
                case nvrhi::ResourceType::TypedBuffer_UAV:
                case nvrhi::ResourceType::StructuredBuffer_UAV:
                    binding -= vulkanOffsets.unorderedAccess;
                    break;
                default:
                    binding -= vulkanOffsets.shaderResource;
                    break;
            }

            const uint32_t arraySize = spirvType.array.empty() ? 1 : spirvType.array[0];

            if (m_ShaderResources.contains(set))
            {
                for (auto& setResource : m_ShaderResources.at(set))
                {
                    if (resource.name == setResource.Name && binding == setResource.Binding)
                    {
                        setResource.Stage = (setResource.Stage | type);
                        return;
                    }
                }
            }

            ShaderResourceBinding& shaderResource = m_ShaderResources[set].emplace_back();
            shaderResource.Name = resource.name;
            shaderResource.Binding = binding;
            shaderResource.ArraySize = arraySize;
            shaderResource.Stage = type;
            shaderResource.Type = resourceType;

            Log::Info("\t\tName: {}", shaderResource.Name);
            Log::Info("\t\tBinding: {} (set: {})", shaderResource.Binding, set);
            Log::Info("\t\tType: {}", nvrhi::utils::ResourceTypeToString(shaderResource.Type));
        };

        const auto addResources = [&addResource](
                                      const spirv_cross::SmallVector<spirv_cross::Resource>& list, const std::string_view label,
                                      const nvrhi::ResourceType resourceType
                                  ) -> void
        {
            if (list.empty())
                return;

            Log::Info("Found {} {}", list.size(), label);

            for (const auto& resource : list)
                addResource(resource, resourceType);
        };

        addResources(resources.uniform_buffers, "uniform_buffers", nvrhi::ResourceType::ConstantBuffer);
        addResources(resources.separate_images, "separate_images", nvrhi::ResourceType::Texture_SRV);
        addResources(resources.separate_samplers, "separate_samplers", nvrhi::ResourceType::Sampler);
        addResources(resources.storage_buffers, "storage_buffers", nvrhi::ResourceType::StructuredBuffer_SRV);
        addResources(resources.storage_images, "storage_images", nvrhi::ResourceType::Texture_UAV);

        Log::Trace("Found {} sampled_images", resources.sampled_images.size());
    }
}
