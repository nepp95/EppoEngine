#include "pch.h"
#include "Renderer/TextureCompression.h"

#include <mutex>

#include <bc7enc_rdo/bc7decomp.h>
#include <bc7enc_rdo/bc7enc.h>
#include <bc7enc_rdo/rgbcx.h>

namespace Eppo::TextureCompression
{
    namespace
    {
        constexpr uint32_t BlockDimension = 4;
        constexpr uint32_t BlockBytes = 16; // BC5 and BC7 both use 16 bytes per 4x4 block
        constexpr uint32_t PixelsPerBlock = BlockDimension * BlockDimension;

        // 0..BC7ENC_MAX_UBER_LEVEL: higher is slower and slightly better. Bump EncoderVersion when changing it.
        constexpr uint32_t Bc7UberLevel = 0;

        auto InitializeEncoders() -> void
        {
            static std::once_flag s_InitFlag;
            std::call_once(
                s_InitFlag,
                []()
                {
                    bc7enc_compress_block_init();
                    rgbcx::init();
                }
            );
        }

        // Gathers the 4x4 block at (blockX, blockY), clamping to the edge for mips smaller than a block.
        auto
        GatherBlock(const ImageMipData& mip, const uint32_t blockX, const uint32_t blockY, std::array<uint8_t, PixelsPerBlock * 4>& out)
            -> void
        {
            const uint8_t* pixels = mip.Pixels.Data();
            for (uint32_t y = 0; y < BlockDimension; y++)
            {
                const uint32_t sourceY = glm::min(blockY * BlockDimension + y, mip.Height - 1);
                for (uint32_t x = 0; x < BlockDimension; x++)
                {
                    const uint32_t sourceX = glm::min(blockX * BlockDimension + x, mip.Width - 1);
                    std::memcpy(&out[(y * BlockDimension + x) * 4], &pixels[sourceY * mip.RowPitch + sourceX * 4], 4);
                }
            }
        }

        auto CompressMip(const ImageMipData& source, const nvrhi::Format format, const bc7enc_compress_block_params& bc7Params)
            -> ImageMipData
        {
            const uint32_t blocksX = (source.Width + BlockDimension - 1) / BlockDimension;
            const uint32_t blocksY = (source.Height + BlockDimension - 1) / BlockDimension;

            ImageMipData destination{
                .Pixels = ScopedBuffer(static_cast<uint64_t>(blocksX) * blocksY * BlockBytes),
                .Width = source.Width,
                .Height = source.Height,
                .RowPitch = blocksX * BlockBytes,
            };

            std::array<uint8_t, PixelsPerBlock * 4> block{};
            for (uint32_t by = 0; by < blocksY; by++)
            {
                for (uint32_t bx = 0; bx < blocksX; bx++)
                {
                    GatherBlock(source, bx, by, block);
                    uint8_t* output = destination.Pixels.Data() + static_cast<uint64_t>(by) * destination.RowPitch + bx * BlockBytes;

                    if (format == nvrhi::Format::BC5_UNORM)
                        rgbcx::encode_bc5_hq(output, block.data(), 0, 1, 4);
                    else
                        bc7enc_compress_block(output, block.data(), &bc7Params);
                }
            }

            return destination;
        }
    }

    auto IsBlockCompressed(const nvrhi::Format format) -> bool
    {
        if (format == nvrhi::Format::UNKNOWN)
            return false;

        return nvrhi::getFormatInfo(format).blockSize > 1;
    }

    auto IsEncodable(const nvrhi::Format format) -> bool
    {
        return format == nvrhi::Format::BC5_UNORM || format == nvrhi::Format::BC7_UNORM || format == nvrhi::Format::BC7_UNORM_SRGB;
    }

    auto GetUncompressedFallback(const nvrhi::Format format) -> nvrhi::Format
    {
        if (!IsBlockCompressed(format))
            return format;

        return nvrhi::getFormatInfo(format).isSRGB ? nvrhi::Format::SRGBA8_UNORM : nvrhi::Format::RGBA8_UNORM;
    }

    auto CanCompress(const uint32_t width, const uint32_t height) -> bool
    {
        return width > 0 && height > 0 && width % BlockDimension == 0 && height % BlockDimension == 0;
    }

    auto GetRowPitch(const nvrhi::Format format, const uint32_t width) -> uint32_t
    {
        if (format == nvrhi::Format::UNKNOWN)
            return 0;

        const auto& info = nvrhi::getFormatInfo(format);
        const uint32_t blockSize = glm::max<uint32_t>(1u, info.blockSize);
        return (width + blockSize - 1) / blockSize * info.bytesPerBlock;
    }

    auto GetMipDataSize(const nvrhi::Format format, const uint32_t width, const uint32_t height) -> uint64_t
    {
        if (format == nvrhi::Format::UNKNOWN)
            return 0;

        const uint32_t blockSize = glm::max<uint32_t>(1u, nvrhi::getFormatInfo(format).blockSize);
        const uint64_t rows = (height + blockSize - 1) / blockSize;
        return rows * GetRowPitch(format, width);
    }

    auto CompressMipChain(const ImageTaskResult& source, const nvrhi::Format format) -> ImageTaskResult
    {
        EP_PROFILE_FN("TextureCompression::CompressMipChain");
        EP_ASSERT(IsEncodable(format), "Unsupported texture compression target!");
        EP_ASSERT(!source.IsHdr && source.Channels == 4, "Texture compression expects RGBA8 input!");
        EP_ASSERT(!source.Mips.empty());

        InitializeEncoders();

        bc7enc_compress_block_params bc7Params{};
        bc7enc_compress_block_params_init(&bc7Params);
        bc7Params.m_uber_level = Bc7UberLevel;
        if (format == nvrhi::Format::BC7_UNORM)
            bc7enc_compress_block_params_init_linear_weights(&bc7Params);

        ImageTaskResult result{
            .Channels = source.Channels,
            .IsHdr = false,
            .Format = format,
        };
        result.Mips.reserve(source.Mips.size());
        for (const auto& mip : source.Mips)
            result.Mips.emplace_back(CompressMip(mip, format, bc7Params));

        return result;
    }

    auto DecompressMip(const ImageMipData& mip, const nvrhi::Format format) -> ImageMipData
    {
        EP_ASSERT(IsEncodable(format), "Unsupported texture compression format!");

        ImageMipData destination{
            .Pixels = ScopedBuffer(static_cast<uint64_t>(mip.Width) * mip.Height * 4),
            .Width = mip.Width,
            .Height = mip.Height,
            .RowPitch = mip.Width * 4,
        };

        const uint32_t blocksX = (mip.Width + BlockDimension - 1) / BlockDimension;
        const uint32_t blocksY = (mip.Height + BlockDimension - 1) / BlockDimension;

        std::array<uint8_t, PixelsPerBlock * 4> block{};
        for (uint32_t by = 0; by < blocksY; by++)
        {
            for (uint32_t bx = 0; bx < blocksX; bx++)
            {
                const uint8_t* input = mip.Pixels.Data() + static_cast<uint64_t>(by) * mip.RowPitch + bx * BlockBytes;

                if (format == nvrhi::Format::BC5_UNORM)
                {
                    for (uint32_t i = 0; i < PixelsPerBlock; i++)
                    {
                        block[i * 4 + 2] = 0;
                        block[i * 4 + 3] = 255;
                    }
                    rgbcx::unpack_bc5(input, block.data(), 0, 1, 4);
                }
                else
                {
                    bc7decomp::unpack_bc7(input, reinterpret_cast<bc7decomp::color_rgba*>(block.data()));
                }

                for (uint32_t y = 0; y < BlockDimension; y++)
                {
                    const uint32_t destinationY = by * BlockDimension + y;
                    if (destinationY >= mip.Height)
                        break;

                    for (uint32_t x = 0; x < BlockDimension; x++)
                    {
                        const uint32_t destinationX = bx * BlockDimension + x;
                        if (destinationX >= mip.Width)
                            break;

                        std::memcpy(
                            destination.Pixels.Data() + destinationY * destination.RowPitch + destinationX * 4,
                            &block[(y * BlockDimension + x) * 4], 4
                        );
                    }
                }
            }
        }

        return destination;
    }
}
