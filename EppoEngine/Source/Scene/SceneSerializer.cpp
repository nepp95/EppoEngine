#include "pch.h"
#include "Scene/SceneSerializer.h"

#include "Scripting/ScriptEngine.h"
#include "Utility/Json.h"

#include <nlohmann/json.hpp>

using json = nlohmann::json;

namespace Eppo
{
    static std::vector<std::string> s_RelationshipRepairNotices;

    namespace
    {
        // Version 2 moved lighting to photometric units (lux, lumens, EV100 exposure). See MigrateLegacyLighting.
        constexpr uint32_t s_SceneVersion = 2;

        // Version 1 scenes were exposed with a plain multiplier. Scaling every light by the saturation luminance of a
        // camera at EV100 15 and exposing at EV100 15 reproduces the old image brightness in physical units.
        constexpr float s_LegacyLightScale = 1.2f * 32768.0f;
        constexpr float s_LegacyEV100 = 15.0f;

        auto ExposureModeToString(const ExposureMode mode) -> std::string_view
        {
            return mode == ExposureMode::Manual ? "Manual" : "Automatic";
        }

        auto ExposureModeFromString(const std::string_view mode) -> ExposureMode
        {
            return mode == "Manual" ? ExposureMode::Manual : ExposureMode::Automatic;
        }

        auto TonemapperToString(const Tonemapper tonemapper) -> std::string_view
        {
            switch (tonemapper)
            {
                case Tonemapper::AgXPunchy:
                    return "AgXPunchy";
                case Tonemapper::PbrNeutral:
                    return "PbrNeutral";
                case Tonemapper::Aces:
                    return "Aces";
                default:
                    return "AgX";
            }
        }

        auto TonemapperFromString(const std::string_view tonemapper) -> Tonemapper
        {
            if (tonemapper == "AgXPunchy")
                return Tonemapper::AgXPunchy;

            if (tonemapper == "PbrNeutral")
                return Tonemapper::PbrNeutral;

            if (tonemapper == "Aces")
                return Tonemapper::Aces;

            return Tonemapper::AgX;
        }
    }

    namespace Utils
    {
        // Serializes a single script field value to JSON as its natural type.
        auto SerializeScriptFieldData(const ScriptFieldValue& value) -> json
        {
            switch (value.Type)
            {
                case ScriptFieldType::Float:
                    return value.Get<float>();
                case ScriptFieldType::Double:
                    return value.Get<double>();
                case ScriptFieldType::Bool:
                    return value.Get<uint8_t>() != 0;
                case ScriptFieldType::Char:
                    return value.Get<uint16_t>();
                case ScriptFieldType::Int16:
                    return value.Get<int16_t>();
                case ScriptFieldType::Int32:
                    return value.Get<int32_t>();
                case ScriptFieldType::Int64:
                    return value.Get<int64_t>();
                case ScriptFieldType::Byte:
                    return value.Get<uint8_t>();
                case ScriptFieldType::UInt16:
                    return value.Get<uint16_t>();
                case ScriptFieldType::UInt32:
                    return value.Get<uint32_t>();
                case ScriptFieldType::UInt64:
                    return value.Get<uint64_t>();
                case ScriptFieldType::Vector2:
                    return value.Get<glm::vec2>();
                case ScriptFieldType::Vector3:
                    return value.Get<glm::vec3>();
                case ScriptFieldType::Vector4:
                    return value.Get<glm::vec4>();
                case ScriptFieldType::Entity:
                    return value.Get<uint64_t>();
                default:
                    return nullptr;
            }
        }

        // Reads a JSON value back into a typed field buffer.
        auto DeserializeScriptFieldData(const json& data, const ScriptFieldType type) -> ScriptFieldValue
        {
            ScriptFieldValue value;
            value.Type = type;

            switch (type)
            {
                case ScriptFieldType::Float:
                    value.Set<float>(data.get<float>());
                    break;
                case ScriptFieldType::Double:
                    value.Set<double>(data.get<double>());
                    break;
                case ScriptFieldType::Bool:
                    value.Set<uint8_t>(data.get<bool>() ? 1 : 0);
                    break;
                case ScriptFieldType::Char:
                    value.Set<uint16_t>(data.get<uint16_t>());
                    break;
                case ScriptFieldType::Int16:
                    value.Set<int16_t>(data.get<int16_t>());
                    break;
                case ScriptFieldType::Int32:
                    value.Set<int32_t>(data.get<int32_t>());
                    break;
                case ScriptFieldType::Int64:
                    value.Set<int64_t>(data.get<int64_t>());
                    break;
                case ScriptFieldType::Byte:
                    value.Set<uint8_t>(data.get<uint8_t>());
                    break;
                case ScriptFieldType::UInt16:
                    value.Set<uint16_t>(data.get<uint16_t>());
                    break;
                case ScriptFieldType::UInt32:
                    value.Set<uint32_t>(data.get<uint32_t>());
                    break;
                case ScriptFieldType::UInt64:
                    value.Set<uint64_t>(data.get<uint64_t>());
                    break;
                case ScriptFieldType::Vector2:
                    value.Set<glm::vec2>(data.get<glm::vec2>());
                    break;
                case ScriptFieldType::Vector3:
                    value.Set<glm::vec3>(data.get<glm::vec3>());
                    break;
                case ScriptFieldType::Vector4:
                    value.Set<glm::vec4>(data.get<glm::vec4>());
                    break;
                case ScriptFieldType::Entity:
                    value.Set<uint64_t>(data.get<uint64_t>());
                    break;
                default:
                    Log::Warn("Skipping script field with unsupported type {}", static_cast<uint8_t>(type));
                    break;
            }

            return value;
        }
    }

    SceneSerializer::SceneSerializer(const Ref<Scene>& scene)
        : m_SceneContext(scene)
    {}

    auto SceneSerializer::Serialize(const std::filesystem::path& path) const -> bool
    {
        EP_PROFILE_FN("SceneSerializer::Serialize");

        std::string sceneName = path.stem().string();
        Log::Info("Serializing scene '{}'", sceneName);

        json data;
        data["Scene"]["Name"] = sceneName;
        data["Scene"]["Handle"] = m_SceneContext->Handle;

        data["Scene"]["Version"] = s_SceneVersion;

        const auto& env = m_SceneContext->GetEnvironmentSettings();
        data["Scene"]["Environment"]["SkyboxHandle"] = env.SkyboxHandle;
        data["Scene"]["Environment"]["ZenithColor"] = env.ZenithColor;
        data["Scene"]["Environment"]["HorizonColor"] = env.HorizonColor;
        data["Scene"]["Environment"]["GroundColor"] = env.GroundColor;
        data["Scene"]["Environment"]["Intensity"] = env.Intensity;
        data["Scene"]["Environment"]["ClampSkyboxSun"] = env.ClampSkyboxSun;
        data["Scene"]["Environment"]["PhysicalSky"] = env.PhysicalSky;
        data["Scene"]["Environment"]["Atmosphere"]["RayleighScale"] = env.Atmosphere.RayleighScale;
        data["Scene"]["Environment"]["Atmosphere"]["MieScale"] = env.Atmosphere.MieScale;
        data["Scene"]["Environment"]["Atmosphere"]["MieAnisotropy"] = env.Atmosphere.MieAnisotropy;
        data["Scene"]["Environment"]["Atmosphere"]["OzoneScale"] = env.Atmosphere.OzoneScale;
        data["Scene"]["Environment"]["Atmosphere"]["GroundAlbedo"] = env.Atmosphere.GroundAlbedo;

        const auto& exposure = m_SceneContext->GetExposureSettings();
        data["Scene"]["Exposure"]["Mode"] = ExposureModeToString(exposure.Mode);
        data["Scene"]["Exposure"]["EV100"] = exposure.EV100;
        data["Scene"]["Exposure"]["Compensation"] = exposure.Compensation;
        data["Scene"]["Exposure"]["MinEV100"] = exposure.MinEV100;
        data["Scene"]["Exposure"]["MaxEV100"] = exposure.MaxEV100;
        data["Scene"]["Exposure"]["AdaptationSpeedUp"] = exposure.AdaptationSpeedUp;
        data["Scene"]["Exposure"]["AdaptationSpeedDown"] = exposure.AdaptationSpeedDown;

        data["Scene"]["Tonemap"]["Operator"] = TonemapperToString(m_SceneContext->GetTonemapSettings().Operator);

        const auto& bloom = m_SceneContext->GetBloomSettings();
        data["Scene"]["Bloom"]["Intensity"] = bloom.Intensity;
        data["Scene"]["Bloom"]["Radius"] = bloom.Radius;

        const auto& ambientOcclusion = m_SceneContext->GetAmbientOcclusionSettings();
        data["Scene"]["AmbientOcclusion"]["Enabled"] = ambientOcclusion.Enabled;
        data["Scene"]["AmbientOcclusion"]["Radius"] = ambientOcclusion.Radius;
        data["Scene"]["AmbientOcclusion"]["Falloff"] = ambientOcclusion.Falloff;
        data["Scene"]["AmbientOcclusion"]["Power"] = ambientOcclusion.Power;
        data["Scene"]["AmbientOcclusion"]["Intensity"] = ambientOcclusion.Intensity;
        data["Scene"]["AmbientOcclusion"]["Quality"] = static_cast<uint32_t>(ambientOcclusion.Quality);

        const auto& shadows = m_SceneContext->GetShadowSettings();
        data["Scene"]["Shadows"]["ContactShadows"] = shadows.ContactShadows;
        data["Scene"]["Shadows"]["ContactShadowLength"] = shadows.ContactShadowLength;

        const auto& fog = m_SceneContext->GetVolumetricFogSettings();
        data["Scene"]["VolumetricFog"]["Enabled"] = fog.Enabled;
        data["Scene"]["VolumetricFog"]["Density"] = fog.Density;
        data["Scene"]["VolumetricFog"]["HeightFalloff"] = fog.HeightFalloff;
        data["Scene"]["VolumetricFog"]["BaseHeight"] = fog.BaseHeight;
        data["Scene"]["VolumetricFog"]["Albedo"] = fog.Albedo;
        data["Scene"]["VolumetricFog"]["Anisotropy"] = fog.Anisotropy;
        data["Scene"]["VolumetricFog"]["MaxDistance"] = fog.MaxDistance;

        data["Scene"]["AntiAliasing"]["Mode"] = static_cast<uint32_t>(m_SceneContext->GetAntiAliasingSettings().Mode);

        const auto& reflections = m_SceneContext->GetReflectionSettings();
        data["Scene"]["Reflections"]["Enabled"] = reflections.Enabled;
        data["Scene"]["Reflections"]["MaxRoughness"] = reflections.MaxRoughness;
        data["Scene"]["Reflections"]["Thickness"] = reflections.Thickness;
        data["Scene"]["Reflections"]["Quality"] = static_cast<uint32_t>(reflections.Quality);

        auto entities = json::array();

        m_SceneContext->SortEntitiesByID();

        m_SceneContext->ForEachEntity(
            [&](const Entity entity) -> void
            {
                SerializeEntity(entities, entity);
            }
        );

        data["Scene"]["Entities"] = entities;
        FS::WriteText(path, data.dump(4), true);

        return true;
    }

    auto SceneSerializer::Deserialize(const std::filesystem::path& path) const -> bool
    {
        EP_PROFILE_FN("SceneSerializer::Deserialize");

        std::ifstream stream(path);
        json data;

        try
        {
            data = json::parse(stream);
        }
        catch (const json::exception& ex)
        {
            Log::Error("Failed to parse scene file '{}'!", path);
            Log::Error("Parse error: {}", ex.what());
            return false;
        }

        return DeserializeScene(data);
    }

    auto SceneSerializer::Deserialize(const Buffer& buffer) const -> bool
    {
        EP_PROFILE_FN("SceneSerializer::Deserialize");

        json data;

        try
        {
            data = json::parse(buffer.Data, buffer.Data + buffer.Size);
        }
        catch (const json::exception& ex)
        {
            Log::Error("Failed to parse packed scene bytes!");
            Log::Error("Parse error: {}", ex.what());
            return false;
        }

        return DeserializeScene(data);
    }

    auto SceneSerializer::ConsumeRelationshipRepairNotices() -> std::vector<std::string>
    {
        std::vector<std::string> notices = std::move(s_RelationshipRepairNotices);
        s_RelationshipRepairNotices.clear();
        return notices;
    }

    auto SceneSerializer::DeserializeScene(const json& data) const -> bool
    {
        const auto sceneName = data["Scene"]["Name"].get<std::string>();
        Log::Info("Deserializing scene '{}'", sceneName);

        const uint32_t version = data["Scene"].value("Version", 1u);
        if (version > s_SceneVersion)
            Log::Warn("Scene '{}' was saved by a newer version ({}) of the engine; loading what is understood.", sceneName, version);

        // Every settings block is optional: scenes saved before it existed keep the defaults.
        if (data["Scene"].contains("Environment"))
        {
            const auto& envJson = data["Scene"]["Environment"];
            auto& env = m_SceneContext->GetEnvironmentSettings();

            env.SkyboxHandle = envJson.value("SkyboxHandle", env.SkyboxHandle);
            env.ZenithColor = envJson.value("ZenithColor", env.ZenithColor);
            env.HorizonColor = envJson.value("HorizonColor", env.HorizonColor);
            env.GroundColor = envJson.value("GroundColor", env.GroundColor);
            env.Intensity = envJson.value("Intensity", env.Intensity);
            env.ClampSkyboxSun = envJson.value("ClampSkyboxSun", env.ClampSkyboxSun);
            env.PhysicalSky = envJson.value("PhysicalSky", env.PhysicalSky);

            if (envJson.contains("Atmosphere"))
            {
                const auto& atmosphereJson = envJson["Atmosphere"];
                auto& atmosphere = env.Atmosphere;
                atmosphere.RayleighScale = atmosphereJson.value("RayleighScale", atmosphere.RayleighScale);
                atmosphere.MieScale = atmosphereJson.value("MieScale", atmosphere.MieScale);
                atmosphere.MieAnisotropy = atmosphereJson.value("MieAnisotropy", atmosphere.MieAnisotropy);
                atmosphere.OzoneScale = atmosphereJson.value("OzoneScale", atmosphere.OzoneScale);
                atmosphere.GroundAlbedo = atmosphereJson.value("GroundAlbedo", atmosphere.GroundAlbedo);
            }
        }

        if (data["Scene"].contains("Exposure"))
        {
            const auto& exposureJson = data["Scene"]["Exposure"];
            auto& exposure = m_SceneContext->GetExposureSettings();

            exposure.Mode = ExposureModeFromString(exposureJson.value("Mode", std::string(ExposureModeToString(exposure.Mode))));
            exposure.EV100 = exposureJson.value("EV100", exposure.EV100);
            exposure.Compensation = exposureJson.value("Compensation", exposure.Compensation);
            exposure.MinEV100 = exposureJson.value("MinEV100", exposure.MinEV100);
            exposure.MaxEV100 = exposureJson.value("MaxEV100", exposure.MaxEV100);
            exposure.AdaptationSpeedUp = exposureJson.value("AdaptationSpeedUp", exposure.AdaptationSpeedUp);
            exposure.AdaptationSpeedDown = exposureJson.value("AdaptationSpeedDown", exposure.AdaptationSpeedDown);
        }

        if (data["Scene"].contains("Tonemap"))
        {
            auto& tonemap = m_SceneContext->GetTonemapSettings();
            tonemap.Operator =
                TonemapperFromString(data["Scene"]["Tonemap"].value("Operator", std::string(TonemapperToString(tonemap.Operator))));
        }

        // Version 1 bloom used a brightness threshold; the energy-conserving bloom starts from its defaults instead.
        if (data["Scene"].contains("Bloom") && version >= 2)
        {
            const auto& bloomJson = data["Scene"]["Bloom"];
            auto& bloom = m_SceneContext->GetBloomSettings();

            bloom.Intensity = bloomJson.value("Intensity", bloom.Intensity);
            bloom.Radius = bloomJson.value("Radius", bloom.Radius);
        }

        // Version 1 lit scenes in unitless intensities with a linear exposure multiplier. Keep their brightness by
        // expressing the same light in physical units under an equivalent manual exposure (lights follow below).
        if (version < 2)
        {
            const auto& envJson = data["Scene"].contains("Environment") ? data["Scene"]["Environment"] : json::object();
            const float legacyExposure = glm::max(envJson.value("Exposure", 1.0f), 1e-4f);

            m_SceneContext->GetEnvironmentSettings().Intensity = envJson.value("AmbientIntensity", 1.0f) * s_LegacyLightScale;

            auto& exposure = m_SceneContext->GetExposureSettings();
            exposure.Mode = ExposureMode::Manual;
            exposure.EV100 = s_LegacyEV100 - glm::log2(legacyExposure);
        }

        // Scenes from before GTAO stored "Ssao"; its radius and intensity carry over.
        const char* ambientOcclusionKey = data["Scene"].contains("AmbientOcclusion") ? "AmbientOcclusion" : "Ssao";
        if (data["Scene"].contains(ambientOcclusionKey))
        {
            const auto& aoJson = data["Scene"][ambientOcclusionKey];
            auto& ambientOcclusion = m_SceneContext->GetAmbientOcclusionSettings();

            ambientOcclusion.Enabled = aoJson.value("Enabled", ambientOcclusion.Enabled);
            ambientOcclusion.Radius = aoJson.value("Radius", ambientOcclusion.Radius);
            ambientOcclusion.Falloff = aoJson.value("Falloff", ambientOcclusion.Falloff);
            ambientOcclusion.Intensity = aoJson.value("Intensity", ambientOcclusion.Intensity);

            if (std::string_view(ambientOcclusionKey) == "AmbientOcclusion")
            {
                ambientOcclusion.Power = aoJson.value("Power", ambientOcclusion.Power);
                const uint32_t quality = aoJson.value("Quality", static_cast<uint32_t>(ambientOcclusion.Quality));
                ambientOcclusion.Quality = static_cast<AmbientOcclusionQuality>(glm::min(quality, 3u));
            }
        }

        if (data["Scene"].contains("Shadows"))
        {
            const auto& shadowJson = data["Scene"]["Shadows"];
            auto& shadows = m_SceneContext->GetShadowSettings();

            shadows.ContactShadows = shadowJson.value("ContactShadows", shadows.ContactShadows);
            shadows.ContactShadowLength = shadowJson.value("ContactShadowLength", shadows.ContactShadowLength);
        }

        if (data["Scene"].contains("VolumetricFog"))
        {
            const auto& fogJson = data["Scene"]["VolumetricFog"];
            auto& fog = m_SceneContext->GetVolumetricFogSettings();

            fog.Enabled = fogJson.value("Enabled", fog.Enabled);
            fog.Density = fogJson.value("Density", fog.Density);
            fog.HeightFalloff = fogJson.value("HeightFalloff", fog.HeightFalloff);
            fog.BaseHeight = fogJson.value("BaseHeight", fog.BaseHeight);
            fog.Albedo = fogJson.value("Albedo", fog.Albedo);
            fog.Anisotropy = fogJson.value("Anisotropy", fog.Anisotropy);
            fog.MaxDistance = fogJson.value("MaxDistance", fog.MaxDistance);
        }

        if (data["Scene"].contains("AntiAliasing"))
        {
            auto& antiAliasing = m_SceneContext->GetAntiAliasingSettings();
            const uint32_t mode = data["Scene"]["AntiAliasing"].value("Mode", static_cast<uint32_t>(antiAliasing.Mode));
            antiAliasing.Mode = static_cast<AntiAliasingMode>(glm::min(mode, 1u));
        }

        if (data["Scene"].contains("Reflections"))
        {
            const auto& reflectionJson = data["Scene"]["Reflections"];
            auto& reflections = m_SceneContext->GetReflectionSettings();

            reflections.Enabled = reflectionJson.value("Enabled", reflections.Enabled);
            reflections.MaxRoughness = reflectionJson.value("MaxRoughness", reflections.MaxRoughness);
            reflections.Thickness = reflectionJson.value("Thickness", reflections.Thickness);
            const uint32_t quality = reflectionJson.value("Quality", static_cast<uint32_t>(reflections.Quality));
            reflections.Quality = static_cast<ReflectionQuality>(glm::min(quality, 3u));
        }

        auto& entities = data["Scene"]["Entities"];
        if (entities.empty())
        {
            Log::Warn("Scene '{}' has no entities, are you sure this is correct?", sceneName);
            return true;
        }

        for (auto& entity : entities)
        {
            // ID
            if (!entity.contains("IDComponent"))
            {
                Log::Warn("Entity did not have a unique identifier, skipping...");
                continue;
            }

            const auto entityId = entity["IDComponent"]["ID"].get<UUID>();

            // Tag
            if (!entity.contains("TagComponent"))
            {
                Log::Warn("Entity did not have a tag, skipping...");
                continue;
            }

            const auto entityName = entity["TagComponent"]["Tag"].get<std::string>();

            // Create new entity
            Entity newEntity = m_SceneContext->CreateEntityWithUUID(entityId, entityName);
            Log::Info("Deserializing entity '{}' ({})", entityName, entityId);

            if (entity.contains("TransformComponent"))
            {
                auto& c = entity["TransformComponent"];
                auto& nc = newEntity.GetComponent<TransformComponent>();
                nc.Translation = c["Translation"].get<glm::vec3>();
                nc.Rotation = c["Rotation"].get<glm::vec3>();
                nc.Scale = c["Scale"].get<glm::vec3>();
            }

            if (entity.contains("RelationshipComponent"))
            {
                auto& c = entity["RelationshipComponent"];
                auto& nc = newEntity.AddComponent<RelationshipComponent>();
                nc.Parent = c["Parent"].get<UUID>();
                if (c.contains("Children"))
                {
                    for (auto& child : c["Children"])
                        nc.Children.emplace_back(child.get<UUID>());
                }
            }

            if (entity.contains("MeshComponent"))
            {
                auto& c = entity["MeshComponent"];
                auto& nc = newEntity.AddComponent<MeshComponent>();
                nc.MeshHandle = c["MeshHandle"].get<AssetHandle>();
            }

            if (entity.contains("CameraComponent"))
            {
                auto& c = entity["CameraComponent"];
                auto& nc = newEntity.AddComponent<CameraComponent>();
                nc.Primary = c["Primary"].get<bool>();
                nc.Camera.SetPerspective(c["VerticalFov"].get<float>(), c["NearClip"].get<float>(), c["FarClip"].get<float>());
            }

            if (entity.contains("DirectionalLightComponent"))
            {
                auto& c = entity["DirectionalLightComponent"];
                auto& nc = newEntity.AddComponent<DirectionalLightComponent>();
                nc.Color = c.value("Color", nc.Color);
                nc.Intensity = c.value("Intensity", nc.Intensity);
                nc.AngularDiameter = c.value("AngularDiameter", nc.AngularDiameter);

                // Unitless intensity -> lux
                if (version < 2)
                    nc.Intensity = c.value("Intensity", 1.0f) * s_LegacyLightScale;
            }

            if (entity.contains("PointLightComponent"))
            {
                auto& c = entity["PointLightComponent"];
                auto& nc = newEntity.AddComponent<PointLightComponent>();
                nc.Color = c.value("Color", nc.Color);
                nc.Intensity = c.value("Intensity", nc.Intensity);
                nc.Range = c.value("Range", nc.Range);

                // Unitless intensity was applied like candela; store it as luminous power (lm = cd * 4pi).
                if (version < 2)
                    nc.Intensity = c.value("Intensity", 10.0f) * s_LegacyLightScale * 4.0f * glm::pi<float>();
            }

            if (entity.contains("ScriptComponent"))
            {
                auto& c = entity["ScriptComponent"];
                auto& nc = newEntity.AddComponent<ScriptComponent>();
                nc.ClassName = c["ClassName"].get<std::string>();

                if (c.contains("Fields") && c["Fields"].is_array() && !c["Fields"].empty())
                {
                    if (ScriptFieldMap* fieldMap = GetScriptFields(newEntity.GetUUID()); !fieldMap)
                    {
                        Log::Warn(
                            "Script field values for entity '{}' were not loaded: the script runtime is not initialized.",
                            newEntity.GetName()
                        );
                    }
                    else
                    {
                        for (auto& field : c["Fields"])
                        {
                            const auto name = field["Name"].get<std::string>();
                            const auto type = static_cast<ScriptFieldType>(field["Type"].get<uint8_t>());
                            (*fieldMap)[name] = Utils::DeserializeScriptFieldData(field["Data"], type);
                        }
                    }
                }
            }

            if (entity.contains("RigidBodyComponent"))
            {
                auto& c = entity["RigidBodyComponent"];
                auto& nc = newEntity.AddComponent<RigidBodyComponent>();
                nc.Type = static_cast<RigidBodyComponent::BodyType>(c["Type"].get<uint8_t>());
                nc.GravityScale = c["GravityScale"].get<float>();
                nc.LinearDamping = c["LinearDamping"].get<float>();
                nc.AngularDamping = c["AngularDamping"].get<float>();
                nc.LockLinearX = c.value("LockLinearX", false);
                nc.LockLinearY = c.value("LockLinearY", false);
                nc.LockLinearZ = c.value("LockLinearZ", false);
                nc.LockAngularX = c.value("LockAngularX", false);
                nc.LockAngularY = c.value("LockAngularY", false);
                nc.LockAngularZ = c.value("LockAngularZ", false);
            }

            if (entity.contains("BoxColliderComponent"))
            {
                auto& c = entity["BoxColliderComponent"];
                auto& nc = newEntity.AddComponent<BoxColliderComponent>();
                nc.HalfSize = c["HalfSize"].get<glm::vec3>();
                nc.Offset = c["Offset"].get<glm::vec3>();
                nc.Density = c["Density"].get<float>();
                nc.Friction = c["Friction"].get<float>();
                nc.Restitution = c["Restitution"].get<float>();
            }

            if (entity.contains("SphereColliderComponent"))
            {
                auto& c = entity["SphereColliderComponent"];
                auto& nc = newEntity.AddComponent<SphereColliderComponent>();
                nc.Radius = c["Radius"].get<float>();
                nc.Offset = c["Offset"].get<glm::vec3>();
                nc.Density = c["Density"].get<float>();
                nc.Friction = c["Friction"].get<float>();
                nc.Restitution = c["Restitution"].get<float>();
            }

            if (entity.contains("CapsuleColliderComponent"))
            {
                auto& c = entity["CapsuleColliderComponent"];
                auto& nc = newEntity.AddComponent<CapsuleColliderComponent>();
                nc.Radius = c["Radius"].get<float>();
                nc.Height = c["Height"].get<float>();
                nc.Offset = c["Offset"].get<glm::vec3>();
                nc.Density = c["Density"].get<float>();
                nc.Friction = c["Friction"].get<float>();
                nc.Restitution = c["Restitution"].get<float>();
            }

            if (entity.contains("CylinderColliderComponent"))
            {
                auto& c = entity["CylinderColliderComponent"];
                auto& nc = newEntity.AddComponent<CylinderColliderComponent>();
                nc.Radius = c["Radius"].get<float>();
                nc.Height = c["Height"].get<float>();
                nc.Offset = c["Offset"].get<glm::vec3>();
                nc.Density = c["Density"].get<float>();
                nc.Friction = c["Friction"].get<float>();
                nc.Restitution = c["Restitution"].get<float>();
            }
        }

        RepairRelationships(sceneName);

        return true;
    }

    auto SceneSerializer::SerializeEntity(nlohmann::json& data, const Entity entity) const -> void
    {
        EP_PROFILE_FN("SceneSerializer::SerializeEntity");
        EP_ASSERT(entity.HasComponent<IDComponent>() && entity.HasComponent<TagComponent>());

        Log::Info("Serializing entity '{}' ({})", entity.GetName(), entity.GetUUID());
        json e;

        e["IDComponent"]["ID"] = entity.GetUUID();
        e["TagComponent"]["Tag"] = entity.GetName();

        if (entity.HasComponent<TransformComponent>())
        {
            const auto& c = entity.GetComponent<TransformComponent>();
            e["TransformComponent"]["Translation"] = c.Translation;
            e["TransformComponent"]["Rotation"] = c.Rotation;
            e["TransformComponent"]["Scale"] = c.Scale;
        }

        if (entity.HasComponent<MeshComponent>())
        {
            const auto& c = entity.GetComponent<MeshComponent>();
            e["MeshComponent"]["MeshHandle"] = c.MeshHandle;
        }

        if (entity.HasComponent<CameraComponent>())
        {
            const auto& c = entity.GetComponent<CameraComponent>();
            e["CameraComponent"]["Primary"] = c.Primary;
            e["CameraComponent"]["VerticalFov"] = c.Camera.GetPerspectiveVerticalFov();
            e["CameraComponent"]["NearClip"] = c.Camera.GetPerspectiveNearClip();
            e["CameraComponent"]["FarClip"] = c.Camera.GetPerspectiveFarClip();
        }

        if (entity.HasComponent<DirectionalLightComponent>())
        {
            const auto& c = entity.GetComponent<DirectionalLightComponent>();
            e["DirectionalLightComponent"]["Color"] = c.Color;
            e["DirectionalLightComponent"]["Intensity"] = c.Intensity;
            e["DirectionalLightComponent"]["AngularDiameter"] = c.AngularDiameter;
        }

        if (entity.HasComponent<PointLightComponent>())
        {
            const auto& c = entity.GetComponent<PointLightComponent>();
            e["PointLightComponent"]["Color"] = c.Color;
            e["PointLightComponent"]["Intensity"] = c.Intensity;
            e["PointLightComponent"]["Range"] = c.Range;
        }

        if (entity.HasComponent<RelationshipComponent>())
        {
            const auto& c = entity.GetComponent<RelationshipComponent>();
            // Emit only for entities in a hierarchy, keeping flat scenes unchanged.
            if (c.Parent || !c.Children.empty())
            {
                e["RelationshipComponent"]["Parent"] = c.Parent;
                auto children = json::array();
                for (const UUID child : c.Children)
                    children.emplace_back(child);
                e["RelationshipComponent"]["Children"] = children;
            }
        }

        if (entity.HasComponent<ScriptComponent>())
        {
            const auto& c = entity.GetComponent<ScriptComponent>();
            e["ScriptComponent"]["ClassName"] = c.ClassName;

            auto fields = json::array();
            const auto* fieldMap = FindScriptFields(entity.GetUUID());
            if (fieldMap)
            {
                for (const auto& [name, value] : *fieldMap)
                {
                    if (value.Type == ScriptFieldType::None)
                        continue;

                    json field;
                    field["Name"] = name;
                    field["Type"] = static_cast<uint8_t>(value.Type);
                    field["Data"] = Utils::SerializeScriptFieldData(value);
                    fields.emplace_back(field);
                }
            }
            e["ScriptComponent"]["Fields"] = fields;
        }

        if (entity.HasComponent<RigidBodyComponent>())
        {
            const auto& c = entity.GetComponent<RigidBodyComponent>();
            e["RigidBodyComponent"]["Type"] = static_cast<uint8_t>(c.Type);
            e["RigidBodyComponent"]["GravityScale"] = c.GravityScale;
            e["RigidBodyComponent"]["LinearDamping"] = c.LinearDamping;
            e["RigidBodyComponent"]["AngularDamping"] = c.AngularDamping;
            e["RigidBodyComponent"]["LockLinearX"] = c.LockLinearX;
            e["RigidBodyComponent"]["LockLinearY"] = c.LockLinearY;
            e["RigidBodyComponent"]["LockLinearZ"] = c.LockLinearZ;
            e["RigidBodyComponent"]["LockAngularX"] = c.LockAngularX;
            e["RigidBodyComponent"]["LockAngularY"] = c.LockAngularY;
            e["RigidBodyComponent"]["LockAngularZ"] = c.LockAngularZ;
        }

        if (entity.HasComponent<BoxColliderComponent>())
        {
            const auto& c = entity.GetComponent<BoxColliderComponent>();
            e["BoxColliderComponent"]["HalfSize"] = c.HalfSize;
            e["BoxColliderComponent"]["Offset"] = c.Offset;
            e["BoxColliderComponent"]["Density"] = c.Density;
            e["BoxColliderComponent"]["Friction"] = c.Friction;
            e["BoxColliderComponent"]["Restitution"] = c.Restitution;
        }

        if (entity.HasComponent<SphereColliderComponent>())
        {
            const auto& c = entity.GetComponent<SphereColliderComponent>();
            e["SphereColliderComponent"]["Radius"] = c.Radius;
            e["SphereColliderComponent"]["Offset"] = c.Offset;
            e["SphereColliderComponent"]["Density"] = c.Density;
            e["SphereColliderComponent"]["Friction"] = c.Friction;
            e["SphereColliderComponent"]["Restitution"] = c.Restitution;
        }

        if (entity.HasComponent<CapsuleColliderComponent>())
        {
            const auto& c = entity.GetComponent<CapsuleColliderComponent>();
            e["CapsuleColliderComponent"]["Radius"] = c.Radius;
            e["CapsuleColliderComponent"]["Height"] = c.Height;
            e["CapsuleColliderComponent"]["Offset"] = c.Offset;
            e["CapsuleColliderComponent"]["Density"] = c.Density;
            e["CapsuleColliderComponent"]["Friction"] = c.Friction;
            e["CapsuleColliderComponent"]["Restitution"] = c.Restitution;
        }

        if (entity.HasComponent<CylinderColliderComponent>())
        {
            const auto& c = entity.GetComponent<CylinderColliderComponent>();
            e["CylinderColliderComponent"]["Radius"] = c.Radius;
            e["CylinderColliderComponent"]["Height"] = c.Height;
            e["CylinderColliderComponent"]["Offset"] = c.Offset;
            e["CylinderColliderComponent"]["Density"] = c.Density;
            e["CylinderColliderComponent"]["Friction"] = c.Friction;
            e["CylinderColliderComponent"]["Restitution"] = c.Restitution;
        }

        data.emplace_back(e);
    }

    auto SceneSerializer::FindScriptFields(const UUID entityId) const -> const ScriptFieldMap*
    {
        return ScriptEngine::IsInitialized() ? ScriptEngine::Get().TryGetFieldMap(entityId) : nullptr;
    }

    auto SceneSerializer::GetScriptFields(const UUID entityId) const -> ScriptFieldMap*
    {
        return ScriptEngine::IsInitialized() ? &ScriptEngine::Get().GetFieldMap(entityId) : nullptr;
    }

    auto SceneSerializer::RepairRelationships(const std::string& sceneName) const -> void
    {
        std::vector<std::string> repairs;
        bool changed = true;
        while (changed)
        {
            changed = false;
            std::unordered_set<UUID> invalidRelationships;

            m_SceneContext->ForEachEntity(
                [&](const Entity entity) -> void
                {
                    if (!entity.HasComponent<RelationshipComponent>())
                        return;

                    const auto& relationship = entity.GetComponent<RelationshipComponent>();
                    if (!relationship.Parent)
                        return;

                    const Entity parent = m_SceneContext->GetEntityByUUID(relationship.Parent);
                    const bool listedByParent = parent && parent.HasComponent<RelationshipComponent>() && [&]
                    {
                        const auto& children = parent.GetComponent<RelationshipComponent>().Children;
                        return std::find(children.begin(), children.end(), entity.GetUUID()) != children.end();
                    }();

                    std::unordered_set<UUID> visited{ entity.GetUUID() };
                    Entity ancestor = parent;
                    bool cyclic = false;
                    while (ancestor)
                    {
                        if (!visited.insert(ancestor.GetUUID()).second)
                        {
                            cyclic = true;
                            break;
                        }

                        const UUID ancestorParent = ancestor.HasComponent<RelationshipComponent>()
                            ? ancestor.GetComponent<RelationshipComponent>().Parent
                            : UUID(0);
                        ancestor = ancestorParent ? m_SceneContext->GetEntityByUUID(ancestorParent) : Entity{};
                    }

                    if (!listedByParent || cyclic)
                        invalidRelationships.insert(entity.GetUUID());
                }
            );

            for (const UUID entityId : invalidRelationships)
            {
                Entity entity = m_SceneContext->GetEntityByUUID(entityId);
                if (!entity || !entity.HasComponent<RelationshipComponent>())
                    continue;

                repairs.push_back(fmt::format("'{}' had an inconsistent relationship; detached to root.", entity.GetName()));
                m_SceneContext->SetParent(entity, {});
                changed = true;
            }

            m_SceneContext->ForEachEntity(
                [&](const Entity entity)
                {
                    if (!entity.HasComponent<RelationshipComponent>())
                        return;

                    auto& relationship = entity.GetComponent<RelationshipComponent>();
                    const size_t oldSize = relationship.Children.size();
                    std::erase_if(
                        relationship.Children,
                        [&](const UUID childId) -> bool
                        {
                            const Entity child = m_SceneContext->GetEntityByUUID(childId);
                            return !child || !child.HasComponent<RelationshipComponent>() ||
                                child.GetComponent<RelationshipComponent>().Parent != entity.GetUUID();
                        }
                    );
                    std::unordered_set<UUID> uniqueChildren;
                    std::erase_if(
                        relationship.Children,
                        [&](const UUID childId) -> bool
                        {
                            return !uniqueChildren.insert(childId).second;
                        }
                    );
                    changed |= oldSize != relationship.Children.size();

                    if (!relationship.Parent && relationship.Children.empty())
                    {
                        entity.RemoveComponent<RelationshipComponent>();
                        changed = true;
                    }
                }
            );
        }

        for (const std::string& repair : repairs)
        {
            Log::Warn("Scene '{}' relationship repaired: {}", sceneName, repair);
            s_RelationshipRepairNotices.push_back(fmt::format("Scene '{}': {}", sceneName, repair));
        }
    }
}
