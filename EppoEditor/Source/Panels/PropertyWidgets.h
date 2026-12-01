#pragma once

#include <EppoEngine.h>

#include <imgui.h>
#include <glm/glm.hpp>

#include <string>

// Shared layout helpers for the property-style panels (Properties, Scene Settings): a fixed label column on the left
// and a value column that fills the rest, so every row lines up regardless of label length.
namespace Eppo::PropertyWidgets
{
    // labelWidth of 0 uses the default label column width, which fits most labels in a narrow panel.
    inline auto BeginTable(const char* id, const float labelWidth = 0.0f) -> bool
    {
        if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_None))
            return false;

        const float width = labelWidth > 0.0f ? labelWidth : ImGui::GetFontSize() * 9.0f;
        ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthFixed, width);
        ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);

        return true;
    }

    inline auto EndTable() -> void
    {
        ImGui::EndTable();
    }

    // Starts a row: draws the label aligned with the widget's text and readies a full-width widget in the value column.
    inline auto Label(const char* label) -> void
    {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label);

        // The label column has a fixed width, so show the full text when it is cut off.
        if (ImGui::CalcTextSize(label).x > ImGui::GetContentRegionAvail().x)
            ImGui::SetItemTooltip("%s", label);

        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-FLT_MIN);
    }

    // Three drag fields, each prefixed by an axis-colored reset button. Clicking X, Y or Z resets that component to
    // resetValue. The fields show two decimals to fit a narrow panel; dragging and typing keep full precision.
    inline auto Vec3(const char* label, glm::vec3& values, const float resetValue, const float speed = 0.1f) -> bool
    {
        Label(label);
        ImGui::PushID(label);

        const float buttonWidth = ImGui::CalcTextSize("X").x + ImGui::GetStyle().FramePadding.x * 2.0f;
        const float groupSpacing = ImGui::GetStyle().ItemInnerSpacing.x;
        const float fieldWidth = (ImGui::GetContentRegionAvail().x - 3.0f * buttonWidth - 2.0f * groupSpacing) / 3.0f;

        constexpr const char* axisNames[] = { "X", "Y", "Z" };
        constexpr ImVec4 axisColors[] = { Theme::AxisX, Theme::AxisY, Theme::AxisZ };

        bool changed = false;

        for (int32_t i = 0; i < 3; i++)
        {
            const ImVec4& color = axisColors[i];
            const ImVec4 hovered = { color.x + 0.1f, color.y + 0.1f, color.z + 0.1f, 1.0f };

            ImGui::PushStyleColor(ImGuiCol_Button, color);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hovered);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, color);

            if (ImGui::Button(axisNames[i], ImVec2(buttonWidth, 0.0f)))
            {
                values[i] = resetValue;
                changed = true;
            }

            ImGui::PopStyleColor(3);

            // The button sits flush against its field so the pair reads as one control.
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::SetNextItemWidth(fieldWidth);
            ImGui::PushID(i);
            changed |= ImGui::DragFloat("##Value", &values[i], speed, 0.0f, 0.0f, "%.2f");
            ImGui::PopID();

            if (i < 2)
                ImGui::SameLine(0.0f, groupSpacing);
        }

        ImGui::PopID();

        return changed;
    }

    // A full-width asset slot that accepts content-browser drops of the given type, with an optional square trailing
    // button (for example "X" to clear). onDrop receives the dropped handle. Returns true when the trailing button is
    // clicked.
    template<typename FN>
    auto
    AssetSlot(const char* id, const std::string& text, const bool assigned, const AssetType type, const char* trailingButton, FN onDrop)
        -> bool
    {
        const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
        const float trailingWidth = trailingButton ? ImGui::GetFrameHeight() + spacing : 0.0f;

        ImGui::PushID(id);
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgHovered));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgHovered));
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(assigned ? ImGuiCol_Text : ImGuiCol_TextDisabled));

        // "###" keeps the ID stable while the displayed asset name changes.
        const std::string label = text + "###Slot";
        ImGui::Button(label.c_str(), ImVec2(ImGui::GetContentRegionAvail().x - trailingWidth, 0.0f));

        ImGui::PopStyleColor(4);
        ImGui::PopStyleVar();

        if (ImGui::BeginDragDropTarget())
        {
            // Assets dragged from the content browser carry their handle.
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_HANDLE"))
            {
                const AssetHandle handle = *static_cast<const uint64_t*>(payload->Data);
                const auto& assetManager = Project::GetActive()->GetAssetManager();

                if (assetManager->HasAssetData(handle) && assetManager->GetMetadata(handle).Type == type)
                    onDrop(handle);
                else
                    Log::Warn("Dropped asset is not a {}; ignoring.", Utils::AssetTypeToString(type));
            }

            ImGui::EndDragDropTarget();
        }

        bool clicked = false;
        if (trailingButton)
        {
            ImGui::SameLine(0.0f, spacing);
            clicked = ImGui::Button(trailingButton, ImVec2(ImGui::GetFrameHeight(), 0.0f));
        }

        ImGui::PopID();

        return clicked;
    }
}
