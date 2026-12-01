#include "TestSupport/EppoTest.h"
#include "TestSupport/TempDir.h"

#include "Renderer/Features/SceneRenderData.h"
#include "Scene/Components.h"
#include "Scene/Entity.h"
#include "Scene/Scene.h"
#include "Scene/SceneSerializer.h"

#include <glm/gtc/constants.hpp>

#include <array>
#include <cmath>
#include <fstream>

using namespace Eppo;

// Photometric exposure. ExposureFromEV100 is the CPU mirror of exposureAdapt.hlsl, and the renderer tests use it as
// their oracle, so a wrong formula there would also be mirrored in their expected values. These tests check it
// against values computed by hand instead.
//
// The saturation-based camera model gives the luminance that just saturates a sensor at a given EV100:
//     L_sat = 78 / (S * q) * 2^EV100, with ISO S = 100 and lens and vignetting attenuation q = 0.65
//           = 1.2 * 2^EV100 cd/m2
// The exposure multiplier maps L_sat to 1.0:
//     Exposure = 1 / L_sat = 1 / (1.2 * 2^EV100)
namespace
{
    // Version 1 scaled every unitless light by L_sat at EV100 15 (SceneSerializer.cpp).
    constexpr float s_LegacyLightScale = 1.2f * 32768.0f;

    auto LoadScene(const std::string& document) -> Ref<Scene>
    {
        const Testing::TempDir dir;
        const auto path = dir.File("exposure.epscene");

        {
            std::ofstream stream(path);
            stream << document;
        }

        const Ref<Scene> scene = CreateRef<Scene>();
        EP_REQUIRE(SceneSerializer(scene).Deserialize(path));

        return scene;
    }
}

TEST(Core, ExposureFromEV100_MatchesHandComputedValues)
{
    struct Reference
    {
        float EV100;
        float Exposure;
    };

    constexpr std::array references{
        Reference{ -4.0f, 13.333333f    }, // 1 / (1.2 * 2^-4) = 16 / 1.2, the default automatic minimum
        Reference{ 0.0f,  0.8333333f    }, // 1 / 1.2
        Reference{ 0.5f,  0.5892557f    }, // 1 / (1.2 * sqrt(2))
        Reference{ 1.0f,  0.4166667f    }, // 1 / 2.4
        Reference{ 10.0f, 8.1380208e-4f }, // 1 / (1.2 * 1024) = 1 / 1228.8
        Reference{ 14.0f, 5.0862630e-5f }, // 1 / (1.2 * 16384) = 1 / 19660.8, the default manual EV100
        Reference{ 15.0f, 2.5431315e-5f }, // 1 / (1.2 * 32768) = 1 / 39321.6, sunny daylight
        Reference{ 18.0f, 3.1789144e-6f }, // 1 / (1.2 * 262144) = 1 / 314572.8, the default automatic maximum
    };

    for (const auto& [ev100, exposure] : references)
        EXPECT_NEAR(exposure, ExposureFromEV100(ev100), exposure * 1e-5f) << "EV100 " << ev100;
}

// One EV is one photographic stop: each step up halves the exposure, so it doubles the luminance needed for the same
// pixel value.
TEST(Core, ExposureFromEV100_EachStopHalvesExposure)
{
    for (float ev100 = -4.0f; ev100 < 18.0f; ev100 += 0.5f)
    {
        const float exposure = ExposureFromEV100(ev100);
        EXPECT_GT(exposure, 0.0f) << "EV100 " << ev100;
        EXPECT_NEAR(0.5f * exposure, ExposureFromEV100(ev100 + 1.0f), exposure * 1e-6f) << "EV100 " << ev100;
    }
}

TEST(Core, ExposureFromEV100_MapsSaturationLuminanceToOne)
{
    for (float ev100 = -4.0f; ev100 <= 18.0f; ev100 += 0.5f)
    {
        const float saturationLuminance = 1.2f * std::exp2(ev100);
        EXPECT_NEAR(1.0f, saturationLuminance * ExposureFromEV100(ev100), 1e-5f) << "EV100 " << ev100;
    }
}

// The version 1 migration exposes at EV100 15 and scales lights by L_sat at EV100 15, so a light of old unitless
// intensity 1 reaches HDR 1.0 after exposure, as it did before; the renderer tests' calibrated camera relies on this.
TEST(Core, Exposure_Version1Scene_KeepsUnitIntensityAtOne)
{
    const Ref<Scene> scene = LoadScene(R"({
        "Scene": {
            "Name": "Legacy Calibration", "Handle": 1,
            "Entities": [
                { "IDComponent": { "ID": 10 }, "TagComponent": { "Tag": "Sun" },
                  "DirectionalLightComponent": { "Color": [1.0, 1.0, 1.0], "Intensity": 1.0 } }
            ]
        }
    })");

    const auto& exposure = scene->GetExposureSettings();
    EXPECT_TRUE(exposure.Mode == ExposureMode::Manual);
    EXPECT_NEAR(15.0f, exposure.EV100, 1e-6f);

    const Entity sun = scene->FindEntityByName("Sun");
    EP_REQUIRE(sun && sun.HasComponent<DirectionalLightComponent>());

    const float illuminance = sun.GetComponent<DirectionalLightComponent>().Intensity;
    EXPECT_NEAR(s_LegacyLightScale, illuminance, s_LegacyLightScale * 1e-6f);
    EXPECT_NEAR(1.0f, illuminance * ExposureFromEV100(exposure.EV100), 1e-5f);
}

// Under the migrated exposure every light keeps the brightness it had with the old linear exposure multiplier:
// old intensity * old exposure. Point lights store luminous power, so their intensity is lm / 4pi.
TEST(Core, Exposure_Version1Scene_PreservesBrightnessUnderLegacyExposure)
{
    const Ref<Scene> scene = LoadScene(R"({
        "Scene": {
            "Name": "Legacy Exposure", "Handle": 1,
            "Environment": { "AmbientIntensity": 0.5, "Exposure": 2.0 },
            "Entities": [
                { "IDComponent": { "ID": 10 }, "TagComponent": { "Tag": "Sun" },
                  "DirectionalLightComponent": { "Color": [1.0, 1.0, 1.0], "Intensity": 3.0 } },
                { "IDComponent": { "ID": 11 }, "TagComponent": { "Tag": "Lamp" },
                  "PointLightComponent": { "Color": [1.0, 1.0, 1.0], "Intensity": 2.0, "Range": 6.0 } }
            ]
        }
    })");

    const float exposure = ExposureFromEV100(scene->GetExposureSettings().EV100);

    EXPECT_NEAR(0.5f * 2.0f, scene->GetEnvironmentSettings().Intensity * exposure, 1e-4f);

    const Entity sun = scene->FindEntityByName("Sun");
    EP_REQUIRE(sun && sun.HasComponent<DirectionalLightComponent>());
    EXPECT_NEAR(3.0f * 2.0f, sun.GetComponent<DirectionalLightComponent>().Intensity * exposure, 6.0f * 1e-4f);

    const Entity lamp = scene->FindEntityByName("Lamp");
    EP_REQUIRE(lamp && lamp.HasComponent<PointLightComponent>());

    const float candela = lamp.GetComponent<PointLightComponent>().Intensity / (4.0f * glm::pi<float>());
    EXPECT_NEAR(2.0f * 2.0f, candela * exposure, 4.0f * 1e-4f);
}

// The migration clamps the old exposure multiplier to at least 1e-4 before taking its log, so a scene saved with an
// exposure of 0 gets a finite EV100 (15 - log2(1e-4) = 28.2877) and a dim but non-zero image instead of EV100 = inf.
TEST(Core, Exposure_Version1SceneWithZeroExposure_ClampsToFiniteEV100)
{
    const Ref<Scene> scene = LoadScene(R"({
        "Scene": {
            "Name": "Legacy Zero Exposure", "Handle": 1,
            "Environment": { "Exposure": 0.0 },
            "Entities": [
                { "IDComponent": { "ID": 10 }, "TagComponent": { "Tag": "Sun" },
                  "DirectionalLightComponent": { "Color": [1.0, 1.0, 1.0], "Intensity": 1.0 } }
            ]
        }
    })");

    const float ev100 = scene->GetExposureSettings().EV100;
    EXPECT_TRUE(std::isfinite(ev100));
    EXPECT_NEAR(28.287712f, ev100, 1e-3f);

    const Entity sun = scene->FindEntityByName("Sun");
    EP_REQUIRE(sun && sun.HasComponent<DirectionalLightComponent>());

    // 1.2 * 2^15 / (1.2 * 2^(15 - log2(1e-4))) = 1e-4: the clamped multiplier.
    const float brightness = sun.GetComponent<DirectionalLightComponent>().Intensity * ExposureFromEV100(ev100);
    EXPECT_GT(brightness, 0.0f);
    EXPECT_NEAR(1e-4f, brightness, 1e-4f * 1e-3f);
}
