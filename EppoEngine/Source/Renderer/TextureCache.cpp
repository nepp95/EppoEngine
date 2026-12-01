#include "pch.h"
#include "Renderer/TextureCache.h"

#include "Asset/PackFormat.h"
#include "Core/Buffer/FileStreamReader.h"
#include "Core/Buffer/FileStreamWriter.h"
#include "Renderer/TextureCompression.h"

#include <mutex>
#include <thread>

namespace Eppo
{
    namespace
    {
        constexpr uint32_t MaxMipCount = 32;

        std::mutex s_DirectoryMutex;
        std::filesystem::path s_Directory;
    }

    auto TextureCache::Configure(const std::filesystem::path& directory) -> void
    {
        if (!directory.empty())
        {
            std::error_code error;
            std::filesystem::create_directories(directory, error);
            if (error)
            {
                Log::Error("Failed to create texture cache directory '{}': {}", directory, error.message());
                return;
            }
        }

        std::scoped_lock lock(s_DirectoryMutex);
        s_Directory = directory;
    }

    auto TextureCache::IsEnabled() -> bool
    {
        std::scoped_lock lock(s_DirectoryMutex);
        return !s_Directory.empty();
    }

    auto TextureCache::GetDirectory() -> std::filesystem::path
    {
        std::scoped_lock lock(s_DirectoryMutex);
        return s_Directory;
    }

    auto TextureCache::ComputeKey(const std::span<const uint8_t> sourceBytes, const nvrhi::Format format, const MipGenerationMode mipMode)
        -> uint64_t
    {
        const std::array<uint32_t, 4> settings{
            static_cast<uint32_t>(format),
            static_cast<uint32_t>(mipMode),
            TextureCompression::EncoderVersion,
            PackFormat::Texture.Version,
        };

        const uint64_t sourceHash = Hash::GenerateFnv(sourceBytes);
        return Hash::GenerateFnv(std::span(reinterpret_cast<const uint8_t*>(settings.data()), sizeof(settings)), sourceHash);
    }

    auto TextureCache::GetEntryPath(const uint64_t key) -> std::filesystem::path
    {
        return GetDirectory() / std::format("{:016x}.etex", key);
    }

    auto TextureCache::TryLoad(const uint64_t key, ImageTaskResult& result) -> bool
    {
        EP_PROFILE_FN("TextureCache::TryLoad");

        if (!IsEnabled())
            return false;

        const auto path = GetEntryPath(key);
        if (!FS::Exists(path))
            return false;

        FileStreamReader reader(path);
        ImageTaskResult loaded;
        if (!reader.IsStreamGood() || !Deserialize(reader, loaded))
        {
            Log::Warn("Ignoring invalid texture cache entry '{}'", path);
            return false;
        }

        result = std::move(loaded);
        return true;
    }

    auto TextureCache::Store(const uint64_t key, const ImageTaskResult& result) -> bool
    {
        EP_PROFILE_FN("TextureCache::Store");

        if (!IsEnabled())
            return false;

        const auto path = GetEntryPath(key);
        const auto threadId = std::hash<std::thread::id>{}(std::this_thread::get_id());
        auto temporaryPath = path;
        temporaryPath += std::format(".{:x}.tmp", threadId);

        {
            FileStreamWriter writer(temporaryPath);
            if (!writer.IsStreamGood() || !Serialize(writer, result))
            {
                std::error_code ignored;
                std::filesystem::remove(temporaryPath, ignored);
                return false;
            }
        }

        std::error_code error;
        std::filesystem::rename(temporaryPath, path, error);
        if (error)
        {
            // Another worker may have stored the same key first; its entry is equally valid.
            std::filesystem::remove(temporaryPath, error);
            return FS::Exists(path);
        }

        return true;
    }

    auto TextureCache::Serialize(StreamWriter& writer, const ImageTaskResult& result) -> bool
    {
        if (result.Mips.empty() || result.Mips.size() > MaxMipCount)
            return false;

        if (!writer.WriteRaw<uint32_t>(PackFormat::Texture.Magic) || !writer.WriteRaw<uint32_t>(PackFormat::Texture.Version) ||
            !writer.WriteRaw<uint32_t>(static_cast<uint32_t>(result.Format)) ||
            !writer.WriteRaw<uint32_t>(static_cast<uint32_t>(result.Mips.size())))
            return false;

        for (const auto& mip : result.Mips)
        {
            if (!writer.WriteRaw<uint32_t>(mip.Width) || !writer.WriteRaw<uint32_t>(mip.Height) ||
                !writer.WriteRaw<uint32_t>(mip.RowPitch) || !writer.WriteBuffer(Buffer(mip.Pixels.Data(), mip.Pixels.Size())))
                return false;
        }

        return true;
    }

    auto TextureCache::Deserialize(StreamReader& reader, ImageTaskResult& result) -> bool
    {
        uint32_t magic = 0;
        uint32_t version = 0;
        uint32_t format = 0;
        uint32_t mipCount = 0;
        if (!reader.ReadRaw(magic) || !reader.ReadRaw(version) || !reader.ReadRaw(format) || !reader.ReadRaw(mipCount))
            return false;

        if (magic != PackFormat::Texture.Magic || version != PackFormat::Texture.Version)
            return false;

        const auto textureFormat = static_cast<nvrhi::Format>(format);
        if (!TextureCompression::IsEncodable(textureFormat) || mipCount == 0 || mipCount > MaxMipCount)
            return false;

        result = ImageTaskResult{ .Channels = 4, .IsHdr = false, .Format = textureFormat };
        result.Mips.reserve(mipCount);

        for (uint32_t i = 0; i < mipCount; i++)
        {
            uint32_t width = 0;
            uint32_t height = 0;
            uint32_t rowPitch = 0;
            if (!reader.ReadRaw(width) || !reader.ReadRaw(height) || !reader.ReadRaw(rowPitch))
                return false;

            if (width == 0 || height == 0 || rowPitch != TextureCompression::GetRowPitch(textureFormat, width))
                return false;

            // Check the stored size before allocating, so a corrupt entry can't request an absurd allocation.
            uint64_t size = 0;
            if (!reader.ReadRaw(size) || size != TextureCompression::GetMipDataSize(textureFormat, width, height))
                return false;

            ScopedBuffer ownedPixels(size);
            if (!reader.ReadData(reinterpret_cast<char*>(ownedPixels.Data()), size))
                return false;

            result.Mips.emplace_back(
                ImageMipData{ .Pixels = std::move(ownedPixels), .Width = width, .Height = height, .RowPitch = rowPitch }
            );
        }

        return true;
    }
}
