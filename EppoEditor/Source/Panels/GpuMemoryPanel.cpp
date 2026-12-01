#include "Panels/GpuMemoryPanel.h"

#include "ImGui/ScopedBegin.h"

#include <imgui.h>

#include <format>

namespace Eppo
{
    namespace
    {
        constexpr double REFRESH_INTERVAL_SECONDS = 0.5;

        auto FormatBytes(const uint64_t bytes) -> std::string
        {
            constexpr double KiB = 1024.0;
            constexpr double MiB = KiB * 1024.0;
            constexpr double GiB = MiB * 1024.0;

            const auto value = static_cast<double>(bytes);
            if (value >= GiB)
                return std::format("{:.2f} GiB", value / GiB);
            if (value >= MiB)
                return std::format("{:.2f} MiB", value / MiB);
            if (value >= KiB)
                return std::format("{:.1f} KiB", value / KiB);
            return std::format("{} B", bytes);
        }

        auto SummaryRow(const char* label, const uint32_t count, const uint64_t bytes) -> void
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(label);
            ImGui::TableNextColumn();
            ImGui::Text("%u", count);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(FormatBytes(bytes).c_str());
        }

        auto LargestTable(const char* id, const std::vector<GpuMemoryEntry>& entries) -> void
        {
            if (entries.empty())
            {
                ImGui::TextDisabled("None");
                return;
            }

            if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp))
                return;

            ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed);
            for (const auto& entry : entries)
            {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(entry.Name.empty() ? "<unnamed>" : entry.Name.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(FormatBytes(entry.Bytes).c_str());
            }
            ImGui::EndTable();
        }
    }

    auto GpuMemoryPanel::RenderGui() -> void
    {
        ScopedBegin scopedBegin("GPU Memory");

        const double now = ImGui::GetTime();
        const bool refreshDue = m_LastRefreshTime < 0.0 || (m_AutoRefresh && now - m_LastRefreshTime >= REFRESH_INTERVAL_SECONDS);
        // The button goes first so it is drawn every frame, not only when no refresh is due.
        if (ImGui::Button("Refresh") || refreshDue)
        {
            m_Stats = GpuMemoryTracker::CollectStats();
            m_LastRefreshTime = now;
        }
        ImGui::SameLine();
        ImGui::Checkbox("Auto refresh", &m_AutoRefresh);

        const uint64_t commandListBytes = m_Stats.CommandListUploadBytes + m_Stats.CommandListScratchBytes;
        const uint64_t total = m_Stats.BufferBytes + m_Stats.TextureBytesEstimated + commandListBytes;

        ImGui::SeparatorText("Summary");
        if (ImGui::BeginTable("Summary", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp))
        {
            ImGui::TableSetupColumn("Resource", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Count", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableHeadersRow();

            SummaryRow("Buffers", m_Stats.BufferCount, m_Stats.BufferBytes);
            SummaryRow("Textures (estimated)", m_Stats.TextureCount, m_Stats.TextureBytesEstimated);
            SummaryRow("Command list upload pools", m_Stats.CommandListCount, m_Stats.CommandListUploadBytes);
            SummaryRow("Command list scratch pools", m_Stats.CommandListCount, m_Stats.CommandListScratchBytes);

            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted("Total");
            ImGui::TableNextColumn();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(FormatBytes(total).c_str());

            ImGui::EndTable();
        }

        if (m_Stats.UnreportedBufferCount > 0)
            ImGui::TextDisabled("%u buffer(s) could not report their size and are not counted.", m_Stats.UnreportedBufferCount);
        ImGui::TextDisabled("Allocation sizes as reported by the backend, not driver residency or budget.");

        if (ImGui::CollapsingHeader("Largest buffers"))
            LargestTable("LargestBuffers", m_Stats.LargestBuffers);

        if (ImGui::CollapsingHeader("Largest textures"))
            LargestTable("LargestTextures", m_Stats.LargestTextures);
    }
}
