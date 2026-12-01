#pragma once

#include "Renderer/Image.h"

#include <nvrhi/nvrhi.h>

namespace Eppo::TextureCompression
{
    // Bump whenever the encoder or its settings change, so cached textures are re-encoded.
    inline constexpr uint32_t EncoderVersion = 1;

    // True for any BCn format (4x4 blocks).
    [[nodiscard]] auto IsBlockCompressed(nvrhi::Format format) -> bool;

    // True for the BC formats this module can encode: BC5_UNORM, BC7_UNORM and BC7_UNORM_SRGB.
    [[nodiscard]] auto IsEncodable(nvrhi::Format format) -> bool;

    // The uncompressed format to use when a BC target cannot be produced (no cache, odd size).
    // BC7_UNORM_SRGB -> SRGBA8_UNORM, other BC formats -> RGBA8_UNORM, everything else unchanged.
    [[nodiscard]] auto GetUncompressedFallback(nvrhi::Format format) -> nvrhi::Format;

    // D3D12 requires the top mip of a block-compressed texture to be a multiple of the block size.
    [[nodiscard]] auto CanCompress(uint32_t width, uint32_t height) -> bool;

    // Bytes per row of texels (uncompressed) or per row of 4x4 blocks (BCn). 0 for UNKNOWN.
    [[nodiscard]] auto GetRowPitch(nvrhi::Format format, uint32_t width) -> uint32_t;

    // Total bytes of one mip level.
    [[nodiscard]] auto GetMipDataSize(nvrhi::Format format, uint32_t width, uint32_t height) -> uint64_t;

    // Encodes every mip of a tightly packed RGBA8 chain into the given BC format.
    // Callable: Any thread
    [[nodiscard]] auto CompressMipChain(const ImageTaskResult& source, nvrhi::Format format) -> ImageTaskResult;

    // Decodes one BC mip back to tightly packed RGBA8 (BC5 decodes to R, G, 0, 255). Used by tests and tools.
    // Callable: Any thread
    [[nodiscard]] auto DecompressMip(const ImageMipData& mip, nvrhi::Format format) -> ImageMipData;
}
