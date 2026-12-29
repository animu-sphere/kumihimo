# Menu and ContextMenu

Menu and ContextMenu compose single-level command menus with public `kumihimo::core` APIs. The [Inspector](inspector-hierarchy.md#operate) opens its Item actions and the selected item's context menu with them, and the [asset-actions fixture](../../tests/render/latest_ui/menu_context.cpp) of the [latest-UI GPU regression](development.md#latest-ui-gpu-regression) scripts the same operations.

## Compose controlled menus

```cpp
namespace ui = kumihimo::authoring;
const std::vector<ui::MenuItem> items{
    {"inspect", "Inspect", "asset.inspect"},
    {"delete", "Delete", "asset.delete", true},
    {"rename", "Rename", "asset.rename"}
};
auto form = ui::Column({
    ui::Button("Actions", "actions.open", {.node = {.id = "actions"}}),
    ui::Button("Asset", "asset.select", {.node = {.id = "asset"}}),
    ui::Menu("Asset actions", "actions", items,
        {.node = {.id = "actions-menu"}, .open = actions_open}),
    ui::ContextMenu("Asset actions", "asset", context_position, items,
        {.node = {.id = "asset-menu"}, .open = context_open})
});
```

Register every action and command as usual, including disabled commands; project command eligibility into each item's `disabled` flag. `MenuItem` has the fields of a `ListItem`, a [shortcut and separators](#shortcuts-and-separators) and a [checked state](#check-and-radio-items), but commands have no selected/expanded state. The menu label and item labels must be nonempty; keys must be unique and nonempty. The host owns open state and context position. Keep at most one menu open in this operation.

Both menus require a stable `node.id` and are [Portal](portal.md) layers declared anywhere below the root, usually beside their anchor or target. Generated IDs are `<id>-title`, `<id>-item-<key>` and `<id>-label-<key>`. A menu is a [Popup](popup-tooltip.md) card, and each item carries the menu item [look](../architecture/styling.md#implemented-widget-looks): `control_radius` corners that fill with `control_hover` under the pointer or while focused and `control_pressed` while pressed, with a `text_disabled` label while disabled. Items, their marks, labels, icons and shortcuts, and the separators are the `item`, `check`, `label`, `icon`, `shortcut` and `separator` [parts](../architecture/styling.md#implemented-widget-parts). Props supply ordinary sizes, styles, classes and source. Menus are scrollable columns by default; constrain their size if needed.

`Menu` uses the ordinary [Popup side/gap and flip/shift rules](popup-tooltip.md). `ContextMenu` instead places its leading corner at the requested **root-logical** point and shifts it inside the root-content/viewport boundary on resize. Its `target` remains the visibility/lifetime anchor, not a strict reference. Missing, hidden, zero-area or fully clipped targets suppress the subtree. Scrolling a still-visible target retains the requested context point; this is not an anchor-relative offset. Root clips and minimum-size floors still apply.

### Shortcuts and separators

`MenuItem::shortcut` is text at the end of the item's row, such as the keys that run its command, and `separator` makes an entry a line between groups of commands. A [MenuBar's items](menu-bar.md#compose-a-controlled-menubar) take both too:

```cpp
const std::vector<ui::MenuItem> items{
    {.key = "open", .label = "Open", .action = "asset.open", .shortcut = "Ctrl+O"},
    {.separator = true},
    {.key = "delete", .label = "Delete", .action = "asset.delete"}};
```

The shortcut, `<id>-shortcut-<key>`, is `text_muted`, or `text_disabled` in a disabled row, and is not part of the item's accessible name. It only shows the keys: the host handles them. A separator takes no input or focus, and the arrow keys skip it. It needs no key, and shows only between two commands: one at an end of the menu or beside another shows nothing, so a view or host can leave out commands without looking after the lines.

### Check and radio items

Give an item whose command turns something on and off a `checked` state, and set `radio` too on items of which one is chosen. A [MenuBar's items](menu-bar.md#compose-a-controlled-menubar) take both:

```cpp
const std::vector<ui::MenuItem> items{
    {.key = "grid", .label = "Grid", .action = "view.grid", .checked = state.grid},
    {.key = "axes", .label = "Axes", .action = "view.axes", .checked = state.axes},
    {.separator = true},
    {.key = "shaded", .label = "Shaded", .action = "view.shaded", .checked = !state.wireframe, .radio = true},
    {.key = "wireframe", .label = "Wireframe", .action = "view.wireframe", .checked = state.wireframe, .radio = true}};
```

A checked item starts with a check, and a checked radio item with a dot, in the `accent` token. While a menu holds such an item, all its rows leave 16 units for the mark, so their labels line up; its submenus decide for themselves. The host owns the state: the item requests its command like any other, and closing the menu stays the host's choice. The menu does not count the chosen radio items, so check one of each group. An item with `radio` but no `checked`, and a submenu item with either, is rejected with `menu_item_checked`.

A check item projects the role `menu_item_checkbox` and a radio item `menu_item_radio`, with the state in `selected`; any other item stays a `menu_item` without one.

## On the runtime facade

On the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) the runtime routes a menu given a close command in the trailing `MenuActions`, and a ContextMenu also an open command; register both, or the presentation is rejected with `runtime_menu`:

```cpp
ui::Menu("Asset actions", "actions", items, {.node = {.id = "actions-menu"}, .open = actions_open},
         {.close = "menu.close"});
ui::ContextMenu("Asset actions", "asset", context_position, items,
                {.node = {.id = "asset-menu"}, .open = context_open},
                {.close = "menu.close", .open = "menu.context"});
```

The close command clears the open state. The open command opens the ContextMenu at `Change::position()`, which a secondary press on the target or Shift+F10 sets; without one, such as from an agent, it has nowhere to open. The runtime focuses the first item on opening and the anchor on closing, runs the close command for Escape, `Cancel`, Tab, a press outside and an anchor that leaves while the menu is open, and leaves item activation on the ordinary command path. A Menu has no open action: its anchor's own command opens it. A host without the runtime wires the menus as below.

### In a .kumihimo view

A view writes the same menus with their items as `MenuItem` entries and the lines between them as `MenuSeparator { }`, both of which `if` and `for` can choose and repeat. `at` names a `Point` the host keeps, which the interface declares as `data`; `open` reads a bool:

```text
Button { id: actions  label: "Actions"  on activate: menu.toggle }
Menu {
    id: "actions-menu"
    label: "Asset actions"
    anchor: actions
    open: actions_open
    on close: menu.close
    MenuItem { key: rename  label: "Rename"  shortcut: "F2"  on activate: asset.rename }
    MenuItem { key: pinned  label: "Pinned"  checked: pinned  on activate: asset.pin }
    MenuSeparator { }
    MenuItem { key: delete  label: "Delete"  disabled: locked  on activate: asset.delete }
}
ContextMenu {
    id: "asset-menu"
    label: "Asset actions"
    target: asset
    at: context_at
    open: context_open
    on open: menu.context
    on close: context.close
    MenuItem { key: rename  label: "Rename"  on activate: asset.rename }
}
```

`anchor` and `target` take an element's ID, so one menu for whichever element was pressed reads the ID the host keeps in parentheses: `anchor: (cell)` with `input cell: string`. A bare `cell` is the ID `cell`; when no element has it, loading or [checking the view](../architecture/ui-model.md#implemented-kumihimo-views) warns with `element_name`. An anchor or target written in a component's body names an element its body writes. The runtime requests `on open` and `on close` without arguments; an item's command can have its own, such as `on activate: asset.open(path: item.path)`. A menu is a layer, so it cannot be the view's root, and its items hold no submenus; a [MenuBar's](menu-bar.md#in-a-kumihimo-view) do.

## Wire the host

Include [popup.hpp](../../include/kumihimo/input/popup.hpp) and retain a `MenuDispatcher` for each menu's stable ID, plus ordinary `PointerDispatcher`/`FocusDispatcher` instances.

1. Lower controlled state, resolve styles and layout, refresh pointer/focus, then refresh both menu dispatchers on every accepted view, including closed ones. Apply their optional `focus` through `FocusDispatcher`. Opening requests the first eligible item once. A surviving eligible focusable anchor receives focus on closure; otherwise use ordinary focus recovery. Apply `dismiss` to host state and publish the closed view before further routing.
2. Dispatch menus before ordinary input, passing current-snapshot focus. For this mutually exclusive pair, offer input to the context menu first, then the ordinary menu if neither consumed nor dismissed it.
3. For ContextMenu, a secondary `PointerDown` whose topmost eligible hit is inside its target returns `open_at` and `consumed`. Nonrepeating Shift+F10 with focus inside that target returns the visible target's lower-left point. Apply `open_at`, close the other menu, publish, and refresh. Neither trigger activates the underlying asset. A gamepad may open the ordinary Menu through its trigger's normal `Activate` command; no new controller event format is introduced.
4. Route inside primary press/release, logical `Navigate` and `Activate` through ordinary dispatch and command execution. Pointer hover requests the eligible menu item's focus. Up/Down follow item order, skip disabled entries and wrap; Home/End reach the first/last item; Left/Right do nothing in a single-level menu. The host translates other keyboard/gamepad input as usual.
5. After an accepted item command, close in host state, publish and refresh. A rejected command must not be presented as a completed choice. Semantic invocation uses the same item action and host closure policy.
6. Outside presses, Cancel and unmodified Escape return consumed dismissal, with eligible anchor focus. Reset/cancel ordinary pointer presses so later releases cannot click through. Tab/Shift-Tab or logical `FocusNext`/`FocusPrevious` return **unconsumed** dismissal: close, publish and refresh first, then forward that one sequential focus command in the closed view. Normalize raw Tab to the logical command once.
7. Route wheel input through `route_scroll`; store offsets and recompute layout. After keyboard/gamepad item movement, use `scroll_into_view` on changed focus and apply its updates to reveal clipped commands. Refresh after resize, scrolling, target replacement or removal.

Do not rebuild between an ordinary primary press/release pair unless intentionally cancelling it: tree replacement resets ordinary pointer state. Refresh returns new-snapshot handles; never retain an old handle across replacement. Dispatch rejects stale focus, malformed events, wrong target kinds and decreasing timestamps without advancing accepted state.

The menus are non-modal, not a general focus trap. Hosts arbitrate other overlays, external focus changes, window-focus loss and owner-free shortcuts. Menu scopes do not block unrelated semantic commands. A [MenuBar](menu-bar.md) composes these menus along the top of a window, with its own dispatcher, and only its menus can hold [submenus](menu-bar.md#submenus). Menu and ContextMenu have no submenu, typeahead, touch long-press, generalized Portal, native accessibility adapter or native/device validation in this slice.

## Check it

```powershell
cmake --build build --config Debug --target kumihimo_menu_tests --parallel 4
ctest --test-dir build -C Debug -R '^menu$' --output-on-failure --no-tests=error
```

[Owner checks](../../tests/input/menu_tests.cpp) cover placement/pixel/hit agreement, ordered focus/scroll reveal, input/semantic parity, controlled dismissal, disabled/modal eligibility, lifecycle/rejection and UI/Semantic JSON v1 plus Replay v1/v2. [Support](../reference/support-matrix.md) owns validation scope.
