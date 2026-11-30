#pragma once

#include <kumihimo/input/pointer.hpp>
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

// The target for moving `panel` onto `stack` at `placement` in the displayed DockSpace `id`, from the
// stack's accepted geometry; nullopt when the DockSpace or stack is not displayed or move_panel would
// reject the move. handle_size is the DockSpace's SplitPaneLimits::handle_size.
Result<std::optional<DockDropTarget>> dock_drop_preview(const HitTestInput&, std::string_view id, const DockLayout&,
                                                        std::string_view panel, std::string_view stack,
                                                        DockPlacement placement, float handle_size = 8);
// The target under a root-logical position: the stack whose visible border box holds it, then center
// over the stack's tab list, else the nearest edge within a quarter of the stack's width or height,
// else center. A placement move_panel would reject falls back to center, and then to no target.
Result<std::optional<DockDropTarget>> dock_drop_target(const HitTestInput&, std::string_view id, const DockLayout&,
                                                       std::string_view panel, Point position, float handle_size = 8);

struct DockDragOptions {
    float threshold = 4;   // Logical units a press travels before it drags; shorter presses stay clicks.
    float handle_size = 8; // The DockSpace's split handle size, for edge sizes.
    bool operator==(const DockDragOptions&) const = default;
};

struct DockDragDispatchResult {
    bool consumed = false;
    bool started = false;                 // Reset ordinary pointer presses so the release activates nothing.
    std::optional<std::string> panel;     // The dragged panel while dragging and at its end.
    std::optional<Point> position;        // The pointer while dragging, for a DragPreview.
    std::optional<DockDropTarget> target; // The current target while dragging.
    std::optional<DockDropTarget> drop;   // Released over `target`: request the host's move command.
    bool ended = false;                   // The drag ended with this event or replacement.
    bool canceled = false;                // Ended without a drop.
    bool operator==(const DockDragDispatchResult&) const = default;
};

// Host-owned single-pointer tab dragging in one DockSpace, identified by its stable author ID, against
// the layout the host composed it from. Dispatch before ordinary pointer routing. A primary press on an
// eligible <id>-stack-<key>-tab-<panel> tab is observed, not consumed, so a click still shows the
// panel. Once the pointer has travelled `threshold` units, the drag starts: moves report the target
// under the pointer and the primary release reports it as `drop`, or cancels where there is none.
// Escape or logical Cancel and matching PointerCancel cancel a drag; other keyboard, text and logical
// input cancels it unconsumed. Scroll, KeyUp, secondary buttons and other pointers pass through. The
// dispatcher never moves panels: the host executes its own command with DockDropTarget::move. Retains
// only the pointer, the panel key and pointer positions.
class DockDragDispatcher final {
public:
    explicit DockDragDispatcher(std::string id, DockDragOptions options = {}) : id_(std::move(id)), options_(options) {}
    Result<DockDragDispatchResult> dispatch(const HitTestInput&, const DockLayout&, const InputEvent&);
    // Call at every accepted replacement. Ends the drag when the DockSpace or the dragged panel's tab
    // disappears or becomes ineligible; otherwise reports the target at the last position.
    Result<DockDragDispatchResult> refresh(const HitTestInput&, const DockLayout&);
    bool pressed() const noexcept { return drag_.has_value(); }
    bool dragging() const noexcept { return drag_ && drag_->dragging; }
    std::optional<std::string> panel() const { return dragging() ? std::optional{drag_->panel} : std::nullopt; }
    void reset() noexcept { drag_.reset(); }

private:
    struct Drag {
        PointerId pointer;
        std::string panel;
        Point origin;
        Point position;
        bool dragging = false;
    };
    std::string id_;
    DockDragOptions options_;
    std::optional<Drag> drag_;
};

} // namespace kumihimo
