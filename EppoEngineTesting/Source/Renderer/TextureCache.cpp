#include "TestSupport/EppoTest.h"
#include "TestSupport/TempDir.h"

#include "Asset/PackFormat.h"
#include "Renderer/TextureCache.h"
#include "Renderer/TextureCompression.h"

using namespace Eppo;

// CPU-only: the cache is plain file I/O, so these ride the Core suite.
namespace
{
    // Points the process-wide cache at a scratch directory and restores the previous one afterwards.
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

    private:
        std::filesystem::path m_Previous;
        Testing::TempDir m_Directory;
    };

    // A two-mip BC7 chain (8x8 and 4x4) with recognizable block bytes.
    [[nodiscard]] auto MakeCompressedChain() -> ImageTaskResult
    {
        ImageTaskResult chain{ .Channels = 4, .IsHdr = false, .Format = nvrhi::Format::BC7_UNORM_SRGB };

        for (uint32_t size = 8; size >= 4; size /= 2)
        {
            const uint64_t bytes = TextureCompression::GetMipDataSize(chain.Format, size, size);
            ImageMipData mip{
                .Pixels = ScopedBuffer(bytes),
                .Width = size,
                .Height = size,
                .RowPitch = TextureCompression::GetRowPitch(chain.Format, size),
            };

            for (uint64_t i = 0; i < bytes; i++)
                mip.Pixels.Data()[i] = static_cast<uint8_t>(i * 7 + size);

            chain.Mips.emplace_back(std::move(mip));
        }

        return chain;
    }

    auto ExpectSameChain(const ImageTaskResult& expected, const ImageTaskResult& actual) -> void
    {
        EXPECT_TRUE(expected.Format == actual.Format);
        EP_REQUIRE(expected.Mips.size() == actual.Mips.size());
        for (size_t i = 0; i < expected.Mips.size(); i++)
        {
            EXPECT_EQ(expected.Mips[i].Width, actual.Mips[i].Width);
            EXPECT_EQ(expected.Mips[i].Height, actual.Mips[i].Height);
            EXPECT_EQ(expected.Mips[i].RowPitch, actual.Mips[i].RowPitch);
            EP_REQUIRE(expected.Mips[i].Pixels.Size() == actual.Mips[i].Pixels.Size());
            EXPECT_EQ(0, std::memcmp(expected.Mips[i].Pixels.Data(), actual.Mips[i].Pixels.Data(), expected.Mips[i].Pixels.Size()));
        }
    }
}

TEST(Core, Hash_GenerateFnvBytes_MatchesFnv1aReferenceValues)
{
    EXPECT_EQ(0xcbf29ce484222325ull, Hash::GenerateFnv(std::span<const uint8_t>{}));

    const std::string a = "a";
    EXPECT_EQ(0xaf63dc4c8601ec8cull, Hash::GenerateFnv(std::span(reinterpret_cast<const uint8_t*>(a.data()), a.size())));

    const std::string foobar = "foobar";
    const std::span foobarBytes(reinterpret_cast<const uint8_t*>(foobar.data()), foobar.size());
    EXPECT_EQ(0x85944171f73967e8ull, Hash::GenerateFnv(foobarBytes));

    // Seeding with a previous result hashes the ranges as if they were one.
    EXPECT_EQ(Hash::GenerateFnv(foobarBytes), Hash::GenerateFnv(foobarBytes.subspan(3), Hash::GenerateFnv(foobarBytes.first(3))));
}

TEST(Core, TextureCache_SerializeRoundTrip)
{
    const ImageTaskResult chain = MakeCompressedChain();

    BufferWriter writer;
    EP_REQUIRE(TextureCache::Serialize(writer, chain));

    BufferReader reader(writer.GetBuffer());
    ImageTaskResult loaded;
    EP_REQUIRE(TextureCache::Deserialize(reader, loaded));
    ExpectSameChain(chain, loaded);
}

TEST(Core, TextureCache_RejectsWrongVersionAndTruncatedData)
{
    const ImageTaskResult chain = MakeCompressedChain();

    BufferWriter writer;
    EP_REQUIRE(TextureCache::Serialize(writer, chain));
    const Buffer written = writer.GetBuffer();

    // Version follows the magic.
    std::vector<uint8_t> wrongVersion(written.Data, written.Data + written.Size);
    const uint32_t futureVersion = PackFormat::Texture.Version + 1;
    std::memcpy(wrongVersion.data() + sizeof(uint32_t), &futureVersion, sizeof(uint32_t));
    {
        BufferReader reader(Buffer(wrongVersion.data(), wrongVersion.size()));
        ImageTaskResult loaded;
        EXPECT_FALSE(TextureCache::Deserialize(reader, loaded));
    }

    // Cut inside the last mip's block data. Goes through a file: BufferReader asserts on overruns, a file stream just fails.
    ScopedTextureCache cache;
    constexpr uint64_t key = 7;
    EP_REQUIRE(FS::WriteBytes(TextureCache::GetEntryPath(key), written.Data, written.Size - 5, true));
    ImageTaskResult loaded;
    EXPECT_FALSE(TextureCache::TryLoad(key, loaded));
}

TEST(Core, TextureCache_KeyDependsOnSourceAndSettings)
{
    const std::array<uint8_t, 4> source{ 1, 2, 3, 4 };
    const std::array<uint8_t, 4> otherSource{ 1, 2, 3, 5 };

    const uint64_t key = TextureCache::ComputeKey(source, nvrhi::Format::BC7_UNORM_SRGB, MipGenerationMode::ColorSRGB);
    EXPECT_EQ(key, TextureCache::ComputeKey(source, nvrhi::Format::BC7_UNORM_SRGB, MipGenerationMode::ColorSRGB));
    EXPECT_NE(key, TextureCache::ComputeKey(otherSource, nvrhi::Format::BC7_UNORM_SRGB, MipGenerationMode::ColorSRGB));
    EXPECT_NE(key, TextureCache::ComputeKey(source, nvrhi::Format::BC7_UNORM, MipGenerationMode::ColorSRGB));
    EXPECT_NE(key, TextureCache::ComputeKey(source, nvrhi::Format::BC7_UNORM_SRGB, MipGenerationMode::Linear));
}

TEST(Core, TextureCache_StoreThenLoad)
{
    ScopedTextureCache cache;
    EP_REQUIRE(TextureCache::IsEnabled());

    const ImageTaskResult chain = MakeCompressedChain();
    constexpr uint64_t key = 0x1234abcd;

    ImageTaskResult missing;
    EXPECT_FALSE(TextureCache::TryLoad(key, missing));

    EP_REQUIRE(TextureCache::Store(key, chain));
    EXPECT_TRUE(FS::Exists(TextureCache::GetEntryPath(key)));

    ImageTaskResult loaded;
    EP_REQUIRE(TextureCache::TryLoad(key, loaded));
    ExpectSameChain(chain, loaded);

    // Storing the same key again replaces the entry atomically and leaves no temp files behind.
    EP_REQUIRE(TextureCache::Store(key, chain));
    size_t fileCount = 0;

    for ([[maybe_unused]] const auto& entry : std::filesystem::directory_iterator(TextureCache::GetDirectory()))
        fileCount++;
    EXPECT_EQ(1u, fileCount);
}

TEST(Core, TextureCache_CorruptEntryIsAMiss)
{
    ScopedTextureCache cache;
    constexpr uint64_t key = 42;

    const std::string garbage = "not a texture";
    EP_REQUIRE(FS::WriteBytes(TextureCache::GetEntryPath(key), garbage.data(), garbage.size(), true));

    ImageTaskResult loaded;
    EXPECT_FALSE(TextureCache::TryLoad(key, loaded));
}

TEST(Core, TextureCache_DisabledCacheNeverLoadsOrStores)
{
    const std::filesystem::path previous = TextureCache::GetDirectory();
    TextureCache::Configure({});

    EXPECT_FALSE(TextureCache::IsEnabled());
    ImageTaskResult loaded;
    EXPECT_FALSE(TextureCache::TryLoad(1, loaded));
    EXPECT_FALSE(TextureCache::Store(1, MakeCompressedChain()));

    TextureCache::Configure(previous);
}
