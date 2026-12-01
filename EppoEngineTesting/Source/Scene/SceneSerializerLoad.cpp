#include "TestSupport/EppoTest.h"
#include "TestSupport/GlmCheck.h"
#include "TestSupport/TempDir.h"

#include "Scene/Components.h"
#include "Scene/Entity.h"
#include "Scene/Scene.h"
#include "Scene/SceneSerializer.h"

#include <glm/gtc/constants.hpp>

#include <fstream>

using namespace Eppo;

// Loading hand-written or older .epscene files: fields and blocks a file leaves out must fall back to the defaults
// instead of tripping a JSON assertion.
namespace
{
    // Version 1 scaled every unitless light by the saturation luminance of a camera at EV100 15 (SceneSerializer.cpp).
    constexpr float s_LegacyLightScale = 1.2f * 32768.0f;

    // Writes an inline .epscene document to a scratch file and loads it into a fresh scene.
    auto LoadScene(const std::string& document) -> Ref<Scene>
    {
        const Testing::TempDir dir;
        const auto path = dir.File("inline.epscene");

        {
            std::ofstream stream(path);
            stream << document;
        }

        const Ref<Scene> scene = CreateRef<Scene>();
        EP_REQUIRE(SceneSerializer(scene).Deserialize(path));

        return scene;
    }
}

TEST(Scene, SceneSerializer_PointLightWithoutRange_GetsDefaultRange)
{
    const Ref<Scene> scene = LoadScene(R"({
        "Scene": {
            "Name": "Missing Range", "Handle": 1, "Version": 2,
            "Entities": [
                { "IDComponent": { "ID": 10 }, "TagComponent": { "Tag": "Lamp" },
                  "PointLightComponent": { "Color": [1.0, 0.5, 0.25], "Intensity": 1200.0 } }
            ]
        }
    })");

    const Entity lamp = scene->FindEntityByName("Lamp");
    EP_REQUIRE(lamp && lamp.HasComponent<PointLightComponent>());

    const auto& light = lamp.GetComponent<PointLightComponent>();
    CHECK_VEC3_CLOSE(glm::vec3(1.0f, 0.5f, 0.25f), light.Color, 1e-6f);
    EXPECT_NEAR(1200.0f, light.Intensity, 1e-3f);
    EXPECT_NEAR(PointLightComponent{}.Range, light.Range, 1e-6f);
}

TEST(Scene, SceneSerializer_EmptyLightComponents_GetComponentDefaults)
{
    const Ref<Scene> scene = LoadScene(R"({
        "Scene": {
            "Name": "Empty Lights", "Handle": 1, "Version": 2,
            "Entities": [
                { "IDComponent": { "ID": 10 }, "TagComponent": { "Tag": "Sun" }, "DirectionalLightComponent": {} },
                { "IDComponent": { "ID": 11 }, "TagComponent": { "Tag": "Lamp" }, "PointLightComponent": {} }
            ]
        }
    })");

    const Entity sun = scene->FindEntityByName("Sun");
    EP_REQUIRE(sun && sun.HasComponent<DirectionalLightComponent>());

    const DirectionalLightComponent directionalDefaults;
    const auto& directional = sun.GetComponent<DirectionalLightComponent>();
    CHECK_VEC3_CLOSE(directionalDefaults.Color, directional.Color, 1e-6f);
    EXPECT_NEAR(directionalDefaults.Intensity, directional.Intensity, 1e-2f);
    EXPECT_NEAR(directionalDefaults.AngularDiameter, directional.AngularDiameter, 1e-6f);

    const Entity lamp = scene->FindEntityByName("Lamp");
    EP_REQUIRE(lamp && lamp.HasComponent<PointLightComponent>());

    const PointLightComponent pointDefaults;
    const auto& point = lamp.GetComponent<PointLightComponent>();
    CHECK_VEC3_CLOSE(pointDefaults.Color, point.Color, 1e-6f);
    EXPECT_NEAR(pointDefaults.Intensity, point.Intensity, 1e-3f);
    EXPECT_NEAR(pointDefaults.Range, point.Range, 1e-6f);
}

// Version 1 lights without an Intensity fall back to the old unitless defaults (1 for the sun, 10 for point lights),
// which the migration then converts to lux and lumens like an authored value.
TEST(Scene, SceneSerializer_Version1LightsWithoutIntensity_MigrateLegacyDefaults)
{
    const Ref<Scene> scene = LoadScene(R"({
        "Scene": {
            "Name": "Legacy Missing Intensity", "Handle": 1,
            "Entities": [
                { "IDComponent": { "ID": 10 }, "TagComponent": { "Tag": "Sun" },
                  "DirectionalLightComponent": { "Color": [1.0, 0.9, 0.8] } },
                { "IDComponent": { "ID": 11 }, "TagComponent": { "Tag": "Lamp" },
                  "PointLightComponent": { "Color": [0.5, 0.7, 1.0] } }
            ]
        }
    })");

    const Entity sun = scene->FindEntityByName("Sun");
    EP_REQUIRE(sun && sun.HasComponent<DirectionalLightComponent>());

    const auto& directional = sun.GetComponent<DirectionalLightComponent>();
    const float expectedIlluminance = 1.0f * s_LegacyLightScale;
    CHECK_VEC3_CLOSE(glm::vec3(1.0f, 0.9f, 0.8f), directional.Color, 1e-6f);
    EXPECT_NEAR(expectedIlluminance, directional.Intensity, expectedIlluminance * 1e-6f);
    EXPECT_NEAR(DirectionalLightComponent{}.AngularDiameter, directional.AngularDiameter, 1e-6f);

    const Entity lamp = scene->FindEntityByName("Lamp");
    EP_REQUIRE(lamp && lamp.HasComponent<PointLightComponent>());

    // Unitless intensity was applied like candela; luminous power is lm = cd * 4pi.
    const auto& point = lamp.GetComponent<PointLightComponent>();
    const float expectedLuminousPower = 10.0f * s_LegacyLightScale * 4.0f * glm::pi<float>();
    CHECK_VEC3_CLOSE(glm::vec3(0.5f, 0.7f, 1.0f), point.Color, 1e-6f);
    EXPECT_NEAR(expectedLuminousPower, point.Intensity, expectedLuminousPower * 1e-6f);
    EXPECT_NEAR(PointLightComponent{}.Range, point.Range, 1e-6f);
}

// Regression for b62afc8: the editor's Def.epscene is a version 1 scene whose point lights have no Range and whose
// directional light has no AngularDiameter. Loading it used to assert in the JSON library.
TEST(Scene, SceneSerializer_DefScene_LoadsLightsWithMissingFields)
{
    const std::filesystem::path scenePath = "Projects/Test/Assets/Scenes/Def.epscene";
    EP_REQUIRE(FS::Exists(scenePath));

    const Ref<Scene> scene = CreateRef<Scene>();
    EP_REQUIRE(SceneSerializer(scene).Deserialize(scenePath));

    for (const std::string name : { "Start Light", "Goal Light" })
    {
        const Entity lamp = scene->FindEntityByName(name);
        EP_REQUIRE(lamp && lamp.HasComponent<PointLightComponent>());
        EXPECT_NEAR(PointLightComponent{}.Range, lamp.GetComponent<PointLightComponent>().Range, 1e-6f) << name;
    }

    const Entity sun = scene->FindEntityByName("Directional Light");
    EP_REQUIRE(sun && sun.HasComponent<DirectionalLightComponent>());
    EXPECT_NEAR(DirectionalLightComponent{}.AngularDiameter, sun.GetComponent<DirectionalLightComponent>().AngularDiameter, 1e-6f);
}

// The renderers index fixed tables with the quality (ReflectionRenderer::Prepare and AmbientOcclusionRenderer::Prepare
// use std::array::at), so loading clamps out-of-range values to the highest defined level instead of throwing later.
TEST(Scene, SceneSerializer_OutOfRangeQualityAndMode_ClampToHighestValue)
{
    const Ref<Scene> scene = LoadScene(R"({
        "Scene": {
            "Name": "Out Of Range", "Handle": 1, "Version": 2,
            "AmbientOcclusion": { "Quality": 9 },
            "AntiAliasing": { "Mode": 7 },
            "Reflections": { "Quality": 4294967295 },
            "Entities": []
        }
    })");

    EXPECT_TRUE(scene->GetAmbientOcclusionSettings().Quality == AmbientOcclusionQuality::Ultra);
    EXPECT_TRUE(scene->GetAntiAliasingSettings().Mode == AntiAliasingMode::Temporal);
    EXPECT_TRUE(scene->GetReflectionSettings().Quality == ReflectionQuality::Ultra);
}

TEST(Scene, SceneSerializer_FirstOutOfRangeQualityAndMode_Clamp)
{
    const Ref<Scene> scene = LoadScene(R"({
        "Scene": {
            "Name": "Just Out Of Range", "Handle": 1, "Version": 2,
            "AmbientOcclusion": { "Quality": 4 },
            "AntiAliasing": { "Mode": 2 },
            "Reflections": { "Quality": 4 },
            "Entities": []
        }
    })");

    EXPECT_TRUE(scene->GetAmbientOcclusionSettings().Quality == AmbientOcclusionQuality::Ultra);
    EXPECT_TRUE(scene->GetAntiAliasingSettings().Mode == AntiAliasingMode::Temporal);
    EXPECT_TRUE(scene->GetReflectionSettings().Quality == ReflectionQuality::Ultra);
}

// Exposure mode and tonemapper are stored by name; a name the engine does not know selects automatic exposure and AgX.
TEST(Scene, SceneSerializer_UnknownExposureModeAndTonemapper_FallBackToAutomaticAndAgX)
{
    const Ref<Scene> scene = LoadScene(R"({
        "Scene": {
            "Name": "Unknown Names", "Handle": 1, "Version": 2,
            "Exposure": { "Mode": "Bogus" },
            "Tonemap": { "Operator": "Bogus" },
            "Entities": []
        }
    })");

    EXPECT_TRUE(scene->GetExposureSettings().Mode == ExposureMode::Automatic);
    EXPECT_TRUE(scene->GetTonemapSettings().Operator == Tonemapper::AgX);
}

TEST(Scene, SceneSerializer_PartialSettingsBlocks_KeepOtherDefaults)
{
    const Ref<Scene> scene = LoadScene(R"({
        "Scene": {
            "Name": "Partial Blocks", "Handle": 1, "Version": 2,
            "Exposure": { "EV100": 9.0 },
            "AmbientOcclusion": { "Radius": 1.5 },
            "Reflections": { "Thickness": 0.3 },
            "Entities": []
        }
    })");

    const ExposureSettings exposureDefaults;
    const auto& exposure = scene->GetExposureSettings();
    EXPECT_NEAR(9.0f, exposure.EV100, 1e-6f);
    EXPECT_TRUE(exposure.Mode == exposureDefaults.Mode);
    EXPECT_NEAR(exposureDefaults.Compensation, exposure.Compensation, 1e-6f);
    EXPECT_NEAR(exposureDefaults.MinEV100, exposure.MinEV100, 1e-6f);
    EXPECT_NEAR(exposureDefaults.MaxEV100, exposure.MaxEV100, 1e-6f);
    EXPECT_NEAR(exposureDefaults.AdaptationSpeedUp, exposure.AdaptationSpeedUp, 1e-6f);
    EXPECT_NEAR(exposureDefaults.AdaptationSpeedDown, exposure.AdaptationSpeedDown, 1e-6f);

    const AmbientOcclusionSettings occlusionDefaults;
    const auto& occlusion = scene->GetAmbientOcclusionSettings();
    EXPECT_NEAR(1.5f, occlusion.Radius, 1e-6f);
    EXPECT_TRUE(occlusion.Enabled == occlusionDefaults.Enabled);
    EXPECT_NEAR(occlusionDefaults.Falloff, occlusion.Falloff, 1e-6f);
    EXPECT_NEAR(occlusionDefaults.Power, occlusion.Power, 1e-6f);
    EXPECT_NEAR(occlusionDefaults.Intensity, occlusion.Intensity, 1e-6f);
    EXPECT_TRUE(occlusion.Quality == occlusionDefaults.Quality);

    const ReflectionSettings reflectionDefaults;
    const auto& reflections = scene->GetReflectionSettings();
    EXPECT_NEAR(0.3f, reflections.Thickness, 1e-6f);
    EXPECT_TRUE(reflections.Enabled == reflectionDefaults.Enabled);
    EXPECT_NEAR(reflectionDefaults.MaxRoughness, reflections.MaxRoughness, 1e-6f);
    EXPECT_TRUE(reflections.Quality == reflectionDefaults.Quality);
}
