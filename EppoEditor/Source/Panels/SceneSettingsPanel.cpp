#include "Panels/SceneSettingsPanel.h"

#include "ImGui/ScopedBegin.h"

#include <imgui.h>
#include <glm/gtc/type_ptr.hpp>

namespace Eppo
{
    auto SceneSettingsPanel::RenderGui() -> void
    {
        ScopedBegin scopedBegin("Scene Settings");

        const Ref<Scene>& scene = GetSceneContext();
        if (!scene)
            return;

        const auto project = Project::GetActive();
        const auto assetManager = project ? project->GetAssetManager() : nullptr;

        EnvironmentSettings& environment = scene->GetEnvironmentSettings();
        ImGui::SeparatorText("Environment");
        ImGui::PushID("Environment");
        if (environment.SkyboxHandle)
        {
            if (assetManager && assetManager->HasAssetData(environment.SkyboxHandle))
            {
                const auto& metadata = assetManager->GetMetadata(environment.SkyboxHandle);
                ImGui::TextDisabled("%s", metadata.Filepath.filename().string().c_str());
            }
            else
            {
                ImGui::TextDisabled("<Missing texture>");
            }

            ImGui::SameLine();
            if (ImGui::Button("X"))
                environment.SkyboxHandle = 0;
        }
        else
        {
            ImGui::Button("Skybox", ImVec2(100.0f, 0.0f));
            if (ImGui::BeginDragDropTarget())
            {
                // Assets dragged from the content browser carry their handle.
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_HANDLE"))
                {
                    const AssetHandle handle = *static_cast<const uint64_t*>(payload->Data);
                    if (assetManager && assetManager->HasAssetData(handle) && assetManager->GetMetadata(handle).Type == AssetType::Texture)
                        environment.SkyboxHandle = handle;
                    else
                        Log::Warn("Dropped asset is not a texture; ignoring.");
                }
                ImGui::EndDragDropTarget();
            }
        }

        ImGui::DragFloat("Intensity (cd/m2)", &environment.Intensity, 50.0f, 0.0f, 200000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
        ImGui::SetItemTooltip("Luminance of a sky color or skybox value of 1.0. A clear daytime sky is roughly 5,000 - 20,000 cd/m2.");

        if (environment.SkyboxHandle)
        {
            ImGui::Checkbox("Clamp sun", &environment.ClampSkyboxSun);
            ImGui::SetItemTooltip("Keep the skybox's sun out of image based lighting so a directional light can provide it with shadows.");
        }

        ImGui::ColorEdit3("Zenith", glm::value_ptr(environment.ZenithColor));
        ImGui::ColorEdit3("Horizon", glm::value_ptr(environment.HorizonColor));
        ImGui::ColorEdit3("Ground", glm::value_ptr(environment.GroundColor));
        ImGui::PopID();

        auto& exposure = scene->GetExposureSettings();
        ImGui::SeparatorText("Exposure");
        ImGui::PushID("Exposure");
        int exposureMode = static_cast<int>(exposure.Mode);
        if (ImGui::Combo("Mode", &exposureMode, "Manual\0Automatic\0"))
            exposure.Mode = static_cast<ExposureMode>(exposureMode);

        if (exposure.Mode == ExposureMode::Manual)
        {
            ImGui::DragFloat("EV100", &exposure.EV100, 0.05f, -6.0f, 24.0f, "%.2f");
            ImGui::SetItemTooltip("Sunny day ~15, overcast ~12, bright interior ~7, dim interior ~4.");
        }
        else
        {
            ImGui::DragFloat("Compensation (EV)", &exposure.Compensation, 0.05f, -8.0f, 8.0f, "%+.2f");
            ImGui::DragFloatRange2("EV100 range", &exposure.MinEV100, &exposure.MaxEV100, 0.1f, -6.0f, 24.0f, "%.1f");
            ImGui::DragFloat("Adapt to brighter", &exposure.AdaptationSpeedUp, 0.05f, 0.01f, 20.0f, "%.2f /s");
            ImGui::DragFloat("Adapt to darker", &exposure.AdaptationSpeedDown, 0.05f, 0.01f, 20.0f, "%.2f /s");
        }

        ImGui::PopID();

        auto& tonemap = scene->GetTonemapSettings();
        ImGui::SeparatorText("Tonemapping");
        ImGui::PushID("Tonemapping");
        int tonemapper = static_cast<int>(tonemap.Operator);
        if (ImGui::Combo("Operator", &tonemapper, "AgX\0AgX (Punchy)\0Khronos PBR Neutral\0ACES (fitted)\0"))
            tonemap.Operator = static_cast<Tonemapper>(tonemapper);

        ImGui::PopID();

        auto& bloom = scene->GetBloomSettings();
        ImGui::SeparatorText("Bloom");
        ImGui::PushID("Bloom");
        ImGui::SliderFloat("Intensity", &bloom.Intensity, 0.0f, 0.5f, "%.3f");
        ImGui::DragFloat("Radius", &bloom.Radius, 0.01f, 0.0f, 4.0f);
        ImGui::PopID();

        auto& ambientOcclusion = scene->GetAmbientOcclusionSettings();
        ImGui::SeparatorText("Ambient Occlusion");
        ImGui::PushID("AmbientOcclusion");
        ImGui::Checkbox("Enabled", &ambientOcclusion.Enabled);
        ImGui::BeginDisabled(!ambientOcclusion.Enabled);
        int quality = static_cast<int>(ambientOcclusion.Quality);
        if (ImGui::Combo("Quality", &quality, "Low\0Medium\0High\0Ultra\0"))
            ambientOcclusion.Quality = static_cast<AmbientOcclusionQuality>(quality);

        ImGui::DragFloat("Radius (m)", &ambientOcclusion.Radius, 0.01f, 0.05f, 10.0f, "%.2f");
        ImGui::SliderFloat("Falloff", &ambientOcclusion.Falloff, 0.05f, 1.0f, "%.2f");
        ImGui::DragFloat("Power", &ambientOcclusion.Power, 0.01f, 0.5f, 4.0f, "%.2f");
        ImGui::SliderFloat("Intensity", &ambientOcclusion.Intensity, 0.0f, 1.0f, "%.2f");
        ImGui::EndDisabled();
        ImGui::PopID();

        auto& shadows = scene->GetShadowSettings();
        ImGui::SeparatorText("Shadows");
        ImGui::PushID("Shadows");
        ImGui::Checkbox("Contact shadows", &shadows.ContactShadows);
        ImGui::BeginDisabled(!shadows.ContactShadows);
        ImGui::DragFloat("Contact length (m)", &shadows.ContactShadowLength, 0.01f, 0.01f, 2.0f, "%.2f");
        ImGui::EndDisabled();
        ImGui::PopID();

        auto& reflections = scene->GetReflectionSettings();
        ImGui::SeparatorText("Screen-Space Reflections");
        ImGui::PushID("Reflections");
        ImGui::Checkbox("Enabled", &reflections.Enabled);
        ImGui::BeginDisabled(!reflections.Enabled);
        int reflectionQuality = static_cast<int>(reflections.Quality);
        if (ImGui::Combo("Quality", &reflectionQuality, "Low\0Medium\0High\0Ultra\0"))
            reflections.Quality = static_cast<ReflectionQuality>(reflectionQuality);

        ImGui::SliderFloat("Max roughness", &reflections.MaxRoughness, 0.0f, 1.0f, "%.2f");
        ImGui::DragFloat("Thickness (m)", &reflections.Thickness, 0.005f, 0.01f, 2.0f, "%.3f");
        ImGui::EndDisabled();
        ImGui::PopID();

        auto& antiAliasing = scene->GetAntiAliasingSettings();
        ImGui::SeparatorText("Anti-Aliasing");
        ImGui::PushID("AntiAliasing");
        int antiAliasingMode = static_cast<int>(antiAliasing.Mode);
        if (ImGui::Combo("Mode", &antiAliasingMode, "None\0Temporal (TAA)\0"))
            antiAliasing.Mode = static_cast<AntiAliasingMode>(antiAliasingMode);

        ImGui::PopID();
    }
}
