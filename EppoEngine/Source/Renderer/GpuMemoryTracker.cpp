#include "pch.h"
#include "Renderer/GpuMemoryTracker.h"

#include <algorithm>

namespace Eppo
{
#if !defined(EP_DIST)
    std::mutex GpuMemoryTracker::s_Mutex;
    std::vector<nvrhi::BufferHandle> GpuMemoryTracker::s_Buffers;
    std::vector<nvrhi::TextureHandle> GpuMemoryTracker::s_Textures;
    std::vector<nvrhi::CommandListHandle> GpuMemoryTracker::s_CommandLists;

    namespace
    {
        template<typename T>
        auto TrackHandle(std::vector<T>& handles, const T& handle) -> void
        {
            if (handle)
                handles.emplace_back(handle);
        }

        template<typename T>
        auto PruneHandles(std::vector<T>& handles) -> void
        {
            // A reference count of one means only the tracker still holds the resource.
            std::erase_if(
                handles,
                [](const T& handle)
                {
                    return handle->GetRefCount() <= 1;
                }
            );
        }

        auto KeepLargest(std::vector<GpuMemoryEntry>& entries, const size_t count) -> void
        {
            const auto byBytes = [](const GpuMemoryEntry& a, const GpuMemoryEntry& b)
            {
                return a.Bytes > b.Bytes;
            };

            if (entries.size() > count)
            {
                std::partial_sort(entries.begin(), entries.begin() + static_cast<std::ptrdiff_t>(count), entries.end(), byBytes);
                entries.resize(count);
            }
            else
            {
                std::ranges::sort(entries, byBytes);
            }
        }
    }

    auto GpuMemoryTracker::Track(const nvrhi::BufferHandle& buffer) -> const nvrhi::BufferHandle&
    {
        std::scoped_lock lock(s_Mutex);
        TrackHandle(s_Buffers, buffer);
        return buffer;
    }

    auto GpuMemoryTracker::Track(const nvrhi::TextureHandle& texture) -> const nvrhi::TextureHandle&
    {
        std::scoped_lock lock(s_Mutex);
        TrackHandle(s_Textures, texture);
        return texture;
    }

    auto GpuMemoryTracker::Track(const nvrhi::CommandListHandle& commandList) -> const nvrhi::CommandListHandle&
    {
        std::scoped_lock lock(s_Mutex);
        TrackHandle(s_CommandLists, commandList);
        return commandList;
    }

    auto GpuMemoryTracker::Prune() -> void
    {
        std::scoped_lock lock(s_Mutex);
        PruneHandles(s_Buffers);
        PruneHandles(s_Textures);
        PruneHandles(s_CommandLists);
    }

    auto GpuMemoryTracker::Clear() -> void
    {
        std::scoped_lock lock(s_Mutex);
        s_Buffers.clear();
        s_Textures.clear();
        s_CommandLists.clear();
    }

    auto GpuMemoryTracker::CollectStats(const size_t largestCount) -> GpuMemoryStats
    {
        std::scoped_lock lock(s_Mutex);

        GpuMemoryStats stats;

        for (const auto& buffer : s_Buffers)
        {
            if (buffer->GetRefCount() <= 1)
                continue;

            stats.BufferCount++;

            nvrhi::MemoryRequirements requirements;
            if (!buffer->queryMemoryRequirements(requirements))
            {
                stats.UnreportedBufferCount++;
                continue;
            }

            stats.BufferBytes += requirements.size;
            stats.LargestBuffers.push_back({ buffer->getDesc().debugName, requirements.size });
        }

        for (const auto& texture : s_Textures)
        {
            if (texture->GetRefCount() <= 1)
                continue;

            const auto& desc = texture->getDesc();
            const uint64_t bytes = EstimateTextureSize(desc);

            stats.TextureCount++;
            stats.TextureBytesEstimated += bytes;
            stats.LargestTextures.push_back({ desc.debugName, bytes });
        }

        for (const auto& commandList : s_CommandLists)
        {
            if (commandList->GetRefCount() <= 1)
                continue;

            const auto usage = commandList->getInternalMemoryUsage();
            stats.CommandListCount++;
            stats.CommandListUploadBytes += usage.uploadBytes;
            stats.CommandListScratchBytes += usage.scratchBytes;
        }

        KeepLargest(stats.LargestBuffers, largestCount);
        KeepLargest(stats.LargestTextures, largestCount);

        return stats;
    }

#endif

    auto GpuMemoryTracker::EstimateTextureSize(const nvrhi::TextureDesc& desc) -> uint64_t
    {
        const auto& formatInfo = nvrhi::getFormatInfo(desc.format);
        const uint64_t blockSize = std::max<uint64_t>(formatInfo.blockSize, 1);

        const bool is3D = desc.dimension == nvrhi::TextureDimension::Texture3D;
        const uint64_t layers = is3D ? 1 : std::max<uint64_t>(desc.arraySize, 1);

        uint64_t total = 0;
        for (uint32_t mip = 0; mip < std::max(desc.mipLevels, 1u); mip++)
        {
            const uint64_t width = std::max<uint64_t>(desc.width >> mip, 1);
            const uint64_t height = std::max<uint64_t>(desc.height >> mip, 1);
            const uint64_t depth = is3D ? std::max<uint64_t>(desc.depth >> mip, 1) : 1;

            const uint64_t blocksX = (width + blockSize - 1) / blockSize;
            const uint64_t blocksY = (height + blockSize - 1) / blockSize;
            total += blocksX * blocksY * depth * formatInfo.bytesPerBlock;
        }

        return total * layers * std::max<uint64_t>(desc.sampleCount, 1);
    }
}
