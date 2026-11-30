#include "ScreenshotLayer.h"
#include "ScreenshotOptions.h"

#include <iostream>

namespace Eppo
{
    namespace
    {
        class ScreenshotApplication final : public Application
        {
        public:
            ScreenshotApplication(ApplicationParams&& params, ScreenshotOptions options)
                : Application(std::move(params))
            {
                m_Layer = PushLayer<ScreenshotLayer>(std::move(options));
            }

            ~ScreenshotApplication() override { GetDeviceManager()->GetDevice()->waitForIdle(); }

            [[nodiscard]] auto Succeeded() const -> bool { return m_Layer->Succeeded(); }

        private:
            Ref<ScreenshotLayer> m_Layer;
        };

        auto Run(const int argc, char** argv) -> int
        {
            auto parsed = ScreenshotOptions::Parse(argc, argv);
            if (const auto* message = std::get_if<std::string>(&parsed))
            {
                const bool help = message->starts_with("Usage:");
                (help ? std::cout : std::cerr) << *message << '\n';
                if (!help)
                    std::cerr << "Run with --help for the available options.\n";
                return help ? 0 : 2;
            }
            ScreenshotOptions options = std::get<ScreenshotOptions>(std::move(parsed));

            // Relative paths are given from where the tool was started; the engine then runs from the directory that holds
            // its shader sources.
            options.ProjectPath = std::filesystem::absolute(options.ProjectPath);
            options.OutputPath = std::filesystem::absolute(options.OutputPath);
            if (options.EngineDirectory.empty())
                options.EngineDirectory = EP_SCREENSHOT_ENGINE_DIR;
            if (!std::filesystem::exists(options.EngineDirectory / "Resources" / "Shaders"))
            {
                std::cerr << "No Resources/Shaders in '" << options.EngineDirectory.string() << "'; pass --engine-dir.\n";
                return 2;
            }
            std::filesystem::current_path(options.EngineDirectory);

            Log::Init();

            ApplicationParams params{
                .Args = CommandLineArgs(argc, argv),
                .Title = "EppoScreenshot",
                // The image is rendered offscreen at the requested size; the window only hosts the device.
                .Width = 640,
                .Height = 360,
                .VSync = false,
                .EnableImGui = false,
            };
#if !defined(EP_PLATFORM_WINDOWS)
            params.RendererAPI = RendererAPI::Vulkan;
#endif
            if (options.Renderer)
                params.RendererAPI = *options.Renderer;

            try
            {
                ScreenshotApplication app(std::move(params), std::move(options));
                app.Run();
                return app.Succeeded() ? 0 : 1;
            }
            catch (const std::exception& exception)
            {
                Log::Error("EppoScreenshot failed: {}", exception.what());
                return 1;
            }
        }
    }
}

auto main(const int argc, char** argv) -> int
{
    return Eppo::Run(argc, argv);
}
