#pragma once

#include <kumihimo/ui/document.hpp>
#include <span>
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
    // A stack otherwise: its panels in tab order, with the shown one. `closed` lists those of them that
    // are closed: they have no tab but keep their place, so a panel opens again where it was. A stack
    // whose panels are all closed shows nothing, its `active` is empty, and the pane beside it takes
    // its split's place on screen.
    std::vector<std::string> panels;
    std::string active;
    std::vector<std::string> closed;

    bool split() const noexcept { return !panes.empty(); }
    // The stack's panels that are not closed, in tab order.
    std::vector<std::string> open_panels() const;
    // Whether the node has an open panel, in itself or in a pane.
    bool displayed() const noexcept;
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
// nonfinite or negative size, an empty stack, a panel listed twice, a closed panel its stack does not
// list, an active panel that is not an open one of its stack, or more than 64 levels or 1024 nodes.
std::vector<Diagnostic> validate(const DockLayout&);
// The split or stack with `key`, or null.
const DockNode* find_dock_node(const DockLayout&, std::string_view key);
// The key of the stack listing `panel`, open or closed, or nullopt.
std::optional<std::string> dock_panel_stack(const DockLayout&, std::string_view panel);
// Every stack in preorder, also those that show nothing: first panes before second panes.
std::vector<const DockNode*> dock_stacks(const DockLayout&);
// Every open panel in stack preorder and tab order.
std::vector<std::string> dock_panels(const DockLayout&);
// Whether the layout lists `panel` and it is not closed.
bool dock_panel_open(const DockLayout&, std::string_view panel);

struct DockMove {
    std::string panel;
    std::string target; // Key of the stack the panel lands on.
    DockPlacement placement = DockPlacement::center;
    // For an edge: the new split's first-pane logical size, such as half the target's extent less
    // half the handle (dock_drop_preview reports it). Ignored for center.
    float size = 0;
    bool operator==(const DockMove&) const = default;
};

// The layout after moving an open panel. The panel leaves its stack first: the stack shows the next
// open panel, or the previous one after the last, and a stack that lists no panel any more disappears
// with its split, which the remaining pane replaces; one left with closed panels only keeps their place. Center appends the panel to the target's tabs; an edge replaces the target
// with a split of the target and a new stack holding only the panel, on that side. The panel becomes
// its stack's shown panel. New nodes take the first free keys "stack-<n>" and "split-<n>" (n >= 1).
// Rejects with dock_move a missing or closed panel, a target that is missing or shows nothing, a center
// move within the panel's own stack, an edge of the panel's own stack when it has no other open panel,
// or a nonfinite or negative edge size; invalid layouts report their validate() diagnostics.
Result<DockLayout> move_panel(const DockLayout&, const DockMove&);
// The layout with `panel` shown in its stack, which opens it where it was when it is closed; dock_panel
// for a missing panel.
Result<DockLayout> activate_panel(const DockLayout&, std::string_view panel);
// The layout with `panel` closed: its stack shows the next open panel, or the previous one after the
// last. Every panel of a layout can be closed. dock_panel for a missing or already closed panel.
Result<DockLayout> close_panel(const DockLayout&, std::string_view panel);
// The layout with a panel it does not list added as the last tab of `stack` and shown; dock_panel for a
// listed or empty panel key, or a stack the layout does not have.
Result<DockLayout> add_panel(const DockLayout&, std::string_view panel, std::string_view stack);
// The layout with the split's first-pane size; dock_split for a missing split or a nonfinite or
// negative size.
Result<DockLayout> resize_split(const DockLayout&, std::string_view split, float size);

inline constexpr unsigned dock_layout_version = 1;
inline constexpr std::size_t max_dock_layout_bytes = 1024 * 1024;
// The layout as JSON that read_dock_layout accepts, for the host to store: every split, size, stack, tab
// order, shown and closed panel. Equal layouts write equal bytes. Invalid layouts report their
// validate() diagnostics.
Result<std::string> write_dock_layout(const DockLayout&);
// A stored layout, for an application whose panels are `known`. Damaged JSON, an unsupported version, a
// missing or unknown field and a layout validate() rejects give no layout, and neither does one without
// a known panel (dock_layout_panels); use the default layout then. A panel that is not known is left
// out, as if it had been closed and its place removed, and reported with a dock_layout_panel warning
// beside the layout. Known panels the stored layout does not list are the host's to add with add_panel.
Result<DockLayout> read_dock_layout(std::string_view json, std::span<const std::string> known);

} // namespace kumihimo
