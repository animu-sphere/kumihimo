#pragma once

#include <kumihimo/layout/geometry.hpp>
#include <kumihimo/ui/dock_layout.hpp>
#include <string>

namespace kumihimo {

// Where a dragged panel would land in the DockSpace with stable ID `id`.
struct DockDropTarget {
    std::string stack;
    DockPlacement placement = DockPlacement::center;
    // The area the panel would take, in the DockSpace's padding-box coordinates: the whole stack for
    // center, else the half on that side. Pass it as DockSpaceProps::indicator.
    Rect indicator;
    // The first-pane size of the split an edge creates: half the stack's extent along the split axis
    // less half the handle, at least zero. Zero for center.
    float size = 0;
    DockMove move(std::string panel) const { return {std::move(panel), stack, placement, size}; }
    bool operator==(const DockDropTarget&) const = default;
};

} // namespace kumihimo
