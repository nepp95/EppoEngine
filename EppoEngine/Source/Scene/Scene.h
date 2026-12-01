#pragma once

#include "Asset/Asset.h"
#include "Renderer/Camera/EditorCamera.h"
#include "Scene/Components.h"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <functional>

namespace Eppo
{
    using EntityHandle = entt::entity;
    class Entity;
    class SceneRenderer;
    class PhysicsWorld;
    class SceneSerializer;

    // Earth-like atmosphere for the physical sky. Scales are relative to Earth's clear-day values.
    struct AtmosphereSettings
    {
        float RayleighScale = 1.0f; // air: the blue of the sky and the red of sunsets
        float MieScale = 1.0f; // aerosols: haze and the glow around the sun; raise for a hazy or polluted sky
        float MieAnisotropy = 0.8f; // how strongly aerosols scatter forward, towards the sun
        float OzoneScale = 1.0f; // ozone absorption, which keeps the twilight sky blue
        glm::vec3 GroundAlbedo = glm::vec3(0.3f);

        auto operator==(const AtmosphereSettings&) const -> bool = default;
    };

    // Sky and image based lighting. Sky colors and skybox texels are relative radiance; Intensity converts them to
    // luminance, so the sky lights the scene in the same photometric units as the lights do.
    struct EnvironmentSettings
    {
        // Simulates the sky from the directional light and Atmosphere instead of using the skybox or gradient below.
        // The directional light's intensity is then the sunlight outside the atmosphere (about 120,000 lux); the
        // atmosphere attenuates and tints it on the way down, and Intensity is not used.
        bool PhysicalSky = false;
        AtmosphereSettings Atmosphere;
        AssetHandle SkyboxHandle = 0; // equirectangular HDR image; without one the gradient below is used
        glm::vec3 ZenithColor = { 0.35f, 0.45f, 0.55f };
        glm::vec3 HorizonColor = { 0.65f, 0.66f, 0.67f };
        glm::vec3 GroundColor = { 0.20f, 0.17f, 0.13f };
        float Intensity = 20000.0f; // cd/m2 per unit of sky color or skybox value
        // Keeps the sun disk of an HDR skybox out of the (unshadowed) image based lighting, so that a directional
        // light can stand in for the sun with proper shadows. The visible sky is unaffected.
        bool ClampSkyboxSun = true;
    };

    enum class ExposureMode : uint8_t
    {
        Manual = 0,
        Automatic = 1,
    };

    // Camera exposure in EV100 (exposure value at ISO 100). Sunny daylight is about 15, an overcast day 12, a bright
    // interior 7 and a dim interior 4.
    struct ExposureSettings
    {
        ExposureMode Mode = ExposureMode::Automatic;
        float EV100 = 14.0f; // used in manual mode
        float Compensation = 0.0f; // EV added to automatic exposure; positive brightens the image
        float MinEV100 = -4.0f; // automatic exposure range
        float MaxEV100 = 18.0f;
        float AdaptationSpeedUp = 3.0f; // per second, when the scene gets brighter
        float AdaptationSpeedDown = 1.0f; // per second, when the scene gets darker
    };

    enum class Tonemapper : uint8_t
    {
        AgX = 0,
        AgXPunchy = 1,
        PbrNeutral = 2,
        Aces = 3,
    };

    struct TonemapSettings
    {
        Tonemapper Operator = Tonemapper::AgX;
    };

    // Energy-conserving bloom: Intensity is the fraction of the image replaced by its blurred copy.
    struct BloomSettings
    {
        float Intensity = 0.04f;
        float Radius = 1.0f;
    };

    enum class AmbientOcclusionQuality : uint8_t
    {
        Low = 0,
        Medium = 1,
        High = 2,
        Ultra = 3,
    };

    // Ground truth ambient occlusion (GTAO), applied to indirect light.
    struct AmbientOcclusionSettings
    {
        bool Enabled = true;
        float Radius = 0.75f; // world-space distance in meters within which surfaces occlude each other
        float Falloff = 0.6f; // fraction of the radius over which occlusion fades out
        float Power = 1.5f; // contrast; 1 is physically based
        float Intensity = 1.0f; // 0 disables the effect, 1 applies it fully
        AmbientOcclusionQuality Quality = AmbientOcclusionQuality::High;
    };

    struct ShadowSettings
    {
        // Screen-space contact shadows for the directional light, recovering detail shadow maps are too coarse for.
        bool ContactShadows = true;
        float ContactShadowLength = 0.3f; // meters
    };

    enum class AntiAliasingMode : uint8_t
    {
        None = 0,
        Temporal = 1,
    };

    struct AntiAliasingSettings
    {
        // Temporal anti-aliasing also resolves the per-pixel noise of the shadow filters and GTAO.
        AntiAliasingMode Mode = AntiAliasingMode::Temporal;
    };

    enum class ReflectionQuality : uint8_t
    {
        Low = 0,
        Medium = 1,
        High = 2,
        Ultra = 3,
    };

    // Screen-space reflections, traced against the depth buffer; where they miss, the environment reflection remains.
    struct ReflectionSettings
    {
        bool Enabled = true;
        float MaxRoughness = 0.6f; // perceptual roughness above which only the environment is reflected
        float Thickness = 0.15f; // meters a surface is assumed to extend behind its depth
        ReflectionQuality Quality = ReflectionQuality::High;
    };

    // Height fog lit by the sun (with shadows), point lights and the sky, integrated in a camera-aligned volume.
    struct VolumetricFogSettings
    {
        bool Enabled = false;
        float Density = 0.02f; // extinction per meter at BaseHeight; 0.02 gives roughly 150 m of visibility
        float HeightFalloff = 0.2f; // per meter above BaseHeight; 0 for uniform fog
        float BaseHeight = 0.0f; // meters
        glm::vec3 Albedo = glm::vec3(1.0f); // scattering over extinction; 1 for water droplets
        float Anisotropy = 0.6f; // Henyey-Greenstein g: positive scatters towards the light, giving sun shafts
        float MaxDistance = 100.0f; // meters from the camera the volume covers
    };

    class Scene : public Asset, public std::enable_shared_from_this<Scene>
    {
    public:
        Scene() = default;
        ~Scene() override = default;

        static auto GetStaticType() -> AssetType { return AssetType::Scene; }

        auto SetViewportSize(uint32_t width, uint32_t height) -> void;

        auto OnRuntimeStart() -> void;
        auto OnRuntimeStop() -> void;
        auto OnUpdateRuntime(float timestep) -> void;

        auto OnRenderEditor(const Ref<SceneRenderer>& sceneRenderer, const EditorCamera& camera) -> void;
        auto OnRenderRuntime(const Ref<SceneRenderer>& sceneRenderer) -> void;

        [[nodiscard]] auto GetPrimaryCameraEntity() -> Entity;

        auto CreateEntity(const std::string& name = std::string()) -> Entity;
        auto CreateEntityWithUUID(const UUID& uuid, const std::string& name) -> Entity;
        auto DuplicateEntity(Entity entity) -> Entity;
        auto DestroyEntity(Entity entity) -> void;
        // Queues an entity for destruction, carried out after the script update loop.
        // Safe to call from a script's OnUpdate, mid-iteration of the script view.
        // Drained only by OnUpdateRuntime, so a non-runtime caller would leave the
        // queue pending until the next runtime update.
        auto DestroyEntityDeferred(Entity entity) -> void;
        auto FitColliderToMesh(Entity entity, BoxColliderComponent& collider) -> void;
        auto FitColliderToMesh(Entity entity, SphereColliderComponent& collider) -> void;
        auto FitColliderToMesh(Entity entity, CapsuleColliderComponent& collider) -> void;
        auto FitColliderToMesh(Entity entity, CylinderColliderComponent& collider) -> void;

        // Reparents child under parent (invalid parent detaches to root), preserving
        // the child's world transform. No-op if the move would create a cycle.
        auto SetParent(Entity child, Entity parent) -> void;

        // Composes an entity's world transform from its parent chain.
        [[nodiscard]] auto GetWorldTransform(Entity entity) -> glm::mat4;
        [[nodiscard]] auto GetWorldRotation(Entity entity) -> glm::quat;

        // Enumerate every entity in creation order, handing each to `func`. Every
        // entity carries an IDComponent, so a view over it covers the whole scene.
        // Use this instead of reaching into the registry for all-entity iteration.
        auto ForEachEntity(const std::function<void(Entity)>& func) -> void;

        // Sort entities by UUID for deterministic iteration (e.g. serialization).
        // Subsequent ForEachEntity calls visit them in this order.
        auto SortEntitiesByID() -> void;

        // Resolve an entity by its stable UUID. Returns an invalid Entity if the
        // UUID is not present in this scene. Used to remap a selection across the
        // editor/runtime scene copies (UUIDs survive Scene::Copy, handles do not).
        [[nodiscard]] auto GetEntityByUUID(const UUID& uuid) -> Entity;

        [[nodiscard]] auto FindEntityByName(const std::string& name) -> Entity;

        template<typename T>
        static auto TryCopyComponent(Entity srcEntity, Entity dstEntity) -> void;

        template<typename T>
        static auto
        CopyComponent(entt::registry& srcRegistry, entt::registry& dstRegistry, const std::unordered_map<UUID, EntityHandle>& entityMap)
            -> void;

        static auto Copy(const Ref<Scene>& scene) -> Ref<Scene>;

        [[nodiscard]] auto GetEnvironmentSettings() -> EnvironmentSettings& { return m_EnvironmentSettings; }
        [[nodiscard]] auto GetEnvironmentSettings() const -> const EnvironmentSettings& { return m_EnvironmentSettings; }
        [[nodiscard]] auto GetExposureSettings() -> ExposureSettings& { return m_ExposureSettings; }
        [[nodiscard]] auto GetExposureSettings() const -> const ExposureSettings& { return m_ExposureSettings; }
        [[nodiscard]] auto GetTonemapSettings() -> TonemapSettings& { return m_TonemapSettings; }
        [[nodiscard]] auto GetTonemapSettings() const -> const TonemapSettings& { return m_TonemapSettings; }
        [[nodiscard]] auto GetBloomSettings() -> BloomSettings& { return m_BloomSettings; }
        [[nodiscard]] auto GetBloomSettings() const -> const BloomSettings& { return m_BloomSettings; }
        [[nodiscard]] auto GetAmbientOcclusionSettings() -> AmbientOcclusionSettings& { return m_AmbientOcclusionSettings; }
        [[nodiscard]] auto GetAmbientOcclusionSettings() const -> const AmbientOcclusionSettings& { return m_AmbientOcclusionSettings; }
        [[nodiscard]] auto GetShadowSettings() -> ShadowSettings& { return m_ShadowSettings; }
        [[nodiscard]] auto GetShadowSettings() const -> const ShadowSettings& { return m_ShadowSettings; }
        [[nodiscard]] auto GetAntiAliasingSettings() -> AntiAliasingSettings& { return m_AntiAliasingSettings; }
        [[nodiscard]] auto GetAntiAliasingSettings() const -> const AntiAliasingSettings& { return m_AntiAliasingSettings; }
        [[nodiscard]] auto GetReflectionSettings() -> ReflectionSettings& { return m_ReflectionSettings; }
        [[nodiscard]] auto GetReflectionSettings() const -> const ReflectionSettings& { return m_ReflectionSettings; }
        [[nodiscard]] auto GetVolumetricFogSettings() -> VolumetricFogSettings& { return m_VolumetricFogSettings; }
        [[nodiscard]] auto GetVolumetricFogSettings() const -> const VolumetricFogSettings& { return m_VolumetricFogSettings; }

        // Null outside runtime (between OnRuntimeStop and the next OnRuntimeStart).
        [[nodiscard]] auto GetPhysicsWorld() const -> Ref<PhysicsWorld> { return m_PhysicsWorld; }
        [[nodiscard]] auto GetColliderlessRigidBodies() const -> const std::vector<std::string>& { return m_ColliderlessRigidBodies; }

    private:
        auto RenderScene(const Ref<SceneRenderer>& sceneRenderer) -> void;

        // Destroys an entity and its descendants (caller detaches the subtree root).
        auto DestroyEntityHierarchy(Entity entity) -> void;

        // Destroys everything queued via DestroyEntityDeferred this frame.
        auto FlushDestroyQueue() -> void;

    private:
        entt::registry m_Registry;
        std::unordered_map<UUID, EntityHandle> m_EntityMap;
        Ref<PhysicsWorld> m_PhysicsWorld;

        EnvironmentSettings m_EnvironmentSettings;
        ExposureSettings m_ExposureSettings;
        TonemapSettings m_TonemapSettings;
        BloomSettings m_BloomSettings;
        AmbientOcclusionSettings m_AmbientOcclusionSettings;
        ShadowSettings m_ShadowSettings;
        AntiAliasingSettings m_AntiAliasingSettings;
        ReflectionSettings m_ReflectionSettings;
        VolumetricFogSettings m_VolumetricFogSettings;

        std::vector<std::string> m_ColliderlessRigidBodies;
        std::vector<UUID> m_EntitiesToDestroy;

        friend class Entity;
    };
}
