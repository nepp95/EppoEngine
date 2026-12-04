#include "pch.h"
#include "Renderer/Features/AtmosphereRenderer.h"

#include "Renderer/DeviceManager.h"
#include "Renderer/Image.h"
#include "Renderer/Renderer.h"
#include "Scene/Scene.h"

namespace Eppo
{
    namespace
    {
        constexpr uint32_t s_GroupSize = 8;
        constexpr glm::uvec2 s_TransmittanceLutSize(256, 64);
        constexpr uint32_t s_MultiScatteringLutSize = 32;
        constexpr glm::uvec2 s_SkyViewLutSize(192, 108);

        // Earth (Bruneton 2017 / Hillaire 2020), per kilometer.
        constexpr float s_BottomRadius = 6360.0f;
        constexpr float s_TopRadius = 6460.0f;
        constexpr glm::vec3 s_RayleighScattering(5.802e-3f, 13.558e-3f, 33.1e-3f);
        constexpr float s_RayleighScaleHeight = 8.0f;
        constexpr float s_MieScattering = 3.996e-3f;
        constexpr float s_MieExtinction = 4.440e-3f;
        constexpr float s_MieScaleHeight = 1.2f;
        constexpr glm::vec3 s_OzoneAbsorption(0.650e-3f, 1.881e-3f, 0.085e-3f);
        constexpr float s_OzoneCenter = 25.0f;
        constexpr float s_OzoneHalfWidth = 15.0f;

        // The camera never sits below the ground; one meter keeps the horizon math well defined.
        constexpr float s_MinCameraAltitude = 0.001f;

        auto CreateLut(const glm::uvec2 size, const std::string& name) -> Ref<Image>
        {
            return Image::Create(
                ImageSpecification{
                    .ImageFormat = nvrhi::Format::RGBA16_FLOAT,
                    .Width = size.x,
                    .Height = size.y,
                    .IsStorage = true,
                    .DebugName = "Image " + name,
                }
            );
        }

        auto SetState(const Ref<RenderCommandBuffer>& commandBuffer, const Ref<Image>& image, const nvrhi::ResourceStates state) -> void
        {
            commandBuffer->GetCommandList()->setTextureState(image->GetTexture(), nvrhi::AllSubresources, state);
        }
    }

    AtmosphereRenderer::AtmosphereRenderer()
    {
        m_TransmittanceLut = CreateLut(s_TransmittanceLutSize, "Atmosphere Transmittance LUT");
        m_MultiScatteringLut = CreateLut(glm::uvec2(s_MultiScatteringLutSize), "Atmosphere Multiple Scattering LUT");
        m_SkyViewLut = CreateLut(s_SkyViewLutSize, "Atmosphere Sky View LUT");

        m_TransmittancePass = RenderUtils::CreateComputePass("Atmosphere Transmittance", "atmosphereTransmittance");
        m_MultiScatteringPass = RenderUtils::CreateComputePass("Atmosphere Multiple Scattering", "atmosphereMultiScattering");
        m_SkyViewPass = RenderUtils::CreateComputePass("Atmosphere Sky View", "atmosphereSkyView");

        m_AtmosphereUB = CreateRef<UniformBuffer>(sizeof(AtmosphereData), "UniformBuffer Atmosphere");
    }

    auto AtmosphereRenderer::BuildAtmosphere(const AtmosphereSettings& settings) -> AtmosphereData
    {
        const float mieScale = glm::max(settings.MieScale, 0.0f);

        return AtmosphereData{
            .RayleighScattering = s_RayleighScattering * glm::max(settings.RayleighScale, 0.0f),
            .BottomRadius = s_BottomRadius,
            .MieScattering = glm::vec3(s_MieScattering * mieScale),
            .TopRadius = s_TopRadius,
            .MieExtinction = glm::vec3(s_MieExtinction * mieScale),
            .RayleighDensityScale = -1.0f / s_RayleighScaleHeight,
            .OzoneAbsorption = s_OzoneAbsorption * glm::max(settings.OzoneScale, 0.0f),
            .MieDensityScale = -1.0f / s_MieScaleHeight,
            .GroundAlbedo = glm::clamp(settings.GroundAlbedo, glm::vec3(0.0f), glm::vec3(1.0f)),
            .MieAnisotropy = glm::clamp(settings.MieAnisotropy, -0.99f, 0.99f),
            .OzoneCenter = s_OzoneCenter,
            .OzoneHalfWidth = s_OzoneHalfWidth,
        };
    }

    auto AtmosphereRenderer::ComputeTransmittance(const AtmosphereData& atmosphere, const float height, const glm::vec3& direction)
        -> glm::vec3
    {
        const glm::vec3 origin(0.0f, height, 0.0f);

        const auto intersect = [&](const float radius) -> float
        {
            const float b = glm::dot(origin, direction);
            const float c = glm::dot(origin, origin) - radius * radius;
            const float discriminant = b * b - c;
            if (discriminant < 0.0f)
                return -1.0f;

            const float root = glm::sqrt(discriminant);
            return -b - root >= 0.0f ? -b - root : -b + root;
        };

        // The planet blocks a sun below the horizon.
        if (intersect(atmosphere.BottomRadius) > 0.0f && glm::dot(origin, direction) < 0.0f)
            return glm::vec3(0.0f);

        const float distance = glm::max(intersect(atmosphere.TopRadius), 0.0f);
        constexpr uint32_t sampleCount = 64;
        const float dt = distance / static_cast<float>(sampleCount);

        glm::vec3 opticalDepth(0.0f);

        for (uint32_t i = 0; i < sampleCount; i++)
        {
            const glm::vec3 position = origin + direction * ((static_cast<float>(i) + 0.5f) * dt);
            const float altitude = glm::max(glm::length(position) - atmosphere.BottomRadius, 0.0f);
            const float rayleighDensity = glm::exp(atmosphere.RayleighDensityScale * altitude);
            const float mieDensity = glm::exp(atmosphere.MieDensityScale * altitude);
            const float ozoneDensity =
                glm::clamp(1.0f - glm::abs(altitude - atmosphere.OzoneCenter) / atmosphere.OzoneHalfWidth, 0.0f, 1.0f);

            opticalDepth += (atmosphere.RayleighScattering * rayleighDensity + atmosphere.MieExtinction * mieDensity +
                             atmosphere.OzoneAbsorption * ozoneDensity) *
                dt;
        }

        return glm::exp(-opticalDepth);
    }

    auto AtmosphereRenderer::Prepare(const AtmosphereSettings& settings, const AtmosphereSun& sun, const float cameraAltitude) -> void
    {
        EP_PROFILE_FN("AtmosphereRenderer::Prepare");

        const AtmosphereData atmosphere = BuildAtmosphere(settings);

        // Only the medium affects the transmittance and multiple scattering LUTs.
        m_LutsDirty |= atmosphere.RayleighScattering != m_AtmosphereData.RayleighScattering ||
            atmosphere.MieScattering != m_AtmosphereData.MieScattering || atmosphere.OzoneAbsorption != m_AtmosphereData.OzoneAbsorption ||
            atmosphere.GroundAlbedo != m_AtmosphereData.GroundAlbedo;

        const uint32_t transmittanceIndex = m_AtmosphereData.TransmittanceIndex;
        const uint32_t multiScatteringIndex = m_AtmosphereData.MultiScatteringIndex;
        const uint32_t skyViewIndex = m_AtmosphereData.SkyViewIndex;
        const uint32_t samplerIndex = m_AtmosphereData.SamplerIndex;

        m_AtmosphereData = atmosphere;
        m_AtmosphereData.SunDirection = glm::normalize(sun.Direction);
        m_AtmosphereData.SunIlluminance = sun.Illuminance;
        m_AtmosphereData.SunColor = sun.Color;
        m_AtmosphereData.SunCosAngularRadius = glm::cos(glm::atan(glm::max(sun.TanAngularRadius, 1e-4f)));
        m_AtmosphereData.CameraHeight = s_BottomRadius + glm::max(cameraAltitude * 0.001f, s_MinCameraAltitude);
        m_AtmosphereData.TransmittanceIndex = transmittanceIndex;
        m_AtmosphereData.MultiScatteringIndex = multiScatteringIndex;
        m_AtmosphereData.SkyViewIndex = skyViewIndex;
        m_AtmosphereData.SamplerIndex = samplerIndex;
        m_AtmosphereData.Enabled = 1;

        m_SunTransmittance = ComputeTransmittance(m_AtmosphereData, m_AtmosphereData.CameraHeight, m_AtmosphereData.SunDirection);
    }

    auto AtmosphereRenderer::Upload(const nvrhi::CommandListHandle& commandList) -> void
    {
        // Resolve bindless views before any pass binds the heap.
        static_cast<void>(m_TransmittanceLut->GetBindlessStorageIndex());
        static_cast<void>(m_MultiScatteringLut->GetBindlessStorageIndex());
        static_cast<void>(m_SkyViewLut->GetBindlessStorageIndex());

        m_AtmosphereData.TransmittanceIndex = m_TransmittanceLut->GetBindlessIndex();
        m_AtmosphereData.MultiScatteringIndex = m_MultiScatteringLut->GetBindlessIndex();
        m_AtmosphereData.SkyViewIndex = m_SkyViewLut->GetBindlessIndex();

        m_AtmosphereData.SamplerIndex = DeviceManager::Get()
                                            ->GetRenderer()
                                            ->GetSampler(
                                                SamplerSpecification{
                                                    .AddressModeU = nvrhi::SamplerAddressMode::Clamp,
                                                    .AddressModeV = nvrhi::SamplerAddressMode::Clamp,
                                                    .AddressModeW = nvrhi::SamplerAddressMode::Clamp,
                                                }
                                            )
                                            ->GetBindlessIndex();

        m_AtmosphereUB->SetData(commandList, &m_AtmosphereData, sizeof(AtmosphereData));
    }

    auto AtmosphereRenderer::Render(const SceneRenderContext& context) -> void
    {
        EP_PROFILE_FN("AtmosphereRenderer::Render");

        const auto& commandBuffer = context.CommandBuffer;
        const ScopedGpuPass scope(commandBuffer, "Atmosphere");

        struct PushConstants
        {
            uint32_t OutputIndex;
        };

        if (m_LutsDirty)
        {
            SetState(commandBuffer, m_TransmittanceLut, nvrhi::ResourceStates::UnorderedAccess);
            m_TransmittancePass->SetInput(0, 1, m_AtmosphereUB);
            m_TransmittancePass->Bake();

            m_TransmittancePass->Dispatch(
                commandBuffer, ComputePass::GetGroupCount(s_TransmittanceLutSize.x, s_GroupSize),
                ComputePass::GetGroupCount(s_TransmittanceLutSize.y, s_GroupSize), 1,
                PushConstants{ .OutputIndex = m_TransmittanceLut->GetBindlessStorageIndex() }
            );

            SetState(commandBuffer, m_TransmittanceLut, nvrhi::ResourceStates::ShaderResource);

            // One group per texel, one thread per integration direction.
            SetState(commandBuffer, m_MultiScatteringLut, nvrhi::ResourceStates::UnorderedAccess);
            m_MultiScatteringPass->SetInput(0, 1, m_AtmosphereUB);
            m_MultiScatteringPass->Bake();

            m_MultiScatteringPass->Dispatch(
                commandBuffer, s_MultiScatteringLutSize, s_MultiScatteringLutSize, 1,
                PushConstants{ .OutputIndex = m_MultiScatteringLut->GetBindlessStorageIndex() }
            );

            SetState(commandBuffer, m_MultiScatteringLut, nvrhi::ResourceStates::ShaderResource);

            m_LutsDirty = false;
        }

        SetState(commandBuffer, m_SkyViewLut, nvrhi::ResourceStates::UnorderedAccess);
        m_SkyViewPass->SetInput(0, 1, m_AtmosphereUB);
        m_SkyViewPass->Bake();

        m_SkyViewPass->Dispatch(
            commandBuffer, ComputePass::GetGroupCount(s_SkyViewLutSize.x, s_GroupSize),
            ComputePass::GetGroupCount(s_SkyViewLutSize.y, s_GroupSize), 1,
            PushConstants{ .OutputIndex = m_SkyViewLut->GetBindlessStorageIndex() }
        );

        SetState(commandBuffer, m_SkyViewLut, nvrhi::ResourceStates::ShaderResource);
    }
}
