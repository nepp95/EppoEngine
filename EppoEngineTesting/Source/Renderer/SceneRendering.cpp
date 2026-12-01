#include "TestSupport/EppoTest.h"
#include "TestSupport/AppHarness.h"
#include "TestSupport/TestContext.h"
#include "TestSupport/TempDir.h"

#include "Asset/AssetManager.h"
#include "Core/Log.h"
#include "Platform/Vulkan/VulkanGpuProfiler.h"
#include "Project/Project.h"
#include "Renderer/Camera/EditorCamera.h"
#include "Renderer/DeviceManager.h"
#include "Renderer/Features/ShadowRenderer.h"
#include "Renderer/Mesh.h"
#include "Renderer/Renderer.h"
#include "Renderer/SceneRenderer.h"
#include "Scene/Components.h"
#include "Scene/Entity.h"

#include <GLFW/glfw3.h>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <spdlog/sinks/base_sink.h>

#include <atomic>
#include <mutex>
#include <set>

using namespace Eppo;

namespace
{
    class ErrorCountingSink final : public spdlog::sinks::base_sink<std::mutex>
    {
    public:
        [[nodiscard]] auto ErrorCount() const -> uint32_t { return m_ErrorCount.load(); }

    protected:
        auto sink_it_(const spdlog::details::log_msg& msg) -> void override
        {
            if (msg.level >= spdlog::level::err)
                m_ErrorCount.fetch_add(1);
        }
        auto flush_() -> void override {}

    private:
        std::atomic<uint32_t> m_ErrorCount{ 0 };
    };

    struct Rgba8Readback
    {
        uint32_t Width = 0;
        uint32_t Height = 0;
        std::vector<uint8_t> Pixels;
    };

    class PrimitiveProjectFixture
    {
    public:
        PrimitiveProjectFixture()
            : m_Previous(Project::GetActive()), m_ProjectDirectory(m_Directory.File("Project")), m_AssetManager(CreateRef<AssetManager>())
        {
            std::filesystem::create_directories(m_ProjectDirectory / "Assets");
            Project::New(ProjectSpecification{ .Name = "PrimitiveRendering", .ProjectDirectory = m_ProjectDirectory }, m_AssetManager);
        }

        ~PrimitiveProjectFixture() { Project::SetActive(m_Previous); }

        auto RegisterMesh(const uint64_t handle, const std::string& filename, const std::string& source) -> AssetHandle
        {
            const std::filesystem::path path = m_ProjectDirectory / "Assets" / filename;
            EP_REQUIRE(FS::WriteText(path, source, true));

            const Ref<Asset> asset = CreateRef<Asset>();
            asset->Handle = AssetHandle(handle);
            EP_REQUIRE(m_AssetManager->CreateAsset(path, asset));
            return asset->Handle;
        }

        [[nodiscard]] auto Manager() const -> const Ref<AssetManager>& { return m_AssetManager; }

    private:
        Ref<Project> m_Previous;
        Testing::TempDir m_Directory;
        std::filesystem::path m_ProjectDirectory;
        Ref<AssetManager> m_AssetManager;
    };

    class ActiveProjectRestorer
    {
    public:
        ActiveProjectRestorer()
            : m_Previous(Project::GetActive())
        {}

        ~ActiveProjectRestorer() { Project::SetActive(m_Previous); }

    private:
        Ref<Project> m_Previous;
    };

    // These scenarios assert on absolute pixel values. A fixed camera keeps them independent of automatic exposure:
    // at EV100 15 a light of `x * s_LightScale` lux (or cd/m2) maps to the HDR value x, and the fitted ACES curve keeps
    // the response close to linear around mid-grey.
    constexpr float s_LightScale = 1.2f * 32768.0f;
    constexpr float s_PointLightScale = s_LightScale * 4.0f * glm::pi<float>(); // to lumens

    auto UseCalibratedCamera(const Ref<Scene>& scene) -> void
    {
        scene->GetExposureSettings().Mode = ExposureMode::Manual;
        scene->GetExposureSettings().EV100 = 15.0f;
        scene->GetTonemapSettings().Operator = Tonemapper::Aces;
    }

    // Uniform equirectangular RADIANCE HDR: every RGBE pixel decodes to (2.0, 1.0, 0.5) linear.
    // 4x2 stays under stb's RLE threshold, so it is read as a flat scanline.
    [[nodiscard]] auto MakeUniformHdr(const uint32_t width, const uint32_t height) -> std::vector<char>
    {
        const std::string header = std::format("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y {} +X {}\n", height, width);
        std::vector<char> bytes(header.begin(), header.end());
        for (uint32_t i = 0; i < width * height; i++)
            bytes.insert(bytes.end(), { static_cast<char>(128), static_cast<char>(64), static_cast<char>(32), static_cast<char>(130) });
        return bytes;
    }

    [[nodiscard]] auto MakeLatitudeHdr(const uint32_t width, const uint32_t height) -> std::vector<char>
    {
        const std::string header = std::format("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y {} +X {}\n", height, width);
        std::vector<char> bytes(header.begin(), header.end());
        for (uint32_t y = 0; y < height; y++)
        {
            const bool top = y < height / 2u;
            for (uint32_t x = 0; x < width; x++)
            {
                if (top)
                    bytes.insert(bytes.end(), { static_cast<char>(128), 0, 0, static_cast<char>(129) });
                else
                    bytes.insert(bytes.end(), { 0, 0, static_cast<char>(128), static_cast<char>(129) });
            }
        }
        return bytes;
    }

    [[nodiscard]] auto MakeHotspotHdr(const uint32_t width, const uint32_t height) -> std::vector<char>
    {
        const std::string header = std::format("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y {} +X {}\n", height, width);
        std::vector<char> bytes(header.begin(), header.end());
        for (uint32_t y = 0; y < height; y++)
        {
            for (uint32_t x = 0; x < width; x++)
            {
                if (x == width / 2u && y == height / 4u)
                    bytes.insert(
                        bytes.end(), { static_cast<char>(128), static_cast<char>(128), static_cast<char>(128), static_cast<char>(145) }
                    );
                else
                    bytes.insert(bytes.end(), { 0, 0, 0, 0 });
            }
        }
        return bytes;
    }

    [[nodiscard]] auto MakeDoubleSidedTriangleGltf() -> std::string
    {
        return R"({
            "asset": { "version": "2.0" },
            "scene": 0,
            "scenes": [{ "nodes": [0] }],
            "nodes": [{ "mesh": 0 }],
            "meshes": [{
                "name": "Double-sided triangle",
                "primitives": [{
                    "attributes": { "POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2 },
                    "indices": 3,
                    "material": 0
                }]
            }],
            "materials": [{
                "doubleSided": true,
                "emissiveFactor": [1.0, 0.25, 0.05],
                "extensions": { "KHR_materials_emissive_strength": { "emissiveStrength": 4.0 } }
            }],
            "extensionsUsed": ["KHR_materials_emissive_strength"],
            "buffers": [{
                "byteLength": 102,
                "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAABAAIA"
            }],
            "bufferViews": [
                { "buffer": 0, "byteOffset": 0, "byteLength": 36 },
                { "buffer": 0, "byteOffset": 36, "byteLength": 36 },
                { "buffer": 0, "byteOffset": 72, "byteLength": 24 },
                { "buffer": 0, "byteOffset": 96, "byteLength": 6 }
            ],
            "accessors": [
                { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0] },
                { "bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3" },
                { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC2" },
                { "bufferView": 3, "componentType": 5123, "count": 3, "type": "SCALAR" }
            ]
        })";
    }

    [[nodiscard]] auto ReadRgba8(const Ref<Image>& image) -> Rgba8Readback
    {
        EP_REQUIRE(image != nullptr);
        EP_REQUIRE(image->GetFormat() == nvrhi::Format::RGBA8_UNORM);

        const auto device = Testing::AppHarness::Get()->GetDeviceManager()->GetDevice();
        const auto stagingTexture = device->createStagingTexture(image->GetTexture()->getDesc(), nvrhi::CpuAccessMode::Read);
        const auto commandList = device->createCommandList();

        commandList->open();
        commandList->copyTexture(stagingTexture, nvrhi::TextureSlice{}, image->GetTexture(), nvrhi::TextureSlice{});
        commandList->close();
        device->executeCommandList(commandList);
        EP_REQUIRE(device->waitForIdle());

        size_t rowPitch = 0;
        const auto* mapped = static_cast<const uint8_t*>(
            device->mapStagingTexture(stagingTexture, nvrhi::TextureSlice{}, nvrhi::CpuAccessMode::Read, &rowPitch)
        );
        EP_REQUIRE(mapped != nullptr);

        Rgba8Readback readback{
            .Width = image->GetWidth(),
            .Height = image->GetHeight(),
            .Pixels = std::vector<uint8_t>(static_cast<size_t>(image->GetWidth()) * image->GetHeight() * 4u),
        };
        const size_t packedRowSize = static_cast<size_t>(readback.Width) * 4u;
        EP_REQUIRE(rowPitch >= packedRowSize);
        for (uint32_t y = 0; y < readback.Height; y++)
            std::memcpy(
                readback.Pixels.data() + static_cast<size_t>(y) * packedRowSize, mapped + static_cast<size_t>(y) * rowPitch, packedRowSize
            );

        device->unmapStagingTexture(stagingTexture);
        return readback;
    }

    [[nodiscard]] auto
    ProjectToPixel(const EditorCamera& camera, const glm::vec3& worldPosition, const uint32_t width, const uint32_t height) -> glm::ivec2
    {
        const glm::vec4 clip = camera.GetViewProjection() * glm::vec4(worldPosition, 1.0f);
        EP_REQUIRE(clip.w > 0.0f);

        const glm::vec3 ndc = glm::vec3(clip) / clip.w;
        EP_REQUIRE(glm::abs(ndc.x) <= 1.0f);
        EP_REQUIRE(glm::abs(ndc.y) <= 1.0f);

        const int32_t x = static_cast<int32_t>((ndc.x * 0.5f + 0.5f) * static_cast<float>(width - 1u));
        const int32_t y = static_cast<int32_t>((-ndc.y * 0.5f + 0.5f) * static_cast<float>(height - 1u));
        return { x, y };
    }

    [[nodiscard]] auto AverageLuminance(const Rgba8Readback& readback, const glm::ivec2 center, const int32_t radius = 2) -> float
    {
        float luminance = 0.0f;
        uint32_t sampleCount = 0;

        for (int32_t y = center.y - radius; y <= center.y + radius; y++)
        {
            for (int32_t x = center.x - radius; x <= center.x + radius; x++)
            {
                if (x < 0 || y < 0 || x >= static_cast<int32_t>(readback.Width) || y >= static_cast<int32_t>(readback.Height))
                    continue;

                const size_t index = (static_cast<size_t>(y) * readback.Width + static_cast<size_t>(x)) * 4u;
                const glm::vec3 color(
                    static_cast<float>(readback.Pixels[index]) / 255.0f, static_cast<float>(readback.Pixels[index + 1u]) / 255.0f,
                    static_cast<float>(readback.Pixels[index + 2u]) / 255.0f
                );
                luminance += glm::dot(color, glm::vec3(0.2126f, 0.7152f, 0.0722f));
                sampleCount++;
            }
        }

        EP_REQUIRE(sampleCount > 0);
        return luminance / static_cast<float>(sampleCount);
    }

    [[nodiscard]] auto MaxLuminance(const Rgba8Readback& readback, const glm::ivec2 center, const int32_t radius = 4) -> float
    {
        float maxLuminance = 0.0f;

        for (int32_t y = center.y - radius; y <= center.y + radius; y++)
        {
            for (int32_t x = center.x - radius; x <= center.x + radius; x++)
            {
                if (x < 0 || y < 0 || x >= static_cast<int32_t>(readback.Width) || y >= static_cast<int32_t>(readback.Height))
                    continue;

                const size_t index = (static_cast<size_t>(y) * readback.Width + static_cast<size_t>(x)) * 4u;
                const glm::vec3 color(
                    static_cast<float>(readback.Pixels[index]) / 255.0f, static_cast<float>(readback.Pixels[index + 1u]) / 255.0f,
                    static_cast<float>(readback.Pixels[index + 2u]) / 255.0f
                );
                maxLuminance = std::max(maxLuminance, glm::dot(color, glm::vec3(0.2126f, 0.7152f, 0.0722f)));
            }
        }

        return maxLuminance;
    }

    [[nodiscard]] auto ReadPixel(const Rgba8Readback& readback, const glm::ivec2 position) -> glm::vec3
    {
        EP_REQUIRE(position.x >= 0 && position.y >= 0);
        EP_REQUIRE(position.x < static_cast<int32_t>(readback.Width) && position.y < static_cast<int32_t>(readback.Height));

        const size_t index = (static_cast<size_t>(position.y) * readback.Width + static_cast<size_t>(position.x)) * 4u;
        return {
            static_cast<float>(readback.Pixels[index]) / 255.0f,
            static_cast<float>(readback.Pixels[index + 1u]) / 255.0f,
            static_cast<float>(readback.Pixels[index + 2u]) / 255.0f,
        };
    }

    [[nodiscard]] auto AverageNeighbourLuminanceDelta(const Rgba8Readback& readback, const glm::ivec2 center, const int32_t radius) -> float
    {
        float delta = 0.0f;
        uint32_t sampleCount = 0;
        const glm::vec3 weights(0.2126f, 0.7152f, 0.0722f);

        for (int32_t y = center.y - radius; y < center.y + radius; y++)
        {
            for (int32_t x = center.x - radius; x < center.x + radius; x++)
            {
                if (glm::distance(glm::vec2(x, y), glm::vec2(center)) > static_cast<float>(radius))
                    continue;

                const float luminance = glm::dot(ReadPixel(readback, { x, y }), weights);
                delta += glm::abs(luminance - glm::dot(ReadPixel(readback, { x + 1, y }), weights));
                delta += glm::abs(luminance - glm::dot(ReadPixel(readback, { x, y + 1 }), weights));
                sampleCount += 2u;
            }
        }

        EP_REQUIRE(sampleCount > 0);
        return delta / static_cast<float>(sampleCount);
    }

    auto ConfigureBloomScene(const Ref<Scene>& scene) -> void
    {
        auto& environment = scene->GetEnvironmentSettings();
        environment.ZenithColor = glm::vec3(0.0f);
        environment.HorizonColor = glm::vec3(0.0f);
        environment.GroundColor = glm::vec3(0.0f);
        environment.Intensity = 0.0f;

        const auto& assetManager = Project::GetActive()->GetAssetManager();
        const Ref<Mesh> mesh = assetManager->GetOrLoadAsset<Mesh>(static_cast<uint64_t>(MeshPrimitiveType::Cube));
        EP_REQUIRE(mesh != nullptr);
        mesh->GetMaterial(0)->EmissiveFactor = glm::vec3(8.0f, 4.0f, 1.0f);

        Entity emitter = scene->CreateEntity("Bloom emitter");
        emitter.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cube);
        emitter.GetComponent<TransformComponent>().Scale = glm::vec3(0.25f);
    }
}

// End-to-end rendering over real frames: these drive a Scene through the SceneRenderer
// on the booted graphical harness, so they need a display + GPU.
TEST(Renderer, SceneRenderer_BloomIntensityRaisesNeighbourLuminance)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    PrimitiveProjectFixture project;
    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    ConfigureBloomScene(scene);

    auto& bloom = scene->GetBloomSettings();
    bloom.Intensity = 0.0f;
    bloom.Radius = 1.0f;

    constexpr uint32_t width = 256u;
    constexpr uint32_t height = 256u;
    const Ref<SceneRenderer> sceneRenderer =
        CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = width, .Height = height });
    EditorCamera camera(glm::vec3(0.0f, 0.0f, 4.0f), 0.0f, -90.0f);
    camera.SetViewportSize(width, height);

    ctx.AdvanceFrames(
        3,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );
    const Rgba8Readback disabled = ReadRgba8(sceneRenderer->GetFinalImage());

    bloom.Intensity = 0.55f;
    ctx.AdvanceFrames(
        3,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );
    const Rgba8Readback enabled = ReadRgba8(sceneRenderer->GetFinalImage());

    const glm::ivec2 neighbour = ProjectToPixel(camera, glm::vec3(0.5f, 0.0f, 0.0f), width, height);
    EXPECT_GT(AverageLuminance(enabled, neighbour), AverageLuminance(disabled, neighbour) + 0.02f);
}

TEST(Renderer, SceneRenderer_BloomRadiusWidensHalo)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    PrimitiveProjectFixture project;
    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    ConfigureBloomScene(scene);

    auto& bloom = scene->GetBloomSettings();
    bloom.Intensity = 0.55f;
    bloom.Radius = 0.0f;

    constexpr uint32_t width = 256u;
    constexpr uint32_t height = 256u;
    const Ref<SceneRenderer> sceneRenderer =
        CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = width, .Height = height });
    EditorCamera camera(glm::vec3(0.0f, 0.0f, 4.0f), 0.0f, -90.0f);
    camera.SetViewportSize(width, height);

    ctx.AdvanceFrames(
        3,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );
    const Rgba8Readback narrow = ReadRgba8(sceneRenderer->GetFinalImage());

    bloom.Radius = 4.0f;
    ctx.AdvanceFrames(
        3,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );
    const Rgba8Readback wide = ReadRgba8(sceneRenderer->GetFinalImage());

    // Bloom is energy conserving (normalized over the pyramid), so a wider radius moves light outward rather than
    // adding it: compare the relative falloff well outside the emitter.
    const glm::ivec2 farNeighbour = ProjectToPixel(camera, glm::vec3(1.6f, 0.0f, 0.0f), width, height);
    EXPECT_GT(AverageLuminance(wide, farNeighbour), AverageLuminance(narrow, farNeighbour) * 1.25f);
}

TEST(Renderer, SceneRenderer_PointLightAndGradientSky_RendersWithoutError)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);

    Entity lamp = scene->CreateEntity("Lamp");
    lamp.GetComponent<TransformComponent>().Translation = { 2.0f, 3.0f, 2.0f };
    auto& light = lamp.AddComponent<PointLightComponent>();
    light.Color = { 1.0f, 0.8f, 0.6f };
    light.Intensity = 15.0f * s_PointLightScale;

    scene->GetEnvironmentSettings().Intensity = 0.75f * s_LightScale;

    const Ref<SceneRenderer> sceneRenderer = CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = 256u, .Height = 256u });
    const EditorCamera camera(glm::vec3(0.0f, 2.0f, 6.0f), 0.0f, 0.0f);

    // Render across several real frames to cycle the frames-in-flight indices.
    ctx.AdvanceFrames(
        3,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );

    EXPECT_TRUE(sceneRenderer->GetFinalImage() != nullptr);
    EXPECT_TRUE(Testing::AppHarness::Get()->IsRunning());
}

TEST(Renderer, SceneRenderer_DeferredSkyDepthBindingSurvivesResize)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    const auto sink = std::make_shared<ErrorCountingSink>();
    Log::AddSink(sink);
    constexpr uint32_t initialWidth = 64u;
    constexpr uint32_t initialHeight = 64u;
    const Ref<SceneRenderer> sceneRenderer =
        CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = initialWidth, .Height = initialHeight });
    EditorCamera camera(glm::vec3(0.0f, 2.0f, 6.0f), 0.0f, 0.0f);
    camera.SetViewportSize(initialWidth, initialHeight);

    ctx.AdvanceFrames(
        2,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );

    constexpr uint32_t resizedWidth = 96u;
    constexpr uint32_t resizedHeight = 48u;
    sceneRenderer->Resize(resizedWidth, resizedHeight);
    camera.SetViewportSize(resizedWidth, resizedHeight);
    ctx.AdvanceFrames(
        2,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );

    const Ref<Image>& finalImage = sceneRenderer->GetFinalImage();
    EP_REQUIRE(finalImage != nullptr);
    EXPECT_EQ(resizedWidth, finalImage->GetWidth());
    EXPECT_EQ(resizedHeight, finalImage->GetHeight());
    EXPECT_EQ(0u, sink->ErrorCount());
    EXPECT_TRUE(Testing::AppHarness::Get()->IsRunning());
}

TEST(Renderer, SceneRenderer_HdrSceneTonemapsBeforeDepthAwareWireframes)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    const Ref<SceneRenderer> sceneRenderer = CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = 64u, .Height = 64u });
    Entity overlay = scene->CreateEntity("Depth-aware wireframe");
    overlay.AddComponent<BoxColliderComponent>();
    sceneRenderer->SetDebugRenderingEnabled(true);
    sceneRenderer->SetShowColliders(true);

    const EditorCamera camera(glm::vec3(0.0f, 2.0f, 6.0f), 0.0f, 0.0f);
    ctx.AdvanceFrames(
        3,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );

    sceneRenderer->Resize(96u, 48u);
    ctx.AdvanceFrames(
        1,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );

    const Ref<Image>& finalImage = sceneRenderer->GetFinalImage();
    EP_REQUIRE(finalImage != nullptr);
    EXPECT_TRUE(finalImage->GetFormat() == nvrhi::Format::RGBA8_UNORM);
    EXPECT_EQ(96u, finalImage->GetWidth());
    EXPECT_EQ(48u, finalImage->GetHeight());
    EXPECT_TRUE(Testing::AppHarness::Get()->IsRunning());
}

TEST(Renderer, SceneRenderer_DirectionalShadowDarkensReceiverAndSurvivesResize)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    PrimitiveProjectFixture project;
    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    scene->GetEnvironmentSettings().ZenithColor = glm::vec3(0.0f);
    scene->GetEnvironmentSettings().HorizonColor = glm::vec3(0.0f);
    scene->GetEnvironmentSettings().GroundColor = glm::vec3(0.0f);
    scene->GetEnvironmentSettings().Intensity = 0.0f * s_LightScale;

    Entity receiver = scene->CreateEntity("Shadow receiver");
    receiver.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cube);
    receiver.GetComponent<TransformComponent>().Translation = { 0.0f, -0.05f, 0.0f };
    receiver.GetComponent<TransformComponent>().Scale = { 3.0f, 0.05f, 3.0f };

    Entity caster = scene->CreateEntity("Shadow caster");
    caster.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cube);
    caster.GetComponent<TransformComponent>().Translation = { 0.0f, 0.5f, 0.0f };
    caster.GetComponent<TransformComponent>().Scale = glm::vec3(0.5f);

    Entity sun = scene->CreateEntity("Sun");
    auto& directionalLight = sun.AddComponent<DirectionalLightComponent>();
    directionalLight.Intensity = 8.0f * s_LightScale;
    sun.GetComponent<TransformComponent>().Rotation.z = glm::radians(30.0f);
    sun.GetComponent<TransformComponent>().Scale = glm::vec3(2.0f, 0.0f, -3.0f);

    constexpr uint32_t initialWidth = 256u;
    constexpr uint32_t initialHeight = 256u;
    const Ref<SceneRenderer> sceneRenderer =
        CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = initialWidth, .Height = initialHeight });
    EditorCamera camera(glm::vec3(0.0f, 5.0f, 16.0f), -32.0f, -90.0f);
    camera.SetViewportSize(initialWidth, initialHeight);

    ctx.AdvanceFrames(
        3,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );

    const Rgba8Readback readback = ReadRgba8(sceneRenderer->GetFinalImage());
    const glm::ivec2 shadowedPixel = ProjectToPixel(camera, glm::vec3(0.3f, 0.001f, 0.15f), initialWidth, initialHeight);
    const glm::ivec2 litPixel = ProjectToPixel(camera, glm::vec3(-1.5f, 0.001f, 0.0f), initialWidth, initialHeight);
    const float shadowed = AverageLuminance(readback, shadowedPixel);
    const float lit = AverageLuminance(readback, litPixel);
    EXPECT_GT(lit, shadowed + 0.05f);

    constexpr uint32_t resizedWidth = 320u;
    constexpr uint32_t resizedHeight = 180u;
    sceneRenderer->Resize(resizedWidth, resizedHeight);
    camera.SetViewportSize(resizedWidth, resizedHeight);
    ctx.AdvanceFrames(
        2,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );

    const Ref<Image>& finalImage = sceneRenderer->GetFinalImage();
    EP_REQUIRE(finalImage != nullptr);
    EXPECT_EQ(resizedWidth, finalImage->GetWidth());
    EXPECT_EQ(resizedHeight, finalImage->GetHeight());
    EXPECT_TRUE(Testing::AppHarness::Get()->IsRunning());
}

// A uniformly lit floor with a box standing on it: GTAO must darken the floor where it meets the box (the box blocks
// half of the sky there) but leave open floor untouched, and switching it off must remove the darkening.
TEST(Renderer, SceneRenderer_AmbientOcclusionDarkensContactCreaseOnly)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    PrimitiveProjectFixture project;
    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    auto& environment = scene->GetEnvironmentSettings();
    environment.ZenithColor = glm::vec3(1.0f);
    environment.HorizonColor = glm::vec3(1.0f);
    environment.GroundColor = glm::vec3(1.0f);
    environment.Intensity = 0.5f * s_LightScale;
    scene->GetBloomSettings().Intensity = 0.0f;
    scene->GetAmbientOcclusionSettings().Radius = 1.0f;

    Entity floor = scene->CreateEntity("Floor");
    floor.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cube);
    floor.GetComponent<TransformComponent>().Translation = { 0.0f, -0.05f, 0.0f };
    floor.GetComponent<TransformComponent>().Scale = { 6.0f, 0.05f, 6.0f };

    Entity box = scene->CreateEntity("Box");
    box.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cube);
    box.GetComponent<TransformComponent>().Translation = { 0.0f, 0.5f, 0.0f };
    box.GetComponent<TransformComponent>().Scale = glm::vec3(0.5f);

    constexpr uint32_t size = 256u;
    const Ref<SceneRenderer> sceneRenderer = CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = size, .Height = size });
    EditorCamera camera(glm::vec3(0.0f, 3.0f, 5.0f), -30.0f, -90.0f);
    camera.SetViewportSize(size, size);

    const auto render = [&]() -> Rgba8Readback
    {
        ctx.AdvanceFrames(
            3,
            [&](float)
            {
                scene->OnRenderEditor(sceneRenderer, camera);
            }
        );

        return ReadRgba8(sceneRenderer->GetFinalImage());
    };

    const Rgba8Readback occluded = render();
    scene->GetAmbientOcclusionSettings().Enabled = false;
    const Rgba8Readback unoccluded = render();

    const glm::ivec2 crease = ProjectToPixel(camera, glm::vec3(0.0f, 0.001f, 0.56f), size, size);
    const glm::ivec2 openFloor = ProjectToPixel(camera, glm::vec3(-2.5f, 0.001f, 1.5f), size, size);

    EXPECT_GT(AverageLuminance(unoccluded, crease, 1), AverageLuminance(occluded, crease, 1) + 0.03f);
    EXPECT_NEAR(AverageLuminance(unoccluded, openFloor), AverageLuminance(occluded, openFloor), 0.02f);
}

// The jitter sequence must stay within half a pixel, cycle, and average out to the pixel center over a cycle so the
// accumulated image is not shifted.
// Pure CPU (no device): Core suite, so headless CI runs it.
TEST(Core, TemporalAntiAliasing_JitterStaysInsidePixelAndCentersOverCycle)
{
    constexpr uint32_t width = 1920;
    constexpr uint32_t height = 1080;
    const glm::vec2 pixelSize = 2.0f / glm::vec2(width, height); // NDC units per pixel

    glm::vec2 sum(0.0f);
    std::set<std::pair<float, float>> distinct;

    for (uint32_t frame = 0; frame < 8; frame++)
    {
        const glm::vec2 pixels = TemporalAntiAliasingRenderer::GetJitter(frame, width, height) / pixelSize;
        EXPECT_LE(glm::abs(pixels.x), 0.5f);
        EXPECT_LE(glm::abs(pixels.y), 0.5f);
        sum += pixels;
        distinct.emplace(pixels.x, pixels.y);
    }

    EXPECT_EQ(8u, distinct.size());
    EXPECT_LT(glm::abs(sum.x / 8.0f), 0.1f);
    EXPECT_LT(glm::abs(sum.y / 8.0f), 0.1f);
    EXPECT_EQ(TemporalAntiAliasingRenderer::GetJitter(3, width, height), TemporalAntiAliasingRenderer::GetJitter(11, width, height));
}

// Sunlight through the atmosphere: almost all of it arrives with the sun overhead, much less and reddened near the
// horizon (blue scatters away first), none once the sun has set.
// Pure CPU (no device): Core suite, so headless CI runs it.
TEST(Core, Atmosphere_SunTransmittanceReddensTowardsHorizon)
{
    const auto atmosphere = AtmosphereRenderer::BuildAtmosphere(AtmosphereSettings{});
    const float groundHeight = atmosphere.BottomRadius + 0.001f;

    const glm::vec3 zenith = AtmosphereRenderer::ComputeTransmittance(atmosphere, groundHeight, glm::vec3(0.0f, 1.0f, 0.0f));

    const glm::vec3 lowSun = AtmosphereRenderer::ComputeTransmittance(
        atmosphere, groundHeight, glm::normalize(glm::vec3(0.0f, glm::sin(glm::radians(3.0f)), glm::cos(glm::radians(3.0f))))
    );

    const glm::vec3 belowHorizon =
        AtmosphereRenderer::ComputeTransmittance(atmosphere, groundHeight, glm::normalize(glm::vec3(0.0f, -0.05f, 1.0f)));

    // Clear-sky optical depth at the zenith: ~0.1 in red, ~0.35 in blue (Rayleigh + aerosols + ozone).
    EXPECT_GT(zenith.r, 0.85f);
    EXPECT_GT(zenith.b, 0.6f);
    EXPECT_GT(zenith.r, zenith.b);

    EXPECT_LT(lowSun.g, zenith.g * 0.6f);
    EXPECT_GT(lowSun.r, lowSun.b * 3.0f);

    EXPECT_EQ(glm::vec3(0.0f), belowHorizon);

    // More haze makes the sky more opaque.
    const auto hazy = AtmosphereRenderer::BuildAtmosphere(AtmosphereSettings{ .MieScale = 5.0f });
    EXPECT_LT(AtmosphereRenderer::ComputeTransmittance(hazy, groundHeight, glm::vec3(0.0f, 1.0f, 0.0f)).g, zenith.g);
}

namespace
{
    // Renders a scene with a physical sky lit by a sun at `sunElevation` degrees (travelling towards +z, so the sun
    // sits towards -z), seen by `camera`.
    auto RenderPhysicalSky(Testing::TestContext& ctx, const float sunElevation, EditorCamera& camera, const uint32_t size) -> Rgba8Readback
    {
        const Ref<Scene> scene = ctx.GetScene();
        UseCalibratedCamera(scene);
        scene->GetEnvironmentSettings().PhysicalSky = true;
        scene->GetBloomSettings().Intensity = 0.0f;

        // One sun per scene: reuse it when the scene was rendered before.
        Entity sun = scene->FindEntityByName("Sun");
        if (!sun)
        {
            sun = scene->CreateEntity("Sun");
            sun.AddComponent<DirectionalLightComponent>().Intensity = 120000.0f;
        }

        sun.GetComponent<TransformComponent>().Rotation = { glm::radians(sunElevation - 90.0f), 0.0f, 0.0f };

        const Ref<SceneRenderer> sceneRenderer =
            CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = size, .Height = size });
        camera.SetViewportSize(size, size);

        ctx.AdvanceFrames(
            3,
            [&](float)
            {
                scene->OnRenderEditor(sceneRenderer, camera);
            }
        );

        return ReadRgba8(sceneRenderer->GetFinalImage());
    }
}

// The simulated sky must be blue overhead at midday and glow orange around a setting sun.
TEST(Renderer, SceneRenderer_PhysicalSkyIsBlueAtZenithAndOrangeAtSunset)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    PrimitiveProjectFixture project;
    constexpr uint32_t size = 64u;

    EditorCamera up(glm::vec3(0.0f, 1.0f, 0.0f), 89.0f, -90.0f);
    const Rgba8Readback noon = RenderPhysicalSky(ctx, 60.0f, up, size);
    const glm::vec3 zenith = ReadPixel(noon, { static_cast<int32_t>(size / 2), static_cast<int32_t>(size / 2) });

    // Looking towards the sun along the horizon, beside the sun disk.
    EditorCamera horizon(glm::vec3(0.0f, 1.0f, 0.0f), 4.0f, -90.0f);
    const Rgba8Readback sunset = RenderPhysicalSky(ctx, 3.0f, horizon, size);
    const glm::vec3 glow = ReadPixel(sunset, { static_cast<int32_t>(size * 3 / 4), static_cast<int32_t>(size / 2) });

    EXPECT_GT(zenith.b, zenith.r + 0.1f);
    EXPECT_GT(zenith.b, zenith.g);
    EXPECT_GT(glow.r, glow.b + 0.1f);
}

// Fog hides distant surfaces behind scattered light far more than near ones: a dark panel 30 m away must brighten a
// lot when fog is switched on, one 2 m away only a little.
TEST(Renderer, SceneRenderer_VolumetricFogThickensWithDistance)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    PrimitiveProjectFixture project;
    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    auto& environment = scene->GetEnvironmentSettings();
    environment.ZenithColor = glm::vec3(1.0f);
    environment.HorizonColor = glm::vec3(1.0f);
    environment.GroundColor = glm::vec3(1.0f);
    environment.Intensity = 0.5f * s_LightScale;
    scene->GetBloomSettings().Intensity = 0.0f;
    scene->GetAmbientOcclusionSettings().Enabled = false;

    const auto& assetManager = Project::GetActive()->GetAssetManager();
    const Ref<Mesh> panelMesh = assetManager->GetOrLoadAsset<Mesh>(static_cast<uint64_t>(MeshPrimitiveType::Cube));
    EP_REQUIRE(panelMesh != nullptr);
    panelMesh->GetMaterial(0)->BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    panelMesh->GetMaterial(0)->Roughness = 1.0f;

    // Both panels cover the same angle on screen: left near, right far.
    Entity nearPanel = scene->CreateEntity("Near");
    nearPanel.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cube);
    nearPanel.GetComponent<TransformComponent>().Translation = { -0.5f, 0.0f, -2.0f };
    nearPanel.GetComponent<TransformComponent>().Scale = { 0.4f, 0.4f, 0.01f };

    Entity farPanel = scene->CreateEntity("Far");
    farPanel.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cube);
    farPanel.GetComponent<TransformComponent>().Translation = { 7.5f, 0.0f, -30.0f };
    farPanel.GetComponent<TransformComponent>().Scale = { 6.0f, 6.0f, 0.15f };

    constexpr uint32_t size = 96u;
    EditorCamera camera(glm::vec3(0.0f), 0.0f, -90.0f);
    camera.SetViewportSize(size, size);

    const auto render = [&](const bool fog) -> Rgba8Readback
    {
        auto& settings = scene->GetVolumetricFogSettings();
        settings.Enabled = fog;
        settings.Density = 0.05f;
        settings.HeightFalloff = 0.0f;
        settings.MaxDistance = 60.0f;

        const Ref<SceneRenderer> sceneRenderer =
            CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = size, .Height = size });

        ctx.AdvanceFrames(
            4,
            [&](float)
            {
                scene->OnRenderEditor(sceneRenderer, camera);
            }
        );

        return ReadRgba8(sceneRenderer->GetFinalImage());
    };

    const Rgba8Readback clear = render(false);
    const Rgba8Readback foggy = render(true);

    const glm::ivec2 nearPixel = ProjectToPixel(camera, glm::vec3(-0.5f, 0.0f, -2.0f), size, size);
    const glm::ivec2 farPixel = ProjectToPixel(camera, glm::vec3(7.5f, 0.0f, -30.0f), size, size);
    const float nearChange = AverageLuminance(foggy, nearPixel, 1) - AverageLuminance(clear, nearPixel, 1);
    const float farChange = AverageLuminance(foggy, farPixel, 1) - AverageLuminance(clear, farPixel, 1);

    EXPECT_GT(farChange, 0.2f);
    EXPECT_GT(nearChange, 0.0f);
    EXPECT_GT(farChange, nearChange * 3.0f);
}

// A flat panel facing the camera, rotated so its edges are slanted, in front of a white sky. Without anti-aliasing
// every pixel is either panel or sky; temporal anti-aliasing accumulates jittered frames into partial coverage along
// the edges.
TEST(Renderer, SceneRenderer_TemporalAntiAliasingProducesPartialEdgeCoverage)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    PrimitiveProjectFixture project;
    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    auto& environment = scene->GetEnvironmentSettings();
    environment.ZenithColor = glm::vec3(1.0f);
    environment.HorizonColor = glm::vec3(1.0f);
    environment.GroundColor = glm::vec3(1.0f);
    environment.Intensity = 0.5f * s_LightScale;
    scene->GetBloomSettings().Intensity = 0.0f;
    scene->GetAmbientOcclusionSettings().Enabled = false;

    const auto& assetManager = Project::GetActive()->GetAssetManager();
    const Ref<Mesh> panelMesh = assetManager->GetOrLoadAsset<Mesh>(static_cast<uint64_t>(MeshPrimitiveType::Cube));
    EP_REQUIRE(panelMesh != nullptr);
    panelMesh->GetMaterial(0)->BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    panelMesh->GetMaterial(0)->Roughness = 1.0f;
    panelMesh->GetMaterial(0)->EmissiveFactor = glm::vec3(0.8f, 0.0f, 0.0f);

    Entity panel = scene->CreateEntity("Panel");
    panel.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cube);
    panel.GetComponent<TransformComponent>().Rotation = { 0.0f, 0.0f, 0.3f };
    panel.GetComponent<TransformComponent>().Scale = { 1.0f, 1.0f, 0.05f };

    constexpr uint32_t size = 96u;
    EditorCamera camera(glm::vec3(0.0f, 0.0f, 4.0f), 0.0f, -90.0f);
    camera.SetViewportSize(size, size);

    // Counts pixels whose green channel (sky only) lies clearly between the panel's and the sky's.
    const auto countPartialPixels = [&](const AntiAliasingMode mode) -> uint32_t
    {
        scene->GetAntiAliasingSettings().Mode = mode;
        const Ref<SceneRenderer> sceneRenderer =
            CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = size, .Height = size });

        ctx.AdvanceFrames(
            12,
            [&](float)
            {
                scene->OnRenderEditor(sceneRenderer, camera);
            }
        );

        const Rgba8Readback image = ReadRgba8(sceneRenderer->GetFinalImage());
        const float sky = ReadPixel(image, { 1, 1 }).g;
        const float inside = ReadPixel(image, { static_cast<int32_t>(size / 2), static_cast<int32_t>(size / 2) }).g;

        uint32_t partial = 0;

        for (int32_t y = 0; y < static_cast<int32_t>(size); y++)
        {
            for (int32_t x = 0; x < static_cast<int32_t>(size); x++)
            {
                const float coverage = (ReadPixel(image, { x, y }).g - inside) / glm::max(sky - inside, 1e-3f);
                if (coverage > 0.2f && coverage < 0.8f)
                    partial++;
            }
        }

        return partial;
    };

    const uint32_t aliased = countPartialPixels(AntiAliasingMode::None);
    const uint32_t antiAliased = countPartialPixels(AntiAliasingMode::Temporal);

    // The panel's outline is roughly 4 * 48 pixels long.
    EXPECT_LT(aliased, 20u);
    EXPECT_GT(antiAliased, 60u);
}

// A red emissive sphere above a mirror floor. With screen-space reflections the floor shows the sphere's reflection
// where the mirror image projects; without them the floor reflects only the white sky there.
TEST(Renderer, SceneRenderer_ScreenSpaceReflectionsMirrorSceneInFloor)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    PrimitiveProjectFixture project;
    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    auto& environment = scene->GetEnvironmentSettings();
    environment.ZenithColor = glm::vec3(1.0f);
    environment.HorizonColor = glm::vec3(1.0f);
    environment.GroundColor = glm::vec3(1.0f);
    environment.Intensity = 0.5f * s_LightScale;
    scene->GetBloomSettings().Intensity = 0.0f;
    scene->GetAmbientOcclusionSettings().Enabled = false;

    const auto& assetManager = Project::GetActive()->GetAssetManager();

    // Floor: the cube primitive as a polished metal slab.
    const Ref<Mesh> floorMesh = assetManager->GetOrLoadAsset<Mesh>(static_cast<uint64_t>(MeshPrimitiveType::Cube));
    EP_REQUIRE(floorMesh != nullptr);
    floorMesh->GetMaterial(0)->BaseColor = glm::vec4(0.9f, 0.9f, 0.9f, 1.0f);
    floorMesh->GetMaterial(0)->Metallic = 1.0f;
    floorMesh->GetMaterial(0)->Roughness = 0.05f;

    Entity floor = scene->CreateEntity("Floor");
    floor.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cube);
    floor.GetComponent<TransformComponent>().Translation = { 0.0f, -0.05f, 0.0f };
    floor.GetComponent<TransformComponent>().Scale = { 6.0f, 0.05f, 6.0f };

    // Sphere: the sphere primitive, emitting red, hovering above the floor.
    const Ref<Mesh> sphereMesh = assetManager->GetOrLoadAsset<Mesh>(static_cast<uint64_t>(MeshPrimitiveType::Sphere));
    EP_REQUIRE(sphereMesh != nullptr);
    sphereMesh->GetMaterial(0)->BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    sphereMesh->GetMaterial(0)->EmissiveFactor = glm::vec3(0.8f, 0.0f, 0.0f);

    Entity sphere = scene->CreateEntity("Sphere");
    sphere.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Sphere);
    sphere.GetComponent<TransformComponent>().Translation = { 0.0f, 0.75f, 0.0f };
    sphere.GetComponent<TransformComponent>().Scale = glm::vec3(0.5f);

    constexpr uint32_t size = 128u;
    EditorCamera camera(glm::vec3(0.0f, 3.0f, 5.0f), -30.0f, -90.0f);
    camera.SetViewportSize(size, size);

    // A fresh renderer per configuration, so neither inherits the other's temporal history.
    const auto render = [&](const bool reflections) -> Rgba8Readback
    {
        scene->GetReflectionSettings().Enabled = reflections;
        const Ref<SceneRenderer> sceneRenderer =
            CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = size, .Height = size });

        ctx.AdvanceFrames(
            4,
            [&](float)
            {
                scene->OnRenderEditor(sceneRenderer, camera);
            }
        );

        return ReadRgba8(sceneRenderer->GetFinalImage());
    };

    const Rgba8Readback reflected = render(true);
    const Rgba8Readback environmentOnly = render(false);

    // The mirror image of the sphere's center lies as far below the floor as the sphere is above it.
    const glm::ivec2 mirrorImage = ProjectToPixel(camera, glm::vec3(0.0f, -0.75f, 0.0f), size, size);
    const glm::vec3 withReflections = ReadPixel(reflected, mirrorImage);
    const glm::vec3 withoutReflections = ReadPixel(environmentOnly, mirrorImage);

    EXPECT_GT(withReflections.r, withReflections.g + 0.2f);
    EXPECT_LT(glm::abs(withoutReflections.r - withoutReflections.g), 0.05f);
}

// A red emissive quad (a flattened cube) behind a white surface in front of the camera. The front surface is drawn by
// the forward pass: blended at 50 % coverage it must mix both colors, fully opaque it hides the red, and as a clear
// transmissive surface it must let the red through.
TEST(Renderer, SceneRenderer_ForwardPassBlendsAndTransmits)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    PrimitiveProjectFixture project;
    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    auto& environment = scene->GetEnvironmentSettings();
    environment.ZenithColor = glm::vec3(1.0f);
    environment.HorizonColor = glm::vec3(1.0f);
    environment.GroundColor = glm::vec3(1.0f);
    environment.Intensity = 0.5f * s_LightScale;
    scene->GetBloomSettings().Intensity = 0.0f;
    scene->GetAmbientOcclusionSettings().Enabled = false;

    const auto& assetManager = Project::GetActive()->GetAssetManager();

    // Background: the cube primitive, emitting red.
    const Ref<Mesh> backgroundMesh = assetManager->GetOrLoadAsset<Mesh>(static_cast<uint64_t>(MeshPrimitiveType::Cube));
    EP_REQUIRE(backgroundMesh != nullptr);
    backgroundMesh->GetMaterial(0)->BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    backgroundMesh->GetMaterial(0)->EmissiveFactor = glm::vec3(0.8f, 0.0f, 0.0f);

    Entity background = scene->CreateEntity("Background");
    background.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cube);
    background.GetComponent<TransformComponent>().Translation = { 0.0f, 0.0f, -2.0f };
    background.GetComponent<TransformComponent>().Scale = { 2.0f, 2.0f, 0.05f };

    // Foreground: the sphere primitive, white and rough.
    const Ref<Mesh> foregroundMesh = assetManager->GetOrLoadAsset<Mesh>(static_cast<uint64_t>(MeshPrimitiveType::Sphere));
    EP_REQUIRE(foregroundMesh != nullptr);
    const Ref<Material>& foreground = foregroundMesh->GetMaterial(0);
    foreground->BaseColor = glm::vec4(1.0f, 1.0f, 1.0f, 0.5f);
    foreground->Metallic = 0.0f;
    foreground->Roughness = 1.0f;
    foreground->AlphaMode = MaterialAlphaMode::Blend;

    Entity sphere = scene->CreateEntity("Foreground");
    sphere.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Sphere);

    constexpr uint32_t size = 128u;
    const Ref<SceneRenderer> sceneRenderer = CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = size, .Height = size });
    EditorCamera camera(glm::vec3(0.0f, 0.0f, 4.0f), 0.0f, -90.0f);
    camera.SetViewportSize(size, size);

    const auto renderCenter = [&]() -> glm::vec3
    {
        ctx.AdvanceFrames(
            3,
            [&](float)
            {
                scene->OnRenderEditor(sceneRenderer, camera);
            }
        );

        return ReadPixel(ReadRgba8(sceneRenderer->GetFinalImage()), { static_cast<int32_t>(size / 2), static_cast<int32_t>(size / 2) });
    };

    const glm::vec3 blended = renderCenter();

    foreground->BaseColor.a = 1.0f;
    const glm::vec3 opaque = renderCenter();

    foreground->BaseColor = glm::vec4(1.0f);
    foreground->AlphaMode = MaterialAlphaMode::Opaque;
    foreground->TransmissionFactor = 1.0f;
    foreground->Roughness = 0.1f;
    const glm::vec3 transmissive = renderCenter();

    // Opaque white hides the red background entirely; half coverage and transmission both reveal it.
    EXPECT_LT(glm::abs(opaque.r - opaque.g), 0.05f);
    EXPECT_GT(blended.r, blended.g + 0.1f);
    EXPECT_GT(transmissive.r, transmissive.g + 0.1f);
}

// A point light beside a box on a floor: the floor behind the box must be in shadow, while the box's face towards the
// light must not shadow itself.
TEST(Renderer, SceneRenderer_PointLightShadowDarkensReceiverButNotLitFace)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    PrimitiveProjectFixture project;
    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    scene->GetEnvironmentSettings().ZenithColor = glm::vec3(0.0f);
    scene->GetEnvironmentSettings().HorizonColor = glm::vec3(0.0f);
    scene->GetEnvironmentSettings().GroundColor = glm::vec3(0.0f);
    scene->GetEnvironmentSettings().Intensity = 0.0f;
    scene->GetBloomSettings().Intensity = 0.0f;

    Entity floor = scene->CreateEntity("Floor");
    floor.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cube);
    floor.GetComponent<TransformComponent>().Translation = { 0.0f, -0.05f, 0.0f };
    floor.GetComponent<TransformComponent>().Scale = { 4.0f, 0.05f, 4.0f };

    Entity box = scene->CreateEntity("Box");
    box.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cube);
    box.GetComponent<TransformComponent>().Translation = { 0.0f, 0.5f, 0.0f };
    box.GetComponent<TransformComponent>().Scale = glm::vec3(0.25f, 0.5f, 0.25f);

    Entity lamp = scene->CreateEntity("Lamp");
    lamp.GetComponent<TransformComponent>().Translation = { 1.5f, 0.8f, 1.0f };
    auto& light = lamp.AddComponent<PointLightComponent>();
    light.Intensity = 30.0f * s_PointLightScale;
    light.Range = 10.0f;

    constexpr uint32_t size = 128u;
    const Ref<SceneRenderer> sceneRenderer = CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = size, .Height = size });
    EditorCamera camera(glm::vec3(0.0f, 3.5f, 4.5f), -35.0f, -90.0f);
    camera.SetViewportSize(size, size);

    ctx.AdvanceFrames(
        3,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );

    const Rgba8Readback readback = ReadRgba8(sceneRenderer->GetFinalImage());

    // The ray from the light through the box's center reaches the floor at (-1.5, 0, -1). A point at the same distance from
    // the light on the open side would be lit exactly as brightly without the box.
    const float shadowedFloor = AverageLuminance(readback, ProjectToPixel(camera, glm::vec3(-1.5f, 0.001f, -1.0f), size, size), 1);
    const float openFloor = AverageLuminance(readback, ProjectToPixel(camera, glm::vec3(1.5f, 0.001f, -2.6f), size, size), 1);
    // The box's front face, which faces the light.
    const float litFace = AverageLuminance(readback, ProjectToPixel(camera, glm::vec3(0.0f, 0.5f, 0.251f), size, size), 1);

    EXPECT_GT(openFloor, 0.1f);
    EXPECT_LT(shadowedFloor, openFloor * 0.3f);
    EXPECT_GT(litFace, 0.1f);
}

TEST(Renderer, SceneRenderer_AlphaMaskMatchesGeometryAndDirectionalShadow)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    PrimitiveProjectFixture project;
    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    auto& environment = scene->GetEnvironmentSettings();
    environment.ZenithColor = glm::vec3(0.0f);
    environment.HorizonColor = glm::vec3(0.0f);
    environment.GroundColor = glm::vec3(0.0f);
    environment.Intensity = 0.0f;
    scene->GetAmbientOcclusionSettings().Enabled = false;
    scene->GetBloomSettings().Intensity = 0.0f;

    const Ref<Mesh> casterMesh = project.Manager()->GetOrLoadAsset<Mesh>(static_cast<uint64_t>(MeshPrimitiveType::Sphere));
    EP_REQUIRE(casterMesh != nullptr);
    const Ref<Material>& casterMaterial = casterMesh->GetMaterial(0);
    casterMaterial->AlphaMode = MaterialAlphaMode::Mask;
    casterMaterial->AlphaCutoff = 0.5f;
    casterMaterial->DoubleSided = true;
    casterMaterial->BaseColor = glm::vec4(1.0f, 0.02f, 0.02f, 0.0f);
    casterMaterial->EmissiveFactor = glm::vec3(4.0f, 0.0f, 0.0f);

    Entity receiver = scene->CreateEntity("Alpha-mask receiver");
    receiver.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cube);
    receiver.GetComponent<TransformComponent>().Translation = { 0.0f, -0.05f, 0.0f };
    receiver.GetComponent<TransformComponent>().Scale = { 3.0f, 0.05f, 3.0f };

    Entity caster = scene->CreateEntity("Alpha-mask caster");
    caster.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Sphere);
    caster.GetComponent<TransformComponent>().Translation = { 0.0f, 0.75f, 0.0f };
    caster.GetComponent<TransformComponent>().Scale = glm::vec3(0.75f);

    Entity sun = scene->CreateEntity("Sun");
    sun.AddComponent<DirectionalLightComponent>().Intensity = 8.0f * s_LightScale;
    sun.GetComponent<TransformComponent>().Rotation.z = glm::radians(30.0f);

    constexpr uint32_t size = 256u;
    const Ref<SceneRenderer> sceneRenderer = CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = size, .Height = size });
    EditorCamera camera(glm::vec3(0.0f, 5.0f, 16.0f), -32.0f, -90.0f);
    camera.SetViewportSize(size, size);

    ctx.AdvanceFrames(
        3,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );
    const Rgba8Readback rejected = ReadRgba8(sceneRenderer->GetFinalImage());

    casterMaterial->BaseColor.a = 1.0f;
    ctx.AdvanceFrames(
        3,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );
    const Rgba8Readback accepted = ReadRgba8(sceneRenderer->GetFinalImage());

    const glm::ivec2 shadowPixel = ProjectToPixel(camera, glm::vec3(0.3f, 0.001f, 0.15f), size, size);
    EXPECT_GT(AverageLuminance(rejected, shadowPixel), AverageLuminance(accepted, shadowPixel) + 0.05f);

    const glm::ivec2 casterPixel = ProjectToPixel(camera, glm::vec3(0.0f, 0.75f, 0.0f), size, size);
    const glm::vec3 rejectedCaster = ReadPixel(rejected, casterPixel);
    const glm::vec3 acceptedCaster = ReadPixel(accepted, casterPixel);
    EXPECT_LT(glm::abs(rejectedCaster.r - rejectedCaster.g), 0.08f);
    EXPECT_GT(acceptedCaster.r, acceptedCaster.g + 0.08f);
}

TEST(Renderer, SceneRenderer_DoubleSidedMaterialRendersFromBothSides)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    PrimitiveProjectFixture project;
    const AssetHandle triangleHandle = project.RegisterMesh(700u, "DoubleSidedTriangle.gltf", MakeDoubleSidedTriangleGltf());
    const Ref<Mesh> triangleMesh = project.Manager()->GetOrLoadAsset<Mesh>(triangleHandle);
    EP_REQUIRE(triangleMesh != nullptr);
    const Ref<Material>& material = triangleMesh->GetMaterial(0);
    EP_REQUIRE(material != nullptr);

    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    auto& environment = scene->GetEnvironmentSettings();
    environment.ZenithColor = glm::vec3(0.0f);
    environment.HorizonColor = glm::vec3(0.0f);
    environment.GroundColor = glm::vec3(0.0f);
    environment.Intensity = 0.0f;
    scene->GetAmbientOcclusionSettings().Enabled = false;
    scene->GetBloomSettings().Intensity = 0.0f;

    Entity triangle = scene->CreateEntity("Double-sided triangle");
    triangle.AddComponent<MeshComponent>().MeshHandle = triangleHandle;
    triangle.GetComponent<TransformComponent>().Translation = { -1.0f, -1.0f, 0.0f };
    triangle.GetComponent<TransformComponent>().Scale = glm::vec3(2.0f);

    constexpr uint32_t size = 128u;
    const Ref<SceneRenderer> sceneRenderer = CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = size, .Height = size });
    EditorCamera frontCamera(glm::vec3(0.0f, 0.0f, 4.0f), 0.0f, -90.0f);
    EditorCamera backCamera(glm::vec3(0.0f, 0.0f, -4.0f), 0.0f, 90.0f);
    frontCamera.SetViewportSize(size, size);
    backCamera.SetViewportSize(size, size);
    const glm::vec3 samplePosition(-0.5f, -0.5f, 0.0f);

    const auto renderLuminance = [&](EditorCamera& camera) -> float
    {
        ctx.AdvanceFrames(
            3,
            [&](float)
            {
                scene->OnRenderEditor(sceneRenderer, camera);
            }
        );
        const glm::ivec2 pixel = ProjectToPixel(camera, samplePosition, size, size);
        return AverageLuminance(ReadRgba8(sceneRenderer->GetFinalImage()), pixel);
    };

    material->DoubleSided = false;
    const float singleSidedFront = renderLuminance(frontCamera);
    const float singleSidedBack = renderLuminance(backCamera);

    material->DoubleSided = true;
    const float doubleSidedFront = renderLuminance(frontCamera);
    const float doubleSidedBack = renderLuminance(backCamera);

    EXPECT_LT(glm::min(singleSidedFront, singleSidedBack), 0.02f);
    EXPECT_GT(glm::min(doubleSidedFront, doubleSidedBack), 0.05f);
}

TEST(Renderer, SceneRenderer_DirectionalShadowIncludesOffFrustumCasterInOuterCascade)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    PrimitiveProjectFixture project;
    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    auto& environment = scene->GetEnvironmentSettings();
    environment.ZenithColor = glm::vec3(0.0f);
    environment.HorizonColor = glm::vec3(0.0f);
    environment.GroundColor = glm::vec3(0.0f);
    environment.Intensity = 0.0f;
    scene->GetAmbientOcclusionSettings().Enabled = false;
    scene->GetBloomSettings().Intensity = 0.0f;

    Entity receiver = scene->CreateEntity("Outer-cascade receiver");
    receiver.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cube);
    receiver.GetComponent<TransformComponent>().Translation = { 0.0f, 0.0f, -20.0f };
    receiver.GetComponent<TransformComponent>().Scale = { 4.0f, 4.0f, 0.05f };

    Entity caster = scene->CreateEntity("Off-frustum caster");
    caster.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cube);
    caster.GetComponent<TransformComponent>().Translation = { 0.0f, 10.0f, -2.6795f };
    caster.GetComponent<TransformComponent>().Scale = glm::vec3(0.75f);

    Entity sun = scene->CreateEntity("Sun");
    sun.AddComponent<DirectionalLightComponent>().Intensity = 8.0f * s_LightScale;
    sun.GetComponent<TransformComponent>().Rotation.x = glm::radians(60.0f);

    constexpr uint32_t size = 256u;
    const Ref<SceneRenderer> sceneRenderer = CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = size, .Height = size });
    EditorCamera camera(glm::vec3(0.0f), 0.0f, -90.0f);
    camera.SetViewportSize(size, size);

    ctx.AdvanceFrames(
        3,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );
    const Rgba8Readback shadowed = ReadRgba8(sceneRenderer->GetFinalImage());

    caster.GetComponent<TransformComponent>().Translation.x = 50.0f;
    ctx.AdvanceFrames(
        3,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );
    const Rgba8Readback unshadowed = ReadRgba8(sceneRenderer->GetFinalImage());

    const glm::ivec2 receiverPixel = ProjectToPixel(camera, glm::vec3(0.0f, 0.0f, -19.94f), size, size);
    EXPECT_GT(AverageLuminance(unshadowed, receiverPixel), AverageLuminance(shadowed, receiverPixel) + 0.05f);
}

TEST(Renderer, SceneRenderer_DebugDirectionalLightArrowFollowsTransformRotation)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    PrimitiveProjectFixture project;
    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    scene->GetEnvironmentSettings().ZenithColor = glm::vec3(0.0f);
    scene->GetEnvironmentSettings().HorizonColor = glm::vec3(0.0f);
    scene->GetEnvironmentSettings().GroundColor = glm::vec3(0.0f);
    scene->GetEnvironmentSettings().Intensity = 0.0f * s_LightScale;

    Entity sun = scene->CreateEntity("Sun");
    sun.AddComponent<DirectionalLightComponent>().Intensity = 0.0f;
    sun.GetComponent<TransformComponent>().Scale = glm::vec3(2.0f, 0.0f, -3.0f);

    constexpr uint32_t size = 256u;
    const Ref<SceneRenderer> sceneRenderer = CreateRef<SceneRenderer>(
        scene,
        SceneRendererSpecification{
            .Width = size,
            .Height = size,
            .EnableDebugRendering = true,
        }
    );
    EditorCamera camera(glm::vec3(0.0f, 0.0f, 5.0f), 0.0f, -90.0f);
    camera.SetViewportSize(size, size);

    ctx.AdvanceFrames(
        2,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );
    const Rgba8Readback down = ReadRgba8(sceneRenderer->GetFinalImage());
    const glm::ivec2 sunSample = ProjectToPixel(camera, glm::vec3(0.28f, 0.0f, 0.0f), size, size);
    const glm::ivec2 downSample = ProjectToPixel(camera, glm::vec3(0.0f, -0.75f, 0.0f), size, size);
    const glm::ivec2 rightSample = ProjectToPixel(camera, glm::vec3(0.75f, 0.0f, 0.0f), size, size);
    EXPECT_TRUE(MaxLuminance(down, sunSample, 1) > 0.3f);
    EXPECT_TRUE(MaxLuminance(down, downSample) > 0.3f);
    EXPECT_TRUE(MaxLuminance(down, rightSample) < 0.1f);

    sun.GetComponent<TransformComponent>().Rotation.z = glm::half_pi<float>();
    ctx.AdvanceFrames(
        2,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );
    const Rgba8Readback right = ReadRgba8(sceneRenderer->GetFinalImage());
    EXPECT_TRUE(MaxLuminance(right, rightSample) > 0.3f);
    EXPECT_TRUE(MaxLuminance(right, downSample) < 0.1f);
}

TEST(Renderer, SceneRenderer_SkyboxEnvironment_BakesIblAndRendersCleanly)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    // A project holding a uniform equirectangular HDR the renderer can bake IBL from.
    const Ref<Project> previous = Project::GetActive();
    const Testing::TempDir dir;
    const auto projectDirectory = dir.File("Project");
    std::filesystem::create_directories(projectDirectory / "Assets" / "Textures");
    const Ref<AssetManager> assetManager = CreateRef<AssetManager>();
    Project::New(ProjectSpecification{ .Name = "Skybox", .ProjectDirectory = projectDirectory }, assetManager);

    const auto hdrPath = projectDirectory / "Assets" / "Textures" / "uniform.hdr";
    EP_REQUIRE(FS::WriteBytes(hdrPath, MakeUniformHdr(4u, 2u), true));
    const Ref<Asset> asset = CreateRef<Asset>();
    asset->Handle = AssetHandle(800);
    EP_REQUIRE(assetManager->CreateAsset(hdrPath, asset));

    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    scene->GetEnvironmentSettings().SkyboxHandle = AssetHandle(800);
    scene->GetEnvironmentSettings().Intensity = 0.25f * s_LightScale;
    scene->GetBloomSettings().Intensity = 0.0f;

    // A mesh so the geometry pass samples the baked irradiance/prefilter/LUT too.
    const Ref<Mesh> mesh = assetManager->GetOrLoadAsset<Mesh>(static_cast<uint64_t>(MeshPrimitiveType::Sphere));
    EP_REQUIRE(mesh != nullptr);
    mesh->GetMaterial(0)->BaseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f);
    mesh->GetMaterial(0)->Metallic = 0.0f;
    mesh->GetMaterial(0)->Roughness = 1.0f;

    Entity sphere = scene->CreateEntity("Sphere");
    sphere.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Sphere);

    const Ref<SceneRenderer> sceneRenderer = CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = 128u, .Height = 128u });
    EditorCamera camera(glm::vec3(0.0f, 0.0f, 4.0f), 0.0f, -90.0f);
    camera.SetViewportSize(128u, 128u);

    // The bake fires on the first frame's SubmitEnvironment; rendering several frames sends the
    // baked cubes/LUT through both the geometry and skybox passes under the validation layer.
    ctx.AdvanceFrames(
        3,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );

    const Ref<Image>& finalImage = sceneRenderer->GetFinalImage();
    EP_REQUIRE(finalImage != nullptr);
    EXPECT_EQ(128u, finalImage->GetWidth());
    EXPECT_TRUE(Testing::AppHarness::Get()->IsRunning());

    const glm::vec3 centerColor = ReadPixel(ReadRgba8(finalImage), glm::ivec2(64));
    EXPECT_TRUE(centerColor.r < 0.9f);
    EXPECT_TRUE(centerColor.r > centerColor.g + 0.05f);
    EXPECT_TRUE(centerColor.g > centerColor.b + 0.08f);

    Project::SetActive(previous);
}

TEST(Renderer, SceneRenderer_EquirectangularSkyMapsTopToPositiveY)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    const ActiveProjectRestorer restoreProject;
    const Testing::TempDir dir;
    const auto projectDirectory = dir.File("Project");
    std::filesystem::create_directories(projectDirectory / "Assets" / "Textures");
    const Ref<AssetManager> assetManager = CreateRef<AssetManager>();
    Project::New(ProjectSpecification{ .Name = "SkyOrientation", .ProjectDirectory = projectDirectory }, assetManager);

    const auto hdrPath = projectDirectory / "Assets" / "Textures" / "latitude.hdr";
    EP_REQUIRE(FS::WriteBytes(hdrPath, MakeLatitudeHdr(8u, 4u), true));
    const Ref<Asset> asset = CreateRef<Asset>();
    asset->Handle = AssetHandle(801);
    EP_REQUIRE(assetManager->CreateAsset(hdrPath, asset));

    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    scene->GetEnvironmentSettings().SkyboxHandle = AssetHandle(801);
    scene->GetBloomSettings().Intensity = 0.0f;

    constexpr uint32_t size = 64u;
    const Ref<SceneRenderer> sceneRenderer = CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = size, .Height = size });
    EditorCamera upward(glm::vec3(0.0f), 89.0f, 0.0f);
    upward.SetViewportSize(size, size);
    ctx.AdvanceFrames(
        3,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, upward);
        }
    );
    const glm::vec3 upColor = ReadPixel(ReadRgba8(sceneRenderer->GetFinalImage()), glm::ivec2(size / 2u));

    EditorCamera downward(glm::vec3(0.0f), -89.0f, 0.0f);
    downward.SetViewportSize(size, size);
    ctx.AdvanceFrames(
        2,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, downward);
        }
    );
    const glm::vec3 downColor = ReadPixel(ReadRgba8(sceneRenderer->GetFinalImage()), glm::ivec2(size / 2u));

    EditorCamera upperSide(glm::vec3(0.0f), 30.0f, 0.0f);
    upperSide.SetViewportSize(size, size);
    ctx.AdvanceFrames(
        2,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, upperSide);
        }
    );
    const glm::vec3 upperSideColor = ReadPixel(ReadRgba8(sceneRenderer->GetFinalImage()), glm::ivec2(size / 2u));

    EditorCamera lowerSide(glm::vec3(0.0f), -30.0f, 0.0f);
    lowerSide.SetViewportSize(size, size);
    ctx.AdvanceFrames(
        2,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, lowerSide);
        }
    );
    const glm::vec3 lowerSideColor = ReadPixel(ReadRgba8(sceneRenderer->GetFinalImage()), glm::ivec2(size / 2u));

    EXPECT_TRUE(upColor.r > upColor.b + 0.25f);
    EXPECT_TRUE(downColor.b > downColor.r + 0.25f);
    EXPECT_TRUE(upperSideColor.r > upperSideColor.b + 0.25f);
    EXPECT_TRUE(lowerSideColor.b > lowerSideColor.r + 0.25f);
}

TEST(Renderer, SceneRenderer_RoughIblSuppressesHighFrequencyFireflies)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    const ActiveProjectRestorer restoreProject;
    const Testing::TempDir dir;
    const auto projectDirectory = dir.File("Project");
    std::filesystem::create_directories(projectDirectory / "Assets" / "Textures");
    const Ref<AssetManager> assetManager = CreateRef<AssetManager>();
    Project::New(ProjectSpecification{ .Name = "IblFiltering", .ProjectDirectory = projectDirectory }, assetManager);

    const auto hdrPath = projectDirectory / "Assets" / "Textures" / "hotspot.hdr";
    EP_REQUIRE(FS::WriteBytes(hdrPath, MakeHotspotHdr(512u, 256u), true));
    const Ref<Asset> asset = CreateRef<Asset>();
    asset->Handle = AssetHandle(802);
    EP_REQUIRE(assetManager->CreateAsset(hdrPath, asset));

    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    scene->GetEnvironmentSettings().SkyboxHandle = AssetHandle(802);
    scene->GetBloomSettings().Intensity = 0.0f;

    const Ref<Mesh> mesh = assetManager->GetOrLoadAsset<Mesh>(static_cast<uint64_t>(MeshPrimitiveType::Sphere));
    EP_REQUIRE(mesh != nullptr);
    mesh->GetMaterial(0)->BaseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f);
    mesh->GetMaterial(0)->Metallic = 0.0f;
    mesh->GetMaterial(0)->Roughness = 1.0f;

    Entity sphere = scene->CreateEntity("Sphere");
    sphere.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Sphere);

    constexpr uint32_t size = 128u;
    const Ref<SceneRenderer> sceneRenderer = CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = size, .Height = size });
    EditorCamera camera(glm::vec3(4.0f, 0.0f, 0.0f), 0.0f, 180.0f);
    camera.SetViewportSize(size, size);
    ctx.AdvanceFrames(
        3,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );

    const Rgba8Readback readback = ReadRgba8(sceneRenderer->GetFinalImage());
    const float neighbourDelta = AverageNeighbourLuminanceDelta(readback, glm::ivec2(size / 2u), 20);
    EXPECT_NEAR(0.0f, neighbourDelta, 0.005f);

    mesh->GetMaterial(0)->Metallic = 1.0f;
    mesh->GetMaterial(0)->Roughness = 0.5f;
    ctx.AdvanceFrames(
        2,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
        }
    );

    const Rgba8Readback specularReadback = ReadRgba8(sceneRenderer->GetFinalImage());
    const float specularDelta = AverageNeighbourLuminanceDelta(specularReadback, glm::ivec2(size / 2u), 20);
    EXPECT_NEAR(0.0f, specularDelta, 0.05f);
}

// Regression: the Tracy GPU context must be set up on its own command buffer, not by wrapping an
// nvrhi command list, which double-began/re-submitted the buffer and tripped Vulkan validation.
// Emission is display-relative and bypasses exposure, so automatic exposure must not meter it. If it did, an
// emissive surface would read brighter the darker the exposure got, and a view dominated by one would drive the
// exposure to its maximum and black out everything else. A sky-lit grey box must look the same whether the sphere
// filling most of the view behind it emits or not.
TEST(Renderer, SceneRenderer_AutomaticExposureIgnoresEmission)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    PrimitiveProjectFixture project;
    const Ref<Scene> scene = ctx.GetScene();
    auto& exposure = scene->GetExposureSettings();
    exposure.Mode = ExposureMode::Automatic;
    exposure.AdaptationSpeedUp = 50.0f;
    exposure.AdaptationSpeedDown = 50.0f;

    auto& environment = scene->GetEnvironmentSettings();
    environment.ZenithColor = glm::vec3(1.0f);
    environment.HorizonColor = glm::vec3(1.0f);
    environment.GroundColor = glm::vec3(1.0f);
    environment.Intensity = 0.5f * s_LightScale;
    scene->GetBloomSettings().Intensity = 0.0f;

    const auto& assetManager = Project::GetActive()->GetAssetManager();
    const Ref<Mesh> boxMesh = assetManager->GetOrLoadAsset<Mesh>(static_cast<uint64_t>(MeshPrimitiveType::Cube));
    const Ref<Mesh> sphereMesh = assetManager->GetOrLoadAsset<Mesh>(static_cast<uint64_t>(MeshPrimitiveType::Sphere));
    EP_REQUIRE(boxMesh != nullptr && sphereMesh != nullptr);
    boxMesh->GetMaterial(0)->BaseColor = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f);
    boxMesh->GetMaterial(0)->Roughness = 1.0f;
    sphereMesh->GetMaterial(0)->BaseColor = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    sphereMesh->GetMaterial(0)->Roughness = 1.0f;

    Entity box = scene->CreateEntity("Box");
    box.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Cube);
    box.GetComponent<TransformComponent>().Translation = { -0.3f, -0.25f, 2.0f };
    box.GetComponent<TransformComponent>().Scale = glm::vec3(0.08f);

    // Covers well over half the frame, so it fills the metering window (50th to 95th percentile) on its own.
    Entity sphere = scene->CreateEntity("Emitter");
    sphere.AddComponent<MeshComponent>().MeshHandle = static_cast<uint64_t>(MeshPrimitiveType::Sphere);
    sphere.GetComponent<TransformComponent>().Scale = glm::vec3(1.5f);

    constexpr uint32_t size = 96u;
    EditorCamera camera(glm::vec3(0.0f, 0.0f, 3.0f), 0.0f, -90.0f);
    camera.SetViewportSize(size, size);

    // A fresh renderer per run, so the second does not inherit the first one's adapted exposure.
    const auto render = [&](const glm::vec3& emission) -> Rgba8Readback
    {
        sphereMesh->GetMaterial(0)->EmissiveFactor = emission;
        const Ref<SceneRenderer> sceneRenderer =
            CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = size, .Height = size });

        ctx.AdvanceFrames(
            30,
            [&](float)
            {
                scene->OnRenderEditor(sceneRenderer, camera);
            }
        );

        return ReadRgba8(sceneRenderer->GetFinalImage());
    };

    const Rgba8Readback dark = render(glm::vec3(0.0f));
    const Rgba8Readback emitting = render(glm::vec3(2.0f));

    const glm::ivec2 boxPixel = ProjectToPixel(camera, glm::vec3(-0.3f, -0.25f, 2.08f), size, size);
    const float boxWithoutEmission = AverageLuminance(dark, boxPixel, 1);
    const float boxWithEmission = AverageLuminance(emitting, boxPixel, 1);

    EXPECT_GT(boxWithoutEmission, 0.1f);
    EXPECT_NEAR(boxWithoutEmission, boxWithEmission, 0.08f);
}

// Shadow casters are culled per layer: a cube face only gets the instances inside its frustum, an instance beyond a
// point light's range casts into none of its faces, and a light whose range does not reach the view renders nothing.
TEST(Renderer, ShadowRenderer_CullsCastersPerLayerAndLight)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    PrimitiveProjectFixture project;
    const Ref<Mesh> cube = project.Manager()->GetOrLoadAsset<Mesh>(static_cast<uint64_t>(MeshPrimitiveType::Cube));
    EP_REQUIRE(cube != nullptr);

    DrawList drawList;
    drawList.Submit(static_cast<uint64_t>(MeshPrimitiveType::Cube), cube, glm::mat4(1.0f));
    drawList.Submit(static_cast<uint64_t>(MeshPrimitiveType::Cube), cube, glm::translate(glm::mat4(1.0f), glm::vec3(50.0f, 0.0f, 0.0f)));
    drawList.Prepare(glm::vec3(0.0f, 2.0f, 10.0f));

    const glm::mat4 view = glm::lookAt(glm::vec3(0.0f, 2.0f, 10.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::mat4 projection = glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
    const FrameData frame{ .UnjitteredViewProjection = projection * view, .NearClip = 0.1f, .FarClip = 100.0f };

    // A light above the cube at the origin; the cube spans -1..1, so it is entirely below the light.
    LightData lights{};
    lights.PointLightCount = 1;
    lights.PointLights[0].Position = glm::vec4(0.0f, 2.0f, 0.0f, 5.0f);

    ShadowRenderer shadows(64, 64);
    shadows.Prepare(frame, lights, drawList, ShadowSettings{});

    // Some of the side faces and the -Y face see the near cube; the +Y face and the far cube contribute nothing.
    EXPECT_GE(shadows.GetPointCasterCount(), 1u);
    EXPECT_LE(shadows.GetPointCasterCount(), 5u);
    EXPECT_EQ(0u, shadows.GetDirectionalCasterCount());

    // Behind the camera and out of reach of the view.
    lights.PointLights[0].Position = glm::vec4(0.0f, 2.0f, 30.0f, 5.0f);
    shadows.Prepare(frame, lights, drawList, ShadowSettings{});
    EXPECT_EQ(0u, shadows.GetPointCasterCount());
}


// Regression: the Tracy GPU context must be set up on its own command buffer, not by wrapping an
// nvrhi command list, which double-began/re-submitted the buffer and tripped Vulkan validation.
TEST(Renderer, VulkanGpuProfiler_Construction_EmitsNoVulkanValidationErrors)
{
    if (!Testing::AppHarness::IsAvailable())
        return;
    // Vulkan only. Return instead of GTEST_SKIP: Visual Studio's Test Explorer lists skipped gtest cases as failed.
    if (DeviceManager::Get()->GetParams().API != RendererAPI::Vulkan)
        return;

    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    const auto sink = std::make_shared<ErrorCountingSink>();
    Log::AddSink(sink);

    {
        const VulkanGpuProfiler profiler;
    }

    EXPECT_EQ(0u, sink->ErrorCount());
}

TEST(Renderer, Renderer_CompositeToSwapchain_SurvivesImageCyclingAndResize)
{
    Testing::TestContext ctx;
    if (!ctx.IsAvailable())
        return;

    Application* app = Testing::AppHarness::Get();
    const Ref<Scene> scene = ctx.GetScene();
    UseCalibratedCamera(scene);
    const Ref<SceneRenderer> sceneRenderer = CreateRef<SceneRenderer>(scene, SceneRendererSpecification{ .Width = 256u, .Height = 256u });
    const EditorCamera camera(glm::vec3(0.0f, 2.0f, 6.0f), 0.0f, 0.0f);
    const uint32_t imageCount = app->GetDeviceManager()->GetBackBufferCount();
    uint32_t renderedFrames = 0;

    app->GetImGuiLayer()->SetClearMainSwapchainTarget(false);
    ctx.AdvanceFrames(
        imageCount + 2,
        [&](float)
        {
            scene->OnRenderEditor(sceneRenderer, camera);
            app->GetDeviceManager()->GetRenderer()->CompositeToSwapchain(sceneRenderer->GetFinalImage());
            renderedFrames++;
        }
    );

    glfwSetWindowSize(app->GetWindow()->GetNative(), 960, 540);
    ctx.AdvanceFrames(
        imageCount + 2,
        [&](float)
        {
            const auto [width, height] = app->GetWindow()->GetFramebufferSize();
            if (width > 0 && height > 0)
                sceneRenderer->Resize(width, height);
            scene->OnRenderEditor(sceneRenderer, camera);
            app->GetDeviceManager()->GetRenderer()->CompositeToSwapchain(sceneRenderer->GetFinalImage());
            renderedFrames++;
        }
    );

    EXPECT_EQ((imageCount + 2) * 2, renderedFrames);
    EXPECT_TRUE(app->IsRunning());
}
