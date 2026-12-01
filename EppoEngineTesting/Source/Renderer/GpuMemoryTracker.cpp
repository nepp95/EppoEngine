#include "TestSupport/EppoTest.h"
#include "TestSupport/AppHarness.h"

#include "Renderer/Buffer/StorageBuffer.h"
#include "Renderer/GpuMemoryTracker.h"

using namespace Eppo;

namespace
{
    // Stands in for a backend buffer so the tracker's bookkeeping can be tested without a device.
    class FakeBuffer final : public nvrhi::RefCounter<nvrhi::IBuffer>
    {
    public:
        FakeBuffer(std::string name, const uint64_t size, bool* destroyed)
            : m_Destroyed(destroyed)
        {
            m_Desc.byteSize = size;
            m_Desc.debugName = std::move(name);
        }

        ~FakeBuffer() override { *m_Destroyed = true; }

        [[nodiscard]] auto getDesc() const -> const nvrhi::BufferDesc& override { return m_Desc; }
        [[nodiscard]] auto getGpuVirtualAddress() const -> nvrhi::GpuVirtualAddress override { return 0; }

        auto queryMemoryRequirements(nvrhi::MemoryRequirements& outRequirements) -> bool override
        {
            outRequirements.size = m_Desc.byteSize;
            outRequirements.alignment = 256;
            return true;
        }

    private:
        nvrhi::BufferDesc m_Desc;
        bool* m_Destroyed;
    };

    auto CreateFakeBuffer(std::string name, const uint64_t size, bool* destroyed) -> nvrhi::BufferHandle
    {
        return nvrhi::BufferHandle::Create(new FakeBuffer(std::move(name), size, destroyed));
    }
}

TEST(Core, GpuMemoryTracker_PruneReleasesBuffersNoLongerReferenced)
{
    if constexpr (!GpuMemoryTracker::IsEnabled)
        GTEST_SKIP() << "GPU memory tracking is compiled out of Dist builds";

    GpuMemoryTracker::Clear();

    bool keptDestroyed = false;
    bool droppedDestroyed = false;
    const auto kept = GpuMemoryTracker::Track(CreateFakeBuffer("Kept", 1024, &keptDestroyed));
    GpuMemoryTracker::Track(CreateFakeBuffer("Dropped", 4096, &droppedDestroyed));

    // The dropped buffer is only held by the tracker, so it no longer counts but stays alive until Prune().
    auto stats = GpuMemoryTracker::CollectStats();
    EXPECT_EQ(1u, stats.BufferCount);
    EXPECT_EQ(1024u, stats.BufferBytes);
    ASSERT_EQ(1u, stats.LargestBuffers.size());
    EXPECT_EQ("Kept", stats.LargestBuffers.front().Name);
    EXPECT_FALSE(droppedDestroyed);

    GpuMemoryTracker::Prune();
    EXPECT_TRUE(droppedDestroyed);
    EXPECT_FALSE(keptDestroyed);
    EXPECT_EQ(2u, kept->GetRefCount());

    GpuMemoryTracker::Clear();
    EXPECT_EQ(1u, kept->GetRefCount());
    EXPECT_EQ(0u, GpuMemoryTracker::CollectStats().BufferCount);
}

TEST(Core, GpuMemoryTracker_ListsLargestBuffersFirst)
{
    if constexpr (!GpuMemoryTracker::IsEnabled)
        GTEST_SKIP() << "GPU memory tracking is compiled out of Dist builds";

    GpuMemoryTracker::Clear();

    bool destroyed[3] = {};
    const nvrhi::BufferHandle buffers[] = {
        GpuMemoryTracker::Track(CreateFakeBuffer("Small", 16, &destroyed[0])),
        GpuMemoryTracker::Track(CreateFakeBuffer("Large", 4096, &destroyed[1])),
        GpuMemoryTracker::Track(CreateFakeBuffer("Medium", 512, &destroyed[2])),
    };

    const auto stats = GpuMemoryTracker::CollectStats(2);
    EXPECT_EQ(3u, stats.BufferCount);
    EXPECT_EQ(16u + 4096u + 512u, stats.BufferBytes);
    ASSERT_EQ(2u, stats.LargestBuffers.size());
    EXPECT_EQ("Large", stats.LargestBuffers[0].Name);
    EXPECT_EQ("Medium", stats.LargestBuffers[1].Name);

    GpuMemoryTracker::Clear();
}

TEST(Core, GpuMemoryTracker_EstimatesUncompressedTextureSize)
{
    const nvrhi::TextureDesc desc{
        .width = 256,
        .height = 128,
        .format = nvrhi::Format::RGBA8_UNORM,
    };

    EXPECT_EQ(256u * 128u * 4u, GpuMemoryTracker::EstimateTextureSize(desc));
}

TEST(Core, GpuMemoryTracker_EstimatesMipChainArrayLayersAndSamples)
{
    // 4x4 + 2x2 + 1x1 texels of 4 bytes, times 6 layers.
    const nvrhi::TextureDesc cube{
        .width = 4,
        .height = 4,
        .arraySize = 6,
        .mipLevels = 3,
        .format = nvrhi::Format::RGBA8_UNORM,
        .dimension = nvrhi::TextureDimension::TextureCube,
    };
    EXPECT_EQ((16u + 4u + 1u) * 4u * 6u, GpuMemoryTracker::EstimateTextureSize(cube));

    const nvrhi::TextureDesc multisampled{
        .width = 8,
        .height = 8,
        .sampleCount = 4,
        .format = nvrhi::Format::D32,
        .dimension = nvrhi::TextureDimension::Texture2DMS,
    };
    EXPECT_EQ(8u * 8u * 4u * 4u, GpuMemoryTracker::EstimateTextureSize(multisampled));
}

TEST(Core, GpuMemoryTracker_EstimatesBlockCompressedAnd3DTextures)
{
    // BC1 stores 4x4 blocks in 8 bytes; partial blocks round up.
    const nvrhi::TextureDesc bc1{
        .width = 10,
        .height = 6,
        .format = nvrhi::Format::BC1_UNORM,
    };
    EXPECT_EQ(3u * 2u * 8u, GpuMemoryTracker::EstimateTextureSize(bc1));

    // Depth halves per mip on 3D textures; arraySize is ignored.
    const nvrhi::TextureDesc volume{
        .width = 4,
        .height = 4,
        .depth = 4,
        .arraySize = 8,
        .mipLevels = 2,
        .format = nvrhi::Format::R8_UNORM,
        .dimension = nvrhi::TextureDimension::Texture3D,
    };
    EXPECT_EQ(4u * 4u * 4u + 2u * 2u * 2u, GpuMemoryTracker::EstimateTextureSize(volume));
}

TEST(Renderer, GpuMemoryTracker_ReportsLiveBuffersAndPrunesReleasedOnes)
{
    if constexpr (!GpuMemoryTracker::IsEnabled)
        GTEST_SKIP() << "GPU memory tracking is compiled out of Dist builds";

    if (!Testing::AppHarness::IsAvailable())
        return;

    GpuMemoryTracker::Prune();
    const auto before = GpuMemoryTracker::CollectStats();

    constexpr uint64_t size = 64 * 1024;
    auto buffer = CreateScopedPtr<StorageBuffer>(16u, size, "GpuMemoryTrackerTestBuffer");

    const auto during = GpuMemoryTracker::CollectStats(std::numeric_limits<size_t>::max());
    EXPECT_EQ(before.BufferCount + 1, during.BufferCount);
    EXPECT_GE(during.BufferBytes, before.BufferBytes + size);
    EXPECT_TRUE(std::ranges::any_of(
        during.LargestBuffers,
        [](const GpuMemoryEntry& entry)
        {
            return entry.Name == "GpuMemoryTrackerTestBuffer" && entry.Bytes >= size;
        }
    ));

    buffer.reset();
    GpuMemoryTracker::Prune();

    const auto after = GpuMemoryTracker::CollectStats();
    EXPECT_EQ(before.BufferCount, after.BufferCount);
    EXPECT_EQ(before.BufferBytes, after.BufferBytes);
}
