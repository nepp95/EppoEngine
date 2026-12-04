#include "Preferences.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>

using json = nlohmann::json;

namespace Eppo
{
    NLOHMANN_JSON_SERIALIZE_ENUM(RendererAPI, { { RendererAPI::Vulkan, "Vulkan" }, { RendererAPI::DX12, "DX12" } })

    NLOHMANN_JSON_SERIALIZE_ENUM(
        StartupProject, { { StartupProject::ReopenLastProject, "ReopenLastProject" }, { StartupProject::NoProject, "NoProject" } }
    )

    namespace
    {
        // %APPDATA%\EppoEngine\Preferences.json on Windows, $XDG_CONFIG_HOME or ~/.config elsewhere.
        auto GetFilepath() -> std::filesystem::path
        {
            std::filesystem::path configDirectory;

#if defined(EP_PLATFORM_WINDOWS)
            char* appData = nullptr;
            size_t length = 0;
            if (_dupenv_s(&appData, &length, "APPDATA") == 0 && appData)
            {
                configDirectory = appData;
                free(appData);
            }
#else
            if (const char* configHome = std::getenv("XDG_CONFIG_HOME"); configHome && *configHome)
                configDirectory = configHome;
            else if (const char* home = std::getenv("HOME"); home && *home)
                configDirectory = std::filesystem::path(home) / ".config";
#endif

            if (configDirectory.empty())
                return {};

            return configDirectory / "EppoEngine" / "Preferences.json";
        }
    }

    auto Preferences::Load() -> Preferences
    {
        Preferences preferences;

        const auto path = GetFilepath();
        if (path.empty() || !FS::Exists(path))
            return preferences;

        try
        {
            const json data = json::parse(FS::ReadText(path));
            preferences.GraphicsAPI = data.value("GraphicsAPI", preferences.GraphicsAPI);
            preferences.FontSize = std::clamp(data.value("FontSize", preferences.FontSize), MinFontSize, MaxFontSize);
            preferences.Startup = data.value("StartupProject", preferences.Startup);
            preferences.LastProject = data.value("LastProject", std::string());
            preferences.DebugRendering = data.value("DebugRendering", preferences.DebugRendering);
            preferences.ShowColliders = data.value("ShowColliders", preferences.ShowColliders);
            preferences.ShowWireframes = data.value("ShowWireframes", preferences.ShowWireframes);
        }
        catch (const json::exception& ex)
        {
            Log::Warn("Could not read preferences '{}', using defaults: {}", path, ex.what());
            return {};
        }

#if !defined(EP_PLATFORM_WINDOWS)
        preferences.GraphicsAPI = RendererAPI::Vulkan;
#endif

        return preferences;
    }

    auto Preferences::Save() const -> void
    {
        const auto path = GetFilepath();
        if (path.empty())
            return;

        const json data = {
            { "GraphicsAPI", GraphicsAPI },
            { "FontSize", FontSize },
            { "StartupProject", Startup },
            { "LastProject", LastProject.string() },
            { "DebugRendering", DebugRendering },
            { "ShowColliders", ShowColliders },
            { "ShowWireframes", ShowWireframes },
        };

        FS::CreateDir(path.parent_path());
        FS::WriteText(path, data.dump(4), true);
    }
}
