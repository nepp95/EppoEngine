#pragma once

#include "Renderer/Features/SceneRenderContext.h"

namespace Eppo
{
    struct AtmosphereSettings;

    // The sun as seen from outside the atmosphere.
    struct AtmosphereSun
    {
        glm::vec3 Direction = glm::vec3(0.0f, 1.0f, 0.0f); // towards the sun
        glm::vec3 Color = glm::vec3(0.0f); // normalized so its largest component is 1
        float Illuminance = 0.0f; // lux
        float TanAngularRadius = 0.0f;
    };

    // Physically based atmosphere (atmosphere.hlsli): an Earth-like planet with Rayleigh, Mie and ozone layers.
    // Builds the transmittance and multiple scattering LUTs when the atmosphere changes and the sky view LUT every
    // frame it is active. EnvironmentRenderer owns it and bakes image based lighting from it.
    class AtmosphereRenderer
    {
    public:
        AtmosphereRenderer();

        auto Prepare(const AtmosphereSettings& settings, const AtmosphereSun& sun, float cameraAltitude) -> void;
        // Creates this frame's bindless views; call before Upload so a table relocation cannot change an index it wrote.
        auto RegisterBindlessViews() -> void;
        auto Upload(const nvrhi::CommandListHandle& commandList) -> void;
        // Rebuilds the LUTs that are out of date; call before anything samples the atmosphere this frame.
        auto Render(const SceneRenderContext& context) -> void;

        // Fraction of sunlight that reaches the camera's altitude through the atmosphere, per channel.
        [[nodiscard]] auto GetSunTransmittance() const -> const glm::vec3& { return m_SunTransmittance; }
        [[nodiscard]] auto GetAtmosphereBuffer() const -> const Ref<UniformBuffer>& { return m_AtmosphereUB; }
        [[nodiscard]] auto GetPasses() const -> std::vector<Ref<ComputePass>>
        {
            return { m_TransmittancePass, m_MultiScatteringPass, m_SkyViewPass };
        }

        // AtmosphereData in atmosphere.hlsli
        struct AtmosphereData
        {
            glm::vec3 RayleighScattering;
            float BottomRadius;
            glm::vec3 MieScattering;
            float TopRadius;
            glm::vec3 MieExtinction;
            float RayleighDensityScale;
            glm::vec3 OzoneAbsorption;
            float MieDensityScale;
            glm::vec3 GroundAlbedo;
            float MieAnisotropy;
            glm::vec3 SunDirection;
            float SunIlluminance;
            glm::vec3 SunColor;
            float SunCosAngularRadius;
            float CameraHeight;
            float OzoneCenter;
            float OzoneHalfWidth;
            uint32_t TransmittanceIndex;
            uint32_t MultiScatteringIndex;
            uint32_t SkyViewIndex;
            uint32_t SamplerIndex;
            uint32_t Enabled;
        };
        static_assert(sizeof(AtmosphereData) == 144, "AtmosphereData must match its HLSL layout.");

        // The atmosphere parameters for `settings`, without the sun, camera and resource indices.
        [[nodiscard]] static auto BuildAtmosphere(const AtmosphereSettings& settings) -> AtmosphereData;
        // CPU transmittance from `height` (km from the planet center) towards `direction`; zero below the horizon.
        [[nodiscard]] static auto ComputeTransmittance(const AtmosphereData& atmosphere, float height, const glm::vec3& direction)
            -> glm::vec3;

    private:
        AtmosphereData m_AtmosphereData{};
        glm::vec3 m_SunTransmittance = glm::vec3(1.0f);
        bool m_LutsDirty = true;

        Ref<UniformBuffer> m_AtmosphereUB = nullptr;
        Ref<Sampler> m_Sampler = nullptr;
        Ref<Image> m_TransmittanceLut = nullptr;
        Ref<Image> m_MultiScatteringLut = nullptr;
        Ref<Image> m_SkyViewLut = nullptr;

        Ref<ComputePass> m_TransmittancePass = nullptr;
        Ref<ComputePass> m_MultiScatteringPass = nullptr;
        Ref<ComputePass> m_SkyViewPass = nullptr;
    };
}
