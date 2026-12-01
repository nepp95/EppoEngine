#include "TestSupport/EppoTest.h"
#include "TestSupport/GlmCheck.h"
#include "TestSupport/TempDir.h"

#include "Scene/Components.h"
#include "Scene/Entity.h"
#include "Scene/Scene.h"
#include "Scene/SceneSerializer.h"

#include <glm/gtc/constants.hpp>
#include <nlohmann/json.hpp>

#include <fstream>

using namespace Eppo;

// Scene-graph consistency across a load. A scene can be stored with only one side of a
// Parent/Children link; on load such an entity is hidden from the hierarchy panel (which
// walks Children) yet still lives in the registry, so its colliders render and can never
// be selected or removed. Deserialize must repair these links.
namespace
{
    auto ParentOf(Entity entity) -> UUID
    {
        return entity.HasComponent<RelationshipComponent>() ? entity.GetComponent<RelationshipComponent>().Parent : UUID(0);
    }

    auto ChildCount(Entity entity) -> size_t
    {
        return entity.HasComponent<RelationshipComponent>() ? entity.GetComponent<RelationshipComponent>().Children.size() : 0;
    }
}

TEST(Scene, Scene_CreateEntity_DoesNotAddRelationshipComponent)
{
    const Ref<Scene> scene = CreateRef<Scene>();
    const Entity entity = scene->CreateEntity("Root");

    EXPECT_TRUE(!entity.HasComponent<RelationshipComponent>());
}

TEST(Scene, Scene_RenderSettings_UsePhysicalDefaults)
{
    const Ref<Scene> scene = CreateRef<Scene>();

    const auto& bloom = scene->GetBloomSettings();
    EXPECT_NEAR(0.04f, bloom.Intensity, 1e-5f);
    EXPECT_NEAR(1.0f, bloom.Radius, 1e-5f);

    const auto& exposure = scene->GetExposureSettings();
    EXPECT_TRUE(exposure.Mode == ExposureMode::Automatic);
    EXPECT_NEAR(0.0f, exposure.Compensation, 1e-5f);
    EXPECT_TRUE(exposure.MinEV100 < exposure.MaxEV100);

    EXPECT_TRUE(scene->GetTonemapSettings().Operator == Tonemapper::AgX);
    EXPECT_TRUE(scene->GetEnvironmentSettings().Intensity > 1000.0f);
}

TEST(Scene, SceneSerializer_RenderSettings_RoundTripFields)
{
    const Ref<Scene> authoring = CreateRef<Scene>();
    auto& bloom = authoring->GetBloomSettings();
    bloom.Intensity = 0.15f;
    bloom.Radius = 2.5f;

    auto& exposure = authoring->GetExposureSettings();
    exposure.Mode = ExposureMode::Manual;
    exposure.EV100 = 9.5f;
    exposure.Compensation = -1.25f;
    exposure.MinEV100 = 2.0f;
    exposure.MaxEV100 = 16.0f;
    exposure.AdaptationSpeedUp = 4.0f;
    exposure.AdaptationSpeedDown = 0.5f;

    authoring->GetTonemapSettings().Operator = Tonemapper::PbrNeutral;

    auto& environment = authoring->GetEnvironmentSettings();
    environment.Intensity = 8000.0f;
    environment.ClampSkyboxSun = false;

    const Testing::TempDir dir;
    const auto path = dir.File("render-settings.epscene");
    EP_REQUIRE(SceneSerializer(authoring).Serialize(path));

    const Ref<Scene> loaded = CreateRef<Scene>();
    EP_REQUIRE(SceneSerializer(loaded).Deserialize(path));

    const auto& loadedBloom = loaded->GetBloomSettings();
    EXPECT_NEAR(0.15f, loadedBloom.Intensity, 1e-5f);
    EXPECT_NEAR(2.5f, loadedBloom.Radius, 1e-5f);

    const auto& loadedExposure = loaded->GetExposureSettings();
    EXPECT_TRUE(loadedExposure.Mode == ExposureMode::Manual);
    EXPECT_NEAR(9.5f, loadedExposure.EV100, 1e-5f);
    EXPECT_NEAR(-1.25f, loadedExposure.Compensation, 1e-5f);
    EXPECT_NEAR(2.0f, loadedExposure.MinEV100, 1e-5f);
    EXPECT_NEAR(16.0f, loadedExposure.MaxEV100, 1e-5f);
    EXPECT_NEAR(4.0f, loadedExposure.AdaptationSpeedUp, 1e-5f);
    EXPECT_NEAR(0.5f, loadedExposure.AdaptationSpeedDown, 1e-5f);

    EXPECT_TRUE(loaded->GetTonemapSettings().Operator == Tonemapper::PbrNeutral);
    EXPECT_NEAR(8000.0f, loaded->GetEnvironmentSettings().Intensity, 1e-2f);
    EXPECT_TRUE(!loaded->GetEnvironmentSettings().ClampSkyboxSun);
}

TEST(Scene, SceneSerializer_OcclusionAndShadowSettings_RoundTrip)
{
    const Ref<Scene> authoring = CreateRef<Scene>();
    auto& ambientOcclusion = authoring->GetAmbientOcclusionSettings();
    ambientOcclusion.Enabled = false;
    ambientOcclusion.Radius = 1.25f;
    ambientOcclusion.Falloff = 0.4f;
    ambientOcclusion.Power = 2.0f;
    ambientOcclusion.Intensity = 0.7f;
    ambientOcclusion.Quality = AmbientOcclusionQuality::Ultra;

    auto& shadows = authoring->GetShadowSettings();
    shadows.ContactShadows = false;
    shadows.ContactShadowLength = 0.8f;

    Entity sun = authoring->CreateEntity("Sun");
    sun.AddComponent<DirectionalLightComponent>().AngularDiameter = 2.5f;

    const Testing::TempDir dir;
    const auto path = dir.File("occlusion-settings.epscene");
    EP_REQUIRE(SceneSerializer(authoring).Serialize(path));

    const Ref<Scene> loaded = CreateRef<Scene>();
    EP_REQUIRE(SceneSerializer(loaded).Deserialize(path));

    const auto& loadedOcclusion = loaded->GetAmbientOcclusionSettings();
    EXPECT_FALSE(loadedOcclusion.Enabled);
    EXPECT_NEAR(1.25f, loadedOcclusion.Radius, 1e-5f);
    EXPECT_NEAR(0.4f, loadedOcclusion.Falloff, 1e-5f);
    EXPECT_NEAR(2.0f, loadedOcclusion.Power, 1e-5f);
    EXPECT_NEAR(0.7f, loadedOcclusion.Intensity, 1e-5f);
    EXPECT_TRUE(loadedOcclusion.Quality == AmbientOcclusionQuality::Ultra);
    EXPECT_FALSE(loaded->GetShadowSettings().ContactShadows);
    EXPECT_NEAR(0.8f, loaded->GetShadowSettings().ContactShadowLength, 1e-5f);
    EXPECT_NEAR(2.5f, loaded->FindEntityByName("Sun").GetComponent<DirectionalLightComponent>().AngularDiameter, 1e-5f);

    const Ref<Scene> copy = Scene::Copy(authoring);
    EXPECT_TRUE(copy->GetAmbientOcclusionSettings().Quality == AmbientOcclusionQuality::Ultra);
    EXPECT_NEAR(0.8f, copy->GetShadowSettings().ContactShadowLength, 1e-5f);
}

TEST(Scene, SceneSerializer_ReflectionAndAntiAliasingSettings_RoundTrip)
{
    const Ref<Scene> authoring = CreateRef<Scene>();
    auto& reflections = authoring->GetReflectionSettings();
    reflections.Enabled = false;
    reflections.MaxRoughness = 0.35f;
    reflections.Thickness = 0.4f;
    reflections.Quality = ReflectionQuality::Low;
    authoring->GetAntiAliasingSettings().Mode = AntiAliasingMode::None;

    const Testing::TempDir dir;
    const auto path = dir.File("reflection-settings.epscene");
    EP_REQUIRE(SceneSerializer(authoring).Serialize(path));

    const Ref<Scene> loaded = CreateRef<Scene>();
    EP_REQUIRE(SceneSerializer(loaded).Deserialize(path));

    const auto& loadedReflections = loaded->GetReflectionSettings();
    EXPECT_FALSE(loadedReflections.Enabled);
    EXPECT_NEAR(0.35f, loadedReflections.MaxRoughness, 1e-5f);
    EXPECT_NEAR(0.4f, loadedReflections.Thickness, 1e-5f);
    EXPECT_TRUE(loadedReflections.Quality == ReflectionQuality::Low);
    EXPECT_TRUE(loaded->GetAntiAliasingSettings().Mode == AntiAliasingMode::None);

    const Ref<Scene> copy = Scene::Copy(authoring);
    EXPECT_NEAR(0.35f, copy->GetReflectionSettings().MaxRoughness, 1e-5f);
    EXPECT_TRUE(copy->GetAntiAliasingSettings().Mode == AntiAliasingMode::None);

    // Scenes saved before these settings existed get the defaults: TAA and reflections on.
    const Ref<Scene> defaults = CreateRef<Scene>();
    EXPECT_TRUE(defaults->GetAntiAliasingSettings().Mode == AntiAliasingMode::Temporal);
    EXPECT_TRUE(defaults->GetReflectionSettings().Enabled);
}

TEST(Scene, SceneSerializer_PhysicalSkyAndFogSettings_RoundTrip)
{
    const Ref<Scene> authoring = CreateRef<Scene>();
    auto& environment = authoring->GetEnvironmentSettings();
    environment.PhysicalSky = true;
    environment.Atmosphere.RayleighScale = 1.5f;
    environment.Atmosphere.MieScale = 4.0f;
    environment.Atmosphere.MieAnisotropy = 0.7f;
    environment.Atmosphere.OzoneScale = 0.5f;
    environment.Atmosphere.GroundAlbedo = glm::vec3(0.1f, 0.2f, 0.3f);

    auto& fog = authoring->GetVolumetricFogSettings();
    fog.Enabled = true;
    fog.Density = 0.05f;
    fog.HeightFalloff = 0.3f;
    fog.BaseHeight = -2.0f;
    fog.Albedo = glm::vec3(0.9f, 0.8f, 0.7f);
    fog.Anisotropy = 0.4f;
    fog.MaxDistance = 64.0f;

    const Testing::TempDir dir;
    const auto path = dir.File("sky-settings.epscene");
    EP_REQUIRE(SceneSerializer(authoring).Serialize(path));

    const Ref<Scene> loaded = CreateRef<Scene>();
    EP_REQUIRE(SceneSerializer(loaded).Deserialize(path));

    const auto& loadedEnvironment = loaded->GetEnvironmentSettings();
    EXPECT_TRUE(loadedEnvironment.PhysicalSky);
    EXPECT_TRUE(loadedEnvironment.Atmosphere == environment.Atmosphere);

    const auto& loadedFog = loaded->GetVolumetricFogSettings();
    EXPECT_TRUE(loadedFog.Enabled);
    EXPECT_NEAR(0.05f, loadedFog.Density, 1e-6f);
    EXPECT_NEAR(0.3f, loadedFog.HeightFalloff, 1e-6f);
    EXPECT_NEAR(-2.0f, loadedFog.BaseHeight, 1e-6f);
    EXPECT_NEAR(0.8f, loadedFog.Albedo.g, 1e-6f);
    EXPECT_NEAR(0.4f, loadedFog.Anisotropy, 1e-6f);
    EXPECT_NEAR(64.0f, loadedFog.MaxDistance, 1e-5f);

    const Ref<Scene> copy = Scene::Copy(authoring);
    EXPECT_TRUE(copy->GetEnvironmentSettings().PhysicalSky);
    EXPECT_NEAR(0.05f, copy->GetVolumetricFogSettings().Density, 1e-6f);

    // Older scenes keep their authored sky and have no fog.
    const Ref<Scene> defaults = CreateRef<Scene>();
    EXPECT_FALSE(defaults->GetEnvironmentSettings().PhysicalSky);
    EXPECT_FALSE(defaults->GetVolumetricFogSettings().Enabled);
}

TEST(Scene, SceneSerializer_LegacySsaoSettings_CarryRadiusAndIntensity)
{
    const std::string scene = R"({
        "Scene": {
            "Name": "Legacy SSAO", "Handle": 1, "Version": 2,
            "Ssao": { "Radius": 0.9, "Bias": 0.025, "Power": 1.5, "Intensity": 0.5 },
            "Entities": []
        }
    })";

    const Testing::TempDir dir;
    const auto path = dir.File("legacy-ssao.epscene");

    {
        std::ofstream stream(path);
        stream << scene;
    }

    const Ref<Scene> loaded = CreateRef<Scene>();
    EP_REQUIRE(SceneSerializer(loaded).Deserialize(path));
    EXPECT_NEAR(0.9f, loaded->GetAmbientOcclusionSettings().Radius, 1e-5f);
    EXPECT_NEAR(0.5f, loaded->GetAmbientOcclusionSettings().Intensity, 1e-5f);
    // SSAO's power curve does not translate to GTAO, which keeps its own default.
    EXPECT_NEAR(AmbientOcclusionSettings{}.Power, loaded->GetAmbientOcclusionSettings().Power, 1e-5f);
}

TEST(Scene, Scene_Copy_CarriesRenderSettings)
{
    const Ref<Scene> scene = CreateRef<Scene>();
    scene->GetBloomSettings().Intensity = 0.15f;
    scene->GetBloomSettings().Radius = 2.5f;
    scene->GetExposureSettings().Mode = ExposureMode::Manual;
    scene->GetExposureSettings().EV100 = 6.0f;
    scene->GetTonemapSettings().Operator = Tonemapper::Aces;

    const Ref<Scene> copy = Scene::Copy(scene);
    EXPECT_NEAR(0.15f, copy->GetBloomSettings().Intensity, 1e-5f);
    EXPECT_NEAR(2.5f, copy->GetBloomSettings().Radius, 1e-5f);
    EXPECT_TRUE(copy->GetExposureSettings().Mode == ExposureMode::Manual);
    EXPECT_NEAR(6.0f, copy->GetExposureSettings().EV100, 1e-5f);
    EXPECT_TRUE(copy->GetTonemapSettings().Operator == Tonemapper::Aces);
}

// Version 1 scenes stored unitless light intensities and a linear exposure multiplier. Loading must express the same
// image brightness in photometric units: every light scaled by 1.2 * 2^15 under a manual exposure of EV100 15 (less
// the old exposure's stops), point lights converted from intensity to luminous power.
TEST(Scene, SceneSerializer_Version1Scene_MigratesLightingToPhysicalUnits)
{
    const std::string legacyScene = R"({
        "Scene": {
            "Name": "Legacy",
            "Handle": 1,
            "Environment": { "AmbientIntensity": 0.5, "Exposure": 2.0 },
            "Bloom": { "Threshold": 1.0, "Knee": 0.25, "Intensity": 0.35, "Radius": 1.0 },
            "Entities": [
                { "IDComponent": { "ID": 10 }, "TagComponent": { "Tag": "Sun" },
                  "DirectionalLightComponent": { "Color": [1.0, 1.0, 1.0], "Intensity": 3.0 } },
                { "IDComponent": { "ID": 11 }, "TagComponent": { "Tag": "Lamp" },
                  "PointLightComponent": { "Color": [1.0, 0.5, 0.25], "Intensity": 2.0, "Range": 6.0 } }
            ]
        }
    })";

    const Testing::TempDir dir;
    const auto path = dir.File("legacy.epscene");

    {
        std::ofstream stream(path);
        stream << legacyScene;
    }

    const Ref<Scene> scene = CreateRef<Scene>();
    EP_REQUIRE(SceneSerializer(scene).Deserialize(path));

    constexpr float scale = 1.2f * 32768.0f;
    const auto& exposure = scene->GetExposureSettings();
    EXPECT_TRUE(exposure.Mode == ExposureMode::Manual);
    EXPECT_NEAR(14.0f, exposure.EV100, 1e-4f); // 15 EV less one stop for the old 2x exposure
    EXPECT_NEAR(0.5f * scale, scene->GetEnvironmentSettings().Intensity, 1e-1f);

    // Threshold-based bloom values do not carry over to energy-conserving bloom.
    EXPECT_NEAR(BloomSettings{}.Intensity, scene->GetBloomSettings().Intensity, 1e-5f);

    const Entity sun = scene->FindEntityByName("Sun");
    EP_REQUIRE(sun && sun.HasComponent<DirectionalLightComponent>());
    EXPECT_NEAR(3.0f * scale, sun.GetComponent<DirectionalLightComponent>().Intensity, 1.0f);

    const Entity lamp = scene->FindEntityByName("Lamp");
    EP_REQUIRE(lamp && lamp.HasComponent<PointLightComponent>());
    EXPECT_NEAR(2.0f * scale * 4.0f * glm::pi<float>(), lamp.GetComponent<PointLightComponent>().Intensity, 10.0f);
    EXPECT_NEAR(6.0f, lamp.GetComponent<PointLightComponent>().Range, 1e-5f);
}

TEST(Scene, SceneSerializer_SavedScene_IsCurrentVersionAndSkipsMigration)
{
    const Ref<Scene> authoring = CreateRef<Scene>();
    Entity sun = authoring->CreateEntity("Sun");
    sun.AddComponent<DirectionalLightComponent>().Intensity = 80000.0f;

    const Testing::TempDir dir;
    const auto path = dir.File("current.epscene");
    EP_REQUIRE(SceneSerializer(authoring).Serialize(path));

    std::ifstream stream(path);
    const auto data = nlohmann::json::parse(stream);
    EXPECT_EQ(2u, data["Scene"]["Version"].get<uint32_t>());

    const Ref<Scene> loaded = CreateRef<Scene>();
    EP_REQUIRE(SceneSerializer(loaded).Deserialize(path));
    EXPECT_NEAR(80000.0f, loaded->FindEntityByName("Sun").GetComponent<DirectionalLightComponent>().Intensity, 1e-2f);
}

TEST(Scene, Scene_SetParent_AddsAndRemovesSparseRelationshipComponents)
{
    const Ref<Scene> scene = CreateRef<Scene>();
    const Entity parent = scene->CreateEntity("Parent");
    const Entity child = scene->CreateEntity("Child");

    scene->SetParent(child, parent);
    EXPECT_TRUE(child.HasComponent<RelationshipComponent>());
    EXPECT_TRUE(parent.HasComponent<RelationshipComponent>());
    EXPECT_EQ(static_cast<uint64_t>(parent.GetUUID()), static_cast<uint64_t>(ParentOf(child)));
    EXPECT_EQ(1u, ChildCount(parent));

    scene->SetParent(child, {});
    EXPECT_TRUE(!child.HasComponent<RelationshipComponent>());
    EXPECT_TRUE(!parent.HasComponent<RelationshipComponent>());
}

TEST(Scene, Scene_GetWorldRotation_ComposesHierarchyWithoutScale)
{
    const Ref<Scene> scene = CreateRef<Scene>();
    const Entity parent = scene->CreateEntity("Parent");
    const Entity child = scene->CreateEntity("Child");
    scene->SetParent(child, parent);

    auto& parentTransform = parent.GetComponent<TransformComponent>();
    parentTransform.Rotation.z = glm::radians(30.0f);
    parentTransform.Scale = glm::vec3(2.0f, 0.0f, -3.0f);
    child.GetComponent<TransformComponent>().Rotation.z = glm::radians(15.0f);

    const glm::vec3 direction = scene->GetWorldRotation(child) * glm::vec3(0.0f, -1.0f, 0.0f);
    const glm::vec3 expected =
        glm::quat(parentTransform.Rotation) * glm::quat(child.GetComponent<TransformComponent>().Rotation) * glm::vec3(0.0f, -1.0f, 0.0f);
    CHECK_VEC3_CLOSE(expected, direction, 1e-5f);
}

TEST(Scene, SceneSerializer_Deserialize_DetachesChildWhoseParentDoesNotListIt)
{
    const UUID parentId;
    const UUID childId;

    // Build the asymmetric link directly (child points up, parent never points down)
    // and round-trip it: the serializer emits only the child's Parent, reproducing a
    // one-directional stored link.
    const Ref<Scene> authoring = CreateRef<Scene>();
    authoring->CreateEntityWithUUID(parentId, "Parent");
    Entity child = authoring->CreateEntityWithUUID(childId, "Child");
    child.AddComponent<RelationshipComponent>().Parent = parentId;

    const Testing::TempDir dir;
    const auto path = dir.File("orphan.epscene");
    EP_REQUIRE(SceneSerializer(authoring).Serialize(path));

    const Ref<Scene> loaded = CreateRef<Scene>();
    EP_REQUIRE(SceneSerializer(loaded).Deserialize(path));

    Entity loadedChild = loaded->GetEntityByUUID(childId);
    EP_REQUIRE(static_cast<bool>(loadedChild));
    EXPECT_TRUE(!loadedChild.HasComponent<RelationshipComponent>());
    // The parent entity is untouched and still present.
    EXPECT_TRUE(static_cast<bool>(loaded->GetEntityByUUID(parentId)));
}

TEST(Scene, SceneSerializer_Deserialize_DetachPreservesWorldTransform)
{
    const UUID parentId;
    const UUID childId;
    const Ref<Scene> authoring = CreateRef<Scene>();
    Entity parent = authoring->CreateEntityWithUUID(parentId, "Parent");
    parent.GetComponent<TransformComponent>().Translation = { 4.0f, 3.0f, -2.0f };
    parent.GetComponent<TransformComponent>().Rotation = { 0.0f, glm::half_pi<float>(), 0.0f };
    parent.GetComponent<TransformComponent>().Scale = { 2.0f, 1.0f, 3.0f };

    Entity child = authoring->CreateEntityWithUUID(childId, "Child");
    child.GetComponent<TransformComponent>().Translation = { 1.0f, 2.0f, 3.0f };
    child.AddComponent<RelationshipComponent>().Parent = parentId;
    const glm::vec3 expectedWorldPosition = glm::vec3(authoring->GetWorldTransform(child)[3]);

    const Testing::TempDir dir;
    const auto path = dir.File("orphan-transform.epscene");
    EP_REQUIRE(SceneSerializer(authoring).Serialize(path));

    const Ref<Scene> loaded = CreateRef<Scene>();
    EP_REQUIRE(SceneSerializer(loaded).Deserialize(path));

    Entity loadedChild = loaded->GetEntityByUUID(childId);
    EP_REQUIRE(static_cast<bool>(loadedChild));
    EXPECT_TRUE(!loadedChild.HasComponent<RelationshipComponent>());
    const glm::vec3 loadedWorldPosition = glm::vec3(loaded->GetWorldTransform(loadedChild)[3]);
    EXPECT_NEAR(expectedWorldPosition.x, loadedWorldPosition.x, 1e-4f);
    EXPECT_NEAR(expectedWorldPosition.y, loadedWorldPosition.y, 1e-4f);
    EXPECT_NEAR(expectedWorldPosition.z, loadedWorldPosition.z, 1e-4f);
}

TEST(Scene, SceneSerializer_Deserialize_KeepsConsistentHierarchy)
{
    const UUID parentId;
    const UUID childId;

    const Ref<Scene> authoring = CreateRef<Scene>();
    Entity parent = authoring->CreateEntityWithUUID(parentId, "Parent");
    Entity child = authoring->CreateEntityWithUUID(childId, "Child");
    authoring->SetParent(child, parent); // both sides maintained

    const Testing::TempDir dir;
    const auto path = dir.File("consistent.epscene");
    EP_REQUIRE(SceneSerializer(authoring).Serialize(path));

    const Ref<Scene> loaded = CreateRef<Scene>();
    EP_REQUIRE(SceneSerializer(loaded).Deserialize(path));

    Entity loadedParent = loaded->GetEntityByUUID(parentId);
    Entity loadedChild = loaded->GetEntityByUUID(childId);
    EP_REQUIRE(static_cast<bool>(loadedParent));
    EP_REQUIRE(static_cast<bool>(loadedChild));

    // A valid relationship survives untouched.
    EXPECT_EQ(static_cast<uint64_t>(parentId), static_cast<uint64_t>(ParentOf(loadedChild)));
    EXPECT_EQ(1u, ChildCount(loadedParent));
}

TEST(Scene, SceneSerializer_Deserialize_ColliderWithMissingParentBecomesRoot)
{
    const UUID parentId;
    const UUID childId;

    const Ref<Scene> authoring = CreateRef<Scene>();
    Entity child = authoring->CreateEntityWithUUID(childId, "Child");
    child.AddComponent<BoxColliderComponent>();
    child.AddComponent<RelationshipComponent>().Parent = parentId;

    const Testing::TempDir dir;
    const auto path = dir.File("orphan-collider.epscene");
    EP_REQUIRE(SceneSerializer(authoring).Serialize(path));

    const Ref<Scene> loaded = CreateRef<Scene>();
    EP_REQUIRE(SceneSerializer(loaded).Deserialize(path));

    // The collider entity is repaired, not deleted: still present, still owns its
    // collider, now reachable as a root.
    Entity loadedChild = loaded->GetEntityByUUID(childId);
    EP_REQUIRE(static_cast<bool>(loadedChild));
    EXPECT_TRUE(loadedChild.HasComponent<BoxColliderComponent>());
    EXPECT_TRUE(!loadedChild.HasComponent<RelationshipComponent>());
}

TEST(Scene, SceneSerializer_Deserialize_InvalidParentPreservesValidChildren)
{
    const UUID missingParentId;
    const Ref<Scene> authoring = CreateRef<Scene>();
    Entity child = authoring->CreateEntity("Child");
    child.AddComponent<RelationshipComponent>().Parent = missingParentId;
    Entity grandchild = authoring->CreateEntity("Grandchild");
    authoring->SetParent(grandchild, child);

    const Testing::TempDir dir;
    const auto path = dir.File("nested-orphan.epscene");
    EP_REQUIRE(SceneSerializer(authoring).Serialize(path));

    const Ref<Scene> loaded = CreateRef<Scene>();
    EP_REQUIRE(SceneSerializer(loaded).Deserialize(path));

    Entity loadedChild = loaded->GetEntityByUUID(child.GetUUID());
    Entity loadedGrandchild = loaded->GetEntityByUUID(grandchild.GetUUID());
    EXPECT_TRUE(!static_cast<bool>(ParentOf(loadedChild)));
    EXPECT_EQ(1u, ChildCount(loadedChild));
    EXPECT_EQ(static_cast<uint64_t>(loadedChild.GetUUID()), static_cast<uint64_t>(ParentOf(loadedGrandchild)));
}

TEST(Scene, SceneSerializer_Deserialize_DeduplicatesChildren)
{
    const Ref<Scene> authoring = CreateRef<Scene>();
    Entity parent = authoring->CreateEntity("Parent");
    Entity child = authoring->CreateEntity("Child");
    authoring->SetParent(child, parent);
    parent.GetComponent<RelationshipComponent>().Children.push_back(child.GetUUID());

    const Testing::TempDir dir;
    const auto path = dir.File("duplicate-child.epscene");
    EP_REQUIRE(SceneSerializer(authoring).Serialize(path));

    const Ref<Scene> loaded = CreateRef<Scene>();
    EP_REQUIRE(SceneSerializer(loaded).Deserialize(path));

    EXPECT_EQ(1u, ChildCount(loaded->GetEntityByUUID(parent.GetUUID())));
}

TEST(Scene, Scene_DestroyEntity_CanDeleteTreeDuringEntityEnumeration)
{
    const Ref<Scene> scene = CreateRef<Scene>();
    const Entity root = scene->CreateEntity("Root");
    const Entity child = scene->CreateEntity("Child");
    const Entity leaf = scene->CreateEntity("Leaf");
    const UUID rootId = root.GetUUID();
    const UUID childId = child.GetUUID();
    const UUID leafId = leaf.GetUUID();
    scene->SetParent(child, root);

    scene->ForEachEntity(
        [&](Entity entity)
        {
            scene->DestroyEntity(entity);
        }
    );

    EXPECT_TRUE(!scene->GetEntityByUUID(rootId));
    EXPECT_TRUE(!scene->GetEntityByUUID(childId));
    EXPECT_TRUE(!scene->GetEntityByUUID(leafId));
}

TEST(Scene, Scene_DuplicateEntity_ClonesDescendantTree)
{
    const Ref<Scene> scene = CreateRef<Scene>();
    const Entity parent = scene->CreateEntity("Parent");
    const Entity root = scene->CreateEntity("Root");
    const Entity child = scene->CreateEntity("Child");
    const Entity grandchild = scene->CreateEntity("Grandchild");
    scene->SetParent(root, parent);
    scene->SetParent(child, root);
    scene->SetParent(grandchild, child);

    const Entity duplicateRoot = scene->DuplicateEntity(root);
    EP_REQUIRE(duplicateRoot);
    EXPECT_TRUE(duplicateRoot.GetUUID() != root.GetUUID());
    EXPECT_EQ(static_cast<uint64_t>(parent.GetUUID()), static_cast<uint64_t>(ParentOf(duplicateRoot)));

    const auto& rootChildren = duplicateRoot.GetComponent<RelationshipComponent>().Children;
    EP_REQUIRE_EQ(1u, rootChildren.size());
    const Entity duplicateChild = scene->GetEntityByUUID(rootChildren.front());
    EP_REQUIRE(duplicateChild);
    EXPECT_TRUE(duplicateChild.GetUUID() != child.GetUUID());
    EXPECT_EQ(static_cast<uint64_t>(duplicateRoot.GetUUID()), static_cast<uint64_t>(ParentOf(duplicateChild)));

    const auto& childChildren = duplicateChild.GetComponent<RelationshipComponent>().Children;
    EP_REQUIRE_EQ(1u, childChildren.size());
    const Entity duplicateGrandchild = scene->GetEntityByUUID(childChildren.front());
    EP_REQUIRE(duplicateGrandchild);
    EXPECT_TRUE(duplicateGrandchild.GetUUID() != grandchild.GetUUID());
    EXPECT_EQ(static_cast<uint64_t>(duplicateChild.GetUUID()), static_cast<uint64_t>(ParentOf(duplicateGrandchild)));
}

// The committed harness scene must round-trip through JSON serialization intact.
// Scene has no entity enumeration, so read the result back through the serializer.
TEST(Scene, SceneSerializer_HarnessScene_LoadsThreeEntities)
{
    const auto scenePath = FS::GetExecutableDirectory() / "TestData" / "Scenes" / "harness.epscene";
    EP_REQUIRE(FS::Exists(scenePath));

    const Ref<Scene> scene = CreateRef<Scene>();
    EP_REQUIRE(SceneSerializer(scene).Deserialize(scenePath));

    const Testing::TempDir dir;
    const auto out = dir.File("readback.epscene");
    EP_REQUIRE(SceneSerializer(scene).Serialize(out));

    std::ifstream stream(out);
    const nlohmann::json data = nlohmann::json::parse(stream);
    const auto& entities = data["Scene"]["Entities"];

    EXPECT_EQ(3u, entities.size());
    // Entities are ID-sorted (1001 Ground, 1002 Player, 1003 Prop).
    EXPECT_EQ(std::string("Ground"), entities[0]["TagComponent"]["Tag"].get<std::string>());
    EXPECT_EQ(std::string("Player"), entities[1]["TagComponent"]["Tag"].get<std::string>());
    EXPECT_EQ(1003ull, entities[2]["IDComponent"]["ID"].get<uint64_t>());
}

TEST(Scene, SceneSerializer_DirectionalLightComponent_RoundTripsFieldsWithoutDirection)
{
    const UUID sunId;
    const Ref<Scene> authoring = CreateRef<Scene>();
    Entity sun = authoring->CreateEntityWithUUID(sunId, "Sun");
    auto& light = sun.AddComponent<DirectionalLightComponent>();
    light.Color = { 0.9f, 0.4f, 0.1f };
    light.Intensity = 2.5f;
    sun.GetComponent<TransformComponent>().Rotation = { 0.1f, 0.2f, 0.3f };

    const Testing::TempDir dir;
    const auto path = dir.File("directional-light.epscene");
    EP_REQUIRE(SceneSerializer(authoring).Serialize(path));

    std::ifstream stream(path);
    const nlohmann::json data = nlohmann::json::parse(stream);
    const auto& serializedLight = data["Scene"]["Entities"][0]["DirectionalLightComponent"];
    EXPECT_TRUE(!serializedLight.contains("Direction"));

    const Ref<Scene> loaded = CreateRef<Scene>();
    EP_REQUIRE(SceneSerializer(loaded).Deserialize(path));

    Entity loadedSun = loaded->GetEntityByUUID(sunId);
    EP_REQUIRE(static_cast<bool>(loadedSun));
    EP_REQUIRE(loadedSun.HasComponent<DirectionalLightComponent>());
    const auto& loadedLight = loadedSun.GetComponent<DirectionalLightComponent>();
    CHECK_VEC3_CLOSE(glm::vec3(0.9f, 0.4f, 0.1f), loadedLight.Color, 1e-5f);
    EXPECT_NEAR(2.5f, loadedLight.Intensity, 1e-5f);
    CHECK_VEC3_CLOSE(glm::vec3(0.1f, 0.2f, 0.3f), loadedSun.GetComponent<TransformComponent>().Rotation, 1e-5f);
}

TEST(Scene, Scene_DuplicateEntity_CarriesDirectionalLightComponent)
{
    const Ref<Scene> scene = CreateRef<Scene>();
    Entity sun = scene->CreateEntity("Sun");
    auto& light = sun.AddComponent<DirectionalLightComponent>();
    light.Color = { 0.9f, 0.4f, 0.1f };
    light.Intensity = 2.5f;

    const Entity duplicate = scene->DuplicateEntity(sun);
    EP_REQUIRE(duplicate);
    EXPECT_TRUE(duplicate.GetUUID() != sun.GetUUID());
    EP_REQUIRE(duplicate.HasComponent<DirectionalLightComponent>());
    const auto& copied = duplicate.GetComponent<DirectionalLightComponent>();
    CHECK_VEC3_CLOSE(glm::vec3(0.9f, 0.4f, 0.1f), copied.Color, 1e-5f);
    EXPECT_NEAR(2.5f, copied.Intensity, 1e-5f);
}

TEST(Scene, Scene_Copy_CarriesDirectionalLightComponent)
{
    const UUID sunId;
    const Ref<Scene> scene = CreateRef<Scene>();
    Entity sun = scene->CreateEntityWithUUID(sunId, "Sun");
    auto& light = sun.AddComponent<DirectionalLightComponent>();
    light.Color = { 0.9f, 0.4f, 0.1f };
    light.Intensity = 2.5f;

    const Ref<Scene> copy = Scene::Copy(scene);
    Entity copiedSun = copy->GetEntityByUUID(sunId);
    EP_REQUIRE(static_cast<bool>(copiedSun));
    EP_REQUIRE(copiedSun.HasComponent<DirectionalLightComponent>());
    const auto& copied = copiedSun.GetComponent<DirectionalLightComponent>();
    CHECK_VEC3_CLOSE(glm::vec3(0.9f, 0.4f, 0.1f), copied.Color, 1e-5f);
    EXPECT_NEAR(2.5f, copied.Intensity, 1e-5f);
}
