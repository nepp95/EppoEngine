#pragma once

#include "Panels/Panel.h"

#include "Renderer/GpuMemoryTracker.h"

namespace Eppo
{
    class GpuMemoryPanel : public Panel
    {
    public:
        virtual ~GpuMemoryPanel() = default;

        auto RenderGui() -> void override;

    private:
        GpuMemoryStats m_Stats;
        double m_LastRefreshTime = -1.0;
        bool m_AutoRefresh = true;
    };
}
