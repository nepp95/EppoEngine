#pragma once

#include "ScreenshotOptions.h"

namespace Eppo
{
    // Loads the scene, renders it until asynchronous loads have settled plus the requested number of frames, then
    // captures the final image, writes it and closes the application.
    class ScreenshotLayer final : public Layer
    {
    public:
        explicit ScreenshotLayer(ScreenshotOptions options);

        auto OnAttach() -> void override;
        auto OnDetach() -> void override;
        auto OnUpdate(float timestep) -> void override;

        [[nodiscard]] auto Succeeded() const -> bool { return m_Succeeded; }

    private:
        auto Fail(const std::string& message) -> void;
        auto CaptureAndClose() -> void;

    private:
        ScreenshotOptions m_Options;

        Ref<Project> m_Project = nullptr;
        Ref<Scene> m_Scene = nullptr;
        Ref<SceneRenderer> m_SceneRenderer = nullptr;
        std::optional<EditorCamera> m_Camera;

        uint32_t m_LoadFrames = 0;
        uint32_t m_SettledFrames = 0;
        bool m_Succeeded = false;
    };
}
