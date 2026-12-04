#include "Panels/SceneSettingsPanel.h"

#include "ImGui/ScopedBegin.h"
#include "Panels/PropertyWidgets.h"

#include <imgui.h>
#include <glm/gtc/type_ptr.hpp>

namespace Eppo
{
    namespace
    {
        // Opens a titled settings section laid out as a label/value table. Pair with EndSection.
        auto BeginSection(const char* title) -> bool
        {
            ImGui::SeparatorText(title);
            ImGui::PushID(title);

            if (PropertyWidgets::BeginTable("##Section"))
                return true;

            ImGui::PopID();

            return false;
        }

        auto EndSection() -> void
        {
            PropertyWidgets::EndTable();
            ImGui::PopID();
        }
    }

    auto SceneSettingsPanel::RenderGui() -> void
    {
        ScopedBegin scopedBegin("Scene Settings");

        const Ref<Scene>& scene = GetSceneContext();
        if (!scene)
            return;

        const auto project = Project::GetActive();
        const auto assetManager = project ? project->GetAssetManager() : nullptr;

        EnvironmentSettings& environment = scene->GetEnvironmentSettings();
        if (BeginSection("Environment"))
        {
            PropertyWidgets::Label("Physical sky");
            ImGui::Checkbox("##PhysicalSky", &environment.PhysicalSky);

            ImGui::SetItemTooltip(
                "Simulate the sky from the directional light. Its intensity is then the sunlight outside the atmosphere "
                "(about 120,000 lux)."
            );

            if (environment.PhysicalSky)
            {
                auto& atmosphere = environment.Atmosphere;
                PropertyWidgets::Label("Air (Rayleigh)");
                ImGui::DragFloat("##Rayleigh", &atmosphere.RayleighScale, 0.01f, 0.0f, 10.0f, "%.2f");
                PropertyWidgets::Label("Haze (Mie)");
                ImGui::DragFloat("##Mie", &atmosphere.MieScale, 0.01f, 0.0f, 50.0f, "%.2f");
                PropertyWidgets::Label("Haze anisotropy");
                ImGui::SliderFloat("##MieAnisotropy", &atmosphere.MieAnisotropy, 0.0f, 0.95f, "%.2f");
                PropertyWidgets::Label("Ozone");
                ImGui::DragFloat("##Ozone", &atmosphere.OzoneScale, 0.01f, 0.0f, 10.0f, "%.2f");
                PropertyWidgets::Label("Ground albedo");
                ImGui::ColorEdit3("##GroundAlbedo", glm::value_ptr(atmosphere.GroundAlbedo));
            }
            else
            {
                const bool assigned = environment.SkyboxHandle != 0;
                std::string skyboxName = "None (drop a texture)";

                if (assigned)
                {
                    skyboxName = assetManager && assetManager->HasAssetData(environment.SkyboxHandle)
                        ? assetManager->GetMetadata(environment.SkyboxHandle).Filepath.filename().string()
                        : "<Missing texture>";
                }

                PropertyWidgets::Label("Skybox");

                const bool cleared = PropertyWidgets::AssetSlot(
                    "SkyboxSlot", skyboxName, assigned, AssetType::Texture, assigned ? "X" : nullptr,
                    [&environment](const AssetHandle handle)
                    {
                        environment.SkyboxHandle = handle;
                    }
                );

                if (cleared)
                    environment.SkyboxHandle = 0;

                PropertyWidgets::Label("Intensity (cd/m2)");
                ImGui::DragFloat("##Intensity", &environment.Intensity, 50.0f, 0.0f, 200000.0f, "%.0f", ImGuiSliderFlags_Logarithmic);
                ImGui::SetItemTooltip(
                    "Luminance of a sky color or skybox value of 1.0. A clear daytime sky is roughly 5,000 - 20,000 cd/m2."
                );

                if (environment.SkyboxHandle)
                {
                    PropertyWidgets::Label("Clamp sun");
                    ImGui::Checkbox("##ClampSun", &environment.ClampSkyboxSun);

                    ImGui::SetItemTooltip(
                        "Keep the skybox's sun out of image based lighting so a directional light can provide it with shadows."
                    );
                }

                PropertyWidgets::Label("Zenith");
                ImGui::ColorEdit3("##Zenith", glm::value_ptr(environment.ZenithColor));
                PropertyWidgets::Label("Horizon");
                ImGui::ColorEdit3("##Horizon", glm::value_ptr(environment.HorizonColor));
                PropertyWidgets::Label("Ground");
                ImGui::ColorEdit3("##Ground", glm::value_ptr(environment.GroundColor));
            }

            EndSection();
        }

        auto& exposure = scene->GetExposureSettings();
        if (BeginSection("Exposure"))
        {
            int exposureMode = static_cast<int>(exposure.Mode);
            PropertyWidgets::Label("Mode");

            if (ImGui::Combo("##Mode", &exposureMode, "Manual\0Automatic\0"))
                exposure.Mode = static_cast<ExposureMode>(exposureMode);

            if (exposure.Mode == ExposureMode::Manual)
            {
                PropertyWidgets::Label("EV100");
                ImGui::DragFloat("##EV100", &exposure.EV100, 0.05f, -6.0f, 24.0f, "%.2f");
                ImGui::SetItemTooltip("Sunny day ~15, overcast ~12, bright interior ~7, dim interior ~4.");
            }
            else
            {
                PropertyWidgets::Label("Compensation (EV)");
                ImGui::DragFloat("##Compensation", &exposure.Compensation, 0.05f, -8.0f, 8.0f, "%+.2f");
                PropertyWidgets::Label("EV100 range");
                ImGui::DragFloatRange2("##EV100Range", &exposure.MinEV100, &exposure.MaxEV100, 0.1f, -6.0f, 24.0f, "%.1f");
                PropertyWidgets::Label("Adapt to brighter");
                ImGui::DragFloat("##AdaptUp", &exposure.AdaptationSpeedUp, 0.05f, 0.01f, 20.0f, "%.2f /s");
                PropertyWidgets::Label("Adapt to darker");
                ImGui::DragFloat("##AdaptDown", &exposure.AdaptationSpeedDown, 0.05f, 0.01f, 20.0f, "%.2f /s");
            }

            EndSection();
        }

        auto& tonemap = scene->GetTonemapSettings();
        if (BeginSection("Tonemapping"))
        {
            int tonemapper = static_cast<int>(tonemap.Operator);
            PropertyWidgets::Label("Operator");

            if (ImGui::Combo("##Operator", &tonemapper, "AgX\0AgX (Punchy)\0Khronos PBR Neutral\0ACES (fitted)\0"))
                tonemap.Operator = static_cast<Tonemapper>(tonemapper);

            EndSection();
        }

        auto& bloom = scene->GetBloomSettings();
        if (BeginSection("Bloom"))
        {
            PropertyWidgets::Label("Intensity");
            ImGui::SliderFloat("##Intensity", &bloom.Intensity, 0.0f, 0.5f, "%.3f");
            PropertyWidgets::Label("Radius");
            ImGui::DragFloat("##Radius", &bloom.Radius, 0.01f, 0.0f, 4.0f);

            EndSection();
        }

        auto& ambientOcclusion = scene->GetAmbientOcclusionSettings();
        if (BeginSection("Ambient Occlusion"))
        {
            PropertyWidgets::Label("Enabled");
            ImGui::Checkbox("##Enabled", &ambientOcclusion.Enabled);

            ImGui::BeginDisabled(!ambientOcclusion.Enabled);
            int quality = static_cast<int>(ambientOcclusion.Quality);
            PropertyWidgets::Label("Quality");

            if (ImGui::Combo("##Quality", &quality, "Low\0Medium\0High\0Ultra\0"))
                ambientOcclusion.Quality = static_cast<AmbientOcclusionQuality>(quality);

            PropertyWidgets::Label("Radius (m)");
            ImGui::DragFloat("##Radius", &ambientOcclusion.Radius, 0.01f, 0.05f, 10.0f, "%.2f");
            PropertyWidgets::Label("Falloff");
            ImGui::SliderFloat("##Falloff", &ambientOcclusion.Falloff, 0.05f, 1.0f, "%.2f");
            PropertyWidgets::Label("Power");
            ImGui::DragFloat("##Power", &ambientOcclusion.Power, 0.01f, 0.5f, 4.0f, "%.2f");
            PropertyWidgets::Label("Intensity");
            ImGui::SliderFloat("##Intensity", &ambientOcclusion.Intensity, 0.0f, 1.0f, "%.2f");
            ImGui::EndDisabled();

            EndSection();
        }

        auto& shadows = scene->GetShadowSettings();
        if (BeginSection("Shadows"))
        {
            PropertyWidgets::Label("Contact shadows");
            ImGui::Checkbox("##ContactShadows", &shadows.ContactShadows);

            ImGui::BeginDisabled(!shadows.ContactShadows);
            PropertyWidgets::Label("Contact length (m)");
            ImGui::DragFloat("##ContactLength", &shadows.ContactShadowLength, 0.01f, 0.01f, 2.0f, "%.2f");
            ImGui::EndDisabled();

            EndSection();
        }

        auto& fog = scene->GetVolumetricFogSettings();
        if (BeginSection("Volumetric Fog"))
        {
            PropertyWidgets::Label("Enabled");
            ImGui::Checkbox("##Enabled", &fog.Enabled);

            ImGui::BeginDisabled(!fog.Enabled);
            PropertyWidgets::Label("Density (1/m)");
            ImGui::DragFloat("##Density", &fog.Density, 0.0005f, 0.0f, 1.0f, "%.4f", ImGuiSliderFlags_Logarithmic);
            ImGui::SetItemTooltip("Extinction at the base height. Visibility is roughly 3 / density meters.");
            PropertyWidgets::Label("Height falloff (1/m)");
            ImGui::DragFloat("##HeightFalloff", &fog.HeightFalloff, 0.005f, 0.0f, 5.0f, "%.3f");
            PropertyWidgets::Label("Base height (m)");
            ImGui::DragFloat("##BaseHeight", &fog.BaseHeight, 0.1f);
            PropertyWidgets::Label("Albedo");
            ImGui::ColorEdit3("##Albedo", glm::value_ptr(fog.Albedo));
            PropertyWidgets::Label("Anisotropy");
            ImGui::SliderFloat("##Anisotropy", &fog.Anisotropy, -0.9f, 0.9f, "%.2f");
            PropertyWidgets::Label("Max distance (m)");
            ImGui::DragFloat("##MaxDistance", &fog.MaxDistance, 1.0f, 1.0f, 1000.0f, "%.0f");
            ImGui::EndDisabled();

            EndSection();
        }

        auto& reflections = scene->GetReflectionSettings();
        if (BeginSection("Screen-Space Reflections"))
        {
            PropertyWidgets::Label("Enabled");
            ImGui::Checkbox("##Enabled", &reflections.Enabled);

            ImGui::BeginDisabled(!reflections.Enabled);
            int reflectionQuality = static_cast<int>(reflections.Quality);
            PropertyWidgets::Label("Quality");

            if (ImGui::Combo("##Quality", &reflectionQuality, "Low\0Medium\0High\0Ultra\0"))
                reflections.Quality = static_cast<ReflectionQuality>(reflectionQuality);

            PropertyWidgets::Label("Max roughness");
            ImGui::SliderFloat("##MaxRoughness", &reflections.MaxRoughness, 0.0f, 1.0f, "%.2f");
            PropertyWidgets::Label("Thickness (m)");
            ImGui::DragFloat("##Thickness", &reflections.Thickness, 0.005f, 0.01f, 2.0f, "%.3f");
            ImGui::EndDisabled();

            EndSection();
        }

        auto& antiAliasing = scene->GetAntiAliasingSettings();
        if (BeginSection("Anti-Aliasing"))
        {
            int antiAliasingMode = static_cast<int>(antiAliasing.Mode);
            PropertyWidgets::Label("Mode");

            if (ImGui::Combo("##Mode", &antiAliasingMode, "None\0Temporal (TAA)\0"))
                antiAliasing.Mode = static_cast<AntiAliasingMode>(antiAliasingMode);

            EndSection();
        }
    }
}
