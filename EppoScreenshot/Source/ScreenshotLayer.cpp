#include "ScreenshotLayer.h"

#include "Renderer/ImageCapture.h"
#include "Scene/SceneSerializer.h"

namespace Eppo
{
    namespace
    {
        // Frames always rendered before checking whether loading has settled: the first frames queue the loads.
        constexpr uint32_t s_MinLoadFrames = 4;
    }

    ScreenshotLayer::ScreenshotLayer(ScreenshotOptions options)
        : m_Options(std::move(options))
    {}

    auto ScreenshotLayer::OnAttach() -> void
    {
        m_Project = Project::Open(m_Options.ProjectPath);
        if (!m_Project)
        {
            Fail(std::format("Could not open project '{}'.", m_Options.ProjectPath.string()));
            return;
        }

        if (m_Options.Scene.empty())
        {
            const AssetHandle startScene = m_Project->GetSpecification().StartScene;
            m_Scene = m_Project->GetAssetManager()->GetOrLoadAsset<Scene>(startScene);
        }
        else
        {
            m_Scene = CreateRef<Scene>();
            const std::filesystem::path scenePath = Project::GetAssetFilepath(m_Options.Scene);
            if (!SceneSerializer(m_Scene).Deserialize(scenePath))
                m_Scene = nullptr;
        }

        if (!m_Scene)
        {
            Fail(
                m_Options.Scene.empty() ? "Could not load the project's start scene."
                                        : std::format("Could not load scene '{}'.", m_Options.Scene)
            );

            return;
        }

        if (m_Options.Camera)
        {
            m_Camera.emplace(m_Options.Camera->Position, m_Options.Camera->Pitch, m_Options.Camera->Yaw);
            m_Camera->SetViewportSize(static_cast<float>(m_Options.Width), static_cast<float>(m_Options.Height));
        }
        else if (!m_Scene->GetPrimaryCameraEntity())
        {
            Fail("The scene has no primary camera; pass --camera.");
            return;
        }

        m_Scene->SetViewportSize(m_Options.Width, m_Options.Height);
        m_SceneRenderer =
            CreateRef<SceneRenderer>(m_Scene, SceneRendererSpecification{ .Width = m_Options.Width, .Height = m_Options.Height });
    }

    auto ScreenshotLayer::OnDetach() -> void
    {
        // Layers detach while the device still exists; the project (and its loaded meshes and textures) must go with
        // them rather than at static destruction.
        m_SceneRenderer = nullptr;
        m_Scene = nullptr;
        m_Project = nullptr;
        Project::SetActive(nullptr);
    }

    auto ScreenshotLayer::OnUpdate(float) -> void
    {
        if (!m_SceneRenderer || !Application::Get().IsRunning())
            return;

        // Wait for meshes and textures to finish loading (they stream in on the thread pool), then render the requested
        // frames. The capture happens at the start of the frame after the last one, once that frame has been submitted.
        const bool loading = m_LoadFrames < s_MinLoadFrames || Application::Get().GetThreadPool()->GetPendingTasksCount() > 0;
        if (loading && m_LoadFrames < m_Options.MaxLoadFrames)
        {
            m_LoadFrames++;
            // A load that starts while settling (e.g. textures requested once their mesh has loaded) restarts the count,
            // so the requested frames all follow the last load.
            m_SettledFrames = 0;
        }
        else
        {
            if (loading && m_SettledFrames == 0)
                Log::Warn("Assets were still loading after {} frames; capturing anyway.", m_LoadFrames);

            if (m_SettledFrames == m_Options.Frames)
            {
                CaptureAndClose();
                return;
            }

            m_SettledFrames++;
        }

        if (m_Camera)
            m_Scene->OnRenderEditor(m_SceneRenderer, *m_Camera);
        else
            m_Scene->OnRenderRuntime(m_SceneRenderer);
    }

    auto ScreenshotLayer::CaptureAndClose() -> void
    {
        const auto captured = ImageCapture::Capture(m_SceneRenderer->GetFinalImage());
        if (!captured)
        {
            Fail("Could not read back the rendered image.");
            return;
        }

        if (!ImageCapture::WritePng(*captured, m_Options.OutputPath))
        {
            Fail(std::format("Could not write '{}'.", m_Options.OutputPath.string()));
            return;
        }

        Log::Info("Wrote {} ({}x{}).", m_Options.OutputPath.string(), captured->Width, captured->Height);
        m_Succeeded = true;
        Application::Get().Close();
    }

    auto ScreenshotLayer::Fail(const std::string& message) -> void
    {
        Log::Error("EppoScreenshot: {}", message);
        m_SceneRenderer = nullptr;
        Application::Get().Close();
    }
}
