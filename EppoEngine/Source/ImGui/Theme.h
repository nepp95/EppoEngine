#pragma once

#include <imgui.h>

namespace Eppo::Theme
{
    // Pumpkin-orange accent shared by the ImGui theme and custom-drawn editor widgets.
    inline constexpr ImVec4 Accent = { 0.910f, 0.392f, 0.110f, 1.00f }; // #E8641C
    inline constexpr ImVec4 AccentHover = { 0.961f, 0.475f, 0.227f, 1.00f }; // #F5793A
    inline constexpr ImVec4 AccentActive = { 0.788f, 0.325f, 0.082f, 1.00f }; // #C95315

    // Axis colors for X/Y/Z controls, matching the gizmo's red/green/blue.
    inline constexpr ImVec4 AxisX = { 0.72f, 0.20f, 0.20f, 1.00f };
    inline constexpr ImVec4 AxisY = { 0.22f, 0.56f, 0.22f, 1.00f };
    inline constexpr ImVec4 AxisZ = { 0.20f, 0.36f, 0.78f, 1.00f };

    // Monitor content scale applied at startup. Multiply hard-coded pixel sizes by this so they track the font size.
    inline auto GetDpiScale() -> float
    {
        return ImGui::GetStyle().FontScaleDpi;
    }
}
