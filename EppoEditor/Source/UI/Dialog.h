#pragma once

#include <imgui.h>

namespace Eppo::UI
{
    // Centered on the main viewport when it appears. A width gives a fixed-width modal that fits its content.
    auto BeginPopupModal(const char* name, float width = 420.0f) -> bool;
    auto BeginPopupModal(const char* name, const ImVec2& size, const ImVec2& minSize) -> bool;
    auto EndPopup() -> void;

    auto Header(const char* text) -> void;

    // A separator and a right-aligned row for buttonCount buttons, the primary button last.
    auto BeginButtonGroup(int buttonCount) -> void;
    auto EndButtonGroup() -> void;
    [[nodiscard]] auto GetButtonGroupHeight() -> float;

    auto Button(const char* label, bool primary = false) -> bool;
}
