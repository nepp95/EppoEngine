#include "pch.h"
#include "Renderer/SceneRenderer.h"

#include "Core/Application.h"
#include "Project/Project.h"
#include "Renderer/Framebuffer.h"
#include "Renderer/GpuProfiler.h"
#include "Renderer/Image.h"
#include "Renderer/Renderer.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Eppo
{
    namespace
    {
        // Longest frame step fed to time-based effects (exposure adaptation), so a hitch does not snap them.
        constexpr float s_MaxDeltaTime = 0.25f;

        auto LoadPrimitiveMesh(const MeshPrimitiveType type) -> Ref<Mesh>
        {
            return Project::GetActive()->GetAssetManager()->GetOrLoadAsset<Mesh>(static_cast<uint64_t>(type));
        }
    }

    SceneRenderer::SceneRenderer(const Ref<Scene>& scene, const SceneRendererSpecification& specification)
        : m_Scene(scene), m_DebugRenderingEnabled(specification.EnableDebugRendering)
    {
        EP_PROFILE_FN("SceneRenderer::SceneRenderer")

        const auto& renderer = DeviceManager::Get()->GetRenderer();

        m_Context.Width = specification.Width == 0 ? Application::Get().GetWindow()->GetWidth() : specification.Width;
        m_Context.Height = specification.Height == 0 ? Application::Get().GetWindow()->GetHeight() : specification.Height;
        m_Context.CommandBuffer = CreateRef<RenderCommandBuffer>();
        m_Context.FrameUB = CreateRef<UniformBuffer>(sizeof(FrameData), "UniformBuffer Frame");
        m_Context.LightsUB = CreateRef<UniformBuffer>(sizeof(LightData), "UniformBuffer Lights");
        m_Context.ExposureSB = CreateRef<StorageBuffer>(sizeof(ExposureData), sizeof(ExposureData), "StorageBuffer Exposure", true);

        constexpr auto clamp = nvrhi::SamplerAddressMode::Clamp;
        m_Context.LinearClampSampler =
            renderer->GetSampler(SamplerSpecification{ .AddressModeU = clamp, .AddressModeV = clamp, .AddressModeW = clamp });

        m_Context.PointClampSampler = renderer->GetSampler(
            SamplerSpecification{
                .AddressModeU = clamp,
                .AddressModeV = clamp,
                .AddressModeW = clamp,
                .MinFilter = false,
                .MagFilter = false,
                .MipFilter = false,
            }
        );

        m_Context.LinearWrapClampSampler = renderer->GetSampler(
            SamplerSpecification{ .AddressModeU = nvrhi::SamplerAddressMode::Wrap, .AddressModeV = clamp, .AddressModeW = clamp }
        );

        // Lighting starts from the authored exposure until the first metering pass has run.
        const float initialEV100 = scene ? scene->GetExposureSettings().EV100 : ExposureSettings{}.EV100;

        const ExposureData initialExposure{
            .Exposure = ExposureFromEV100(initialEV100),
            .EV100 = initialEV100,
            .PreviousExposure = ExposureFromEV100(initialEV100),
        };

        m_Context.ExposureSB->SetData(&initialExposure, sizeof(ExposureData));

        // G-buffer (layout documented in Includes/gbuffer.hlsli)
        {
            const auto framebuffer = CreateRef<Framebuffer>(FramebufferSpecification{
                .Width = m_Context.Width,
                .Height = m_Context.Height,
                .Attachments = { nvrhi::Format::SRGBA8_UNORM, nvrhi::Format::RGBA16_FLOAT, nvrhi::Format::RGBA8_UNORM,
                                nvrhi::Format::RGBA16_FLOAT, nvrhi::Format::RGBA8_UNORM, nvrhi::Format::D32 },
                .DebugName = "Framebuffer G-Buffer",
            });

            PipelineSpecification pipelineSpec{
                .Shader = renderer->GetShader("geometry"),
                .CullMode = nvrhi::RasterCullMode::Front,
                .DepthTestEnable = true,
                .DepthWriteEnable = true,
            };

            m_GeometryPass = CreateRef<RenderPass>(RenderPassSpecification{
                .Name = "Geometry",
                .Pipeline = CreateRef<Pipeline>(pipelineSpec, framebuffer->GetFramebuffer()->getFramebufferInfo()),
                .Framebuffer = framebuffer,
                .ClearColorOnLoad = true,
                .ClearColor = glm::vec4(0.0f),
                .ClearDepthOnLoad = true,
            });

            pipelineSpec.CullMode = nvrhi::RasterCullMode::None;
            m_GeometryDoubleSidedPipeline = CreateRef<Pipeline>(pipelineSpec, framebuffer->GetFramebuffer()->getFramebufferInfo());
        }

        // Lighting into the HDR scene color target, which the sky and post-processing then share.
        m_LightingPass = RenderUtils::CreateFullscreenPass(
            FullscreenPassSpecification{
                .Name = "Lighting",
                .ShaderName = "lighting",
                .Width = m_Context.Width,
                .Height = m_Context.Height,
                .Formats = { nvrhi::Format::RGBA16_FLOAT },
            }
        );

        m_ShadowRenderer = CreateScopedPtr<ShadowRenderer>(m_Context.Width, m_Context.Height);
        m_AmbientOcclusionRenderer = CreateScopedPtr<AmbientOcclusionRenderer>(m_Context.Width, m_Context.Height);
        m_EnvironmentRenderer = CreateScopedPtr<EnvironmentRenderer>(m_LightingPass->GetFramebuffer());
        m_ReflectionRenderer = CreateScopedPtr<ReflectionRenderer>(m_Context.Width, m_Context.Height);
        m_VolumetricFogRenderer =
            CreateScopedPtr<VolumetricFogRenderer>(m_Context.Width, m_Context.Height, m_LightingPass->GetFramebuffer());
        m_ForwardRenderer = CreateScopedPtr<ForwardRenderer>(m_Context.Width, m_Context.Height);
        m_TemporalAntiAliasingRenderer = CreateScopedPtr<TemporalAntiAliasingRenderer>(m_Context.Width, m_Context.Height);
        m_PostProcessRenderer = CreateScopedPtr<PostProcessRenderer>(m_Context.Width, m_Context.Height);

        // Debug wireframes, drawn over the final image and depth-tested against the scene
        {
            const PipelineSpecification pipelineSpec{
                .Shader = renderer->GetShader("wireframe"),
                .CullMode = nvrhi::RasterCullMode::None,
                .FillMode = nvrhi::RasterFillMode::Wireframe,
                .DepthTestEnable = false,
                .DepthWriteEnable = false,
                .DepthBias = -1,
                .SlopeScaledDepthBias = -1.0f,
            };

            const auto& target = m_PostProcessRenderer->GetTonemapPass()->GetFramebuffer();

            m_WireframePass = CreateRef<RenderPass>(RenderPassSpecification{
                .Name = "Wireframe",
                .Pipeline = CreateRef<Pipeline>(pipelineSpec, target->GetFramebuffer()->getFramebufferInfo()),
                .Framebuffer = target,
                .OwnsFramebuffer = false,
            });

            m_WireframeInstanceSB =
                CreateRef<StorageBuffer>(sizeof(glm::mat4), sizeof(glm::mat4), "StorageBuffer Wireframe Instance Transforms");
        }

        m_LastFrameTime = std::chrono::steady_clock::now();
    }

    auto SceneRenderer::RenderGui() const -> void
    {
        EP_PROFILE_FN("SceneRenderer::RenderGui");

        const auto& app = Application::Get();
        if (!app.GetImGuiLayer())
            return;

        const auto& dm = DeviceManager::Get();
        const uint32_t frameIndex = dm->GetCurrentFrameIndex();
        EP_ASSERT(frameIndex < dm->GetMaxFramesInFlight());

        const auto& imguiRenderer = app.GetImGuiLayer()->GetMainImGuiRenderer();
        const auto& commandBuffer = m_Context.CommandBuffer;

        // One row per timed step; statistics come from the passes recorded under that timer.
        struct Row
        {
            std::string Label;
            std::vector<Ref<RenderPass>> Passes;
            std::vector<Ref<ComputePass>> ComputePasses;
        };

        const std::vector<Row> rows{
            { .Label = m_ShadowRenderer->GetDirectionalPass()->GetName(), .Passes = { m_ShadowRenderer->GetDirectionalPass() } },
            { .Label = m_ShadowRenderer->GetPointPass()->GetName(), .Passes = { m_ShadowRenderer->GetPointPass() } },
            { .Label = m_GeometryPass->GetName(), .Passes = { m_GeometryPass } },
            { .Label = "Contact Shadows", .ComputePasses = { m_ShadowRenderer->GetContactShadowPass() } },
            { .Label = "GTAO", .ComputePasses = m_AmbientOcclusionRenderer->GetPasses() },
            { .Label = "SSR", .ComputePasses = m_ReflectionRenderer->GetPasses() },
            { .Label = m_LightingPass->GetName(), .Passes = { m_LightingPass } },
            { .Label = "Atmosphere", .ComputePasses = m_EnvironmentRenderer->GetAtmospherePasses() },
            { .Label = m_EnvironmentRenderer->GetSkyPass()->GetName(), .Passes = { m_EnvironmentRenderer->GetSkyPass() } },
            { .Label = "Volumetric Fog",
             .Passes = { m_VolumetricFogRenderer->GetApplyPass() },
             .ComputePasses = m_VolumetricFogRenderer->GetPasses() },
            { .Label = "Forward", .Passes = m_ForwardRenderer->GetPasses() },
            { .Label = "TAA", .ComputePasses = { m_TemporalAntiAliasingRenderer->GetPass() } },
            { .Label = "SSR History", .Passes = { m_ReflectionRenderer->GetHistoryPass() } },
            { .Label = "Exposure", .ComputePasses = m_PostProcessRenderer->GetExposurePasses() },
            { .Label = "Bloom Downsample", .Passes = { m_PostProcessRenderer->GetBloomPasses().at(0) } },
            { .Label = "Bloom Upsample", .Passes = { m_PostProcessRenderer->GetBloomPasses().at(1) } },
            { .Label = m_PostProcessRenderer->GetTonemapPass()->GetName(), .Passes = { m_PostProcessRenderer->GetTonemapPass() } },
            { .Label = m_WireframePass->GetName(), .Passes = { m_WireframePass } },
        };

        ImGui::Begin("Scene Renderer");

        // Right-aligns a value in the current table cell so the timing column lines up.
        const auto RightAlignedText = [](const char* text) -> void
        {
            const float offset = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(text).x;

            if (offset > 0.0f)
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offset);

            ImGui::TextUnformatted(text);
        };

        const auto BeginStatsTable = [](const char* id) -> bool
        {
            if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp))
                return false;

            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("000000000").x);

            return true;
        };

        const auto StatRow = [&RightAlignedText](const char* name, const std::string& value) -> void
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(name);
            ImGui::TableNextColumn();
            RightAlignedText(value.c_str());
        };

        PassStatistics totalStatistics{};
        float totalTimeMs = 0.0f;

        ImGui::SeparatorText("Scene (GPU ms)");

        if (BeginStatsTable("##ScenePasses"))
        {
            for (const auto& row : rows)
            {
                PassStatistics statistics{};

                for (const auto& pass : row.Passes)
                {
                    // Some passes are created lazily (the forward pass on the first frame with transparency).
                    if (pass)
                        statistics += pass->GetStatistics();
                }

                for (const auto& pass : row.ComputePasses)
                    statistics += pass->GetStatistics();

                const float timeMs = commandBuffer->GetTimeMs(row.Label, frameIndex);
                totalStatistics += statistics;
                totalTimeMs += timeMs;

                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const bool opened = ImGui::TreeNodeEx(row.Label.c_str(), ImGuiTreeNodeFlags_SpanAllColumns);
                ImGui::TableNextColumn();
                RightAlignedText(std::format("{:.2f}", timeMs).c_str());

                if (opened)
                {
                    StatRow("Draw calls", std::to_string(statistics.DrawCalls));
                    StatRow("Dispatches", std::to_string(statistics.Dispatches));
                    StatRow("Meshes", std::to_string(statistics.Meshes));
                    StatRow("Submeshes", std::to_string(statistics.Submeshes));
                    StatRow("Instances", std::to_string(statistics.Instances));
                    StatRow("Vertices", std::to_string(statistics.Vertices));
                    StatRow("Indices", std::to_string(statistics.Indices));
                    ImGui::TreePop();
                }
            }

            StatRow("Scene total", std::format("{:.2f}", totalTimeMs));
            StatRow("Draw calls", std::to_string(totalStatistics.DrawCalls));
            ImGui::EndTable();
        }

        // UI is tracked and reported separately from the scene.
        const PassStatistics uiStats = imguiRenderer->GetStats();
        const float uiTimeMs = imguiRenderer->GetGPUTime(frameIndex);
        ImGui::SeparatorText("UI");

        if (BeginStatsTable("##UiStats"))
        {
            StatRow("GPU ms", std::format("{:.2f}", uiTimeMs));
            StatRow("Draw calls", std::to_string(uiStats.DrawCalls));
            StatRow("Vertices", std::to_string(uiStats.Vertices));
            StatRow("Indices", std::to_string(uiStats.Indices));
            ImGui::EndTable();
        }

        // Everything on screen: scene passes plus UI.
        ImGui::SeparatorText("Total");

        if (BeginStatsTable("##TotalStats"))
        {
            StatRow("GPU ms", std::format("{:.2f}", totalTimeMs + uiTimeMs));
            StatRow("Draw calls", std::to_string(totalStatistics.DrawCalls + uiStats.DrawCalls));
            StatRow("Vertices", std::to_string(totalStatistics.Vertices + uiStats.Vertices));
            StatRow("Indices", std::to_string(totalStatistics.Indices + uiStats.Indices));
            ImGui::EndTable();
        }

        ImGui::SeparatorText("Camera");
        const glm::vec4& position = m_FrameData.CameraPosition;

        if (BeginStatsTable("##CameraStats"))
        {
            StatRow("X", std::format("{:.2f}", position.x));
            StatRow("Y", std::format("{:.2f}", position.y));
            StatRow("Z", std::format("{:.2f}", position.z));
            ImGui::EndTable();
        }

        ImGui::End();
    }

    auto SceneRenderer::BeginScene(const EditorCamera& camera) -> void
    {
        BeginSceneInternal(
            camera.GetViewMatrix(), camera.GetProjectionMatrix(), camera.GetPosition(), camera.GetNearClip(), camera.GetFarClip()
        );
    }

    auto SceneRenderer::BeginScene(const SceneCamera& camera, const glm::mat4& transform) -> void
    {
        BeginSceneInternal(
            glm::inverse(transform), camera.GetProjectionMatrix(), glm::vec3(transform[3]), camera.GetPerspectiveNearClip(),
            camera.GetPerspectiveFarClip()
        );
    }

    auto SceneRenderer::BeginSceneInternal(
        const glm::mat4& view, const glm::mat4& projection, const glm::vec3& position, const float nearClip, const float farClip
    ) -> void
    {
        EP_PROFILE_FN("SceneRenderer::BeginScene");

        const auto now = std::chrono::steady_clock::now();
        m_Context.DeltaTime = glm::min(std::chrono::duration<float>(now - m_LastFrameTime).count(), s_MaxDeltaTime);
        m_LastFrameTime = now;
        m_Time += m_Context.DeltaTime;
        m_Context.FrameIndex++;

        // Temporal anti-aliasing renders every frame from a slightly different sub-pixel position. Offsetting in clip
        // space (a translation applied after the projection) works for perspective and orthographic cameras alike.
        const bool temporalAntiAliasing = m_Scene && m_Scene->GetAntiAliasingSettings().Mode == AntiAliasingMode::Temporal;

        const glm::vec2 jitter = temporalAntiAliasing
            ? TemporalAntiAliasingRenderer::GetJitter(m_Context.FrameIndex, m_Context.Width, m_Context.Height)
            : glm::vec2(0.0f);

        const glm::mat4 jitteredProjection = glm::translate(glm::mat4(1.0f), glm::vec3(jitter, 0.0f)) * projection;

        const glm::mat4 viewProjection = projection * view;
        const glm::mat4 jitteredViewProjection = jitteredProjection * view;

        m_FrameData = FrameData{
            .View = view,
            .Projection = jitteredProjection,
            .ViewProjection = jitteredViewProjection,
            .InverseView = glm::inverse(view),
            .InverseProjection = glm::inverse(jitteredProjection),
            .InverseViewProjection = glm::inverse(jitteredViewProjection),
            .UnjitteredViewProjection = viewProjection,
            .PreviousViewProjection = m_HasPreviousFrame ? m_FrameData.UnjitteredViewProjection : viewProjection,
            .CameraPosition = glm::vec4(position, 1.0f),
            .ViewportSize = glm::vec4(
                static_cast<float>(m_Context.Width), static_cast<float>(m_Context.Height), 1.0f / static_cast<float>(m_Context.Width),
                1.0f / static_cast<float>(m_Context.Height)
            ),
            .Jitter = jitter,
            .NearClip = nearClip,
            .FarClip = farClip,
            .Time = m_Time,
            .DeltaTime = m_Context.DeltaTime,
            .FrameIndex = m_Context.FrameIndex,
        };

        m_HasPreviousFrame = true;

        m_DrawList.Clear();
        m_PointLights.clear();
        m_LightData.PointLightCount = 0;
        m_LightData.HasDirectionalLight = 0;
    }

    auto SceneRenderer::EndScene() -> void
    {
        EP_PROFILE_FN("SceneRenderer::EndScene")

        EnsureDebugMeshes();
        GatherWireframes();
        PrepareRenderData();

        Renderer::Submit(
            [this]()
            {
                RecordFrame();
            }
        );
    }

    auto SceneRenderer::GetFinalImage() const -> const Ref<Image>&
    {
        return m_PostProcessRenderer->GetFinalImage();
    }

    auto SceneRenderer::SubmitMesh(const AssetHandle meshHandle, const glm::mat4& transform) -> void
    {
        const auto& commands = m_DrawList.GetCommands();
        if (const auto it = commands.find(meshHandle); it != commands.end())
        {
            m_DrawList.Submit(meshHandle, it->second.Mesh, transform);
            return;
        }

        m_DrawList.Submit(meshHandle, Project::GetActive()->GetAssetManager()->GetOrLoadAsset<Mesh>(meshHandle), transform);
    }

    auto SceneRenderer::SubmitDirectionalLight(
        const glm::vec3& direction, const glm::vec3& color, const float illuminance, const float angularDiameter
    ) -> void
    {
        if (m_LightData.HasDirectionalLight)
            Log::Warn("Directional light was already set, overwriting");

        // w carries tan(angular radius), which sets how fast shadow penumbrae widen with distance.
        const float angularRadius = glm::radians(glm::clamp(angularDiameter, 0.0f, 20.0f)) * 0.5f;

        m_LightData.Directional = {
            .Direction = glm::vec4(direction, glm::tan(angularRadius)),
            .Illuminance = glm::vec4(color * glm::max(illuminance, 0.0f), 0.0f),
        };

        m_LightData.HasDirectionalLight = 1;
    }

    auto SceneRenderer::SubmitPointLight(const glm::vec3& position, const glm::vec3& color, const float luminousPower, const float range)
        -> void
    {
        // An isotropic point light spreads its luminous power over the full sphere: I = phi / 4pi.
        const float intensity = glm::max(luminousPower, 0.0f) / (4.0f * glm::pi<float>());

        m_PointLights.push_back(
            PointLightData{
                .Position = glm::vec4(position, glm::max(range, 0.01f)),
                .Intensity = glm::vec4(color * intensity, 0.0f),
            }
        );
    }

    auto SceneRenderer::Resize(const uint32_t width, const uint32_t height) -> void
    {
        EP_PROFILE_FN("SceneRenderer::Resize")

        if (m_Context.Width == width && m_Context.Height == height)
            return;

        m_Context.Width = width;
        m_Context.Height = height;

        m_GeometryPass->Resize(width, height);
        m_LightingPass->Resize(width, height);
        m_AmbientOcclusionRenderer->Resize(width, height);
        m_ShadowRenderer->Resize(width, height);
        m_ReflectionRenderer->Resize(width, height);
        m_VolumetricFogRenderer->Resize(width, height);
        m_ForwardRenderer->Resize(width, height);
        m_TemporalAntiAliasingRenderer->Resize(width, height);
        m_PostProcessRenderer->Resize(width, height);
    }

    auto SceneRenderer::PrepareRenderData() -> void
    {
        EP_PROFILE_FN("SceneRenderer::PrepareRenderData");

        // Keep the point lights closest to the camera when there are more than the shaders support.
        if (m_PointLights.size() > s_MaxPointLights)
        {
            const auto cameraPosition = glm::vec3(m_FrameData.CameraPosition);

            std::ranges::partial_sort(
                m_PointLights, m_PointLights.begin() + s_MaxPointLights, std::ranges::less{},
                [&cameraPosition](const PointLightData& light)
                {
                    return glm::distance(glm::vec3(light.Position), cameraPosition);
                }
            );
        }

        m_LightData.PointLightCount = glm::min(static_cast<uint32_t>(m_PointLights.size()), s_MaxPointLights);
        std::copy_n(m_PointLights.begin(), m_LightData.PointLightCount, m_LightData.PointLights.begin());

        // Linearizes device depth for the screen-space passes: view depth = B / (depth + A) for a zero-to-one projection.
        m_Context.DepthToViewZ = glm::vec2(m_FrameData.Projection[2][2], m_FrameData.Projection[3][2]);

        m_DrawList.Prepare(glm::vec3(m_FrameData.CameraPosition));
        m_ShadowRenderer->Prepare(m_FrameData, m_LightData, m_DrawList, m_Scene ? m_Scene->GetShadowSettings() : ShadowSettings{});

        // Must agree with the jitter BeginScene applied.
        m_TemporalAntiAliasingRenderer->Prepare(
            m_Scene ? m_Scene->GetAntiAliasingSettings() : AntiAliasingSettings{ .Mode = AntiAliasingMode::None }
        );

        if (m_Scene)
        {
            m_AmbientOcclusionRenderer->Prepare(m_Scene->GetAmbientOcclusionSettings());
            m_ReflectionRenderer->Prepare(m_Scene->GetReflectionSettings());
            m_VolumetricFogRenderer->Prepare(m_Scene->GetVolumetricFogSettings());
            m_EnvironmentRenderer->Prepare(m_Scene->GetEnvironmentSettings(), m_LightData, glm::vec3(m_FrameData.CameraPosition));
            // The physical atmosphere attenuates and tints sunlight on its way down.
            const glm::vec3 sunTransmittance = m_EnvironmentRenderer->GetSunTransmittance();
            m_LightData.Directional.Illuminance *= glm::vec4(sunTransmittance, 1.0f);
            m_PostProcessRenderer->Prepare(m_Scene->GetExposureSettings(), m_Scene->GetBloomSettings(), m_Scene->GetTonemapSettings());
        }

        m_WireframeTransforms.clear();

        for (auto& command : m_WireframeCommands)
        {
            command.InstanceOffset = static_cast<uint32_t>(m_WireframeTransforms.size());
            m_WireframeTransforms.insert(m_WireframeTransforms.end(), command.Transforms.begin(), command.Transforms.end());
        }
    }

    auto SceneRenderer::RecordFrame() -> void
    {
        EP_PROFILE_FN("SceneRenderer::RecordFrame");

        const auto& commandBuffer = m_Context.CommandBuffer;
        commandBuffer->Begin();

        // Statistics describe the frame being recorded.
        for (const auto& pass : { m_ShadowRenderer->GetDirectionalPass(), m_ShadowRenderer->GetPointPass(), m_GeometryPass, m_LightingPass,
                                  m_EnvironmentRenderer->GetSkyPass(), m_PostProcessRenderer->GetTonemapPass(), m_WireframePass })
            pass->GetStatistics() = {};

        for (const auto& pass : m_AmbientOcclusionRenderer->GetPasses())
            pass->GetStatistics() = {};

        m_ShadowRenderer->GetContactShadowPass()->GetStatistics() = {};

        for (const auto& pass : m_PostProcessRenderer->GetBloomPasses())
            pass->GetStatistics() = {};

        for (const auto& pass : m_ForwardRenderer->GetPasses())
        {
            if (pass)
                pass->GetStatistics() = {};
        }

        for (const auto& pass : m_PostProcessRenderer->GetExposurePasses())
            pass->GetStatistics() = {};

        for (const auto& pass : m_ReflectionRenderer->GetPasses())
            pass->GetStatistics() = {};

        m_ReflectionRenderer->GetHistoryPass()->GetStatistics() = {};
        m_TemporalAntiAliasingRenderer->GetPass()->GetStatistics() = {};

        for (const auto& pass : m_EnvironmentRenderer->GetAtmospherePasses())
            pass->GetStatistics() = {};

        for (const auto& pass : m_VolumetricFogRenderer->GetPasses())
            pass->GetStatistics() = {};

        m_VolumetricFogRenderer->GetApplyPass()->GetStatistics() = {};

        UploadRenderData();

        m_EnvironmentRenderer->Bake(m_Context);
        m_ShadowRenderer->Render(m_Context, m_DrawList, m_LightData);
        GeometryPass();

        const auto& gbuffer = m_GeometryPass->GetFramebuffer();
        m_ShadowRenderer->RenderContactShadows(m_Context, gbuffer->GetDepthImage());
        m_AmbientOcclusionRenderer->Render(m_Context, gbuffer->GetDepthImage(), gbuffer->GetImage(1));
        m_ReflectionRenderer->Render(m_Context, gbuffer->GetDepthImage(), gbuffer->GetImage(1));

        LightingPass();
        m_EnvironmentRenderer->RenderSky(m_Context, gbuffer->GetDepthImage());

        m_VolumetricFogRenderer->Render(
            m_Context, gbuffer->GetDepthImage(), m_ShadowRenderer->GetShadowBuffer(), m_EnvironmentRenderer->GetEnvironmentBuffer()
        );

        m_ForwardRenderer->Render(
            m_Context, m_DrawList, m_LightingPass->GetFramebuffer()->GetFinalImage(), gbuffer->GetDepthImage(),
            m_ShadowRenderer->GetShadowBuffer(), m_EnvironmentRenderer->GetEnvironmentBuffer(), m_VolumetricFogRenderer->GetFogBuffer(),
            m_VolumetricFogRenderer->GetVolume()
        );

        // Everything after this point sees the anti-aliased image; it is also what the next frame reflects.
        const auto& litColor = m_LightingPass->GetFramebuffer()->GetFinalImage();
        m_TemporalAntiAliasingRenderer->Render(m_Context, litColor, gbuffer->GetDepthImage());
        const auto& sceneColor = m_TemporalAntiAliasingRenderer->IsEnabled() ? m_TemporalAntiAliasingRenderer->GetOutput() : litColor;
        m_ReflectionRenderer->CaptureHistory(m_Context, sceneColor);

        // Metering reads the lit color from before TAA: there it is exactly exposed light plus the G-buffer's
        // display-relative emission, which RenderExposure subtracts. TAA rescales its history by the exposure ratio,
        // emission included, so its output would leak emission into the metering.
        m_PostProcessRenderer->RenderExposure(m_Context, litColor, gbuffer->GetImage(3));
        m_PostProcessRenderer->RenderBloom(m_Context, sceneColor);
        m_PostProcessRenderer->RenderTonemap(m_Context, sceneColor);
        WireframePass();

        EP_GPU_COLLECT(commandBuffer);
        commandBuffer->End();
        commandBuffer->Submit();
    }

    auto SceneRenderer::UploadRenderData() -> void
    {
        EP_PROFILE_FN("SceneRenderer::UploadRenderData");

        const auto& commandList = m_Context.CommandBuffer->GetCommandList();
        const auto& gbuffer = m_GeometryPass->GetFramebuffer();

        // Register every bindless view before uploading any data that stores an index. Growing the descriptor table
        // relocates it in the shader-visible heap, and every index captured before that move would point at the wrong
        // descriptor afterwards, which on DX12 can hang the GPU. DrawList resolves its material slots at upload time.
        m_ShadowRenderer->RegisterBindlessViews(gbuffer->GetDepthImage());
        m_EnvironmentRenderer->RegisterBindlessViews();
        m_VolumetricFogRenderer->RegisterBindlessViews();
        m_AmbientOcclusionRenderer->RegisterBindlessViews(gbuffer->GetDepthImage(), gbuffer->GetImage(1));
        m_ReflectionRenderer->RegisterBindlessViews(gbuffer->GetDepthImage(), gbuffer->GetImage(1));
        m_ForwardRenderer->RegisterBindlessViews();
        m_TemporalAntiAliasingRenderer->RegisterBindlessViews(m_LightingPass->GetFramebuffer()->GetFinalImage(), gbuffer->GetDepthImage());
        m_PostProcessRenderer->RegisterBindlessViews(m_LightingPass->GetFramebuffer()->GetFinalImage(), gbuffer->GetImage(3));
        m_PostProcessRenderer->RegisterBindlessViews(m_TemporalAntiAliasingRenderer->GetOutput(), gbuffer->GetImage(3));

        m_Context.FrameUB->SetData(commandList, &m_FrameData, sizeof(FrameData));
        m_Context.LightsUB->SetData(commandList, &m_LightData, sizeof(LightData));
        m_DrawList.Upload(commandList);
        m_ShadowRenderer->Upload(commandList);
        m_EnvironmentRenderer->Upload(commandList);
        m_VolumetricFogRenderer->Upload(commandList);
        m_WireframeInstanceSB->SetData(commandList, m_WireframeTransforms.data(), m_WireframeTransforms.size() * sizeof(glm::mat4));
    }

    auto SceneRenderer::GeometryPass() -> void
    {
        EP_PROFILE_FN("SceneRenderer::GeometryPass");

        struct PushConstants
        {
            uint32_t DrawIndex;
        };

        m_GeometryPass->SetInput(0, 1, m_Context.FrameUB);
        m_GeometryPass->SetInput(0, 0, m_DrawList.GetInstanceTransformsBuffer());
        m_GeometryPass->SetInput(0, 1, m_DrawList.GetDrawDataBuffer());
        m_GeometryPass->SetInput(0, 2, m_DrawList.GetMaterialDataBuffer());
        m_GeometryPass->Bake();

        const ScopedGpuPass scope(m_Context.CommandBuffer, m_GeometryPass->GetName());
        Renderer::BeginRenderPass(m_Context.CommandBuffer, m_GeometryPass);

        m_DrawList.Draw(
            m_Context.CommandBuffer, m_GeometryPass->GetStatistics(),
            [this](const Material& material) -> nvrhi::IGraphicsPipeline*
            {
                // Transparent surfaces are drawn by the forward pass instead.
                if (material.IsTransparent())
                    return nullptr;

                return material.DoubleSided ? m_GeometryDoubleSidedPipeline->GetPipeline() : m_GeometryPass->GetPipeline()->GetPipeline();
            },
            [](const nvrhi::CommandListHandle& commandList, const uint32_t drawIndex)
            {
                const PushConstants pushConstants{ .DrawIndex = drawIndex };
                commandList->setPushConstants(&pushConstants, sizeof(PushConstants));
            }
        );

        Renderer::EndRenderPass(m_Context.CommandBuffer);
    }

    auto SceneRenderer::LightingPass() -> void
    {
        EP_PROFILE_FN("SceneRenderer::LightingPass");

        const auto& gbuffer = m_GeometryPass->GetFramebuffer();

        for (uint32_t i = 0; i < 5; i++)
            RenderUtils::TransitionToShaderResource(m_Context.CommandBuffer, gbuffer->GetImage(i));

        RenderUtils::TransitionToShaderResource(m_Context.CommandBuffer, gbuffer->GetDepthImage());

        m_LightingPass->SetInput(0, 1, m_Context.FrameUB);
        m_LightingPass->SetInput(0, 2, m_Context.LightsUB);
        m_LightingPass->SetInput(0, 3, m_ShadowRenderer->GetShadowBuffer());
        m_LightingPass->SetInput(0, 4, m_EnvironmentRenderer->GetEnvironmentBuffer());

        for (uint32_t i = 0; i < 4; i++)
            m_LightingPass->SetInput(0, i, gbuffer->GetImage(i));

        m_LightingPass->SetInput(0, 4, gbuffer->GetDepthImage());
        m_LightingPass->SetInput(0, 5, m_AmbientOcclusionRenderer->GetOcclusion());
        m_LightingPass->SetInput(0, 6, m_Context.ExposureSB);
        m_LightingPass->SetInput(0, 7, m_ShadowRenderer->GetContactShadows());
        m_LightingPass->SetInput(0, 8, gbuffer->GetImage(4));
        m_LightingPass->SetInput(0, 9, m_ReflectionRenderer->GetReflections());
        m_LightingPass->Bake();

        const ScopedGpuPass scope(m_Context.CommandBuffer, m_LightingPass->GetName());
        RenderUtils::DrawFullscreen(m_Context.CommandBuffer, m_LightingPass);
    }

    auto SceneRenderer::WireframePass() -> void
    {
        EP_PROFILE_FN("SceneRenderer::WireframePass");

        const ScopedGpuPass scope(m_Context.CommandBuffer, m_WireframePass->GetName());

        if (!m_DebugRenderingEnabled || m_WireframeCommands.empty())
            return;

        struct PushConstants
        {
            glm::mat4 Transform;
            glm::vec4 Color;
            uint32_t InstanceOffset;
        };

        m_WireframePass->SetInput(0, 0, m_WireframeInstanceSB);
        m_WireframePass->SetInput(0, 1, m_Context.FrameUB);
        m_WireframePass->SetInput(0, 2, m_GeometryPass->GetFramebuffer()->GetDepthImage());
        m_WireframePass->Bake();

        const auto& commandList = m_Context.CommandBuffer->GetCommandList();
        auto& statistics = m_WireframePass->GetStatistics();
        auto& state = m_Context.CommandBuffer->GetGraphicsState();

        Renderer::BeginRenderPass(m_Context.CommandBuffer, m_WireframePass);

        for (const auto& command : m_WireframeCommands)
        {
            const auto instanceCount = static_cast<uint32_t>(command.Transforms.size());
            if (instanceCount == 0 || !command.Mesh)
                continue;

            for (const auto& submesh : command.Mesh->GetSubmeshes())
            {
                state.vertexBuffers = {
                    nvrhi::VertexBufferBinding{ .buffer = submesh.VertexBuffer->GetBuffer(), .slot = 0, .offset = 0 }
                };

                state.indexBuffer =
                    nvrhi::IndexBufferBinding{ .buffer = submesh.IndexBuffer->GetBuffer(), .format = nvrhi::Format::R32_UINT, .offset = 0 };
                m_Context.CommandBuffer->CommitGraphicsState();

                const PushConstants pushConstants{
                    .Transform = submesh.LocalTransform,
                    .Color = command.Color,
                    .InstanceOffset = command.InstanceOffset,
                };

                for (const auto& primitive : submesh.Primitives)
                {
                    commandList->setPushConstants(&pushConstants, sizeof(PushConstants));

                    const nvrhi::DrawArguments drawArgs{
                        .vertexCount = static_cast<uint32_t>(primitive.IndexCount),
                        .instanceCount = instanceCount,
                        .startIndexLocation = primitive.FirstIndex,
                        .startVertexLocation = primitive.FirstVertex,
                    };

                    commandList->drawIndexed(drawArgs);

                    statistics.DrawCalls++;
                    statistics.Vertices += static_cast<uint32_t>(primitive.VertexCount);
                    statistics.Indices += static_cast<uint32_t>(primitive.IndexCount);
                }

                statistics.Submeshes++;
            }

            statistics.Meshes++;
            statistics.Instances += instanceCount;
        }

        Renderer::EndRenderPass(m_Context.CommandBuffer);
    }

    auto SceneRenderer::EnsureDebugMeshes() -> void
    {
        EP_PROFILE_FN("SceneRenderer::EnsureDebugMeshes")

        if (!m_DebugRenderingEnabled || !Project::GetActive() || m_BoxMesh)
            return;

        m_BoxMesh = LoadPrimitiveMesh(MeshPrimitiveType::Cube);
        m_SphereMesh = LoadPrimitiveMesh(MeshPrimitiveType::Sphere);
        m_CapsuleMesh = LoadPrimitiveMesh(MeshPrimitiveType::Capsule);
        m_CylinderMesh = LoadPrimitiveMesh(MeshPrimitiveType::Cylinder);
        m_ConeMesh = LoadPrimitiveMesh(MeshPrimitiveType::Cone);
    }

    auto SceneRenderer::GatherWireframes() -> void
    {
        EP_PROFILE_FN("SceneRenderer::GatherWireframes")

        m_WireframeCommands.clear();

        if (!m_DebugRenderingEnabled || !m_Scene || !m_BoxMesh)
            return;

        constexpr auto colliderColor = glm::vec4(0.2f, 0.8f, 0.3f, 1.0f);
        constexpr auto highlightColor = glm::vec4(0.91f, 0.39f, 0.11f, 1.0f);
        constexpr auto directionalLightColor = glm::vec4(1.0f, 0.8f, 0.1f, 1.0f);
        constexpr auto directionalLightMarkerColor = glm::vec4(0.95f, 0.95f, 0.85f, 1.0f);
        constexpr auto meshWireframeColor = glm::vec4(0.45f, 0.63f, 0.95f, 1.0f);

        const auto addCommand = [this](WireframeCommand&& command) -> void
        {
            if (!command.Transforms.empty())
                m_WireframeCommands.emplace_back(std::move(command));
        };

        // Directional light gizmo: a marker sphere with an arrow pointing along the light direction.
        if (m_LightData.HasDirectionalLight)
        {
            WireframeCommand marker{ .Mesh = m_SphereMesh, .Color = directionalLightMarkerColor };
            WireframeCommand shaft{ .Mesh = m_CylinderMesh, .Color = directionalLightColor };
            WireframeCommand head{ .Mesh = m_ConeMesh, .Color = directionalLightColor };

            m_Scene->ForEachEntity(
                [&](const Entity entity) -> void
                {
                    if (!entity.HasComponent<DirectionalLightComponent>())
                        return;

                    const glm::mat4 worldTransform = m_Scene->GetWorldTransform(entity);
                    const glm::mat4 lightTransform =
                        glm::translate(glm::mat4(1.0f), glm::vec3(worldTransform[3])) * glm::mat4_cast(m_Scene->GetWorldRotation(entity));
                    marker.Transforms.emplace_back(lightTransform * glm::scale(glm::mat4(1.0f), glm::vec3(0.3f)));

                    shaft.Transforms.emplace_back(
                        lightTransform * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -0.6f, 0.0f)) *
                        glm::scale(glm::mat4(1.0f), glm::vec3(0.04f, 0.6f, 0.04f))
                    );

                    head.Transforms.emplace_back(
                        lightTransform * glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -1.4f, 0.0f)) *
                        glm::scale(glm::mat4(1.0f), glm::vec3(0.16f, -0.2f, 0.16f))
                    );
                }
            );

            addCommand(std::move(marker));
            addCommand(std::move(shaft));
            addCommand(std::move(head));
        }

        if (m_ShowColliders)
        {
            WireframeCommand boxes{ .Mesh = m_BoxMesh, .Color = colliderColor };
            WireframeCommand spheres{ .Mesh = m_SphereMesh, .Color = colliderColor };
            WireframeCommand capsules{ .Mesh = m_CapsuleMesh, .Color = colliderColor };
            WireframeCommand cylinders{ .Mesh = m_CylinderMesh, .Color = colliderColor };

            m_Scene->ForEachEntity(
                [&](const Entity entity) -> void
                {
                    const glm::mat4 world = m_Scene->GetWorldTransform(entity);

                    if (entity.HasComponent<BoxColliderComponent>())
                    {
                        const auto& c = entity.GetComponent<BoxColliderComponent>();
                        boxes.Transforms.emplace_back(glm::scale(glm::translate(world, c.Offset), c.HalfSize));
                    }

                    if (entity.HasComponent<SphereColliderComponent>())
                    {
                        const auto& c = entity.GetComponent<SphereColliderComponent>();
                        spheres.Transforms.emplace_back(glm::scale(glm::translate(world, c.Offset), glm::vec3(c.Radius)));
                    }

                    if (entity.HasComponent<CapsuleColliderComponent>())
                    {
                        const auto& c = entity.GetComponent<CapsuleColliderComponent>();

                        capsules.Transforms.emplace_back(
                            glm::scale(glm::translate(world, c.Offset), glm::vec3(c.Radius, c.Height / 2.0f, c.Radius))
                        );
                    }

                    if (entity.HasComponent<CylinderColliderComponent>())
                    {
                        const auto& c = entity.GetComponent<CylinderColliderComponent>();

                        cylinders.Transforms.emplace_back(
                            glm::scale(glm::translate(world, c.Offset), glm::vec3(c.Radius, c.Height / 2.0f, c.Radius))
                        );
                    }
                }
            );

            addCommand(std::move(boxes));
            addCommand(std::move(spheres));
            addCommand(std::move(capsules));
            addCommand(std::move(cylinders));
        }

        if (m_ShowWireframes)
        {
            for (const auto& command : m_DrawList.GetCommands() | std::views::values)
                addCommand(WireframeCommand{ .Mesh = command.Mesh, .Transforms = command.Transforms, .Color = meshWireframeColor });
        }

        if (m_HighlightedEntity && m_HighlightedEntity.HasComponent<MeshComponent>())
        {
            if (const auto& mc = m_HighlightedEntity.GetComponent<MeshComponent>(); mc.MeshHandle)
            {
                const auto mesh = Project::GetActive()->GetAssetManager()->GetOrLoadAsset<Mesh>(mc.MeshHandle);
                if (mesh && mesh->GetBounds().IsValid())
                {
                    const auto& bounds = mesh->GetBounds();
                    const glm::mat4 world = m_Scene->GetWorldTransform(m_HighlightedEntity);

                    addCommand(
                        WireframeCommand{
                            .Mesh = m_BoxMesh,
                            .Transforms = { glm::scale(glm::translate(world, bounds.GetCenter()), bounds.GetHalfExtent()) },
                            .Color = highlightColor,
                        }
                    );
                }
            }
        }
    }
}
