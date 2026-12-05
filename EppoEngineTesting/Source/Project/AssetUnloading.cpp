#include "TestSupport/EppoTest.h"
#include "TestSupport/TempDir.h"

#include "Asset/AssetManager.h"
#include "Project/Project.h"
#include "Scene/Scene.h"
#include "Scene/SceneSerializer.h"

using namespace Eppo;

namespace
{
    // A project with two packed scenes. Packed payloads need no GPU and no scene file on disk,
    // so these tests also run on headless machines.
    class PackedSceneFixture
    {
    public:
        static constexpr uint64_t FirstHandle = 500;
        static constexpr uint64_t SecondHandle = 501;

        PackedSceneFixture()
            : m_Previous(Project::GetActive())
        {
            const auto projectDirectory = m_Directory.File("Project");
            std::filesystem::create_directories(projectDirectory / "Assets" / "Scenes");

            std::map<AssetHandle, AssetMetadata> registry;
            std::map<AssetHandle, PackedAssetData> packedAssets;
            AddPackedScene(registry, packedAssets, projectDirectory, FirstHandle, 501, "FirstEntity", "Scenes/first.epscene");
            AddPackedScene(registry, packedAssets, projectDirectory, SecondHandle, 502, "SecondEntity", "Scenes/second.epscene");

            m_Manager = CreateRef<AssetManager>(std::move(registry), std::move(packedAssets));
            Project::New(ProjectSpecification{ .Name = "Unloading", .ProjectDirectory = projectDirectory }, m_Manager);
        }

        ~PackedSceneFixture() { Project::SetActive(m_Previous); }

        PackedSceneFixture(const PackedSceneFixture&) = delete;
        PackedSceneFixture& operator=(const PackedSceneFixture&) = delete;

        [[nodiscard]] auto Manager() const -> const Ref<AssetManager>& { return m_Manager; }

    private:
        auto AddPackedScene(
            std::map<AssetHandle, AssetMetadata>& registry, std::map<AssetHandle, PackedAssetData>& packedAssets,
            const std::filesystem::path& projectDirectory, const uint64_t handle, const uint64_t entityId, const std::string& entityName,
            const std::string& relativePath
        ) const -> void
        {
            const auto scenePath = projectDirectory / "Assets" / relativePath;
            const Ref<Scene> authored = CreateRef<Scene>();
            authored->Handle = AssetHandle(handle);
            authored->CreateEntityWithUUID(UUID(entityId), entityName);
            EP_REQUIRE(SceneSerializer(authored).Serialize(scenePath));

            const auto bytes = FS::ReadBytes(scenePath);
            EP_REQUIRE(!bytes.empty());
            std::filesystem::remove(scenePath);

            registry.emplace(AssetHandle(handle), AssetMetadata{ AssetHandle(handle), AssetType::Scene, relativePath });
            packedAssets.emplace(
                AssetHandle(handle),
                PackedAssetData{ AssetType::Scene, Buffer::Copy(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()) }
            );
        }

    private:
        Testing::TempDir m_Directory;
        Ref<Project> m_Previous;
        Ref<AssetManager> m_Manager;
    };
}

TEST(Project, AssetManager_UnloadAsset_RemovesLoadedInstanceButKeepsMetadata)
{
    const PackedSceneFixture fixture;
    const AssetHandle handle(PackedSceneFixture::FirstHandle);

    Ref<Scene> scene = fixture.Manager()->GetOrLoadAsset<Scene>(handle);
    EP_REQUIRE(scene != nullptr);
    EXPECT_TRUE(fixture.Manager()->IsAssetLoaded(handle));

    const Scene* const loadedScene = scene.get();
    const WeakRef<Scene> loadedSceneRef = scene;

    EXPECT_TRUE(fixture.Manager()->UnloadAsset(handle));
    EXPECT_FALSE(fixture.Manager()->IsAssetLoaded(handle));
    EXPECT_TRUE(fixture.Manager()->HasAssetData(handle));
    EXPECT_TRUE(fixture.Manager()->GetMetadata(handle).Type == AssetType::Scene);

    // A second unload has nothing left to remove.
    EXPECT_FALSE(fixture.Manager()->UnloadAsset(handle));

    // The unloaded instance dies as soon as the test's own reference goes away.
    scene.reset();
    EXPECT_TRUE(loadedSceneRef.expired());

    const Ref<Scene> reloaded = fixture.Manager()->GetOrLoadAsset<Scene>(handle);
    EP_REQUIRE(reloaded != nullptr);
    EXPECT_TRUE(fixture.Manager()->IsAssetLoaded(handle));
    EXPECT_NE(loadedScene, reloaded.get());
}

TEST(Project, AssetManager_UnloadAllLoadedAssets_KeepsMetadataAndCanReload)
{
    const PackedSceneFixture fixture;
    const AssetHandle handle(PackedSceneFixture::FirstHandle);

    Ref<Scene> scene = fixture.Manager()->GetOrLoadAsset<Scene>(handle);
    EP_REQUIRE(scene != nullptr);

    const Scene* const loadedScene = scene.get();
    const WeakRef<Scene> loadedSceneRef = scene;

    fixture.Manager()->UnloadAllLoadedAssets();

    EXPECT_FALSE(fixture.Manager()->IsAssetLoaded(handle));
    EXPECT_TRUE(fixture.Manager()->HasAssetData(handle));
    EXPECT_TRUE(fixture.Manager()->GetMetadata(handle).Type == AssetType::Scene);

    scene.reset();
    EXPECT_TRUE(loadedSceneRef.expired());

    const Ref<Scene> reloaded = fixture.Manager()->GetOrLoadAsset<Scene>(handle);
    EP_REQUIRE(reloaded != nullptr);
    EXPECT_TRUE(fixture.Manager()->IsAssetLoaded(handle));
    EXPECT_NE(loadedScene, reloaded.get());
}

TEST(Project, AssetManager_UnloadAllLoadedAssets_KeepsSpecifiedHandle)
{
    const PackedSceneFixture fixture;
    const AssetHandle keptHandle(PackedSceneFixture::FirstHandle);
    const AssetHandle unloadedHandle(PackedSceneFixture::SecondHandle);

    EP_REQUIRE(fixture.Manager()->GetOrLoadAsset<Scene>(keptHandle) != nullptr);
    EP_REQUIRE(fixture.Manager()->GetOrLoadAsset<Scene>(unloadedHandle) != nullptr);

    fixture.Manager()->UnloadAllLoadedAssets(keptHandle);

    EXPECT_TRUE(fixture.Manager()->IsAssetLoaded(keptHandle));
    EXPECT_FALSE(fixture.Manager()->IsAssetLoaded(unloadedHandle));
    EXPECT_TRUE(fixture.Manager()->HasAssetData(unloadedHandle));

    fixture.Manager()->UnloadAllLoadedAssets();
    EXPECT_FALSE(fixture.Manager()->IsAssetLoaded(keptHandle));
}

TEST(Project, AssetManager_UnloadAllLoadedAssets_KeepsRuntimeAssets)
{
    const PackedSceneFixture fixture;
    const AssetHandle runtimeHandle(PackedSceneFixture::FirstHandle);
    const AssetHandle regularHandle(PackedSceneFixture::SecondHandle);

    // Runtime metadata marks manager-owned resources that must survive scene changes.
    fixture.Manager()->GetMetadata(runtimeHandle).IsRuntimeAsset = true;
    EP_REQUIRE(fixture.Manager()->GetOrLoadAsset<Scene>(runtimeHandle) != nullptr);
    EP_REQUIRE(fixture.Manager()->GetOrLoadAsset<Scene>(regularHandle) != nullptr);

    fixture.Manager()->UnloadAllLoadedAssets();

    EXPECT_TRUE(fixture.Manager()->IsAssetLoaded(runtimeHandle));
    EXPECT_FALSE(fixture.Manager()->IsAssetLoaded(regularHandle));
}

// RemoveAsset is registry deletion, unlike unloading: it must still drop both halves.
TEST(Project, AssetManager_RemoveAsset_StillRemovesMetadataAndLoadedInstance)
{
    const PackedSceneFixture fixture;
    const AssetHandle handle(PackedSceneFixture::FirstHandle);

    EP_REQUIRE(fixture.Manager()->GetOrLoadAsset<Scene>(handle) != nullptr);
    EXPECT_TRUE(fixture.Manager()->IsAssetLoaded(handle));
    EXPECT_TRUE(fixture.Manager()->HasAssetData(handle));

    fixture.Manager()->RemoveAsset(handle);

    EXPECT_FALSE(fixture.Manager()->IsAssetLoaded(handle));
    EXPECT_FALSE(fixture.Manager()->HasAssetData(handle));
}
