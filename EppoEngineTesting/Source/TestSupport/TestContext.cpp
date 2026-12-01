#include "pch.h"

#include "TestSupport/TestContext.h"
#include "TestSupport/AppHarness.h"
#include "TestSupport/ScenarioLayer.h"

namespace Eppo::Testing
{
    namespace
    {
        // One ScenarioLayer pushed per app instance. Keyed on the boot generation, not the Application address: a
        // re-booted app can land at the freed address, and the cached layer would then dangle.
        auto GetScenarioLayer() -> ScenarioLayer*
        {
            static ScenarioLayer* layer = nullptr;
            static uint64_t ownerGeneration = 0;

            Application* app = AppHarness::Get();
            if (!app)
                return nullptr;

            if (const uint64_t generation = AppHarness::GetBootGeneration(); generation != ownerGeneration)
            {
                layer = app->PushLayer<ScenarioLayer>().get();
                ownerGeneration = generation;
            }

            return layer;
        }
    }

    TestContext::TestContext()
        : m_Scene(CreateRef<Scene>())
    {
        // Boot the shared app (no-op if already up).
        (void)AppHarness::Get();
    }

    TestContext::~TestContext() = default;

    auto TestContext::IsAvailable() const -> bool
    {
        return AppHarness::IsAvailable();
    }

    auto TestContext::AdvanceFrames(uint32_t count, const std::function<void(float)>& perFrame, float timestep) -> void
    {
        if (!AppHarness::IsAvailable())
            return;

        // The layer's OnUpdate runs `perFrame`, so it only fires on real stepped frames.
        ScenarioLayer* layer = GetScenarioLayer();
        if (layer)
            layer->SetUpdate(perFrame);

        AppHarness::AdvanceFrames(count, timestep);

        if (layer)
            layer->ClearUpdate();
    }
}
