#include "TestSupport/EppoTest.h"

#include "Renderer/TextureCompression.h"

using namespace Eppo;

// CPU-only: encoding and decoding need no device, so these ride the Core suite.
namespace
{
    // Tightly packed RGBA8 mip filled by a per-texel function.
    template<typename Fn>
    [[nodiscard]] auto MakeMip(const uint32_t width, const uint32_t height, Fn&& texel) -> ImageMipData
    {
        ImageMipData mip{
            .Pixels = ScopedBuffer(static_cast<uint64_t>(width) * height * 4),
            .Width = width,
            .Height = height,
            .RowPitch = width * 4,
        };

        for (uint32_t y = 0; y < height; y++)
        {
            for (uint32_t x = 0; x < width; x++)
            {
                const std::array<uint8_t, 4> value = texel(x, y);
                std::memcpy(mip.Pixels.Data() + y * mip.RowPitch + x * 4, value.data(), 4);
            }
        }

        return mip;
    }

    // Opaque, red along X and green along Y, 4 levels per texel. BC formats fit lines per 4x4 block, so a much
    // steeper 2D ramp loses precision by design; this slope is closer to real texture content.
    [[nodiscard]] auto MakeGradient(const uint32_t width, const uint32_t height) -> ImageMipData
    {
        return MakeMip(
            width, height,
            [](const uint32_t x, const uint32_t y) -> std::array<uint8_t, 4>
            {
                return {
                    static_cast<uint8_t>(40 + x * 4),
                    static_cast<uint8_t>(90 + y * 4),
                    static_cast<uint8_t>(128),
                    static_cast<uint8_t>(255),
                };
            }
        );
    }

    // Color and alpha both fade along X, like a soft-edged decal.
    [[nodiscard]] auto MakeAlphaFade(const uint32_t width, const uint32_t height) -> ImageMipData
    {
        return MakeMip(
            width, height,
            [width](const uint32_t x, uint32_t) -> std::array<uint8_t, 4>
            {
                const auto t = static_cast<uint8_t>(x * 255 / (width - 1));
                return { t, static_cast<uint8_t>(64), static_cast<uint8_t>(200), static_cast<uint8_t>(255 - t) };
            }
        );
    }

    [[nodiscard]] auto MakeChain(ImageMipData mip) -> ImageTaskResult
    {
        ImageTaskResult chain{ .Channels = 4, .IsHdr = false, .Format = nvrhi::Format::RGBA8_UNORM };
        chain.Mips.emplace_back(std::move(mip));
        return chain;
    }

    // Largest per-channel difference over the given channels.
    [[nodiscard]] auto MaxChannelError(const ImageMipData& a, const ImageMipData& b, const uint32_t channels) -> uint32_t
    {
        uint32_t maxError = 0;

        for (uint32_t y = 0; y < a.Height; y++)
        {
            for (uint32_t x = 0; x < a.Width; x++)
            {
                for (uint32_t c = 0; c < channels; c++)
                {
                    const int lhs = a.Pixels.Data()[y * a.RowPitch + x * 4 + c];
                    const int rhs = b.Pixels.Data()[y * b.RowPitch + x * 4 + c];
                    maxError = glm::max(maxError, static_cast<uint32_t>(glm::abs(lhs - rhs)));
                }
            }
        }

        return maxError;
    }

    // Mean absolute per-channel difference over the given channels.
    [[nodiscard]] auto MeanChannelError(const ImageMipData& a, const ImageMipData& b, const uint32_t channels) -> double
    {
        double total = 0.0;

        for (uint32_t y = 0; y < a.Height; y++)
        {
            for (uint32_t x = 0; x < a.Width; x++)
            {
                for (uint32_t c = 0; c < channels; c++)
                {
                    const int lhs = a.Pixels.Data()[y * a.RowPitch + x * 4 + c];
                    const int rhs = b.Pixels.Data()[y * b.RowPitch + x * 4 + c];
                    total += glm::abs(lhs - rhs);
                }
            }
        }

        return total / (static_cast<double>(a.Width) * a.Height * channels);
    }
}

TEST(Core, TextureCompression_RowPitchAndSizeCountWholeBlocks)
{
    EXPECT_EQ(16u, TextureCompression::GetRowPitch(nvrhi::Format::BC7_UNORM, 1));
    EXPECT_EQ(16u, TextureCompression::GetRowPitch(nvrhi::Format::BC7_UNORM, 4));
    EXPECT_EQ(32u, TextureCompression::GetRowPitch(nvrhi::Format::BC7_UNORM, 5));
    EXPECT_EQ(16384u, TextureCompression::GetRowPitch(nvrhi::Format::BC5_UNORM, 4096));
    EXPECT_EQ(20u, TextureCompression::GetRowPitch(nvrhi::Format::RGBA8_UNORM, 5));
    EXPECT_EQ(0u, TextureCompression::GetRowPitch(nvrhi::Format::UNKNOWN, 5));

    EXPECT_EQ(16u, TextureCompression::GetMipDataSize(nvrhi::Format::BC7_UNORM_SRGB, 1, 1));
    EXPECT_EQ(16u, TextureCompression::GetMipDataSize(nvrhi::Format::BC7_UNORM_SRGB, 2, 2));
    EXPECT_EQ(64u, TextureCompression::GetMipDataSize(nvrhi::Format::BC7_UNORM_SRGB, 5, 5));
    EXPECT_EQ(4096ull * 4096ull, TextureCompression::GetMipDataSize(nvrhi::Format::BC5_UNORM, 4096, 4096));
    EXPECT_EQ(100u, TextureCompression::GetMipDataSize(nvrhi::Format::RGBA8_UNORM, 5, 5));
}

TEST(Core, TextureCompression_FormatClassification)
{
    EXPECT_TRUE(TextureCompression::IsBlockCompressed(nvrhi::Format::BC1_UNORM));
    EXPECT_TRUE(TextureCompression::IsBlockCompressed(nvrhi::Format::BC7_UNORM_SRGB));
    EXPECT_FALSE(TextureCompression::IsBlockCompressed(nvrhi::Format::RGBA8_UNORM));
    EXPECT_FALSE(TextureCompression::IsBlockCompressed(nvrhi::Format::UNKNOWN));

    EXPECT_TRUE(TextureCompression::IsEncodable(nvrhi::Format::BC5_UNORM));
    EXPECT_TRUE(TextureCompression::IsEncodable(nvrhi::Format::BC7_UNORM));
    EXPECT_TRUE(TextureCompression::IsEncodable(nvrhi::Format::BC7_UNORM_SRGB));
    EXPECT_FALSE(TextureCompression::IsEncodable(nvrhi::Format::BC6H_UFLOAT));
    EXPECT_FALSE(TextureCompression::IsEncodable(nvrhi::Format::BC1_UNORM));

    EXPECT_TRUE(TextureCompression::GetUncompressedFallback(nvrhi::Format::BC7_UNORM_SRGB) == nvrhi::Format::SRGBA8_UNORM);
    EXPECT_TRUE(TextureCompression::GetUncompressedFallback(nvrhi::Format::BC7_UNORM) == nvrhi::Format::RGBA8_UNORM);
    EXPECT_TRUE(TextureCompression::GetUncompressedFallback(nvrhi::Format::BC5_UNORM) == nvrhi::Format::RGBA8_UNORM);
    EXPECT_TRUE(TextureCompression::GetUncompressedFallback(nvrhi::Format::SRGBA8_UNORM) == nvrhi::Format::SRGBA8_UNORM);
}

TEST(Core, TextureCompression_CanCompressOnlyBlockAlignedSizes)
{
    EXPECT_TRUE(TextureCompression::CanCompress(4, 4));
    EXPECT_TRUE(TextureCompression::CanCompress(2048, 1024));
    EXPECT_FALSE(TextureCompression::CanCompress(2, 2));
    EXPECT_FALSE(TextureCompression::CanCompress(6, 8));
    EXPECT_FALSE(TextureCompression::CanCompress(0, 4));
}

TEST(Core, TextureCompression_Bc7RoundTripStaysCloseToSource)
{
    // bc7enc encodes blocks with varying alpha in mode 6 only (one RGBA line per block), so the alpha case
    // varies along a single axis; an opaque block can use the two-subset mode 1 for a 2D gradient.
    for (auto& sourceMip : { MakeGradient(16, 16), MakeAlphaFade(16, 16) })
    {
        const auto source = MakeChain(
            ImageMipData{
                .Pixels = ScopedBuffer(Buffer::Copy(sourceMip.Pixels.Data(), sourceMip.Pixels.Size())),
                .Width = sourceMip.Width,
                .Height = sourceMip.Height,
                .RowPitch = sourceMip.RowPitch,
            }
        );

        for (const auto format : { nvrhi::Format::BC7_UNORM, nvrhi::Format::BC7_UNORM_SRGB })
        {
            const ImageTaskResult compressed = TextureCompression::CompressMipChain(source, format);
            EP_REQUIRE(compressed.Mips.size() == 1);
            EXPECT_TRUE(compressed.Format == format);
            EXPECT_EQ(64u, compressed.Mips[0].RowPitch);
            EXPECT_EQ(256u, compressed.Mips[0].Pixels.Size());

            const ImageMipData decoded = TextureCompression::DecompressMip(compressed.Mips[0], format);
            EXPECT_LE(MaxChannelError(source.Mips[0], decoded, 4), 8u);
            EXPECT_LE(MeanChannelError(source.Mips[0], decoded, 4), 2.0);
        }
    }
}

TEST(Core, TextureCompression_Bc5RoundTripKeepsRedAndGreen)
{
    const auto source = MakeChain(MakeGradient(16, 16));

    const ImageTaskResult compressed = TextureCompression::CompressMipChain(source, nvrhi::Format::BC5_UNORM);
    EP_REQUIRE(compressed.Mips.size() == 1);

    const ImageMipData decoded = TextureCompression::DecompressMip(compressed.Mips[0], nvrhi::Format::BC5_UNORM);
    EXPECT_LE(MaxChannelError(source.Mips[0], decoded, 2), 4u);
    EXPECT_EQ(0u, decoded.Pixels.Data()[2]);
    EXPECT_EQ(255u, decoded.Pixels.Data()[3]);
}

TEST(Core, TextureCompression_CompressesEveryMipIncludingSubBlockSizes)
{
    ImageTaskResult chain{ .Channels = 4, .IsHdr = false, .Format = nvrhi::Format::RGBA8_UNORM };

    for (uint32_t size = 8; size >= 1; size /= 2)
    {
        chain.Mips.emplace_back(MakeMip(
            size, size,
            [](uint32_t, uint32_t) -> std::array<uint8_t, 4>
            {
                return { 200, 100, 50, 255 };
            }
        ));
    }

    const ImageTaskResult compressed = TextureCompression::CompressMipChain(chain, nvrhi::Format::BC7_UNORM_SRGB);
    EP_REQUIRE(compressed.Mips.size() == 4);

    for (size_t i = 0; i < compressed.Mips.size(); i++)
    {
        const auto& mip = compressed.Mips[i];
        EXPECT_EQ(chain.Mips[i].Width, mip.Width);
        EXPECT_EQ(chain.Mips[i].Height, mip.Height);
        EXPECT_EQ(TextureCompression::GetRowPitch(nvrhi::Format::BC7_UNORM_SRGB, mip.Width), mip.RowPitch);
        EXPECT_EQ(TextureCompression::GetMipDataSize(nvrhi::Format::BC7_UNORM_SRGB, mip.Width, mip.Height), mip.Pixels.Size());

        const ImageMipData decoded = TextureCompression::DecompressMip(mip, nvrhi::Format::BC7_UNORM_SRGB);
        EXPECT_LE(MaxChannelError(chain.Mips[i], decoded, 4), 1u) << "mip " << i;
    }
}
