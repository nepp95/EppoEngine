#pragma once

#include <glm/glm.hpp>

namespace Eppo
{
    // C++ mirrors of the constant/structured buffer layouts in Resources/Shaders/Includes. Keep both sides in sync;
    // constant buffers follow 16-byte packing rules.

    // FrameData in common.hlsli
    struct FrameData
    {
        glm::mat4 View;
        glm::mat4 Projection;
        glm::mat4 ViewProjection;
        glm::mat4 InverseView;
        glm::mat4 InverseProjection;
        glm::mat4 InverseViewProjection;
        glm::mat4 UnjitteredViewProjection;
        glm::mat4 PreviousViewProjection;
        glm::vec4 CameraPosition;
        glm::vec4 ViewportSize; // xy = size, zw = 1 / size
        glm::vec2 Jitter;
        float NearClip;
        float FarClip;
        float Time;
        float DeltaTime;
        uint32_t FrameIndex;
        uint32_t Padding;
    };
    static_assert(sizeof(FrameData) % 16 == 0);

    // ExposureData in common.hlsli
    struct ExposureData
    {
        float Exposure;
        float EV100;
        float AverageLuminance;
        float PreviousExposure;
    };

    static constexpr uint32_t s_MaxPointLights = 16;

    // LightData in lights.hlsli
    struct DirectionalLightData
    {
        glm::vec4 Direction; // xyz = direction the light travels in
        glm::vec4 Illuminance; // rgb = color * lux
    };

    struct PointLightData
    {
        glm::vec4 Position; // xyz = position, w = range
        glm::vec4 Intensity; // rgb = color * candela
    };

    struct LightData
    {
        DirectionalLightData Directional{};
        std::array<PointLightData, s_MaxPointLights> PointLights{};
        uint32_t PointLightCount = 0;
        uint32_t HasDirectionalLight = 0;
        uint32_t Padding[2]{};
    };
    static_assert(sizeof(LightData) % 16 == 0);

    // Converts an EV100 exposure value to the multiplier applied to scene radiance (see exposureAdapt.hlsl).
    [[nodiscard]] inline auto ExposureFromEV100(const float ev100) -> float
    {
        return 1.0f / (1.2f * glm::exp2(ev100));
    }
}
