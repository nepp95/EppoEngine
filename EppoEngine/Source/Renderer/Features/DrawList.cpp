#include "pch.h"
#include "Renderer/Features/DrawList.h"

#include "Renderer/DescriptorManager.h"
#include "Renderer/DeviceManager.h"

namespace Eppo
{
    DrawList::DrawList()
    {
        m_InstanceTransformsSB = CreateRef<StorageBuffer>(sizeof(glm::mat4), sizeof(glm::mat4), "StorageBuffer Instance Transforms");
        m_DrawDataSB = CreateRef<StorageBuffer>(sizeof(DrawData), sizeof(DrawData), "StorageBuffer Draw Data");
        m_MaterialDataSB = CreateRef<StorageBuffer>(sizeof(MaterialData), sizeof(MaterialData), "StorageBuffer Material Data");
    }

    auto DrawList::Clear() -> void
    {
        m_Commands.clear();
    }

    auto DrawList::Submit(const AssetHandle meshHandle, const Ref<Mesh>& mesh, const glm::mat4& transform) -> void
    {
        if (!mesh || !mesh->IsValid())
            return;

        auto& command = m_Commands[meshHandle];
        command.Mesh = mesh;
        command.Transforms.emplace_back(transform);
    }

    auto DrawList::Prepare(const glm::vec3& cameraPosition) -> void
    {
        EP_PROFILE_FN("DrawList::Prepare");

        m_InstanceTransforms.clear();
        m_DrawData.clear();
        m_MaterialData.clear();
        m_TransparentDraws.clear();
        m_HasTransmission = false;
        m_DrawBounds.clear();

        for (auto& command : m_Commands | std::views::values)
        {
            command.InstanceOffset = static_cast<uint32_t>(m_InstanceTransforms.size());
            m_InstanceTransforms.insert(m_InstanceTransforms.end(), command.Transforms.begin(), command.Transforms.end());

            for (const auto& submesh : command.Mesh->GetSubmeshes())
            {
                for (const auto& primitive : submesh.Primitives)
                {
                    m_DrawData.emplace_back(
                        DrawData{
                            .Transform = submesh.LocalTransform,
                            .InstanceOffset = command.InstanceOffset,
                            .MaterialIndex = static_cast<uint32_t>(m_MaterialData.size()),
                        }
                    );

                    m_MaterialData.emplace_back(PackMaterial(*primitive.Material));

                    m_DrawBounds.emplace_back(
                        DrawBounds{
                            .Bounds = primitive.Bounds.Transformed(submesh.LocalTransform),
                            .InstanceOffset = command.InstanceOffset,
                            .InstanceCount = static_cast<uint32_t>(command.Transforms.size()),
                        }
                    );

                    if (!primitive.Material->IsTransparent())
                        continue;

                    // Transparent primitives are drawn per instance so the forward pass can sort them by distance.
                    const uint32_t drawIndex = static_cast<uint32_t>(m_DrawData.size() - 1);
                    const glm::vec3 localCenter =
                        command.Mesh->GetBounds().IsValid() ? command.Mesh->GetBounds().GetCenter() : glm::vec3(0.0f);

                    for (uint32_t instance = 0; instance < static_cast<uint32_t>(command.Transforms.size()); instance++)
                    {
                        const glm::vec3 worldCenter = glm::vec3(command.Transforms[instance] * glm::vec4(localCenter, 1.0f));
                        const glm::vec3 toCamera = cameraPosition - worldCenter;

                        m_TransparentDraws.emplace_back(
                            TransparentDraw{
                                .DistanceSquared = glm::dot(toCamera, toCamera),
                                .Submesh = &submesh,
                                .Primitive = &primitive,
                                .DrawIndex = drawIndex,
                                .InstanceIndex = instance,
                            }
                        );
                    }

                    m_HasTransmission |= primitive.Material->TransmissionFactor > 0.0f;
                }
            }
        }
    }

    auto DrawList::Upload(const nvrhi::CommandListHandle& commandList) const -> void
    {
        EP_PROFILE_FN("DrawList::Upload");

        m_InstanceTransformsSB->SetData(commandList, m_InstanceTransforms.data(), m_InstanceTransforms.size() * sizeof(glm::mat4));
        m_DrawDataSB->SetData(commandList, m_DrawData.data(), m_DrawData.size() * sizeof(DrawData));

        // Material data is packed during Prepare, before the frame's bindless registrations. Resolve the slots here, after
        // those registrations, so a descriptor table that grew or moved in between still yields the right heap indices.
        const auto& descriptorManager = DeviceManager::Get()->GetRenderer()->GetDescriptorManager();
        std::vector<MaterialData> materialData = m_MaterialData;

        for (auto& material : materialData)
        {
            for (auto& texture : material.Textures)
            {
                if (texture.ImageIndex >= 0)
                {
                    texture.ImageIndex = static_cast<int32_t>(
                        descriptorManager->GetIndexInHeap(BindlessHeapType::Resource, static_cast<uint32_t>(texture.ImageIndex))
                    );
                }

                texture.SamplerIndex = descriptorManager->GetIndexInHeap(BindlessHeapType::Sampler, texture.SamplerIndex);
            }
        }

        m_MaterialDataSB->SetData(commandList, materialData.data(), materialData.size() * sizeof(MaterialData));
    }

    auto DrawList::Draw(
        const Ref<RenderCommandBuffer>& commandBuffer, PassStatistics& statistics, const PipelineSelector& selectPipeline,
        const PushConstantWriter& writePushConstants, const InstanceCounter& countInstances
    ) const -> void
    {
        const auto& commandList = commandBuffer->GetCommandList();
        auto& state = commandBuffer->GetGraphicsState();

        // Draw indices address m_DrawData, which holds every primitive; skipped primitives still consume one.
        uint32_t drawIndex = 0;

        for (const auto& command : m_Commands | std::views::values)
        {
            const auto commandInstanceCount = static_cast<uint32_t>(command.Transforms.size());
            uint32_t drawnInstanceCount = 0; // the most instances any of the command's draws recorded

            for (const auto& submesh : command.Mesh->GetSubmeshes())
            {
                state.vertexBuffers = {
                    nvrhi::VertexBufferBinding{ .buffer = submesh.VertexBuffer->GetBuffer(), .slot = 0, .offset = 0 }
                };

                state.indexBuffer =
                    nvrhi::IndexBufferBinding{ .buffer = submesh.IndexBuffer->GetBuffer(), .format = nvrhi::Format::R32_UINT, .offset = 0 };

                for (const auto& primitive : submesh.Primitives)
                {
                    const uint32_t primitiveDrawIndex = drawIndex++;
                    const uint32_t instanceCount = countInstances ? countInstances(primitiveDrawIndex) : commandInstanceCount;
                    if (instanceCount == 0)
                        continue;

                    nvrhi::IGraphicsPipeline* pipeline = selectPipeline(*primitive.Material);
                    if (!pipeline)
                        continue;

                    state.pipeline = pipeline;
                    commandBuffer->CommitGraphicsState();
                    writePushConstants(commandList, primitiveDrawIndex);

                    const nvrhi::DrawArguments drawArgs{
                        .vertexCount = static_cast<uint32_t>(primitive.IndexCount),
                        .instanceCount = instanceCount,
                        .startIndexLocation = primitive.FirstIndex,
                        .startVertexLocation = primitive.FirstVertex,
                    };

                    commandList->drawIndexed(drawArgs);
                    drawnInstanceCount = glm::max(drawnInstanceCount, instanceCount);

                    statistics.DrawCalls++;
                    statistics.Vertices += static_cast<uint32_t>(primitive.VertexCount) * instanceCount;
                    statistics.Indices += static_cast<uint32_t>(primitive.IndexCount) * instanceCount;
                }

                statistics.Submeshes++;
            }

            statistics.Instances += drawnInstanceCount;
            statistics.Meshes++;
        }

        EP_ASSERT(drawIndex == m_DrawData.size());
    }

    auto DrawList::DrawTransparent(
        const Ref<RenderCommandBuffer>& commandBuffer, PassStatistics& statistics, const PipelineSelector& selectPipeline,
        const InstancePushConstantWriter& writePushConstants
    ) const -> void
    {
        const auto& commandList = commandBuffer->GetCommandList();
        auto& state = commandBuffer->GetGraphicsState();

        // Back to front, so blending composites each surface over everything behind it.
        std::vector<const TransparentDraw*> order;
        order.reserve(m_TransparentDraws.size());

        for (const auto& draw : m_TransparentDraws)
            order.push_back(&draw);

        std::ranges::stable_sort(
            order, std::ranges::greater{},
            [](const TransparentDraw* draw)
            {
                return draw->DistanceSquared;
            }
        );

        for (const TransparentDraw* draw : order)
        {
            nvrhi::IGraphicsPipeline* pipeline = selectPipeline(*draw->Primitive->Material);
            if (!pipeline)
                continue;

            state.vertexBuffers = {
                nvrhi::VertexBufferBinding{ .buffer = draw->Submesh->VertexBuffer->GetBuffer(), .slot = 0, .offset = 0 }
            };

            state.indexBuffer = nvrhi::IndexBufferBinding{ .buffer = draw->Submesh->IndexBuffer->GetBuffer(),
                                                           .format = nvrhi::Format::R32_UINT,
                                                           .offset = 0 };

            state.pipeline = pipeline;
            commandBuffer->CommitGraphicsState();
            writePushConstants(commandList, draw->DrawIndex, draw->InstanceIndex);

            const nvrhi::DrawArguments drawArgs{
                .vertexCount = static_cast<uint32_t>(draw->Primitive->IndexCount),
                .instanceCount = 1,
                .startIndexLocation = draw->Primitive->FirstIndex,
                .startVertexLocation = draw->Primitive->FirstVertex,
            };

            commandList->drawIndexed(drawArgs);

            statistics.DrawCalls++;
            statistics.Instances++;
            statistics.Vertices += static_cast<uint32_t>(draw->Primitive->VertexCount);
            statistics.Indices += static_cast<uint32_t>(draw->Primitive->IndexCount);
        }
    }

    auto DrawList::PackMaterial(const Material& material) -> MaterialData
    {
        MaterialData data{
            .BaseColor = material.BaseColor,
            .Emissive = material.EmissiveFactor * material.EmissiveStrength,
            .Metallic = material.Metallic,
            .Roughness = material.Roughness,
            .NormalScale = material.NormalScale,
            .OcclusionStrength = material.OcclusionStrength,
            .AlphaCutoff = material.AlphaCutoff,
            .SpecularColor = material.SpecularColorFactor,
            .Specular = material.SpecularFactor,
            .Ior = material.Ior,
            .Clearcoat = material.ClearcoatFactor,
            .ClearcoatRoughness = material.ClearcoatRoughnessFactor,
            .Flags = static_cast<uint32_t>(material.AlphaMode) | (material.DoubleSided ? 1u << 2u : 0u),
            .SheenColor = material.SheenColorFactor,
            .SheenRoughness = material.SheenRoughnessFactor,
            .Transmission = material.TransmissionFactor,
        };

        for (size_t slot = 0; slot < data.Textures.size(); slot++)
        {
            const auto& texture = material.Textures.at(slot);
            data.Textures.at(slot) = { .ImageIndex = texture.GetImageSlot(), .SamplerIndex = texture.GetSamplerSlot() };
        }

        return data;
    }
}
