# Dock panels in a workspace

Use [dock_layout.hpp](../../include/kumihimo/ui/dock_layout.hpp), [authoring.hpp](../../include/kumihimo/ui/authoring.hpp) and [dock_drag.hpp](../../include/kumihimo/input/dock_drag.hpp) with the build prerequisites from [Getting Started](getting-started.md). The [Hierarchy / Inspector application](inspector-hierarchy.md#dock-panels) docks its two panels this way.

A docking workspace arranges panels in groups. Each group shows its panels as tabs; groups sit side by side or above one another, separated by handles that resize them. Dragging a tab moves its panel into another group's tabs or beside a group on one side. A panel can be closed and opened again where it was, and a host can [store the arrangement](#store-the-layout) between runs. Panels stay in one window: there are no floating windows.

## Describe the layout

The application owns a `DockLayout` value. Its root is a `DockNode` that is either a **split** of two panes or a **stack** of tabbed panels:

```cpp
using namespace kumihimo;
DockLayout layout{dock_split("main", DockAxis::horizontal, 220,
                             dock_stack("left", {"hierarchy"}),
                             dock_stack("right", {"inspector", "console"}, "inspector"))};
```

- `dock_split(key, axis, size, first, second)`: `DockAxis::horizontal` places the panes left and right, `vertical` top and bottom. `size` is the first pane's size in logical units, as for a [SplitPane](split-pane.md).
- `dock_stack(key, panels, active)`: the panels in tab order and the one shown; an empty `active` shows the first.

Every split and stack has a key that is unique in the layout. Every panel key appears in exactly one stack. A stack's `closed` lists those of its panels that are closed. `validate(layout)` reports anything else with `dock_layout` diagnostics, as do the functions below.

Change the layout only through these functions. Each returns a new layout or diagnostics and leaves its argument unchanged:

| Function | Result |
| --- | --- |
| `move_panel(layout, DockMove{panel, target, placement, size})` | The panel leaves its stack and joins `target`'s tabs (`center`), or `target` is split and the panel gets a new stack on the `left`, `right`, `top` or `bottom`, with `size` as the new split's first-pane size. The moved panel is shown. |
| `activate_panel(layout, panel)` | The panel is shown in its stack, which opens it where it was if it is closed. |
| `close_panel(layout, panel)` | The panel is closed and its stack shows the next open panel, or the previous one if it was last. |
| `add_panel(layout, panel, stack)` | A panel the layout does not list is the last tab of `stack`, and shown. |
| `resize_split(layout, split, size)` | The split's first pane has the new size. |

A stack that loses its last panel disappears, and the pane beside it takes its split's place. The stack the panel left shows the next panel, or the previous one if the panel was last. New nodes take the first unused keys `stack-1`, `stack-2`, … and `split-1`, …. `move_panel` rejects with `dock_move` a missing panel or target, a closed panel, a target with no open panel, a `center` move within the panel's own stack and an edge of the panel's own stack when no other panel is open there.

A closed panel keeps its place in the layout: its tab position, its stack and the sizes around it. A stack whose panels are all closed shows nothing, and the pane beside it takes the space until one of them opens. Every panel can be closed, so give people a command that opens each one, such as an entry of a View menu.

`find_dock_node`, `dock_panel_stack`, `dock_panel_open`, `dock_stacks` and `dock_panels`, which lists the open panels, look the layout up. Keep view state, such as scroll offsets, by panel key, never by stack or split key, because moves create and remove those nodes.

## Compose

```cpp
namespace ui = kumihimo::authoring;
std::vector<ui::DockPanel> panels{
    {"hierarchy", "Hierarchy", "dock.show.hierarchy", {HierarchyPanel()}},
    {"inspector", "Inspector", "dock.show.inspector", {InspectorPanel()}},
    {"console", "Console", "dock.show.console", {ConsolePanel()}}};
auto workspace = ui::DockSpace("Panels", layout, std::move(panels),
                               {.node = {.id = "dock", .style = {.height = Dimension::points(480)}},
                                .limits = {140, 140, 8},
                                .resize_action = "dock.resize",
                                .indicator = drop ? std::optional{drop->indicator} : std::nullopt});
```

Each `DockPanel` gives a panel's key, its tab title, the command its tab requests, its content and, as an optional last member `close`, the command that closes it. Supply every open panel of the layout; a closed one may be left out, and a panel the layout does not list is rejected (`dock_space_panels`). Only shown panels compose their content, so a hidden panel's controls are absent from the tree.

`DockSpace` is a clipping Column with the stable ID you give it. Size it through ordinary styles. Inside it, splits and stacks compose existing controls:

- Each split is a `HorizontalSplitPane` or `VerticalSplitPane` with ID `<id>-split-<key>`, named `Resize <label>`, whose handle requests `resize_action`. `limits` applies to left/right splits and `vertical_limits`, when given, to top/bottom ones.
- Each stack is a [Tabs](tabs-toolbar.md) with ID `<id>-stack-<key>`, named by its panels' titles. Its tabs are `<id>-stack-<key>-tab-<panel>`, and its `-panel` part fills the rest of the stack and clips. Give panel content `grow` and `shrink` 1 and a `min_height` of 0, so a ScrollView inside it scrolls instead of overflowing.
- While the shown panel names a `close` command, the button `<id>-stack-<key>-close` at the end of the tabs requests it. It is named `Close <title>`. The tabs and the button share the Row `<id>-stack-<key>-bar`.
- `indicator` draws `<id>-indicator`, a translucent blue rectangle in the DockSpace's padding-box coordinates. It is above the panels and does not take pointer hits.

Tabs behave as ordinary Tabs: Tab enters at the shown tab, and Left/Right/Home/End move between tabs and request their commands. On the runtime facade, Delete on a tab requests its panel's `close` command; a held key closes one panel. Register `resize_action` and every tab and close command in the ordinary validation context and command registry.

The close command usually sets the layout to `close_panel(layout, panel)`. Its tab, and the button once the stack is empty, leave the screen with focus on them, so choose where focus goes, for example to the tab of the panel now shown.

## Route input

Resize each split with its own [SplitPaneDispatcher](split-pane.md#route-and-accept), created for `<id>-split-<key>`. After every accepted replacement, create dispatchers for new splits, drop those whose split is gone, refresh the rest and store each split's resolved size with `resize_split`. A handled adjustment carries the size the host passes to its resize command.

On the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade), give the DockSpace a `DockRearrange` and the runtime routes the tab drags for you. Register a typed move command taking `panel` and `target` (strings or enumerations) and enumeration `placement` (`center`, `left`, `right`, `top`, `bottom`), and make a state for the drag in progress. The runtime stages each drag on that state, so a `validate` check can refuse a panel or clear a target, and a release over the target the state holds clears it and requests the command once:

```cpp
auto drag = runtime.state("tab_drag", std::optional<ui::DockDrag>{});
// In the composition: show the target and place a DragPreview from the state.
const auto shown = drag.read();
ui::DockSpace("Panels", layout.read(), panels,
              {.node = {.id = "dock"},
               .resize_action = "dock.resize",
               .indicator = shown && shown->target ? std::optional{shown->target->indicator} : std::nullopt,
               .rearrange = ui::DockRearrange{drag, "dock.move"}});
```

The command can call `dock_drop_preview` against `Runtime::presentation()` to size a new split, as below. A disabled move command or a refused panel leaves the press an ordinary tab click. The steps below are what the runtime does, for a host that composes the stages itself.

Drag tabs with one host-owned `DockDragDispatcher`, dispatched before ordinary pointer routing with the layout the view was composed from:

```cpp
kumihimo::DockDragDispatcher tabs("dock", {.handle_size = 8});
auto dragged = tabs.dispatch(hit, layout, event);
```

- A primary press on a tab is observed, not consumed, so a click still shows the panel.
- After 4 logical units of travel the result reports `started`; reset ordinary pointer presses then, so the release does not also show the panel.
- Moves report `target`, a `DockDropTarget`: the stack, the placement, the `indicator` rectangle and the `size` an edge would give the new split. Over a stack's tab list the placement is `center`; otherwise it is the nearest edge within a quarter of the stack's width or height, else `center`. Placements `move_panel` would reject give no target.
- The primary release reports `drop`, or cancels where there is no target. Escape, logical Cancel and `PointerCancel` cancel; other keys and text cancel without being consumed.
- Moves also report `position`, the pointer, for a [drag preview](drag-preview.md) such as the panel's title.
- Call `refresh(hit, layout)` after every accepted replacement. It keeps the drag while the panel's tab is displayed, even in another stack, and recomputes the target.

Run your move command with `drop->move(panel)`. `dock_drop_preview(hit, id, layout, panel, stack, placement)` gives the same target for a named stack and placement, which lets a typed command, such as one an agent requests, compute the new split's size from the accepted geometry.

## Store the layout

Kumihimo opens no files. `write_dock_layout(layout)` gives the layout as JSON for the host to keep, and `read_dock_layout(json, known)` reads it back for an application whose panels are `known`:

```cpp
const std::vector<std::string> known{"hierarchy", "inspector", "console"};
auto stored = read_dock_layout(text, known);
DockLayout layout = stored ? std::move(*stored.value) : default_layout();
```

The JSON holds `version`, now 1, and the tree of splits and stacks with their sizes, tab orders, shown and closed panels. What a file says that the application cannot use is handled by these rules:

| Stored layout | Result |
| --- | --- |
| Damaged JSON, more than 1 MiB, a missing or unknown field, or a layout `validate` rejects | No layout, with located diagnostics. Use the default one. |
| Another `version` | No layout, `unsupported_version` at `/version` |
| A panel that is not in `known` | The layout without it, and without a stack or split it leaves empty, with a `dock_layout_panel` warning for each |
| No panel in `known` | No layout, `dock_layout_panels` |
| A known panel it does not list, such as one a newer version of the application added | The layout as stored. Find it with `dock_panel_stack` and place it with `add_panel`. |

The layout clamps each split to its panes' limits when it is presented, so an arrangement stored in a larger window opens in a smaller one. The [Inspector](inspector-hierarchy.md#dock-panels) keeps its layout in a file this way.

## Limits

Panels cannot float in their own windows or be docked with the keyboard. Split handles keep the SplitPane contract, including its lack of a numeric accessibility range. [Owner tests](../../tests/ui/dock_tests.cpp) cover the layout model, closing, the stored form, composition, targets, dragging and resizing.
