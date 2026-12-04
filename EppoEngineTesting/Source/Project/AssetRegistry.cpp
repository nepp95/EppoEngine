#include "TestSupport/EppoTest.h"
#include "TestSupport/TempDir.h"

#include "Asset/AssetManager.h"
#include "Project/Project.h"

#include <nlohmann/json.hpp>

#include <fstream>

using namespace Eppo;

// AssetRegistry.json stores asset-relative paths. They are written with forward slashes on every platform, and
// registries saved on Windows before that (backslash separators) are normalized when read (0aa11c3).
namespace
{
    // Makes a scratch project with an Assets directory active, and restores the previous project afterwards even when
    // an EP_REQUIRE aborts the test.
    class ScratchProject
    {
    public:
        explicit ScratchProject(const Ref<AssetManager>& assetManager)
            : m_Previous(Project::GetActive())
        {
            const auto projectDirectory = m_Directory.File("Project");
            std::filesystem::create_directories(projectDirectory / "Assets");
            Project::New(ProjectSpecification{ .Name = "Registry", .ProjectDirectory = projectDirectory }, assetManager);
        }

        ~ScratchProject() { Project::SetActive(m_Previous); }

        ScratchProject(const ScratchProject&) = delete;
        ScratchProject& operator=(const ScratchProject&) = delete;

        [[nodiscard]] auto RegistryPath() const -> std::filesystem::path { return Project::GetAssetsDirectory() / "AssetRegistry.json"; }

        auto WriteRegistry(const std::string& text) const -> void
        {
            std::ofstream stream(RegistryPath());
            stream << text;
        }

        [[nodiscard]] auto ReadRegistry() const -> nlohmann::json
        {
            std::ifstream stream(RegistryPath());
            return nlohmann::json::parse(stream);
        }

    private:
        Testing::TempDir m_Directory;
        Ref<Project> m_Previous;
    };
}

TEST(Project, AssetRegistry_CreateAsset_WritesForwardSlashPaths)
{
    const Ref<AssetManager> manager = CreateRef<AssetManager>();
    const ScratchProject project(manager);

    // Built with operator/, so the path uses native separators (backslashes on Windows) until it is serialized.
    const auto textureDirectory = Project::GetAssetsDirectory() / "Textures" / "sub";
    std::filesystem::create_directories(textureDirectory);
    const auto texturePath = textureDirectory / "a.png";

    {
        std::ofstream stream(texturePath);
    }

    EP_REQUIRE(manager->CreateAsset(texturePath));
    EP_REQUIRE(FS::Exists(project.RegistryPath()));

    const nlohmann::json registry = project.ReadRegistry();
    EP_REQUIRE(registry.contains("Assets"));
    EP_REQUIRE_EQ(1u, registry["Assets"].size());

    const auto& entry = registry["Assets"][0];
    const auto filepath = entry["Filepath"].get<std::string>();
    EXPECT_EQ(std::string("Textures/sub/a.png"), filepath);
    EXPECT_EQ(std::string::npos, filepath.find('\\'));
    EXPECT_EQ(std::string("Texture"), entry["Type"].get<std::string>());
}

// Runtime assets (generated primitives, fallback textures) and assets without a file are never written.
TEST(Project, AssetRegistry_Serialize_SkipsRuntimeAndPathlessAssets)
{
    std::map<AssetHandle, AssetMetadata> assets;
    assets.emplace(
        700,
        AssetMetadata{ .Handle = AssetHandle(700), .Type = AssetType::Texture, .Filepath = std::filesystem::path("Textures") / "b.png" }
    );
    assets.emplace(
        701, AssetMetadata{ .Handle = AssetHandle(701), .Type = AssetType::Mesh, .Filepath = "Meshes/cube.gltf", .IsRuntimeAsset = true }
    );
    assets.emplace(702, AssetMetadata{ .Handle = AssetHandle(702), .Type = AssetType::Texture });

    // The only constructor that seeds metadata directly; serialization does not depend on the packed flag it sets.
    const Ref<AssetManager> manager = CreateRef<AssetManager>(std::move(assets), std::map<AssetHandle, PackedAssetData>{});
    const ScratchProject project(manager);

    manager->SerializeAssetRegistry();

    const nlohmann::json registry = project.ReadRegistry();
    EP_REQUIRE(registry.contains("Assets"));
    EP_REQUIRE_EQ(1u, registry["Assets"].size());

    const auto& entry = registry["Assets"][0];
    EXPECT_EQ(700u, entry["Handle"].get<uint64_t>());
    EXPECT_EQ(std::string("Textures/b.png"), entry["Filepath"].get<std::string>());
}

TEST(Project, AssetRegistry_Deserialize_NormalizesBackslashSeparators)
{
    const Ref<AssetManager> manager = CreateRef<AssetManager>();
    const ScratchProject project(manager);

    // JSON escapes: the stored paths are Textures\sub\a.png and Meshes\.\x\..\b.gltf.
    project.WriteRegistry(R"({
        "Assets": [
            { "Handle": 600, "Type": "Texture", "Filepath": "Textures\\sub\\a.png" },
            { "Handle": 601, "Type": "Mesh", "Filepath": "Meshes\\.\\x\\..\\b.gltf" }
        ]
    })");

    EP_REQUIRE(manager->DeserializeAssetRegistry());
    EP_REQUIRE(manager->HasAssetData(AssetHandle(600)));
    EP_REQUIRE(manager->HasAssetData(AssetHandle(601)));

    // On Linux an unnormalized backslash path would be a single file name.
    const auto& texture = manager->GetMetadata(AssetHandle(600));
    EXPECT_EQ(std::string("Textures/sub/a.png"), texture.Filepath.generic_string());
    EXPECT_EQ(std::string("a.png"), texture.Filepath.filename().string());
    EXPECT_TRUE(texture.Type == AssetType::Texture);

    const auto& mesh = manager->GetMetadata(AssetHandle(601));
    EXPECT_EQ(std::string("Meshes/b.gltf"), mesh.Filepath.generic_string());
    EXPECT_TRUE(mesh.Type == AssetType::Mesh);

    EXPECT_EQ(600u, static_cast<uint64_t>(manager->GetHandleForPath(std::filesystem::path("Textures/sub/a.png"))));
    EXPECT_EQ(601u, static_cast<uint64_t>(manager->GetHandleForPath(std::filesystem::path("Meshes/b.gltf"))));

    // Saving a legacy registry again rewrites it with forward slashes.
    manager->SerializeAssetRegistry();

    const nlohmann::json registry = project.ReadRegistry();
    EP_REQUIRE_EQ(2u, registry["Assets"].size());
    EXPECT_EQ(std::string("Textures/sub/a.png"), registry["Assets"][0]["Filepath"].get<std::string>());
    EXPECT_EQ(std::string("Meshes/b.gltf"), registry["Assets"][1]["Filepath"].get<std::string>());
}

TEST(Project, AssetRegistry_Deserialize_RejectsMissingOrMalformedRegistry)
{
    const Ref<AssetManager> manager = CreateRef<AssetManager>();
    const ScratchProject project(manager);

    EXPECT_FALSE(manager->DeserializeAssetRegistry());

    project.WriteRegistry("{ \"Assets\": [");
    EXPECT_FALSE(manager->DeserializeAssetRegistry());

    project.WriteRegistry(R"({ "Entries": [] })");
    EXPECT_FALSE(manager->DeserializeAssetRegistry());

    EXPECT_TRUE(manager->GetAssetRegistry().empty());
}
