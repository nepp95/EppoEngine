#include "pch.h"
#include "Renderer/Features/ShadowRenderer.h"

#include "Renderer/DeviceManager.h"
#include "Renderer/Framebuffer.h"
#include "Renderer/Image.h"
#include "Renderer/Renderer.h"
#include "Scene/Scene.h"

#include <glm/gtc/matrix_transform.hpp>

namespace Eppo
{
    namespace
    {
        constexpr uint32_t s_ShadowMapSize = 2048;
        constexpr float s_ShadowCascadeSplitLambda = 0.85f;
        constexpr float s_ShadowBiasTexels = 2.0f;
        constexpr float s_ShadowNormalBiasTexels = 1.0f;

        constexpr uint32_t s_PointShadowMapSize = 512;
        constexpr float s_PointShadowNearClip = 0.05f;

        // Softest penumbra the PCSS filter produces, in shadow map texels; wider penumbrae are clamped.
        constexpr float s_MaxPenumbraTexels = 16.0f;

        constexpr uint32_t s_ContactShadowSteps = 16;
        constexpr float s_ContactShadowThickness = 0.1f; // meters an occluder is assumed to extend behind its visible surface

        constexpr uint32_t s_ShadowTypeDirectional = 0;
        constexpr uint32_t s_ShadowTypePoint = 1;

        struct LayeredPass
        {
            Ref<RenderPass> Pass;
            Ref<Pipeline> DoubleSidedPipeline;
        };

        auto CreateLayeredShadowPass(const std::string& name, const uint32_t size, const uint32_t layers, const bool cubemap) -> LayeredPass
        {
            const auto& renderer = DeviceManager::Get()->GetRenderer();

            const auto shadowMap = Image::Create(
                ImageSpecification{
                    .ImageFormat = nvrhi::Format::D32,
                    .Width = size,
                    .Height = size,
                    .ArraySize = layers,
                    .IsCubemap = cubemap,
                    .IsRenderTarget = true,
                    .DebugName = std::format("Image {}", name),
                }
            );

            const auto framebuffer = CreateRef<Framebuffer>(FramebufferSpecification{
                .Width = size,
                .Height = size,
                .Attachments = { FramebufferTextureSpecification(shadowMap) },
                .DebugName = std::format("Framebuffer {}", name),
            });

            // Every layer is rendered in one draw, so the pass targets all array slices.
            const nvrhi::TextureSubresourceSet subresources(0, 1, 0, layers);
            const auto framebufferInfo = framebuffer->GetFramebuffer(subresources)->getFramebufferInfo();

            // Front-face culling pushes self-shadowing acne to back faces, which are unlit anyway.
            PipelineSpecification pipelineSpec{
                .Shader = renderer->GetShader("shadowDepth"),
                .CullMode = nvrhi::RasterCullMode::Front,
                .DepthTestEnable = true,
                .DepthWriteEnable = true,
            };

            LayeredPass result;

            result.Pass = CreateRef<RenderPass>(RenderPassSpecification{
                .Name = name,
                .Pipeline = CreateRef<Pipeline>(pipelineSpec, framebufferInfo),
                .Framebuffer = framebuffer,
                .Subresources = subresources,
                .ClearDepthOnLoad = true,
                .DepthClearValue = 1.0f,
            });

            pipelineSpec.CullMode = nvrhi::RasterCullMode::None;
            result.DoubleSidedPipeline = CreateRef<Pipeline>(pipelineSpec, framebufferInfo);
            return result;
        }
    }

    ShadowRenderer::ShadowRenderer(const uint32_t width, const uint32_t height)
    {
        EP_PROFILE_FN("ShadowRenderer::ShadowRenderer");

        const auto directional = CreateLayeredShadowPass("Shadow Cascades", s_ShadowMapSize, s_CascadeCount, false);
        m_DirectionalPass = directional.Pass;
        m_DirectionalDoubleSidedPipeline = directional.DoubleSidedPipeline;

        const auto point = CreateLayeredShadowPass("Point Shadows", s_PointShadowMapSize, s_PointShadowFaceCount, true);
        m_PointPass = point.Pass;
        m_PointDoubleSidedPipeline = point.DoubleSidedPipeline;

        m_ShadowUB = CreateRef<UniformBuffer>(sizeof(ShadowData), "UniformBuffer Shadow Data");

        const auto& renderer = DeviceManager::Get()->GetRenderer();

        m_PointSampler = renderer->GetSampler(
            SamplerSpecification{
                .AddressModeU = nvrhi::SamplerAddressMode::Clamp,
                .AddressModeV = nvrhi::SamplerAddressMode::Clamp,
                .AddressModeW = nvrhi::SamplerAddressMode::Clamp,
                .MinFilter = false,
                .MagFilter = false,
                .MipFilter = false,
            }
        );

        // Bilinear comparison: each tap already filters a 2x2 footprint.
        m_ComparisonSampler = renderer->GetSampler(
            SamplerSpecification{
                .AddressModeU = nvrhi::SamplerAddressMode::Clamp,
                .AddressModeV = nvrhi::SamplerAddressMode::Clamp,
                .AddressModeW = nvrhi::SamplerAddressMode::Clamp,
                .MipFilter = false,
                .Comparison = true,
            }
        );

        m_ContactShadowPass = RenderUtils::CreateComputePass("Contact Shadows", "contactShadows");
        Resize(width, height);
    }

    auto ShadowRenderer::Resize(const uint32_t width, const uint32_t height) -> void
    {
        m_ContactShadows = Image::Create(
            ImageSpecification{
                .ImageFormat = nvrhi::Format::R16_FLOAT,
                .Width = width,
                .Height = height,
                .IsStorage = true,
                .DebugName = "Image Contact Shadows",
            }
        );
    }

    auto ShadowRenderer::RegisterBindlessViews(const Ref<Image>& depth) const -> void
    {
        static_cast<void>(depth->GetBindlessIndex());
        static_cast<void>(m_ContactShadows->GetBindlessStorageIndex());
    }

    auto ShadowRenderer::Prepare(const FrameData& frame, const LightData& lights, const DrawList& drawList, const ShadowSettings& settings)
        -> void
    {
        EP_PROFILE_FN("ShadowRenderer::Prepare");

        m_ShadowData = ShadowData{
            .DepthBiasTexels = s_ShadowBiasTexels,
            .NormalBiasTexels = s_ShadowNormalBiasTexels,
            .DirectionalInvMapSize = 1.0f / static_cast<float>(s_ShadowMapSize),
            .PointInvMapSize = 1.0f / static_cast<float>(s_PointShadowMapSize),
            .SunTanAngularRadius = lights.Directional.Direction.w,
            .MaxPenumbraTexels = s_MaxPenumbraTexels,
            .PointShadowLightCount = lights.PointLightCount,
        };

        m_ContactShadowsEnabled = settings.ContactShadows && lights.HasDirectionalLight;
        m_ContactShadowLength = glm::max(settings.ContactShadowLength, 0.0f);

        if (lights.HasDirectionalLight && !drawList.IsEmpty())
        {
            const auto direction = glm::vec3(lights.Directional.Direction);
            if (const float lengthSquared = glm::dot(direction, direction); lengthSquared > glm::epsilon<float>())
                FitCascades(frame, direction / glm::sqrt(lengthSquared), drawList);
        }

        FitPointLightFaces(lights);
    }

    auto ShadowRenderer::Upload(const nvrhi::CommandListHandle& commandList) -> void
    {
        const nvrhi::TextureSubresourceSet cascades(0, 1, 0, s_CascadeCount);
        const nvrhi::TextureSubresourceSet pointFaces(0, 1, 0, s_PointShadowFaceCount);

        m_ShadowData.ShadowMapIndex = m_DirectionalPass->GetFramebuffer()->GetDepthImage()->GetBindlessIndex(cascades);
        m_ShadowData.PointShadowMapIndex = m_PointPass->GetFramebuffer()->GetDepthImage()->GetBindlessIndex(pointFaces);
        m_ShadowData.PointSamplerIndex = m_PointSampler->GetBindlessIndex();
        m_ShadowData.ComparisonSamplerIndex = m_ComparisonSampler->GetBindlessIndex();

        m_ShadowUB->SetData(commandList, &m_ShadowData, sizeof(ShadowData));
    }

    auto ShadowRenderer::Render(const SceneRenderContext& context, const DrawList& drawList, const LightData& lights) -> void
    {
        EP_PROFILE_FN("ShadowRenderer::Render");

        for (const auto& pass : { m_DirectionalPass, m_PointPass })
        {
            pass->SetInput(0, 1, m_ShadowUB);
            pass->SetInput(0, 2, context.LightsUB);
            pass->SetInput(0, 0, drawList.GetInstanceTransformsBuffer());
            pass->SetInput(0, 1, drawList.GetDrawDataBuffer());
            pass->SetInput(0, 2, drawList.GetMaterialDataBuffer());
            pass->Bake();
        }

        {
            const ScopedGpuPass scope(context.CommandBuffer, m_DirectionalPass->GetName());
            RenderLayered(context, drawList, m_DirectionalPass, m_DirectionalDoubleSidedPipeline, s_ShadowTypeDirectional, s_CascadeCount);
        }

        {
            const ScopedGpuPass scope(context.CommandBuffer, m_PointPass->GetName());

            if (lights.PointLightCount > 0)
                RenderLayered(context, drawList, m_PointPass, m_PointDoubleSidedPipeline, s_ShadowTypePoint, lights.PointLightCount * 6);
        }

        RenderUtils::TransitionToShaderResource(context.CommandBuffer, m_DirectionalPass->GetFramebuffer()->GetDepthImage());
        RenderUtils::TransitionToShaderResource(context.CommandBuffer, m_PointPass->GetFramebuffer()->GetDepthImage());
    }

    auto ShadowRenderer::RenderContactShadows(const SceneRenderContext& context, const Ref<Image>& depth) -> void
    {
        EP_PROFILE_FN("ShadowRenderer::RenderContactShadows");

        const auto& commandBuffer = context.CommandBuffer;
        const auto& commandList = commandBuffer->GetCommandList();
        const ScopedGpuPass scope(commandBuffer, m_ContactShadowPass->GetName());

        if (!m_ContactShadowsEnabled || m_ContactShadowLength <= 0.0f)
        {
            commandList->clearTextureFloat(m_ContactShadows->GetTexture(), nvrhi::AllSubresources, nvrhi::Color(1.0f));
            commandList->setTextureState(m_ContactShadows->GetTexture(), nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
            return;
        }

        struct PushConstants
        {
            uint32_t DepthIndex;
            uint32_t OutputIndex;
            uint32_t StepCount;
            uint32_t FrameIndex;
            float Length;
            float Thickness;
            float Padding[2];
        } pushConstants{
            .DepthIndex = depth->GetBindlessIndex(),
            .OutputIndex = m_ContactShadows->GetBindlessStorageIndex(),
            .StepCount = s_ContactShadowSteps,
            .FrameIndex = context.FrameIndex,
            .Length = m_ContactShadowLength,
            .Thickness = s_ContactShadowThickness,
        };

        m_ContactShadowPass->SetInput(0, 1, context.FrameUB);
        m_ContactShadowPass->SetInput(0, 2, context.LightsUB);
        m_ContactShadowPass->Bake();

        // Both images are accessed bindlessly, so their states are set by hand.
        commandList->setTextureState(depth->GetTexture(), nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
        commandList->setTextureState(m_ContactShadows->GetTexture(), nvrhi::AllSubresources, nvrhi::ResourceStates::UnorderedAccess);

        m_ContactShadowPass->Dispatch(
            commandBuffer, ComputePass::GetGroupCount(m_ContactShadows->GetWidth(), 8),
            ComputePass::GetGroupCount(m_ContactShadows->GetHeight(), 8), 1, pushConstants
        );

        commandList->setTextureState(m_ContactShadows->GetTexture(), nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
    }

    auto ShadowRenderer::RenderLayered(
        const SceneRenderContext& context, const DrawList& drawList, const Ref<RenderPass>& pass, const Ref<Pipeline>& doubleSidedPipeline,
        const uint32_t shadowType, const uint32_t layerCount
    ) const -> void
    {
        struct PushConstants
        {
            uint32_t DrawIndex;
            uint32_t ShadowType;
            uint32_t ProjectionCount;
        };

        Renderer::BeginRenderPass(context.CommandBuffer, pass);

        drawList.Draw(
            context.CommandBuffer, pass->GetStatistics(),
            [&](const Material& material) -> nvrhi::IGraphicsPipeline*
            {
                // Blended surfaces do not cast shadows.
                if (material.AlphaMode == MaterialAlphaMode::Blend)
                    return nullptr;

                return material.DoubleSided ? doubleSidedPipeline->GetPipeline() : pass->GetPipeline()->GetPipeline();
            },
            [shadowType, layerCount](const nvrhi::CommandListHandle& commandList, const uint32_t drawIndex)
            {
                const PushConstants pushConstants{ .DrawIndex = drawIndex, .ShadowType = shadowType, .ProjectionCount = layerCount };
                commandList->setPushConstants(&pushConstants, sizeof(PushConstants));
            },
            layerCount
        );

        Renderer::EndRenderPass(context.CommandBuffer);
    }

    auto ShadowRenderer::FitCascades(const FrameData& frame, const glm::vec3& lightDirection, const DrawList& drawList) -> void
    {
        const float nearClip = glm::max(frame.NearClip, 0.001f);
        const float farClip = glm::max(frame.FarClip, nearClip);
        m_ShadowData.ShadowDistance = farClip;

        if (farClip <= nearClip)
            return;

        // View-space split depths: a blend of logarithmic (even texel density) and uniform splits.
        std::array<float, s_CascadeCount> splits{};

        for (uint32_t i = 0; i < s_CascadeCount; i++)
        {
            const float fraction = static_cast<float>(i + 1) / static_cast<float>(s_CascadeCount);
            const float logarithmic = nearClip * glm::pow(farClip / nearClip, fraction);
            const float uniform = nearClip + (farClip - nearClip) * fraction;
            splits[i] = glm::mix(uniform, logarithmic, s_ShadowCascadeSplitLambda);
            m_ShadowData.Cascades[i].SplitDistance = splits[i];
        }

        // Full-frustum world corners from the inverse view projection. The first four are the near plane (NDC z = 0),
        // the last four the far plane (NDC z = 1); Eppo uses zero-to-one depth. The unjittered matrix keeps cascades
        // from moving with temporal jitter.
        const glm::mat4 inverseViewProjection = glm::inverse(frame.UnjitteredViewProjection);
        std::array<glm::vec3, 8> frustumCorners{};
        uint32_t cornerIndex = 0;

        for (uint32_t z = 0; z < 2; z++)
        {
            for (uint32_t y = 0; y < 2; y++)
            {
                for (uint32_t x = 0; x < 2; x++)
                {
                    const glm::vec4 ndc(
                        static_cast<float>(x) * 2.0f - 1.0f, static_cast<float>(y) * 2.0f - 1.0f, static_cast<float>(z), 1.0f
                    );

                    const glm::vec4 world = inverseViewProjection * ndc;
                    frustumCorners[cornerIndex++] = glm::vec3(world) / world.w;
                }
            }
        }

        constexpr glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
        const glm::vec3 lightUp = glm::abs(glm::dot(lightDirection, worldUp)) > 0.99f ? glm::vec3(1.0f, 0.0f, 0.0f) : worldUp;

        float cascadeNear = nearClip;

        for (uint32_t cascade = 0; cascade < s_CascadeCount; cascade++)
        {
            const float cascadeFar = splits[cascade];
            const float nearRatio = glm::clamp((cascadeNear - nearClip) / (farClip - nearClip), 0.0f, 1.0f);
            const float farRatio = glm::clamp((cascadeFar - nearClip) / (farClip - nearClip), 0.0f, 1.0f);

            // Slice this cascade's eight corners along each near->far frustum edge.
            std::array<glm::vec3, 8> corners{};

            for (uint32_t i = 0; i < 4; i++)
            {
                const glm::vec3 edge = frustumCorners[i + 4] - frustumCorners[i];
                corners[i] = frustumCorners[i] + edge * nearRatio;
                corners[i + 4] = frustumCorners[i] + edge * farRatio;
            }

            glm::vec3 center(0.0f);

            for (const glm::vec3& corner : corners)
                center += corner;

            center /= static_cast<float>(corners.size());

            // Bounding-sphere radius, rounded up so small frustum changes don't resize the map.
            float radius = 0.0f;

            for (const glm::vec3& corner : corners)
                radius = glm::max(radius, glm::length(corner - center));

            radius = glm::ceil(radius * 16.0f) / 16.0f;

            // Snap the center to shadow texels so sub-texel camera motion doesn't shimmer. The snap view shares its
            // rotation with lightView below, so snapping here aligns the final grid.
            const float worldUnitsPerTexel = (2.0f * radius) / static_cast<float>(s_ShadowMapSize);
            const float previousSplit = cascade == 0 ? nearClip : splits[cascade - 1];
            m_ShadowData.Cascades[cascade].WorldUnitsPerTexel = worldUnitsPerTexel;
            m_ShadowData.Cascades[cascade].TransitionStart = glm::mix(previousSplit, cascadeFar, 0.9f);
            const glm::mat4 snapView = glm::lookAt(-lightDirection, glm::vec3(0.0f), lightUp);
            glm::vec4 snappedCenter = snapView * glm::vec4(center, 1.0f);
            snappedCenter.x = glm::floor(snappedCenter.x / worldUnitsPerTexel) * worldUnitsPerTexel;
            snappedCenter.y = glm::floor(snappedCenter.y / worldUnitsPerTexel) * worldUnitsPerTexel;
            center = glm::vec3(glm::inverse(snapView) * snappedCenter);

            // Pull the near plane back to include casters outside the view frustum that shadow into it.
            float minimumCasterDistance = -radius;

            for (const auto& command : drawList.GetCommands() | std::views::values)
            {
                const AABB& bounds = command.Mesh->GetBounds();
                if (!bounds.IsValid())
                    continue;

                for (const auto& transform : command.Transforms)
                {
                    glm::vec3 lightSpaceMin(std::numeric_limits<float>::max());
                    glm::vec3 lightSpaceMax(std::numeric_limits<float>::lowest());
                    float instanceMinimumDistance = std::numeric_limits<float>::max();

                    for (uint32_t corner = 0; corner < 8; corner++)
                    {
                        const glm::vec3 localPosition(
                            (corner & 1u) != 0 ? bounds.Max.x : bounds.Min.x, (corner & 2u) != 0 ? bounds.Max.y : bounds.Min.y,
                            (corner & 4u) != 0 ? bounds.Max.z : bounds.Min.z
                        );

                        const glm::vec3 relativePosition = glm::vec3(transform * glm::vec4(localPosition, 1.0f)) - center;
                        const glm::vec3 lightSpacePosition = glm::vec3(snapView * glm::vec4(relativePosition, 0.0f));
                        lightSpaceMin = glm::min(lightSpaceMin, lightSpacePosition);
                        lightSpaceMax = glm::max(lightSpaceMax, lightSpacePosition);
                        instanceMinimumDistance = glm::min(instanceMinimumDistance, glm::dot(relativePosition, lightDirection));
                    }

                    const bool overlapsCascade =
                        lightSpaceMax.x >= -radius && lightSpaceMin.x <= radius && lightSpaceMax.y >= -radius && lightSpaceMin.y <= radius;
                    if (overlapsCascade)
                        minimumCasterDistance = glm::min(minimumCasterDistance, instanceMinimumDistance);
                }
            }

            const float depthPadding = glm::max(worldUnitsPerTexel * 4.0f, 0.1f);
            const glm::vec3 lightPosition = center + lightDirection * (minimumCasterDistance - depthPadding);
            const glm::mat4 lightView = glm::lookAt(lightPosition, center, lightUp);
            const float farPlane = radius - minimumCasterDistance + depthPadding * 2.0f;
            const glm::mat4 lightProjection = glm::ortho(-radius, radius, -radius, radius, 0.0f, farPlane);
            m_ShadowData.Cascades[cascade].LightViewProjection = lightProjection * lightView;
            m_ShadowData.Cascades[cascade].DepthRange = farPlane;
            cascadeNear = cascadeFar;
        }
    }

    auto ShadowRenderer::FitPointLightFaces(const LightData& lights) -> void
    {
        constexpr std::array directions = {
            glm::vec3(1.0f, 0.0f, 0.0f),  glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f),
            glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f),  glm::vec3(0.0f, 0.0f, -1.0f),
        };

        constexpr std::array ups = {
            glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f),
            glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f),
        };

        for (uint32_t i = 0; i < lights.PointLightCount; i++)
        {
            const auto position = glm::vec3(lights.PointLights[i].Position);
            const float range = lights.PointLights[i].Position.w;
            // Keep the near plane in front of the far plane for lights with a tiny range.
            const float nearClip = glm::min(s_PointShadowNearClip, range * 0.5f);
            glm::mat4 projection = glm::perspective(glm::half_pi<float>(), 1.0f, nearClip, range);
            projection[1][1] *= -1.0f;

            for (uint32_t face = 0; face < 6; face++)
            {
                const glm::mat4 view = glm::lookAt(position, position + directions.at(face), ups.at(face));
                m_ShadowData.PointLightViewProjections[i * 6 + face] = projection * view;
            }
        }
    }
}
