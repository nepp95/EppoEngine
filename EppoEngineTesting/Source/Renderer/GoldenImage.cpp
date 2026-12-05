#include "TestSupport/EppoTest.h"

#include "TestSupport/AppHarness.h"
#include "TestSupport/GoldenImage.h"
#include "TestSupport/TestContext.h"

#include "Core/Application.h"
#include "Project/Project.h"
#include "Renderer/Camera/EditorCamera.h"
#include "Renderer/ImageCapture.h"
#include "Renderer/SceneRenderer.h"
#include "Scene/Scene.h"
#include "Scene/SceneSerializer.h"

using namespace Eppo;

namespace
{
    // The reference images must only change when the renderer does, so everything that feeds them is pinned: the
    // size, the camera, a manual exposure and the number of frames. TAA and the noise of the shadow and occlusion
    // passes converge over frames rather than wall-clock time, so a fixed frame count is reproducible.
    constexpr uint32_t s_Width = 1280;
    constexpr uint32_t s_Height = 720;
    constexpr uint32_t s_Frames = 32;
    constexpr float s_Ev100 = 14.0f;
    constexpr float s_SponzaEv100 = 4.0f;

    // The first frames queue the mesh and texture loads; the capture waits for those to drain.
    constexpr uint32_t s_MinLoadFrames = 4;
    constexpr uint32_t s_MaxLoadFrames = 2000;
    constexpr uint32_t s_SettledFrames = 4;

    // Opened relative to EP_TEST_WORKING_DIR, the EppoEditor folder the test runner runs in.
    constexpr std::string_view s_ProjectPath = "Projects/Test/Test.epproj";

    // Reference images are rendered from the editor's Test project; the scene files ship with it.
    class TestProject
    {
    public:
        TestProject()
            : m_Previous(Project::GetActive()), m_Project(Project::Open(s_ProjectPath))
        {}

        ~TestProject() { Project::SetActive(m_Previous); }

        TestProject(const TestProject&) = delete;
        auto operator=(const TestProject&) -> TestProject& = delete;

        [[nodiscard]] auto IsOpen() const -> bool { return m_Project != nullptr; }

    private:
        Ref<Project> m_Previous;
        Ref<Project> m_Project;
    };

    [[nodiscard]] auto LoadScene(const std::string_view assetPath) -> Ref<Scene>
    {
        Ref<Scene> scene = CreateRef<Scene>();
        if (!SceneSerializer(scene).Deserialize(Project::GetAssetFilepath(std::string(assetPath))))
            return nullptr;

        return scene;
    }

    // Renders `scene` from a fixed camera until the asynchronous loads have settled, followed by `s_Frames` frames
    // for the temporal passes, then reads the final image back.
    [[nodiscard]] auto
    RenderReference(Testing::TestContext& context, const Ref<Scene>& scene, const EditorCamera& camera, const float ev100 = s_Ev100)
        -> std::optional<CapturedImage>
    {
        scene->SetViewportSize(s_Width, s_Height);

        // Automatic exposure adapts at a speed in seconds, which would tie the image to how fast this machine draws.
        scene->GetExposureSettings().Mode = ExposureMode::Manual;
        scene->GetExposureSettings().EV100 = ev100;

        const Ref<SceneRenderer> sceneRenderer =
            CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = s_Width, .Height = s_Height });

        const auto renderFrame = [&scene, &sceneRenderer, &camera](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        };

        uint32_t settled = 0;
        uint32_t frame = 0;
        for (; frame < s_MaxLoadFrames && settled < s_SettledFrames; frame++)
        {
            const bool loading = frame < s_MinLoadFrames || Application::Get().GetThreadPool()->GetPendingTasksCount() > 0;
            settled = loading ? 0 : settled + 1;

            context.AdvanceFrames(1, renderFrame);
        }

        EXPECT_LT(frame, s_MaxLoadFrames) << "the scene's assets were still loading after " << s_MaxLoadFrames << " frames";

        context.AdvanceFrames(s_Frames, renderFrame);

        return ImageCapture::Capture(sceneRenderer->GetFinalImage());
    }
}

// A material grid over the sky: metallic rises to the right, roughness rises towards the top.
TEST(GoldenImage, MaterialGrid)
{
    Testing::TestContext context;
    if (!context.IsAvailable())
        return;

    const TestProject project;
    if (!project.IsOpen())
    {
        ADD_FAILURE() << "could not open '" << s_ProjectPath << "'";
        return;
    }

    const Ref<Scene> scene = LoadScene("Scenes/MaterialGrid.epscene");
    EP_REQUIRE(scene != nullptr);

    const EditorCamera camera(glm::vec3(0.0f, 0.0f, 6.5f), 0.0f, -90.0f);
    const auto captured = RenderReference(context, scene, camera);
    EP_REQUIRE(captured.has_value());

    Testing::ExpectGoldenImage(*captured, "MaterialGrid", Testing::GoldenImageTolerance{});
}

// The Sponza atrium: the closest thing to a real content test, with textures, transparency and many lights.
TEST(GoldenImage, Sponza)
{
    Testing::TestContext context;
    if (!context.IsAvailable())
        return;

    const TestProject project;
    if (!project.IsOpen())
    {
        ADD_FAILURE() << "could not open '" << s_ProjectPath << "'";
        return;
    }

    const Ref<Scene> scene = LoadScene("Scenes/Sponza.epscene");
    EP_REQUIRE(scene != nullptr);

    // The scene is set at dusk, lit by its lanterns, so it needs a far brighter exposure than the daylight default.
    const EditorCamera camera(glm::vec3(15.0f, 3.2f, 0.0f), -4.0f, 180.0f);
    const auto captured = RenderReference(context, scene, camera, s_SponzaEv100);
    EP_REQUIRE(captured.has_value());

    Testing::ExpectGoldenImage(*captured, "Sponza", Testing::GoldenImageTolerance{});
}

// Loading the same texture-heavy scene twice in one process keeps the first scene's bindless slots retired while the
// second registers its own, which grows the descriptor table. On DX12 that moves the table to a new shader-visible heap
// range, so every bindless index must include the new offset; before that was accounted for, the second load indexed
// unrelated descriptors and hung the GPU (issue #102).
TEST(GoldenImage, SponzaReload)
{
    Testing::TestContext context;
    if (!context.IsAvailable())
        return;

    const TestProject project;
    if (!project.IsOpen())
    {
        ADD_FAILURE() << "could not open '" << s_ProjectPath << "'";
        return;
    }

    const EditorCamera camera(glm::vec3(15.0f, 3.2f, 0.0f), -4.0f, 180.0f);

    for (uint32_t load = 0; load < 2; load++)
    {
        SCOPED_TRACE(testing::Message() << "scene load " << load);

        const Ref<Scene> scene = LoadScene("Scenes/Sponza.epscene");
        EP_REQUIRE(scene != nullptr);

        const auto captured = RenderReference(context, scene, camera, s_SponzaEv100);
        EP_REQUIRE(captured.has_value());

        Testing::ExpectGoldenImage(*captured, "Sponza", Testing::GoldenImageTolerance{});
    }
}
