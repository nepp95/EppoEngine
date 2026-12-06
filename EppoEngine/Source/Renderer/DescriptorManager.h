#pragma once

#include "Renderer/Buffer/StorageBuffer.h"
#include "Renderer/Buffer/UniformBuffer.h"
#include "Renderer/DeviceManager.h"
#include "Renderer/Image.h"

#include <nvrhi/nvrhi.h>

#include <deque>

namespace Eppo
{
    class DescriptorManager;
    class Sampler;

    enum class BindlessHeapType
    {
        Resource,
        Sampler,
    };

    struct BindlessHandle
    {
        WeakRef<DescriptorManager> Manager;
        uint32_t Index = std::numeric_limits<uint32_t>::max();
        BindlessHeapType HeapType = BindlessHeapType::Resource;

        BindlessHandle() = default;
        BindlessHandle(const Ref<DescriptorManager>& manager, const uint32_t index, const BindlessHeapType heapType);
        ~BindlessHandle();

        // Descriptor index a shader can use, unlike Index which identifies the slot for ownership and release.
        [[nodiscard]] auto GetIndexInHeap() const -> uint32_t;
        BindlessHandle(const BindlessHandle&) = delete;
        BindlessHandle& operator=(const BindlessHandle&) = delete;
        BindlessHandle(BindlessHandle&& other) noexcept;
        auto operator=(BindlessHandle&& other) noexcept -> BindlessHandle&;
    };

    template<typename T>
    concept ResourceType = std::same_as<T, Image> || std::same_as<T, UniformBuffer> || std::same_as<T, StorageBuffer>;

    class DescriptorManager : public std::enable_shared_from_this<DescriptorManager>
    {
    public:
        explicit DescriptorManager();

        static constexpr uint32_t s_MaxSlots = 16384;
        // DX12 gives the whole device one shader-visible sampler heap of 2048 descriptors, shared by every sampler
        // table and binding set. Growing a table holds the old and new ranges at once, so a cap near 2048 can never be
        // reached there. Samplers are deduplicated by Renderer::GetSampler, so real use needs only a handful.
        static constexpr uint32_t s_MaxSamplerSlots = 512;

        // Released slots the GPU may still read, waiting for every command list submitted before the release to finish.
        struct RetiredBatch
        {
            nvrhi::EventQueryHandle Query = nullptr;
            std::vector<uint32_t> Slots;
        };

        struct Heap
        {
            nvrhi::BindingLayoutHandle BindingLayout = nullptr;
            nvrhi::DescriptorTableHandle DescriptorTable = nullptr;
            uint32_t Capacity = 0;
            uint32_t NextFreeSlot = 0;
            // What each slot's descriptor points at, sized to Capacity. Writing a descriptor takes no reference, so the
            // heap keeps the resource alive until the slot is back on the free list: a released slot can still be read by
            // in-flight frames after its owner (Image, buffer, sampler) is gone.
            std::vector<nvrhi::ResourceHandle> Resources;
            std::vector<uint32_t> FreeList; // Safe to reuse
            std::vector<uint32_t> Retired; // Released since the last CollectGarbage
            std::deque<RetiredBatch> InFlight; // Retired slots waiting on the GPU, oldest first
            std::mutex Mutex;
        };

        template<ResourceType T>
        [[nodiscard]] auto Register(const Ref<T>& resource, const nvrhi::TextureSubresourceSet& subresources = nvrhi::AllSubresources)
            -> BindlessHandle
        {
            const auto& dm = DeviceManager::Get();
            const auto device = dm->GetDevice();

            const std::scoped_lock lock(m_ResourceHeap->Mutex);

            // Resize if full
            const uint32_t slot = GetNextSlot(device, m_ResourceHeap);
            if (slot == std::numeric_limits<uint32_t>::max())
                return {};

            // Write to table
            nvrhi::BindingSetItem item;
            if constexpr (std::same_as<T, Image>)
                item = nvrhi::BindingSetItem::Texture_SRV(slot, resource->GetTexture(), resource->GetFormat(), subresources);
            if constexpr (std::same_as<T, UniformBuffer>)
                item = nvrhi::BindingSetItem::ConstantBuffer(slot, resource->GetBuffer());
            if constexpr (std::same_as<T, StorageBuffer>)
                item = nvrhi::BindingSetItem::StructuredBuffer_SRV(slot, resource->GetBuffer());

            WriteSlot(device, m_ResourceHeap, item);

            return { shared_from_this(), slot, BindlessHeapType::Resource };
        }

        [[nodiscard]] auto Register(const Ref<Sampler>& resource) -> BindlessHandle;
        // Read-write (UAV) view of one mip of a storage image, spanning all of its array slices.
        [[nodiscard]] auto RegisterStorage(const Ref<Image>& image, uint32_t mipLevel) -> BindlessHandle;

        [[nodiscard]] auto GetResourceHeap() const -> const ScopedPtr<Heap>& { return m_ResourceHeap; }
        [[nodiscard]] auto GetSamplerHeap() const -> const ScopedPtr<Heap>& { return m_SamplerHeap; }
        [[nodiscard]] auto GetResourceDT() const -> nvrhi::DescriptorTableHandle;
        [[nodiscard]] auto GetSamplerDT() const -> nvrhi::DescriptorTableHandle;

        // Index a shader can use with ResourceDescriptorHeap / SamplerDescriptorHeap. DX12 indexes the whole
        // shader-visible heap, so the table's current offset has to be added to the slot, and the table moves when it
        // grows. Vulkan reports an offset of zero and indexes relative to the bound set.
        [[nodiscard]] auto GetIndexInHeap(BindlessHeapType type, uint32_t slot) const -> uint32_t;

        // Call once per frame, after the frame's command lists are submitted. A released slot is only handed out again,
        // and its resource only let go, once the GPU has finished all work submitted before this call: rewriting a
        // descriptor that an in-flight frame still reads gives that frame the wrong resource, and on DX12 a mismatched
        // view type can hang the GPU; destroying the resource under it loses the device.
        auto CollectGarbage() -> void;

    private:
        auto Release(BindlessHeapType type, uint32_t index) const -> void;

        // Writes the descriptor and takes the heap's reference on its resource. Caller holds the heap's mutex.
        static auto WriteSlot(nvrhi::IDevice* device, const ScopedPtr<Heap>& heap, const nvrhi::BindingSetItem& item) -> void;

        // Internally reallocates the descriptor table if necessary
        static auto GetNextSlot(nvrhi::IDevice* device, const ScopedPtr<Heap>& heap) -> uint32_t;
        static auto CollectGarbage(nvrhi::IDevice* device, const ScopedPtr<Heap>& heap) -> void;

    private:
        ScopedPtr<Heap> m_ResourceHeap = nullptr;
        ScopedPtr<Heap> m_SamplerHeap = nullptr;

        friend struct BindlessHandle;
    };
}
