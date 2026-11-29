# MenuBar

`authoring::MenuBar` is the row of menus along the top of a desktop application window, such as Edit, View and Help. Each trigger opens a single-level command [Menu](menu-context.md) below it. People open a menu with a click, or press F10 and use the arrow keys; once one menu is open, hovering or pressing Left/Right moves to the next one. The [Inspector](inspector-hierarchy.md#menu-bar) puts one at the top of its window.

Use a [Menu](menu-context.md) for one menu opened from an ordinary button, and a [Toolbar](tabs-toolbar.md) for controls that act at once.

## Compose a controlled MenuBar

```cpp
namespace ui = tessera::authoring;
std::vector<ui::MenuBarMenu> menus{
    {"edit", "Edit", "menubar.edit", {{"undo", "Undo", "edit.undo"}, {"redo", "Redo", "edit.redo"}}},
    {"view", "View", "menubar.view", {{"reset", "Reset layout", "view.reset"}}},
    {"help", "Help", "menubar.help", {{"about", "About", "help.about"}}}};
auto bar = ui::MenuBar("Application menu", std::move(menus),
                       {.node = {.id = "menubar"}, .menu = {.classes = {"popup"}}, .open = state.open_menu});
std::vector<ui::Element> root{std::move(bar.bar) /* first, along the top */, /* ordinary content */};
for (auto& menu : bar.menus) root.push_back(std::move(menu)); // Directly under the root, after ordinary content.
auto window = ui::Column(std::move(root));
```

`MenuBar(label, menus, props)` returns `MenuBarParts{bar, menus}`. Compose `bar` where the bar belongs, usually first in the window, and every entry of `menus` as a direct root child after ordinary content, like any [Popup](popup-tooltip.md). Each `MenuBarMenu` has:

- `key`: unique and nonempty within the bar; it forms the generated IDs.
- `label`: the trigger's text, which also names the menu.
- `action`: the trigger's activate command. The host opens this menu, closing any other popup, or closes it while it is open.
- `items`: the menu's commands, with the `{key, label, action, disabled}` description of `MenuItem`. Register every command, including disabled ones, and project command eligibility into each item as for a Menu.
- `disabled`: disables the trigger and every item.

`MenuBarProps` holds the bar's node props, `trigger` props (classes, styles and source applied to every trigger; their IDs are generated), `menu` props (the same for every menu popup), the `open` key, which names the open menu or is `std::nullopt` while every menu is closed, and the `open_style` of the open menu's trigger (a light blue fill after the trigger's generated layout; pass `{}` to style it from a sheet).

The MenuBar requires a stable nonempty `node.id`, a nonempty label and at least one menu. Keys must be unique and nonempty, every menu needs a label, an action and at least one command, and `open` must name an enabled menu. The trigger and menu IDs are generated and cannot be set. Invalid input returns `menu_bar_*` diagnostics through `Session::lower`, and the commands keep the Menu diagnostics.

The bar is a Row with centered alignment unless `node.style` sets it. Each trigger has 4/10-unit padding, a 4-unit corner radius and centered content unless `trigger.style` sets them. Each menu is a scrolling Menu 2 units below its trigger and at least as wide through `popup_match_width`, following the ordinary Popup side and flip rules. Generated IDs:

| ID | Part |
| --- | --- |
| `<id>` | The bar, projected as a `menu_bar` |
| `<id>-title` | The display-none label Text naming the bar |
| `<id>-<key>` | The menu's trigger, a button with `expanded`, holding its label Text |
| `<id>-<key>-menu` | The menu's anchored Popup, projected as a `menu` |
| `<id>-<key>-menu-title` | The display-none Text naming the menu with the trigger's label |
| `<id>-<key>-menu-item-<item>` | A `menu_item` row with its `<id>-<key>-menu-label-<item>` Text |

## Semantics and document vocabulary

The bar projects the additive `menu_bar` role, named by its title, without an action. Each trigger is a disclosure button: named by its label, with `expanded` as its menu's open state and, while enabled, one `activate` action. An open menu projects the ordinary `menu` and `menu_item` roles under the root; closed menus are display-none and have no entries. No controls or owns relationship is introduced.

In UI JSON v1, Box-only `collection_role` adds `menu_bar`. Its direct children are noninteractive Text or triggers: Boxes without a collection role that have an activate action and `expanded`, reported as `menu_bar_child`. The bar itself takes no action (`collection_action`), and no collection role may appear inside it (`toolbar_child`). The `menu_bar` role round trips in Semantic JSON v1, Replay v1/v2, snapshot bundles and inspection/invariant targets. Older readers reject it; existing documents keep their encoding.

## Wire input

Include [popup.hpp](../../include/tessera/input/popup.hpp) and retain a `MenuBarDispatcher` constructed with the bar's ID, together with the ordinary `PointerDispatcher` and `FocusDispatcher`.

1. Refresh the dispatcher on every accepted view, including closed ones and views without the bar, and apply its `focus`. Opening a menu, or switching to another, focuses the menu's first enabled command. A `dismiss` from refresh means the open menu's trigger became ineligible, a Modal covered it or the bar disappeared: close it in host state and publish.
2. Dispatch it before ordinary pointer and focus input and before other popups, passing current-snapshot focus. Keep at most one popup open. The dispatcher remembers the last focused control outside the bar and its menus that has an author ID: its origin.
3. Triggers move like [Toolbar](tabs-toolbar.md) controls: the bar is one Tab stop, entered at its first enabled trigger, and Left/Right move between triggers, wrapping, with Home/End reaching the first and last. Enter, Space, `Activate` and a click request the trigger's ordinary command.
4. While every menu is closed, nonrepeating unmodified F10 returns the first enabled trigger's `focus` and `consumed`, or the origin's focus when focus is already in the bar. On a focused trigger, Down (key or `Navigate`) returns `open` and the trigger's `action`: run the action, which opens the menu. Escape and `Cancel` on a trigger return the origin's focus.
5. While a menu is open, Left/Right (keys or `Navigate`) with focus in the bar or the menu return the previous or next enabled menu as `open` with its trigger's `action`, wrapping; run it to switch. Hovering another enabled trigger, or a primary press on it, does the same; hovering a command requests its focus. Up/Down, Home/End and command activation stay on the ordinary [Menu](menu-context.md#wire-the-host) path.
6. After an accepted command, close the menu in host state, publish and refresh: focus returns to the origin, or to the trigger when the origin is gone. A rejected command must not close the menu.
7. Escape and `Cancel` return consumed dismissal with the trigger's focus, so a second Escape leaves the bar. A press on the open trigger, a press outside the bar and the menu, and F10 return consumed dismissal with the origin's focus; reset ordinary pointer presses so later releases cannot click through. Tab/Shift-Tab, `FocusNext` and `FocusPrevious` return **unconsumed** dismissal with the trigger's focus: close, publish and refresh first, then forward the one sequential command, which leaves the bar.

A Windows host receives F10 as `WM_SYSKEYDOWN`; translate it to `KeyDown{Key::f10}` without passing it to `DefWindowProc`, which would enter the system menu loop. Dispatch rejects stale focus handles, decreasing timestamps and IDs that name something other than a MenuBar.

## Build and check

```powershell
cmake --build build --config Debug --target tessera_menu_bar_tests tessera_inspector_hierarchy
ctest --test-dir build -C Debug -R '^(menu_bar|inspector_hierarchy)$' --output-on-failure --no-tests=error
```

The [owner fixture](../../tests/input/menu_bar_tests.cpp) covers semantics of the bar, triggers and open menu, UI/Semantic JSON, inspection targets and invariants, Replay v1/v2 trigger movement and activation, trigger order, menu placement and width, the open style, paint and hit order, Toolbar-like trigger focus, F10 entry and exit, opening with Down, switching by Left/Right, hover and press, hover focus on commands, every dismissal and its focus, host closure returning to the origin or the trigger, Modal and removal dismissal, rejection of stale focus and out-of-order events, and authoring and document diagnostics.

Submenus, check and radio items, separators, shortcut text, access keys (Alt+letter) and their underlines, Alt alone entering the bar, opening on press rather than release, a native platform menu, native accessibility and physical-input validation are not included. [Support](../reference/support-matrix.md) owns validation scope.
