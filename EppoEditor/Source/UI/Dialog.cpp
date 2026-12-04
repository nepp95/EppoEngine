#include "UI/Dialog.h"

#include <EppoEngine.h>

namespace Eppo::UI
{
    namespace
    {
        constexpr ImVec2 WINDOW_PADDING = { 16.0f, 14.0f };
        constexpr ImVec2 BUTTON_PADDING = { 12.0f, 6.0f };
        constexpr float BUTTON_WIDTH = 88.0f;
        constexpr float SPACING = 6.0f;

        int s_ButtonIndex = 0;

        auto Scaled(const ImVec2& value) -> ImVec2
        {
            return { value.x * Theme::GetDpiScale(), value.y * Theme::GetDpiScale() };
        }

        auto BeginCenteredPopupModal(const char* name, const ImGuiWindowFlags flags) -> bool
        {
            ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, Scaled(WINDOW_PADDING));
            const bool open = ImGui::BeginPopupModal(name, nullptr, flags | ImGuiWindowFlags_NoSavedSettings);
            ImGui::PopStyleVar();

            return open;
        }
    }

    auto BeginPopupModal(const char* name, const float width) -> bool
    {
        const float scaledWidth = width * Theme::GetDpiScale();
        ImGui::SetNextWindowSizeConstraints(ImVec2(scaledWidth, 0.0f), ImVec2(scaledWidth, FLT_MAX));

        return BeginCenteredPopupModal(name, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize);
    }

    auto BeginPopupModal(const char* name, const ImVec2& size, const ImVec2& minSize) -> bool
    {
        ImGui::SetNextWindowSize(Scaled(size), ImGuiCond_Appearing);
        ImGui::SetNextWindowSizeConstraints(Scaled(minSize), ImVec2(FLT_MAX, FLT_MAX));

        return BeginCenteredPopupModal(name, ImGuiWindowFlags_None);
    }

    auto EndPopup() -> void
    {
        ImGui::EndPopup();
    }

    auto Header(const char* text) -> void
    {
        ImGui::TextWrapped("%s", text);
        ImGui::Dummy(ImVec2(0.0f, SPACING * Theme::GetDpiScale()));
    }

    auto BeginButtonGroup(const int buttonCount) -> void
    {
        ImGui::Dummy(ImVec2(0.0f, SPACING * Theme::GetDpiScale()));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0.0f, SPACING * Theme::GetDpiScale()));

        const float buttonWidth = BUTTON_WIDTH * Theme::GetDpiScale();
        const float spacing = ImGui::GetStyle().ItemSpacing.x;
        const float groupWidth = buttonWidth * static_cast<float>(buttonCount) + spacing * static_cast<float>(buttonCount - 1);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - groupWidth));

        s_ButtonIndex = 0;
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, Scaled(BUTTON_PADDING));
        ImGui::BeginGroup();
    }

    auto EndButtonGroup() -> void
    {
        ImGui::EndGroup();
        ImGui::PopStyleVar();
    }

    auto GetButtonGroupHeight() -> float
    {
        // The item spacing above the group, after both spacers and after the separator, and the buttons.
        const float itemSpacing = ImGui::GetStyle().ItemSpacing.y;
        return itemSpacing * 4.0f + SPACING * Theme::GetDpiScale() * 2.0f + 1.0f + ImGui::GetFontSize() + Scaled(BUTTON_PADDING).y * 2.0f;
    }

    auto Button(const char* label, const bool primary) -> bool
    {
        if (s_ButtonIndex++ > 0)
            ImGui::SameLine();

        if (primary)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, Theme::Accent);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Theme::AccentHover);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, Theme::AccentActive);
        }

        const bool clicked = ImGui::Button(label, ImVec2(BUTTON_WIDTH * Theme::GetDpiScale(), 0.0f));

        if (primary)
            ImGui::PopStyleColor(3);

        return clicked;
    }
}
