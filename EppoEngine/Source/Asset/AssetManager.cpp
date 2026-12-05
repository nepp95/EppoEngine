#include "pch.h"
#include "Asset/AssetManager.h"

#include "Asset/AssetImporter.h"
#include "Project/Project.h"
#include "Utility/Json.h"

#include <nlohmann/json.hpp>

using json = nlohmann::json;

namespace Eppo
{
    namespace Utils
    {
        namespace
        {
            // Registries written on Windows before paths were stored generically use backslashes, which are an
            // ordinary filename character elsewhere. A registry path is always relative, so treat both as separators.
            auto NormalizeRegistryPath(std::string path) -> std::filesystem::path
            {
                std::ranges::replace(path, '\\', '/');
                return std::filesystem::path(path).lexically_normal();
            }
        }
    }

    AssetManager::AssetManager(std::map<AssetHandle, AssetMetadata>&& assetData, std::map<AssetHandle, PackedAssetData>&& packedAssets)
        : m_AssetData(std::move(assetData)), m_PackedAssets(std::move(packedAssets)), m_UsesPackedAssets(true)
    {}

    auto AssetManager::GetAssetTypeFromPath(const std::filesystem::path& path) -> AssetType
    {
        const auto ext = path.extension().string();

        if (ext == ".gltf" || ext == ".glb")
            return AssetType::Mesh;
        if (ext == ".epscene")
            return AssetType::Scene;
        if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp" || ext == ".hdr")
            return AssetType::Texture;
        if (ext == ".cs")
            return AssetType::Script;

        return AssetType::None;
    }

    auto AssetManager::CreateAsset(const std::filesystem::path& path, const Ref<Asset>& existingAsset) -> bool
    {
        EP_PROFILE_FN("AssetManager::CreateAsset");

        const AssetHandle handle = existingAsset ? existingAsset->Handle : UUID();
        const AssetMetadata metadata{
            .Handle = handle,
            .Type = GetAssetTypeFromPath(path),
            .Filepath = Project::GetAssetRelativeFilepath(path),
        };

        {
            std::scoped_lock lock(m_Mutex);

            if (m_AssetData.contains(handle))
            {
                Log::Error("Asset already contained in asset manager!");
                return false;
            }
            else
            {
                m_AssetData[handle] = metadata;
            }
        }

        SerializeAssetRegistry();

        return true;
    }

    auto AssetManager::GetOrLoadAsset(AssetHandle handle, const bool async) -> Ref<Asset>
    {
        EP_PROFILE_FN("AssetManager::GetOrLoadAsset");

        std::scoped_lock lock(m_Mutex);

        // Asset already loaded
        if (m_LoadedAssets.contains(handle))
            return m_LoadedAssets.at(handle);

        Ref<Asset> asset = nullptr;

        // Get placeholder asset if handle is reserved
        if (auto id = static_cast<uint64_t>(handle); id < 11)
            asset = GenerateAsset(handle);

        // Create asset instance
        if (!asset && !m_AssetData.contains(handle))
        {
            Log::Error("Failed to load asset with handle '{}'", handle);
            return nullptr;
        }

        const auto& metadata = m_AssetData.at(handle);

        if (!asset)
        {
            if (async)
            {
                // EP_ASSERT(!m_LoadFutures.contains(handle));

                // m_LoadFutures[handle] = std::async(std::launch::async, [this, handle, asset, metadata]()
                //{
                //     EP_PROFILE_FN("AssetManager::LoadAsset::Lambda");

                //    // Load asset here


                //    m_LoadedComplete.insert(handle);
                //});
            }
            else
            {
                if (const auto packedAsset = m_PackedAssets.find(handle); packedAsset != m_PackedAssets.end())
                {
                    asset = AssetImporter::ImportPackedAsset(handle, metadata, packedAsset->second.Payload);
                }
                else if (m_UsesPackedAssets && metadata.Type == AssetType::Scene)
                {
                    Log::Error("Packed scene '{}' has no payload", handle);
                    return nullptr;
                }
                else
                {
                    asset = AssetImporter::ImportAsset(handle, metadata);
                }
            }
        }

        if (!asset)
            return nullptr;

        asset->Handle = handle;
        m_LoadedAssets[handle] = asset;

        return asset;
    }

    auto AssetManager::Tick() -> void {}

    auto AssetManager::HasAssetData(AssetHandle handle) const -> bool
    {
        std::shared_lock lock(m_Mutex);
        return m_AssetData.contains(handle);
    }

    auto AssetManager::IsAssetLoaded(AssetHandle handle) const -> bool
    {
        std::shared_lock lock(m_Mutex);
        return m_LoadedAssets.contains(handle);
    }

    auto AssetManager::GetMetadata(AssetHandle handle) -> AssetMetadata&
    {
        return m_AssetData.at(handle);
    }

    auto AssetManager::GetMetadata(AssetHandle handle) const -> const AssetMetadata&
    {
        return m_AssetData.at(handle);
    }

    auto AssetManager::GetHandleForPath(const std::filesystem::path& path) const -> AssetHandle
    {
        // Registry stores asset-relative paths, so normalize whatever we get.
        const auto relative = path.is_absolute() ? Project::GetAssetRelativeFilepath(path) : path;

        std::shared_lock lock(m_Mutex);

        for (const auto& [handle, metadata] : m_AssetData)
        {
            if (metadata.Filepath == relative)
                return handle;
        }

        return 0;
    }

    auto AssetManager::UnloadAsset(const AssetHandle handle) -> bool
    {
        // Release the instance after the lock so a destructor cannot re-enter the manager.
        Ref<Asset> unloaded = nullptr;

        {
            std::scoped_lock lock(m_Mutex);

            const auto it = m_LoadedAssets.find(handle);
            if (it == m_LoadedAssets.end())
                return false;

            unloaded = std::move(it->second);
            m_LoadedAssets.erase(it);
        }

        return true;
    }

    auto AssetManager::UnloadAllLoadedAssets(const AssetHandle keep) -> void
    {
        // Release the instances after the lock so their destructors cannot re-enter the manager.
        std::vector<Ref<Asset>> unloaded;

        {
            std::scoped_lock lock(m_Mutex);

            for (auto it = m_LoadedAssets.begin(); it != m_LoadedAssets.end();)
            {
                const bool isKeptScene = keep && it->first == keep;
                const auto metadata = m_AssetData.find(it->first);
                const bool isRuntimeAsset = metadata != m_AssetData.end() && metadata->second.IsRuntimeAsset;

                if (isKeptScene || isRuntimeAsset)
                {
                    ++it;
                    continue;
                }

                unloaded.emplace_back(std::move(it->second));
                it = m_LoadedAssets.erase(it);
            }
        }

        if (!unloaded.empty())
            Log::Info("Unloaded {} loaded asset instance(s)", unloaded.size());
    }

    auto AssetManager::RemoveAsset(AssetHandle handle) -> void
    {
        {
            std::scoped_lock lock(m_Mutex);

            if (!m_AssetData.contains(handle))
            {
                Log::Warn("Tried to remove asset '{}' which is not in the registry!", handle);
                return;
            }

            m_AssetData.erase(handle);
            m_LoadedAssets.erase(handle);
        }

        SerializeAssetRegistry();
    }

    auto AssetManager::GetPlaceholderAsset(AssetType type) -> Ref<Asset>
    {
        // Reserved id's listed in UUID.cpp
        switch (type)
        {
            case AssetType::Mesh:
            {
                return GetOrLoadAsset<Mesh>(static_cast<uint64_t>(MeshPrimitiveType::Cube));
                break;
            }

            case AssetType::Scene:
            {
                EP_ASSERT(false);
                break;
            }

            case AssetType::Script:
            {
                EP_ASSERT(false);
                break;
            }

            case AssetType::Texture:
            {
                return GetOrLoadAsset<Image>(10);
                break;
            }
        }

        return nullptr;
    }

    auto AssetManager::SerializeAssetRegistry() const -> void
    {
        EP_PROFILE_FN("AssetManager::SerializeAssetRegistry");

        std::shared_lock lock(m_Mutex);

        json data;
        data["Assets"] = nlohmann::json::array();
        for (const auto& [handle, metadata] : m_AssetData)
        {
            if (metadata.Filepath.empty() || metadata.IsRuntimeAsset)
                continue;

            json asset;
            asset["Handle"] = handle;
            asset["Type"] = Utils::AssetTypeToString(metadata.Type);
            // Forward slashes read back correctly on every platform; native separators do not.
            asset["Filepath"] = metadata.Filepath.generic_string();
            data["Assets"].emplace_back(asset);
        }

        lock.unlock();
        FS::WriteText(Project::GetAssetsDirectory() / "AssetRegistry.json", data.dump(4), true);
    }

    auto AssetManager::DeserializeAssetRegistry() -> bool
    {
        EP_PROFILE_FN("AssetManager::DeserializeAssetRegistry");

        const auto path = Project::GetAssetsDirectory() / "AssetRegistry.json";
        if (!FS::Exists(path))
        {
            Log::Error("Could not deserialize asset registry!");
            return false;
        }

        std::ifstream stream(path);
        json data;

        try
        {
            data = json::parse(stream);
        }
        catch (const json::exception& ex)
        {
            Log::Error("Failed to parse asset registry file '{}'!", path);
            Log::Error("Parse error: {}", ex.what());
            return false;
        }

        if (!data.contains("Assets"))
            return false;

        std::scoped_lock lock(m_Mutex);

        for (const auto& e : data["Assets"])
        {
            const AssetHandle handle = e["Handle"].get<UUID>();

            const AssetMetadata metadata{
                .Handle = handle,
                .Type = Utils::AssetTypeFromString(e["Type"].get<std::string>()),
                .Filepath = Utils::NormalizeRegistryPath(e["Filepath"].get<std::string>()),
            };

            m_AssetData[handle] = metadata;
        }

        return true;
    }

    auto AssetManager::GenerateAsset(AssetHandle handle) -> Ref<Asset>
    {
        const auto id = static_cast<uint64_t>(handle);

        if (id > 0 && id < 10)
        {
            Ref<Mesh> mesh = Mesh::GenerateMeshPrimitive(static_cast<MeshPrimitiveType>(id));

            const AssetMetadata metadata{
                .Handle = handle,
                .Type = AssetType::Mesh,
                .IsRuntimeAsset = true,
            };

            m_AssetData[handle] = metadata;

            return mesh;
        }

        if (id == 10)
        {
            Ref<Image> image = Image::GenerateFallbackImage();

            const AssetMetadata metadata{
                .Handle = handle,
                .Type = AssetType::Texture,
                .IsRuntimeAsset = true,
            };

            m_AssetData[handle] = metadata;

            return image;
        }

        return nullptr;
    }
}
