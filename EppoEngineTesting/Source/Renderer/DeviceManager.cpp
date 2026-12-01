#include "TestSupport/EppoTest.h"
#include "TestSupport/AppHarness.h"

#include "Platform/Vulkan/DeviceManagerVK.h"
#include "Renderer/DeviceManager.h"

using namespace Eppo;

TEST(Renderer, DeviceManager_UnderHarness_ExposesLiveDevice)
{
	if (!Testing::AppHarness::IsAvailable())
		return;

	const auto& dm = DeviceManager::Get();
	EP_REQUIRE(dm);
	EXPECT_TRUE(dm->GetDevice());
	EXPECT_TRUE(dm->GetRenderer());
}

TEST(Renderer, PhysicalDevice_ReportsAllRequiredFeatures)
{
    if (!Testing::AppHarness::IsAvailable())
        return;

    const auto& dm = DeviceManager::Get();
    // Vulkan only. Return instead of GTEST_SKIP: Visual Studio's Test Explorer lists skipped gtest cases as failed.
    if (dm->GetParams().API != RendererAPI::Vulkan)
        return;

    const auto* deviceManager = dynamic_cast<DeviceManagerVK*>(dm.get());
    EP_REQUIRE(deviceManager);
    EP_REQUIRE(deviceManager->GetPhysicalDevice());
    EXPECT_TRUE(deviceManager->GetPhysicalDevice()->SupportsRequiredFeatures());
}
