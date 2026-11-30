#pragma once

#include <kumihimo/ui/document.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace kumihimo {

// Which way a dock split places its two panes: horizontal is left/right, vertical is top/bottom.
enum class DockAxis : std::uint8_t { horizontal, vertical };
// Where a moved panel lands relative to a target stack: center joins its tabs; an edge splits the
// stack and places the panel in a new stack on that side.
enum class DockPlacement : std::uint8_t { center, left, right, top, bottom };

// One node of a dock layout: a split of two panes or a stack of tabbed panels. Keys of every split
// and stack are unique, nonempty and stable across moves that keep the node; hosts key retained view
// state such as scroll offsets by panel key, never by node key.
struct DockNode {
    std::string key;
    // A split while `panes` holds its two nodes, the first left of or above the second.
    DockAxis axis = DockAxis::horizontal;
    float size = 0; // The first pane's logical border-box size, as for a SplitPane.
    std::vector<DockNode> panes;
    // A stack otherwise: its panels in tab order, with the shown one.
    std::vector<std::string> panels;
    std::string active;

    bool split() const noexcept { return !panes.empty(); }
    bool operator==(const DockNode&) const = default;
};

// A stack of panels; an empty `active` shows the first panel.
DockNode dock_stack(std::string key, std::vector<std::string> panels, std::string active = {});
DockNode dock_split(std::string key, DockAxis axis, float size, DockNode first, DockNode second);

// A host-owned value: Kumihimo never stores it. Every panel key appears in exactly one stack.
struct DockLayout {
    DockNode root;
    bool operator==(const DockLayout&) const = default;
};

// dock_layout diagnostics: empty or duplicate keys, a split without exactly two panes or with a
// nonfinite or negative size, an empty stack, a panel listed twice, an active panel its stack does
// not list, or more than 64 levels or 1024 nodes.
std::vector<Diagnostic> validate(const DockLayout&);
// The split or stack with `key`, or null.
const DockNode* find_dock_node(const DockLayout&, std::string_view key);
// The key of the stack listing `panel`, or nullopt.
std::optional<std::string> dock_panel_stack(const DockLayout&, std::string_view panel);
// Every stack in preorder: first panes before second panes.
std::vector<const DockNode*> dock_stacks(const DockLayout&);
// Every panel in stack preorder and tab order.
std::vector<std::string> dock_panels(const DockLayout&);

struct DockMove {
    std::string panel;
    std::string target; // Key of the stack the panel lands on.
    DockPlacement placement = DockPlacement::center;
    // For an edge: the new split's first-pane logical size, such as half the target's extent less
    // half the handle (dock_drop_preview reports it). Ignored for center.
    float size = 0;
    bool operator==(const DockMove&) const = default;
};

// The layout after moving a panel. The panel leaves its stack first: the stack shows the next panel,
// or the previous one after the last, and an emptied stack disappears with its split, which the
// remaining pane replaces. Center appends the panel to the target's tabs; an edge replaces the target
// with a split of the target and a new stack holding only the panel, on that side. The panel becomes
// its stack's shown panel. New nodes take the first free keys "stack-<n>" and "split-<n>" (n >= 1).
// Rejects with dock_move a missing panel or target, a center move within the panel's own stack, an
// edge of the panel's own single-panel stack, or a nonfinite or negative edge size; invalid layouts
// report their validate() diagnostics.
Result<DockLayout> move_panel(const DockLayout&, const DockMove&);
// The layout with `panel` shown in its stack; dock_panel for a missing panel.
Result<DockLayout> activate_panel(const DockLayout&, std::string_view panel);
// The layout with the split's first-pane size; dock_split for a missing split or a nonfinite or
// negative size.
Result<DockLayout> resize_split(const DockLayout&, std::string_view split, float size);

} // namespace kumihimo
