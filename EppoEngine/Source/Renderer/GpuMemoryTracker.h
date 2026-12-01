#pragma once

#include <nvrhi/nvrhi.h>

#include <mutex>

namespace Eppo
{
    struct GpuMemoryEntry
    {
        std::string Name;
        uint64_t Bytes = 0;
    };

    struct GpuMemoryStats
    {
        // Buffers report their backing allocation through IResource::queryMemoryRequirements.
        uint32_t BufferCount = 0;
        uint64_t BufferBytes = 0;
        // Buffers the backend could not report on (e.g. DX12 volatile constant buffers); not included in BufferBytes.
        uint32_t UnreportedBufferCount = 0;

        // NVRHI cannot query texture allocations, so this is estimated from the texture description
        // (size, format, mips, array layers and samples). Alignment and driver overhead are not included.
        uint32_t TextureCount = 0;
        uint64_t TextureBytesEstimated = 0;

        // Chunks held by the internal upload and scratch pools of long-lived command lists.
        uint32_t CommandListCount = 0;
        uint64_t CommandListUploadBytes = 0;
        uint64_t CommandListScratchBytes = 0;

        // Largest resources first.
        std::vector<GpuMemoryEntry> LargestBuffers;
        std::vector<GpuMemoryEntry> LargestTextures;
    };

    // Debug tool: keeps track of the GPU resources the engine creates so the editor can show how much memory they use.
    // Compiled out of Dist builds, where Track() just passes the handle through and CollectStats() reports nothing.
    //
    // The tracker holds a reference to each resource and lets go of it once it holds the last one, which happens in
    // Prune() at the end of every frame. Clear() must run before the device is destroyed.
    class GpuMemoryTracker
    {
    public:
#if !defined(EP_DIST)
        static constexpr bool IsEnabled = true;

        static auto Track(const nvrhi::BufferHandle& buffer) -> const nvrhi::BufferHandle&;
        static auto Track(const nvrhi::TextureHandle& texture) -> const nvrhi::TextureHandle&;
        static auto Track(const nvrhi::CommandListHandle& commandList) -> const nvrhi::CommandListHandle&;

        // Drops every resource that is no longer referenced anywhere else.
        static auto Prune() -> void;
        static auto Clear() -> void;

        // Must not run while a tracked command list is being recorded on another thread.
        [[nodiscard]] static auto CollectStats(size_t largestCount = 10) -> GpuMemoryStats;
#else
        static constexpr bool IsEnabled = false;

        static auto Track(const nvrhi::BufferHandle& buffer) -> const nvrhi::BufferHandle& { return buffer; }
        static auto Track(const nvrhi::TextureHandle& texture) -> const nvrhi::TextureHandle& { return texture; }
        static auto Track(const nvrhi::CommandListHandle& commandList) -> const nvrhi::CommandListHandle& { return commandList; }

        static auto Prune() -> void {}
        static auto Clear() -> void {}

        [[nodiscard]] static auto CollectStats(size_t = 10) -> GpuMemoryStats { return {}; }
#endif

        [[nodiscard]] static auto EstimateTextureSize(const nvrhi::TextureDesc& desc) -> uint64_t;

#if !defined(EP_DIST)
    private:
        static std::mutex s_Mutex;
        static std::vector<nvrhi::BufferHandle> s_Buffers;
        static std::vector<nvrhi::TextureHandle> s_Textures;
        static std::vector<nvrhi::CommandListHandle> s_CommandLists;
#endif
    };
}
