#include "TestSupport/EppoTest.h"
#include "TestSupport/AppHarness.h"

#include "Renderer/DescriptorManager.h"
#include "Renderer/Sampler.h"

using namespace Eppo;

namespace
{
    // Hand retired slots back to the free list: the first collection stamps them with a GPU event, and once the device is
    // idle the second one finds it signalled.
    auto ReclaimRetiredSlots(const Ref<DescriptorManager>& manager) -> void
    {
        manager->CollectGarbage();
        static_cast<void>(DeviceManager::Get()->WaitIdle());
        manager->CollectGarbage();
    }
}

TEST(Renderer, DescriptorManager_ConstructsResourceAndSamplerHeaps)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto& manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);
    EXPECT_TRUE(resourceHeap->BindingLayout);
    EXPECT_TRUE(resourceHeap->DescriptorTable);
    EXPECT_EQ(256, resourceHeap->Capacity);
    EXPECT_EQ(0, resourceHeap->NextFreeSlot);

    const auto& samplerHeap = manager->GetSamplerHeap();
    EP_REQUIRE(samplerHeap);
    EXPECT_TRUE(samplerHeap->BindingLayout);
    EXPECT_TRUE(samplerHeap->DescriptorTable);
    EXPECT_EQ(256, samplerHeap->Capacity);
    EXPECT_EQ(0, samplerHeap->NextFreeSlot);
}

TEST(Renderer, DescriptorManager_RegisterImageTakesNextResourceSlot)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto& manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto image = Image::Create(
        ImageSpecification{
            .ImageFormat = nvrhi::Format::RGBA8_UNORM,
            .Width = 1,
            .Height = 1,
        }
    );
    EP_REQUIRE(image);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);

    EXPECT_EQ(0, resourceHeap->NextFreeSlot);
    const auto handle = manager->Register(image);
    EXPECT_EQ(0u, handle.Index);
    EXPECT_TRUE(handle.HeapType == BindlessHeapType::Resource);
    EXPECT_EQ(1, resourceHeap->NextFreeSlot);
}

TEST(Renderer, DescriptorManager_RegisterSamplerReturnsValidHandle)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto& manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto sampler = Sampler::Create({}, manager);
    EP_REQUIRE(sampler);

    const auto& handle = sampler->GetBindlessHandle();
    EXPECT_TRUE(handle.Index != std::numeric_limits<uint32_t>::max());
    EXPECT_TRUE(handle.Index < 2048);
    EXPECT_TRUE(handle.HeapType == BindlessHeapType::Sampler);
}

TEST(Renderer, DescriptorManager_RegisterResourceGrowsCapacityByHalfWhenFull)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto& manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);

    // Two growth steps pin the 1.5x policy: 256 -> 384 on slot 256, then 384 -> 576 on slot 384.
    constexpr uint32_t firstGrowth = 256 + 1;
    constexpr uint32_t secondGrowth = 384 + 1;

    std::vector<BindlessHandle> handles;
    handles.reserve(secondGrowth);
    for (uint32_t i = 0; i < secondGrowth; i++)
    {
        const auto buffer = CreateRef<UniformBuffer>(256);
        EP_REQUIRE(buffer);
        handles.emplace_back(manager->Register(buffer));
        EXPECT_TRUE(handles.back().Index != std::numeric_limits<uint32_t>::max());
        EXPECT_TRUE(handles.back().HeapType == BindlessHeapType::Resource);

        if (i + 1 == firstGrowth)
            EXPECT_EQ(384, resourceHeap->Capacity);
    }

    EXPECT_EQ(576, resourceHeap->Capacity);
    EXPECT_EQ(secondGrowth, resourceHeap->NextFreeSlot);
}

TEST(Renderer, DescriptorManager_HandleIndexesFollowTableRelocation)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);

    // Force one growth: on DX12 the descriptor table then moves to a new range in the shader-visible heap.
    const uint32_t initialCapacity = resourceHeap->Capacity;
    std::vector<Ref<UniformBuffer>> buffers;
    std::vector<BindlessHandle> handles;
    buffers.reserve(initialCapacity + 1);
    handles.reserve(initialCapacity + 1);

    for (uint32_t i = 0; i <= initialCapacity; i++)
    {
        buffers.emplace_back(CreateRef<UniformBuffer>(256));
        handles.emplace_back(manager->Register(buffers.back()));
    }

    EP_REQUIRE(resourceHeap->Capacity > initialCapacity);

    const uint32_t offset = resourceHeap->DescriptorTable->getFirstDescriptorIndexInHeap();

    if (DeviceManager::Get()->GetParams().API == RendererAPI::DX12)
        EXPECT_GT(offset, 0u);

    // The handle keeps its slot for ownership, while the shader-facing index includes the table's heap offset.
    EXPECT_EQ(offset + handles.back().Index, handles.back().GetIndexInHeap());
}

TEST(Renderer, DescriptorManager_SamplerIndexesFollowTableRelocation)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& samplerHeap = manager->GetSamplerHeap();
    EP_REQUIRE(samplerHeap);

    const uint32_t initialCapacity = samplerHeap->Capacity;
    std::vector<Ref<Sampler>> samplers;
    samplers.reserve(initialCapacity + 1);

    for (uint32_t i = 0; i <= initialCapacity; i++)
        samplers.emplace_back(Sampler::Create({}, manager));

    EP_REQUIRE(samplerHeap->Capacity > initialCapacity);

    const uint32_t offset = samplerHeap->DescriptorTable->getFirstDescriptorIndexInHeap();

    if (DeviceManager::Get()->GetParams().API == RendererAPI::DX12)
        EXPECT_GT(offset, 0u);

    const auto& sampler = samplers.back();
    EXPECT_EQ(offset + sampler->GetBindlessHandle().Index, sampler->GetBindlessIndex());
}

TEST(Renderer, DescriptorManager_RegisterSamplerIncreasesCapacityIfFull)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto& manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    constexpr uint32_t initialSize = 256;
    constexpr uint32_t trySize = initialSize + 1;

    std::vector<Ref<Sampler>> samplers;
    samplers.reserve(trySize);
    for (uint32_t i = 0; i < trySize; i++)
    {
        samplers.emplace_back(Sampler::Create({}, manager));
        EP_REQUIRE(samplers.back());
        EXPECT_TRUE(samplers.back()->GetBindlessHandle().Index != std::numeric_limits<uint32_t>::max());
        EXPECT_TRUE(samplers.back()->GetBindlessHandle().HeapType == BindlessHeapType::Sampler);
    }

    const auto& samplerHeap = manager->GetSamplerHeap();
    EP_REQUIRE(samplerHeap);
    EXPECT_EQ(384, samplerHeap->Capacity);
    EXPECT_EQ(trySize, samplerHeap->NextFreeSlot);
}

TEST(Renderer, DescriptorManager_ReleaseRetiresSlotInsteadOfFreeingIt)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);

    uint32_t index = std::numeric_limits<uint32_t>::max();
    {
        const auto buffer = CreateRef<UniformBuffer>(256);
        const auto handle = manager->Register(buffer);
        index = handle.Index;
        EXPECT_TRUE(handle.Manager.lock() == manager);
        EXPECT_TRUE(resourceHeap->Retired.empty());
    }

    // The handle releases to the manager that issued it, which retires the slot instead of freeing it.
    EXPECT_EQ(1, resourceHeap->Retired.size());
    EXPECT_EQ(index, resourceHeap->Retired.back());
    EXPECT_TRUE(resourceHeap->FreeList.empty());
}

TEST(Renderer, DescriptorManager_RetiredSlotIsNotReusedUntilTheGpuIsDone)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);

    uint32_t retired = std::numeric_limits<uint32_t>::max();

    {
        const auto buffer = CreateRef<UniformBuffer>(256);
        const auto handle = manager->Register(buffer);
        retired = handle.Index;
    }

    // An in-flight frame may still read the retired descriptor, so the next registration must not overwrite it.
    const auto buffer = CreateRef<UniformBuffer>(256);
    const auto handle = manager->Register(buffer);
    EXPECT_NE(retired, handle.Index);

    // Collecting moves the slot to a batch waiting on the GPU; it only becomes free once the GPU has caught up.
    manager->CollectGarbage();
    EXPECT_TRUE(resourceHeap->Retired.empty());
    EXPECT_EQ(1, resourceHeap->InFlight.size());

    static_cast<void>(DeviceManager::Get()->WaitIdle());
    manager->CollectGarbage();
    EXPECT_TRUE(resourceHeap->InFlight.empty());
    EXPECT_EQ(1, resourceHeap->FreeList.size());
    EXPECT_EQ(retired, resourceHeap->FreeList.back());
}

TEST(Renderer, DescriptorManager_SlotHoldsItsResource)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);
    EXPECT_EQ(resourceHeap->Capacity, resourceHeap->Resources.size());

    const auto buffer = CreateRef<UniformBuffer>(256);
    const auto handle = manager->Register(buffer);
    EP_REQUIRE(handle.Index < resourceHeap->Resources.size());

    EXPECT_TRUE(resourceHeap->Resources.at(handle.Index).Get() == buffer->GetBuffer().Get());
}

TEST(Renderer, DescriptorManager_ReleasedSlotKeepsItsResourceUntilTheGpuIsDone)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);

    uint32_t index = std::numeric_limits<uint32_t>::max();
    nvrhi::IResource* resource = nullptr;
    {
        const auto buffer = CreateRef<UniformBuffer>(256);
        const auto handle = manager->Register(buffer);
        index = handle.Index;
        resource = buffer->GetBuffer().Get();
    }

    // The buffer and its handle are gone, but an in-flight frame may still read the descriptor, so the heap's
    // reference must keep the GPU buffer alive through retirement and the wait on the GPU.
    EXPECT_TRUE(resourceHeap->Resources.at(index).Get() == resource);
    manager->CollectGarbage();
    EXPECT_TRUE(resourceHeap->Resources.at(index).Get() == resource);

    ReclaimRetiredSlots(manager);
    EXPECT_TRUE(resourceHeap->Resources.at(index) == nullptr);
}

TEST(Renderer, DescriptorManager_ResourcesGrowWithCapacity)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& samplerHeap = manager->GetSamplerHeap();
    EP_REQUIRE(samplerHeap);

    const uint32_t initialCapacity = samplerHeap->Capacity;
    std::vector<Ref<Sampler>> samplers;
    samplers.reserve(initialCapacity + 1);
    for (uint32_t i = 0; i <= initialCapacity; i++)
    {
        samplers.emplace_back(Sampler::Create({}, manager));
        EP_REQUIRE(samplers.back());
    }

    // The last sampler forced the heap to grow; its slot lies past the old capacity.
    EP_REQUIRE(samplerHeap->Capacity > initialCapacity);
    EXPECT_EQ(samplerHeap->Capacity, samplerHeap->Resources.size());

    const auto& last = samplers.back();
    EXPECT_TRUE(samplerHeap->Resources.at(last->GetBindlessHandle().Index).Get() == last->GetSampler().Get());
}

TEST(Renderer, DescriptorManager_ReleasedSlotIsReused)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);

    uint32_t freed = std::numeric_limits<uint32_t>::max();
    {
        const auto buffer = CreateRef<UniformBuffer>(256);
        const auto handle = manager->Register(buffer);
        freed = handle.Index;
    }

    ReclaimRetiredSlots(manager);

    const auto buffer = CreateRef<UniformBuffer>(256);
    const auto handle = manager->Register(buffer);
    EXPECT_EQ(freed, handle.Index);
    EXPECT_EQ(1, resourceHeap->NextFreeSlot);
    EXPECT_TRUE(resourceHeap->FreeList.empty());
}

TEST(Renderer, DescriptorManager_MoveConstructorTransfersOwnership)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);

    uint32_t index = std::numeric_limits<uint32_t>::max();
    {
        const auto buffer = CreateRef<UniformBuffer>(256);
        BindlessHandle handle = manager->Register(buffer);
        index = handle.Index;

        const BindlessHandle moved = std::move(handle);
        EXPECT_EQ(std::numeric_limits<uint32_t>::max(), handle.Index);
        EXPECT_TRUE(handle.HeapType == BindlessHeapType::Resource);
        EXPECT_EQ(moved.Index, index);
        EXPECT_TRUE(resourceHeap->Retired.empty());
    }

    EXPECT_EQ(1, resourceHeap->Retired.size());
    EXPECT_EQ(index, resourceHeap->Retired.back());
}

TEST(Renderer, DescriptorManager_MoveAssignReleasesTargetSlot)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);

    const auto bufferA = CreateRef<UniformBuffer>(256);
    const auto bufferB = CreateRef<UniformBuffer>(256);
    BindlessHandle a = manager->Register(bufferA);
    BindlessHandle b = manager->Register(bufferB);
    const uint32_t indexA = a.Index;
    const uint32_t indexB = b.Index;

    a = std::move(b);
    EXPECT_EQ(1, resourceHeap->Retired.size());
    EXPECT_EQ(indexA, resourceHeap->Retired.back());
    EXPECT_EQ(indexB, a.Index);
    EXPECT_EQ(std::numeric_limits<uint32_t>::max(), b.Index);
    EXPECT_EQ(2, resourceHeap->NextFreeSlot);
}

TEST(Renderer, DescriptorManager_ResourceLayoutIsMutableSrvUavCbv)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);

    const auto& layout = manager->GetResourceHeap()->BindingLayout;
    EP_REQUIRE(layout);

    EXPECT_TRUE(layout->getBindlessDesc()->layoutType == nvrhi::BindlessLayoutDesc::LayoutType::MutableSrvUavCbv);
}

TEST(Renderer, DescriptorManager_SamplerLayoutIsMutableSampler)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& samplerHeap = manager->GetSamplerHeap();
    EP_REQUIRE(samplerHeap);

    const auto& layout = samplerHeap->BindingLayout;
    EP_REQUIRE(layout);

    EXPECT_TRUE(layout->getBindlessDesc()->layoutType == nvrhi::BindlessLayoutDesc::LayoutType::MutableSampler);
}

TEST(Renderer, DescriptorManager_DescriptorTableCapacityCoversAllocatedSlots)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);

    const auto& layout = resourceHeap->BindingLayout;
    EP_REQUIRE(layout);

    EXPECT_GE(resourceHeap->DescriptorTable->getCapacity(), resourceHeap->Capacity);
    EXPECT_LE(resourceHeap->DescriptorTable->getCapacity(), layout->getBindlessDesc()->maxCapacity);
}

TEST(Renderer, DescriptorManager_ResourceAndSamplerHeapsAllocateIndependently)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);
    const auto& samplerHeap = manager->GetSamplerHeap();
    EP_REQUIRE(samplerHeap);

    const auto buffer = CreateRef<UniformBuffer>(256);
    EP_REQUIRE(buffer);
    (void)manager->Register(buffer);
    EXPECT_EQ(1, resourceHeap->NextFreeSlot);
    EXPECT_EQ(0, samplerHeap->NextFreeSlot);

    const auto sampler = Sampler::Create({}, manager);
    EP_REQUIRE(sampler);
    EXPECT_EQ(1, resourceHeap->NextFreeSlot);
    EXPECT_EQ(1, samplerHeap->NextFreeSlot);
}

TEST(Renderer, DescriptorManager_FreeListReuseTakesPriorityOverGrowth)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);

    std::vector<Ref<UniformBuffer>> buffers;
    std::vector<BindlessHandle> handles;
    for (uint32_t i = 0; i < 256; i++)
    {
        buffers.emplace_back(CreateRef<UniformBuffer>(256));
        handles.emplace_back(manager->Register(buffers.back()));
    }
    EXPECT_EQ(256, resourceHeap->NextFreeSlot);

    const uint32_t freed = handles.back().Index;
    handles.pop_back();
    ReclaimRetiredSlots(manager);

    // With the heap full, the freed slot must be reused rather than triggering a grow.
    buffers.emplace_back(CreateRef<UniformBuffer>(256));
    const auto reused = manager->Register(buffers.back());
    EXPECT_EQ(freed, reused.Index);
    EXPECT_EQ(256, resourceHeap->Capacity);
    EXPECT_TRUE(resourceHeap->FreeList.empty());

    // A following allocation will grow the heap
    buffers.emplace_back(CreateRef<UniformBuffer>(256));
    const auto grown = manager->Register(buffers.back());
    EXPECT_TRUE(resourceHeap->Capacity > 256);
    EXPECT_EQ(256, grown.Index);
    EXPECT_TRUE(resourceHeap->FreeList.empty());
}

TEST(Renderer, DescriptorManager_RegisterAssignsDistinctSequentialSlots)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    std::array<Ref<UniformBuffer>, 256> buffers{};
    std::array<BindlessHandle, 256> handles{};
    for (uint32_t i = 0; i < 256; i++)
    {
        const auto buffer = CreateRef<UniformBuffer>(256);
        buffers.at(i) = buffer;
        handles.at(i) = manager->Register(buffer);
    }

    for (uint32_t i = 0; i < 256; i++)
        EXPECT_EQ(i, handles.at(i).Index);
}

TEST(Renderer, DescriptorManager_ReleaseDoesNotChangeNextFreeSlot)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);

    const auto buffer = CreateRef<UniformBuffer>(256);
    EXPECT_EQ(0, resourceHeap->NextFreeSlot);

    {
        const auto handle = manager->Register(buffer);
        EXPECT_EQ(1, resourceHeap->NextFreeSlot);
    }

    EXPECT_EQ(1, resourceHeap->NextFreeSlot);
    EXPECT_EQ(1, resourceHeap->Retired.size());
}

// Pure CPU (no device): Core suite, so headless CI runs it.
TEST(Core, DescriptorManager_DefaultHandleIsInvalid)
{
    const BindlessHandle handle;

    EXPECT_EQ(std::numeric_limits<uint32_t>::max(), handle.Index);
    EXPECT_TRUE(handle.HeapType == BindlessHeapType::Resource);
    EXPECT_TRUE(!handle.Manager.lock());
}

TEST(Renderer, DescriptorManager_DefaultHandleDestructionDoesNotRetireASlot)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);
    const auto& samplerHeap = manager->GetSamplerHeap();
    EP_REQUIRE(samplerHeap);

    {
        const BindlessHandle handle;
    }

    EXPECT_TRUE(resourceHeap->Retired.empty());
    EXPECT_TRUE(samplerHeap->Retired.empty());
}

TEST(Renderer, DescriptorManager_MoveAssignFromInvalidHandleReleasesTargetSlot)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);

    const auto buffer = CreateRef<UniformBuffer>(256);
    BindlessHandle a = manager->Register(buffer);
    const uint32_t indexA = a.Index;

    BindlessHandle invalid;
    a = std::move(invalid);

    EXPECT_EQ(std::numeric_limits<uint32_t>::max(), a.Index);
    EXPECT_EQ(1, resourceHeap->Retired.size());
    EXPECT_EQ(indexA, resourceHeap->Retired.back());
}

TEST(Renderer, DescriptorManager_MoveAssignIntoInvalidHandleTakesOwnership)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();
    EP_REQUIRE(resourceHeap);

    const auto buffer = CreateRef<UniformBuffer>(256);
    BindlessHandle a = manager->Register(buffer);
    const uint32_t indexA = a.Index;

    BindlessHandle target;
    target = std::move(a);

    EXPECT_EQ(indexA, target.Index);
    EXPECT_EQ(std::numeric_limits<uint32_t>::max(), a.Index);
    EXPECT_TRUE(resourceHeap->Retired.empty());
}

TEST(Renderer, DescriptorManager_SelfMoveAssignmentKeepsSlot)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& resourceHeap = manager->GetResourceHeap();

    const auto buffer = CreateRef<UniformBuffer>(256);
    BindlessHandle a = manager->Register(buffer);
    const uint32_t indexA = a.Index;

    BindlessHandle& alias = a;
    a = std::move(alias);

    EXPECT_EQ(indexA, a.Index);
    EXPECT_TRUE(resourceHeap->Retired.empty());
}

TEST(Renderer, DescriptorManager_SeparateManagersAllocateIndependently)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto managerA = CreateRef<DescriptorManager>();
    EP_REQUIRE(managerA);
    const auto managerB = CreateRef<DescriptorManager>();
    EP_REQUIRE(managerB);

    const auto buffer = CreateRef<UniformBuffer>(256);
    (void)managerA->Register(buffer);

    EXPECT_EQ(1, managerA->GetResourceHeap()->NextFreeSlot);
    EXPECT_EQ(0, managerB->GetResourceHeap()->NextFreeSlot);
}

TEST(Renderer, DescriptorManager_RegisterOnFullHeapReturnsInvalidHandle)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    // The sampler heap has a hard cap; registering past it must fail rather than grow beyond max.
    constexpr uint32_t maxSlots = DescriptorManager::s_MaxSamplerSlots;
    const auto manager = CreateRef<DescriptorManager>();
    EP_REQUIRE(manager);

    const auto& samplerHeap = manager->GetSamplerHeap();
    EP_REQUIRE(samplerHeap);

    std::vector<Ref<Sampler>> samplers;

    for (uint32_t i = 0; i < maxSlots; i++)
        samplers.emplace_back(Sampler::Create({}, manager));

    EXPECT_EQ(maxSlots, samplerHeap->NextFreeSlot);

    const auto sampler = Sampler::Create({}, manager);
    EXPECT_EQ(std::numeric_limits<uint32_t>::max(), sampler->GetBindlessIndex());
    EXPECT_TRUE(samplerHeap->Capacity <= maxSlots);
}
