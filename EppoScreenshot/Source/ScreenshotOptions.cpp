#include "ScreenshotOptions.h"

#include <charconv>
#include <format>

namespace Eppo
{
    namespace
    {
        auto ParseUnsigned(const std::string_view text, uint32_t& value) -> bool
        {
            const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
            return error == std::errc() && end == text.data() + text.size() && value > 0;
        }

        auto ParseCamera(const std::string& text) -> std::optional<ScreenshotCamera>
        {
            ScreenshotCamera camera;
            char trailing = 0;

            const int count = std::sscanf(
                text.c_str(), "%f,%f,%f,%f,%f%c", &camera.Position.x, &camera.Position.y, &camera.Position.z, &camera.Pitch, &camera.Yaw,
                &trailing
            );

            return count == 5 ? std::optional(camera) : std::nullopt;
        }
    }

    auto ScreenshotOptions::Usage() -> std::string
    {
        return R"(Usage: EppoScreenshot --project <file.epproj> --output <file.png> [options]

Renders one scene of a project offscreen and writes the final (tonemapped) image as a PNG.

Options:
  --project <path>       Project file (.epproj) to open. Required.
  --output <path>        PNG file to write. Required.
  --scene <path>         Scene asset path under the project's Assets folder, e.g. Scenes/Sponza.epscene.
                         Defaults to the project's start scene.
  --width <pixels>       Image width (default 1920).
  --height <pixels>      Image height (default 1080).
  --frames <count>       Frames rendered after loading has settled, before capturing (default 16), so
                         temporal effects (anti-aliasing, exposure adaptation) converge.
  --camera x,y,z,pitch,yaw
                         Free camera position (meters) and orientation (degrees) instead of the scene's
                         primary camera. Yaw -90 looks down -Z.
  --renderer <vulkan|dx12>
                         Graphics API (default: the platform default).
  --engine-dir <path>    Directory containing Resources/ (the engine shaders). Defaults to the
                         repository's EppoEditor folder.
  --help                 Show this text.

Exit code 0 means the PNG was written.)";
    }

    auto ScreenshotOptions::Parse(const int argc, char** argv) -> std::variant<ScreenshotOptions, std::string>
    {
        ScreenshotOptions options;

        for (int i = 1; i < argc; i++)
        {
            const std::string_view argument = argv[i];
            if (argument == "--help" || argument == "-h")
                return Usage();

            // An option never takes another option as its value: "--project --output x.png" lacks the project.
            if (i + 1 >= argc || std::string_view(argv[i + 1]).starts_with("--"))
                return std::format("Missing value for '{}'.", argument);

            const std::string value = argv[++i];

            if (argument == "--project")
                options.ProjectPath = value;
            else if (argument == "--output")
                options.OutputPath = value;
            else if (argument == "--scene")
                options.Scene = value;
            else if (argument == "--engine-dir")
                options.EngineDirectory = value;
            else if (argument == "--width" || argument == "--height" || argument == "--frames")
            {
                uint32_t number = 0;
                if (!ParseUnsigned(value, number))
                    return std::format("'{}' expects a positive whole number, got '{}'.", argument, value);

                (argument == "--width" ? options.Width : argument == "--height" ? options.Height : options.Frames) = number;
            }
            else if (argument == "--camera")
            {
                options.Camera = ParseCamera(value);

                if (!options.Camera)
                    return std::format("'--camera' expects x,y,z,pitch,yaw, got '{}'.", value);
            }
            else if (argument == "--renderer")
            {
                if (value == "vulkan")
                    options.Renderer = RendererAPI::Vulkan;
                else if (value == "dx12")
                    options.Renderer = RendererAPI::DX12;
                else
                    return std::format("Unknown renderer '{}'; expected vulkan or dx12.", value);
            }
            else
            {
                return std::format("Unknown option '{}'.", argument);
            }
        }

        if (options.ProjectPath.empty())
            return std::string("'--project' is required.");

        if (options.OutputPath.empty())
            return std::string("'--output' is required.");

        return options;
    }
}
