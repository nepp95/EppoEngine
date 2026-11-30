#pragma once

#include <EppoEngine.h>

#include <filesystem>
#include <optional>
#include <string>

namespace Eppo
{
    struct ScreenshotCamera
    {
        glm::vec3 Position = glm::vec3(0.0f);
        float Pitch = 0.0f; // degrees
        float Yaw = 0.0f; // degrees
    };

    // Command line of EppoScreenshot; see Usage().
    struct ScreenshotOptions
    {
        std::filesystem::path ProjectPath;
        std::string Scene; // asset path under Assets/, empty for the project's start scene
        std::filesystem::path OutputPath;
        uint32_t Width = 1920;
        uint32_t Height = 1080;
        uint32_t Frames = 16; // rendered after loading settles, so temporal effects converge
        uint32_t MaxLoadFrames = 2000; // gives up waiting for asynchronous loads after this many frames
        std::optional<ScreenshotCamera> Camera; // without one, the scene's primary camera is used
        std::optional<RendererAPI> Renderer;
        std::filesystem::path EngineDirectory; // holds Resources/ (the engine shaders)

        // Returns the options, or an error message.
        [[nodiscard]] static auto Parse(int argc, char** argv) -> std::variant<ScreenshotOptions, std::string>;
        [[nodiscard]] static auto Usage() -> std::string;
    };
}
