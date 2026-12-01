#pragma once

#include "Panels/Panel.h"

namespace Eppo
{
    class PropertyPanel : public Panel
    {
    public:
        virtual ~PropertyPanel() = default;

        auto RenderGui() -> void override;

    private:
        template<typename T>
        auto DrawAddComponentEntry(const std::string& label) const -> void;

        // Draws a removable, collapsible section for component T. With propertyTable set, uiFn runs inside the shared
        // label/value table, so it only needs PropertyWidgets::Label plus a widget per row.
        template<typename T, typename FN>
        auto DrawComponent(const char* label, Entity entity, FN uiFn, bool propertyTable = true) -> void;
    };
}
