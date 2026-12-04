#pragma once

#include <EppoEngine.h>

#include <filesystem>

namespace Eppo
{
    enum class StartupProject
    {
        ReopenLastProject,
        NoProject,
    };

    struct Preferences
    {
        static constexpr float MinFontSize = 10.0f;
        static constexpr float MaxFontSize = 24.0f;

        RendererAPI GraphicsAPI = RendererAPI::Vulkan;
        float FontSize = 14.0f;
        StartupProject Startup = StartupProject::ReopenLastProject;
        std::filesystem::path LastProject;

        bool DebugRendering = true;
        bool ShowColliders = false;
        bool ShowWireframes = false;

        static auto Load() -> Preferences;
        auto Save() const -> void;
    };
}
