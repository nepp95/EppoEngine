#include "TestSupport/EppoTest.h"
#include "TestSupport/AppHarness.h"
#include "TestSupport/TempDir.h"

#include "Core/Window.h"
#include "Renderer/ImageCapture.h"

#include <GLFW/glfw3.h>
#include <spdlog/sinks/base_sink.h>

#include <atomic>
#include <mutex>
#include <string_view>

using namespace Eppo;

// Graphical: needs a real display + GPU (suite CoreGraphical, label `graphical`, excluded
// from headless CI). The WM resize/fullscreen/creation-failure branches can't be driven
// from a test and stay uncovered; what is reachable is the spec echo, cursor mode, and the
// SetIcon decode-or-noop split.

namespace
{
    // Counts Image::DecodeToRGBA8 failures, which is how SetIcon's decode and no-op paths differ.
    class DecodeFailureSink final : public spdlog::sinks::base_sink<std::mutex>
    {
    public:
        [[nodiscard]] auto FailureCount() const -> uint32_t { return m_FailureCount.load(); }

    protected:
        auto sink_it_(const spdlog::details::log_msg& msg) -> void override
        {
            const std::string_view payload(msg.payload.data(), msg.payload.size());

            if (msg.level >= spdlog::level::err && payload.starts_with("Failed to decode image"))
                m_FailureCount.fetch_add(1);
        }
        auto flush_() -> void override {}

    private:
        std::atomic<uint32_t> m_FailureCount{ 0 };
    };
}

TEST(CoreGraphical, Window_Boot_EchoesHarnessSpec)
{
    Testing::AppHarness::Shutdown();
    ApplicationParams params{
        .Args = CommandLineArgs(0, nullptr),
        .Title = "Window Spec Test",
        .Width = 800,
        .Height = 600,
        .EnableImGui = false,
    };
    Application* app = Testing::AppHarness::Get(std::move(params));
    if (!app)
        return;

    const Ref<Window>& window = app->GetWindow();
    EP_REQUIRE(window != nullptr);

    EXPECT_TRUE(window->GetNative() != nullptr);
    EXPECT_EQ(std::string("Window Spec Test"), window->GetSpecification().Title);
    EXPECT_EQ(800u, window->GetWidth());
    EXPECT_EQ(600u, window->GetHeight());

    const auto [framebufferWidth, framebufferHeight] = window->GetFramebufferSize();
    EXPECT_TRUE(framebufferWidth > 0);
    EXPECT_TRUE(framebufferHeight > 0);
}

TEST(CoreGraphical, Window_SetCursorMode_AppliesEveryMode)
{
    Application* app = Testing::AppHarness::Get();
    if (!app)
        return;

    const Ref<Window>& window = app->GetWindow();
    EP_REQUIRE(window != nullptr);

    for (const CursorMode mode : { CursorMode::Hidden, CursorMode::Disabled, CursorMode::Normal })
    {
        window->SetCursorMode(mode);
        EXPECT_EQ(static_cast<int>(mode), glfwGetInputMode(window->GetNative(), GLFW_CURSOR));
    }
}

TEST(CoreGraphical, Window_SetIcon_DecodesImageOrSkipsMissingOne)
{
    Application* app = Testing::AppHarness::Get();
    if (!app)
        return;

    const Ref<Window>& window = app->GetWindow();
    EP_REQUIRE(window != nullptr);

    // Log has no RemoveSink, so attach one counting sink for the whole process.
    static const auto sink = []
    {
        auto created = std::make_shared<DecodeFailureSink>();
        Log::AddSink(created);
        return created;
    }();

    // Write the icon at test time: checked-in PNGs are Git LFS pointers until `git lfs pull`.
    const Testing::TempDir directory;
    const CapturedImage icon{
        .Width = 16,
        .Height = 16,
        .Pixels = std::vector<uint8_t>(16 * 16 * 4, 255),
    };
    EP_REQUIRE(ImageCapture::WritePng(icon, directory.File("Icon.png"), true));

    const uint32_t failuresBefore = sink->FailureCount();
    window->SetIcon(directory.File("Icon.png"));
    EXPECT_EQ(failuresBefore, sink->FailureCount());

    // A missing image fails to decode and SetIcon returns before handing GLFW a null image.
    window->SetIcon(directory.File("Missing.png"));
    EXPECT_EQ(failuresBefore + 1, sink->FailureCount());
    EXPECT_TRUE(window->GetNative() != nullptr);
}
