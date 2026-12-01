#pragma once

#include "Renderer/Image.h"

namespace Eppo
{
    class StreamReader;
    class StreamWriter;

    // On-disk cache of block-compressed mip chains, keyed by the source bytes and the encode settings.
    // Encoding BC7 is slow, so the editor does it once per texture and later loads read the cached blocks.
    // Disabled (empty directory) by default: the runtime never configures it and keeps uncompressed textures.
    class TextureCache
    {
    public:
        // Callable: Main thread, before texture loads are queued. An empty path disables the cache.
        static auto Configure(const std::filesystem::path& directory) -> void;
        [[nodiscard]] static auto IsEnabled() -> bool;
        [[nodiscard]] static auto GetDirectory() -> std::filesystem::path;

        [[nodiscard]] static auto ComputeKey(std::span<const uint8_t> sourceBytes, nvrhi::Format format, MipGenerationMode mipMode)
            -> uint64_t;
        [[nodiscard]] static auto GetEntryPath(uint64_t key) -> std::filesystem::path;

        // Callable: Any thread
        static auto TryLoad(uint64_t key, ImageTaskResult& result) -> bool;
        // Callable: Any thread. Writes atomically (temp file + rename), so concurrent stores of one key are safe.
        static auto Store(uint64_t key, const ImageTaskResult& result) -> bool;

        // ETEX payload: FormatId, format, mip count, then per mip width, height, row pitch and the block data.
        static auto Serialize(StreamWriter& writer, const ImageTaskResult& result) -> bool;
        static auto Deserialize(StreamReader& reader, ImageTaskResult& result) -> bool;
    };
}
