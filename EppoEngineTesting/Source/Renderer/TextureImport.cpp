#include "TestSupport/EppoTest.h"
#include "TestSupport/AppHarness.h"
#include "TestSupport/TempDir.h"

#include "Asset/AssetManager.h"
#include "Project/Project.h"
#include "Renderer/Image.h"
#include "Renderer/TextureCache.h"

#include <chrono>
#include <thread>

using namespace Eppo;

// Registering a texture on disk and resolving it through GetOrLoadAsset<Image> is the
// guard that the whole IBL chain has a handle to bake from. Image creation needs a GPU,
// so this rides the graphical Renderer suite.
namespace
{
    auto WaitForImage(const Ref<Image>& image) -> bool
    {
        for (uint32_t frame = 0; frame < 120 && !image->IsLoaded.load(std::memory_order_acquire); frame++)
        {
            Testing::AppHarness::AdvanceFrames(1);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        return image->IsLoaded.load(std::memory_order_acquire);
    }

    // Minimal uncompressed 2x2 24-bit TGA (stb decodes it to RGBA -> SRGBA8_UNORM).
    [[nodiscard]] auto MakeTgaBytes() -> std::vector<char>
    {
        std::vector<char> bytes(18, 0);
        bytes[2] = 2;  // uncompressed true-color
        bytes[12] = 2; // width lo
        bytes[14] = 2; // height lo
        bytes[16] = 24; // bits per pixel
        for (int i = 0; i < 4; i++)
            bytes.insert(bytes.end(), { static_cast<char>(64), static_cast<char>(128), static_cast<char>(200) });
        return bytes;
    }

    [[nodiscard]] auto MakeGrayscaleTgaBytes() -> std::vector<char>
    {
        std::vector<char> bytes(18, 0);
        bytes[2] = 3;  // uncompressed grayscale
        bytes[12] = 2; // width lo
        bytes[14] = 2; // height lo
        bytes[16] = 8; // bits per pixel
        bytes.insert(bytes.end(), { static_cast<char>(32), static_cast<char>(96), static_cast<char>(160), static_cast<char>(224) });
        return bytes;
    }

    // Uncompressed 24-bit TGA of any size with a simple gradient, for block-aligned sizes.
    [[nodiscard]] auto MakeTgaBytes(const uint8_t width, const uint8_t height) -> std::vector<char>
    {
        std::vector<char> bytes(18, 0);
        bytes[2] = 2;
        bytes[12] = static_cast<char>(width);
        bytes[14] = static_cast<char>(height);
        bytes[16] = 24;

        for (uint32_t y = 0; y < height; y++)
        {
            for (uint32_t x = 0; x < width; x++)
                bytes.insert(bytes.end(), { static_cast<char>(x * 30), static_cast<char>(y * 30), static_cast<char>(90) });
        }
        return bytes;
    }

    // Enables the texture cache in a scratch directory for one test; Project::New does not configure it.
    class ScopedTextureCache
    {
    public:
        ScopedTextureCache()
            : m_Previous(TextureCache::GetDirectory())
        {
            TextureCache::Configure(m_Directory.Path());
        }

        ~ScopedTextureCache() { TextureCache::Configure(m_Previous); }

        ScopedTextureCache(const ScopedTextureCache&) = delete;
        auto operator=(const ScopedTextureCache&) -> ScopedTextureCache& = delete;

        [[nodiscard]] auto EntryCount() const -> size_t
        {
            size_t count = 0;

            for (const auto& entry : std::filesystem::directory_iterator(m_Directory.Path()))
                count += entry.path().extension() == ".etex" ? 1 : 0;
            return count;
        }

    private:
        std::filesystem::path m_Previous;
        Testing::TempDir m_Directory;
    };

    // 1x1 RADIANCE HDR (matches the Image suite's fixture) -> RGBA32_FLOAT.
    [[nodiscard]] auto MakeHdrBytes() -> std::vector<char>
    {
        const std::string header = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 1\n";
        std::vector<char> bytes(header.begin(), header.end());
        bytes.insert(bytes.end(), { static_cast<char>(128), static_cast<char>(64), static_cast<char>(32), static_cast<char>(130) });
        return bytes;
    }

    class TextureProjectFixture
    {
    public:
        TextureProjectFixture()
            : m_Previous(Project::GetActive()), m_ProjectDirectory(m_Directory.File("Project")),
              m_AssetManager(CreateRef<AssetManager>())
        {
            std::filesystem::create_directories(m_ProjectDirectory / "Assets" / "Textures");
            Project::New(ProjectSpecification{ .Name = "TextureImport", .ProjectDirectory = m_ProjectDirectory }, m_AssetManager);
        }

        ~TextureProjectFixture() { Project::SetActive(m_Previous); }

        auto Register(const uint64_t handle, const std::string& filename, const std::vector<char>& bytes) -> AssetHandle
        {
            const auto path = m_ProjectDirectory / "Assets" / "Textures" / filename;
            EP_REQUIRE(FS::WriteBytes(path, bytes, true));
            const Ref<Asset> asset = CreateRef<Asset>();
            asset->Handle = AssetHandle(handle);
            EP_REQUIRE(m_AssetManager->CreateAsset(path, asset));
            return AssetHandle(handle);
        }

        [[nodiscard]] auto Manager() const -> const Ref<AssetManager>& { return m_AssetManager; }

    private:
        Ref<Project> m_Previous;
        Testing::TempDir m_Directory;
        std::filesystem::path m_ProjectDirectory;
        Ref<AssetManager> m_AssetManager;
    };
}

TEST(Renderer, ImportTexture_LdrFile_LoadsAsSrgbaImageWithExpectedDimensions)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    TextureProjectFixture fixture;
    const AssetHandle handle = fixture.Register(700, "ldr.tga", MakeTgaBytes());

    const Ref<Image> image = fixture.Manager()->GetOrLoadAsset<Image>(handle);

    EP_REQUIRE(image != nullptr);
    EP_REQUIRE(WaitForImage(image));
    EXPECT_TRUE(image->GetTexture() != nullptr);
    EXPECT_EQ(static_cast<uint64_t>(handle), static_cast<uint64_t>(image->Handle));
    EXPECT_EQ(2u, image->GetWidth());
    EXPECT_EQ(2u, image->GetHeight());
    EXPECT_TRUE(image->GetFormat() == nvrhi::Format::SRGBA8_UNORM);
}

TEST(Renderer, ImportTexture_GrayscaleLdrFile_ExpandsToSrgbaImage)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    TextureProjectFixture fixture;
    const AssetHandle handle = fixture.Register(702, "grayscale.tga", MakeGrayscaleTgaBytes());

    const Ref<Image> image = fixture.Manager()->GetOrLoadAsset<Image>(handle);

    EP_REQUIRE(image != nullptr);
    EP_REQUIRE(WaitForImage(image));
    EXPECT_EQ(2u, image->GetWidth());
    EXPECT_EQ(2u, image->GetHeight());
    EXPECT_TRUE(image->GetFormat() == nvrhi::Format::SRGBA8_UNORM);
}

TEST(Renderer, ImportTexture_HdrFile_LoadsAsFloatImage)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    TextureProjectFixture fixture;
    const AssetHandle handle = fixture.Register(701, "sky.hdr", MakeHdrBytes());

    const Ref<Image> image = fixture.Manager()->GetOrLoadAsset<Image>(handle);

    EP_REQUIRE(image != nullptr);
    EP_REQUIRE(WaitForImage(image));
    EXPECT_EQ(1u, image->GetWidth());
    EXPECT_EQ(1u, image->GetHeight());
    EXPECT_TRUE(image->GetFormat() == nvrhi::Format::RGBA32_FLOAT);
}

TEST(Renderer, ImportTexture_WithTextureCache_CompressesToBc7WithFullMipChain)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    ScopedTextureCache cache;
    const auto bytes = MakeTgaBytes(8, 8);

    {
        TextureProjectFixture fixture;
        const AssetHandle handle = fixture.Register(703, "bc7.tga", bytes);
        const Ref<Image> image = fixture.Manager()->GetOrLoadAsset<Image>(handle);

        EP_REQUIRE(image != nullptr);
        EP_REQUIRE(WaitForImage(image));
        EXPECT_TRUE(image->GetFormat() == nvrhi::Format::BC7_UNORM_SRGB);
        EXPECT_EQ(8u, image->GetWidth());
        EXPECT_EQ(4u, image->GetMipLevels());
        EXPECT_EQ(1u, cache.EntryCount());
    }

    // A second import of the same bytes is served from the cache entry written above.
    {
        TextureProjectFixture fixture;
        const AssetHandle handle = fixture.Register(704, "bc7-again.tga", bytes);
        const Ref<Image> image = fixture.Manager()->GetOrLoadAsset<Image>(handle);

        EP_REQUIRE(image != nullptr);
        EP_REQUIRE(WaitForImage(image));
        EXPECT_TRUE(image->GetFormat() == nvrhi::Format::BC7_UNORM_SRGB);
        EXPECT_EQ(4u, image->GetMipLevels());
        EXPECT_EQ(1u, cache.EntryCount());
    }
}

TEST(Renderer, ImportTexture_WithTextureCache_UnalignedSizeFallsBackToSrgba)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    ScopedTextureCache cache;
    TextureProjectFixture fixture;
    const AssetHandle handle = fixture.Register(705, "odd.tga", MakeTgaBytes());
    const Ref<Image> image = fixture.Manager()->GetOrLoadAsset<Image>(handle);

    EP_REQUIRE(image != nullptr);
    EP_REQUIRE(WaitForImage(image));
    EXPECT_TRUE(image->GetFormat() == nvrhi::Format::SRGBA8_UNORM);
    EXPECT_EQ(0u, cache.EntryCount());
}

TEST(Renderer, ImportTexture_WithTextureCache_HdrStaysFloat)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    ScopedTextureCache cache;
    TextureProjectFixture fixture;
    const AssetHandle handle = fixture.Register(706, "sky-cached.hdr", MakeHdrBytes());
    const Ref<Image> image = fixture.Manager()->GetOrLoadAsset<Image>(handle);

    EP_REQUIRE(image != nullptr);
    EP_REQUIRE(WaitForImage(image));
    EXPECT_TRUE(image->GetFormat() == nvrhi::Format::RGBA32_FLOAT);
    EXPECT_EQ(1u, image->GetMipLevels());
    EXPECT_EQ(0u, cache.EntryCount());
}
