#include "TestSupport/EppoTest.h"
#include "TestSupport/AppHarness.h"

#include "Renderer/Buffer/StorageBuffer.h"
#include "Renderer/ComputePass.h"
#include "Renderer/DeviceManager.h"
#include "Renderer/Features/SceneRenderData.h"
#include "Renderer/RenderCommandBuffer.h"
#include "Renderer/Renderer.h"

using namespace Eppo;

namespace
{
    // Push constant block of exposureAdapt.hlsl.
    struct ExposureAdaptConstants
    {
        uint32_t Mode = 0;
        float ManualEV100 = 0.0f;
        float Compensation = 0.0f;
        float MinEV100 = -10.0f;
        float MaxEV100 = 30.0f;
        float MinLogLuminance = -10.0f;
        float LogLuminanceRange = 30.0f;
        float DeltaTime = 1.0f / 60.0f;
        float AdaptationSpeedUp = 1.0f;
        float AdaptationSpeedDown = 1.0f;
        float LowPercentile = 0.0f;
        float HighPercentile = 1.0f;
        uint32_t Reset = 1;
    };

    struct ExposureFixture
    {
        Ref<StorageBuffer> Histogram = CreateRef<StorageBuffer>(sizeof(uint32_t), sizeof(uint32_t) * 256, "Test Histogram", true);
        Ref<StorageBuffer> Exposure = CreateRef<StorageBuffer>(sizeof(ExposureData), sizeof(ExposureData), "Test Exposure", true);
        Ref<ComputePass> Pass = CreateRef<ComputePass>(ComputePassSpecification{
            .Name = "Test Exposure Adapt",
            .Shader = DeviceManager::Get()->GetRenderer()->GetShader("exposureAdapt"),
        });

        explicit ExposureFixture(const std::array<uint32_t, 256>& bins)
        {
            Histogram->SetData(bins.data(), sizeof(bins));
            const ExposureData zero{};
            Exposure->SetData(&zero, sizeof(zero));

            Pass->SetStorage(0, 0, Histogram);
            Pass->SetStorage(0, 1, Exposure);
            Pass->Bake();
        }

        auto Run(const ExposureAdaptConstants& constants) const -> ExposureData
        {
            const auto commandBuffer = CreateRef<RenderCommandBuffer>();
            commandBuffer->Begin();
            Pass->Dispatch(commandBuffer, 1, 1, 1, constants);
            commandBuffer->End();
            commandBuffer->Submit();

            const auto device = DeviceManager::Get()->GetDevice();
            EP_REQUIRE(device->waitForIdle());

            nvrhi::BufferDesc stagingDesc{};
            stagingDesc.byteSize = sizeof(ExposureData);
            stagingDesc.cpuAccess = nvrhi::CpuAccessMode::Read;
            stagingDesc.debugName = "Test Exposure Readback";
            const auto staging = device->createBuffer(stagingDesc);

            const auto commandList = device->createCommandList();
            commandList->open();
            commandList->copyBuffer(staging, 0, Exposure->GetBuffer(), 0, sizeof(ExposureData));
            commandList->close();
            device->executeCommandList(commandList);
            EP_REQUIRE(device->waitForIdle());

            ExposureData result{};
            const void* mapped = device->mapBuffer(staging, nvrhi::CpuAccessMode::Read);
            EP_REQUIRE(mapped != nullptr);
            std::memcpy(&result, mapped, sizeof(ExposureData));
            device->unmapBuffer(staging);
            return result;
        }
    };
}

TEST(Renderer, ComputePass_ExposureAdaptWritesManualExposure)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const ExposureFixture fixture({});
    const ExposureData result = fixture.Run(ExposureAdaptConstants{ .Mode = 0, .ManualEV100 = 10.0f });

    EXPECT_NEAR(10.0f, result.EV100, 1e-4f);
    EXPECT_NEAR(ExposureFromEV100(10.0f), result.Exposure, 1e-8f);
    EXPECT_EQ(1u, fixture.Pass->GetStatistics().Dispatches);
}

TEST(Renderer, ComputePass_ExposureAdaptMetersHistogramInAutomaticMode)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    // Every metered pixel in one bin: the average luminance is that bin's center.
    constexpr uint32_t bin = 160;
    std::array<uint32_t, 256> bins{};
    bins[0] = 5000; // unmeterable black pixels must not pull the average down
    bins[bin] = 1000;

    const ExposureFixture fixture(bins);
    const ExposureAdaptConstants constants{ .Mode = 1, .Compensation = 1.0f, .Reset = 1 };
    const ExposureData result = fixture.Run(constants);

    const float logLuminance = constants.MinLogLuminance + (static_cast<float>(bin) - 0.5f) / 254.0f * constants.LogLuminanceRange;
    const float expectedEV100 = glm::log2(glm::exp2(logLuminance) * 100.0f / 12.5f) - constants.Compensation;
    EXPECT_NEAR(glm::exp2(logLuminance), result.AverageLuminance, glm::exp2(logLuminance) * 1e-3f);
    EXPECT_NEAR(expectedEV100, result.EV100, 1e-3f);
    EXPECT_NEAR(ExposureFromEV100(expectedEV100), result.Exposure, ExposureFromEV100(expectedEV100) * 1e-3f);

    // The kernel clears the histogram for the next frame, so a second run without new samples keeps the history.
    const ExposureData second = fixture.Run(ExposureAdaptConstants{ .Mode = 1, .Compensation = 1.0f, .Reset = 0 });
    EXPECT_NEAR(result.EV100, second.EV100, 1e-3f);
}
