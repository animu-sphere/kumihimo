# MenuBar

`authoring::MenuBar` is the row of menus along the top of a desktop application window, such as Edit, View and Help. Each trigger opens a command [Menu](menu-context.md) below it, and a menu can hold submenu items that open further menus beside them, such as View > Panels. People open a menu with a click, or press F10 and use the arrow keys; once one menu is open, hovering or pressing Left/Right moves to the next one. The [Inspector](inspector-hierarchy.md#menu-bar) puts one at the top of its window.

Use a [Menu](menu-context.md) for one menu opened from an ordinary button, and a [Toolbar](tabs-toolbar.md) for controls that act at once.

## Compose a controlled MenuBar

```cpp
namespace ui = kumihimo::authoring;
std::vector<ui::MenuBarMenu> menus{
    {"edit", "Edit", "menubar.edit", {{"undo", "Undo", "edit.undo"}, {"redo", "Redo", "edit.redo"}}},
    {"view", "View", "menubar.view",
     {{"panels", "Panels", "submenu.panels", false, {{"tree", "Tree", "panel.tree"}, {"log", "Log", "panel.log"}}},
      {"reset", "Reset layout", "view.reset"}}},
    {"help", "Help", "menubar.help", {{"about", "About", "help.about"}}}};
auto bar = ui::MenuBar("Application menu", std::move(menus),
                       {.node = {.id = "menubar"},
                        .menu = {.classes = {"popup"}},
                        .open = state.open_menu,           // std::optional<std::string>
                        .submenus = state.open_submenus}); // std::vector<std::string>, outermost first
std::vector<ui::Element> root{std::move(bar.bar) /* first, along the top */, /* ordinary content */};
for (auto& menu : bar.menus) root.push_back(std::move(menu)); // Directly under the root, after ordinary content.
auto window = ui::Column(std::move(root));
```

`MenuBar(label, menus, props)` returns `MenuBarParts{bar, menus}`. Compose `bar` where the bar belongs, usually first in the window, and every entry of `menus` anywhere below the root, usually right after `bar`, like any [Popup](popup-tooltip.md). Each `MenuBarMenu` has:

- `key`: unique and nonempty within the bar; it forms the generated IDs.
- `label`: the trigger's text, which also names the menu.
- `action`: the trigger's activate command. The host opens this menu, closing any other popup, or closes it while it is open.
- `items`: the menu's `MenuBarItem` rows, each `{key, label, action, disabled, items, arguments, icon, shortcut, separator}`. A row without `items` is a command, like a `MenuItem`; a row with `items` is a [submenu item](#submenus). `shortcut` and `separator` are [a MenuItem's](menu-context.md#shortcuts-and-separators); a submenu item shows no shortcut. Keys are unique within each menu. Register every action, including disabled ones, and project command eligibility into each item as for a Menu.
- `disabled`: disables the trigger and every item.

`MenuBarProps` holds the bar's node props, `trigger` props (classes, styles and source applied to every trigger; their IDs are generated), `menu` props (the same for every menu and submenu popup), the `open` key, which names the open menu or is `std::nullopt` while every menu is closed, the `submenus` path of open submenu item keys, and the `open_style` of the open menu's trigger, an instance style after the trigger's generated layout that is empty by default. Each trigger carries a [look](../architecture/styling.md#implemented-widget-looks) that fills it with `control_hover` on hover and while its menu is open, `control_pressed` while pressed, turns its label `text_disabled` while disabled and draws the focus ring; `open_style`, theme and sheet rules replace it.

The MenuBar requires a stable nonempty `node.id`, a nonempty label and at least one menu. Keys must be unique and nonempty, every menu needs a label, an action and at least one command, `open` must name an enabled menu, and `submenus` must follow enabled submenu items from the open menu down (`menu_bar_submenu`). Submenus nest at most 8 levels (`menu_bar_depth`). The trigger and menu IDs are generated and cannot be set. Invalid input returns `menu_bar_*` diagnostics through `Session::lower`, and the commands keep the Menu diagnostics.

The bar is a Row with centered alignment unless `node.style` sets it. Each trigger has 4/10-unit padding, a 4-unit corner radius and centered content unless `trigger.style` sets them. Each menu is a scrolling Menu 2 units below its trigger and at least as wide through `popup_match_width`, following the ordinary Popup side and flip rules. Generated IDs:

| ID | Part |
| --- | --- |
| `<id>` | The bar, projected as a `menu_bar` |
| `<id>-title` | The display-none label Text naming the bar |
| `<id>-<key>` | The menu's trigger, a button with `expanded`, holding its label Text |
| `<id>-<key>-menu` | The menu's anchored Popup, projected as a `menu` |
| `<id>-<key>-menu-title` | The display-none Text naming the menu with the trigger's label |
| `<id>-<key>-menu-item-<item>` | A `menu_item` row, or a `menu_item_checkbox` or `menu_item_radio` for a [check or radio item](menu-context.md#check-and-radio-items), with its `<id>-<key>-menu-label-<item>` Text |
| `<menu>-shortcut-<item>` | The muted Text ending the row of an item with a `shortcut` |
| `<menu>-arrow-<item>` | The `>` Text ending a submenu item's row in the menu `<menu>` |
| `<menu>-item-<item>-menu` | The submenu of item `<item>` of the menu `<menu>`, projected as a `menu`, with `-title` and `-item-<key>` parts like a bar menu |

## Submenus

A `MenuBarItem` with nested `items` is a submenu item. Its row is an ordinary `menu_item` whose `expanded` is its submenu's open state; its label grows so the `<menu>-arrow-<item>` chevron icon, pointing right, ends the row. Its submenu is another Menu, named by the item's label and composed in `MenuBarParts::menus` after the menu that holds it, so `menus` lists each bar menu followed by its submenus, depth first. A submenu opens beside its item: level with the item's top and against its right edge, on its left when the right has too little room and the left has more, and otherwise shifted inside the window. A disabled submenu item disables its submenu.

The host owns the path of open submenus as `MenuBarProps::submenus`: for View > Panels > Docked it is `{"panels", "docked"}`. A submenu item's action opens its submenu, closing any other submenu at its level and every deeper one, and closes it, with every deeper one, while it is open. Opening another bar menu clears the path, and an accepted command closes every menu. In the example above, `submenu.panels` sets `open_submenus` to `{"panels"}`, or clears it when it already is. If such an action runs while its menu is closed, for example from a command palette or an agent, open that menu too.

## Semantics and document vocabulary

The bar projects the additive `menu_bar` role, named by its title, without an action. Each trigger is a disclosure button: named by its label, with `expanded` as its menu's open state and, while enabled, one `activate` action. An open menu projects the ordinary `menu` and `menu_item` roles under the root; closed menus are display-none and have no entries. A submenu item is a `menu_item` that also carries `expanded`, with its one `activate` action, and an open submenu is another root-level `menu`. No controls or owns relationship is introduced.

In UI JSON v1, Box-only `collection_role` adds `menu_bar`. Its direct children are noninteractive Text or triggers: Boxes without a collection role that have an activate action and `expanded`, reported as `menu_bar_child`. The bar itself takes no action (`collection_action`), and no collection role may appear inside it (`toolbar_child`). A `menu_item` may carry `expanded`, and a Menu may anchor to such an item of a menu popup earlier among the root's children; every other anchor into a popup is still rejected as `popup_anchor`. Semantic JSON v1 accepts `expanded` on a `menu_item`. The role is serialized like every [semantic role](../architecture/semantics.md#implemented-prototype-projection). Older readers reject it; existing documents keep their encoding.

## On the runtime facade

On the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) the runtime routes every MenuBar for you, before any other popup. Make each trigger's command open its menu, closing any other and every submenu, or close it while it is open, and each submenu item's command open or close its submenu, as below; the runtime closes the open menu by requesting its trigger's command. A window can have several MenuBars, such as one over a viewport: F10 enters the first in document order that has an enabled trigger, whatever their IDs, and from any of them, or its open menu, returns to the control focused before. A host without the runtime wires it as follows.

## In a .kumihimo view

A view writes the bar with its menus inside it and does not place the popups: they compose right after the bar. `open` reads the open menu's key from a string, empty while every menu is closed, and `submenus` names a list of strings with the open path:

```text
view Window {
    input open_menu: string
    input open_submenus: list<string>
    input recent: list<string>
    input can_undo: bool
    command menu.file
    command menu.edit
    command menu.recent
    command stage.open(path: string)
    command stage.reload
    command edit.undo
    Column {
        MenuBar {
            id: menus
            label: "Application menu"
            open: open_menu
            submenus: open_submenus
            MenuBarMenu {
                key: file
                label: "File"
                on activate: menu.file
                MenuItem {
                    key: recent
                    label: "Open Recent"
                    on activate: menu.recent
                    for path in recent { MenuItem { key: path  label: path  on activate: stage.open(path: path) } }
                }
                MenuSeparator { }
                MenuItem { key: reload  label: "Reload"  shortcut: "Ctrl+R"  on activate: stage.reload }
            }
            MenuBarMenu {
                key: edit
                label: "Edit"
                on activate: menu.edit
                MenuItem { key: undo  label: "Undo"  disabled: !can_undo  on activate: edit.undo }
            }
        }
    }
}
```

The commands are the C++ form's: `menu.file` opens its menu or closes it while it is open, `menu.recent` does the same with its submenu, and an item's command also closes the menu. A `MenuBarMenu`'s command takes no arguments. A `MenuItem` whose `if` and `for` leave its submenu empty, such as a list of recent files at first, is disabled. The bar needs a container beside which its menus go, so it cannot be the view's root. A `MenuItem` with [`checked`, and `radio`](menu-context.md#check-and-radio-items), such as `MenuItem { key: grid  label: "Grid"  checked: grid_shown  on activate: view.grid }`, shows its state. A style's `trigger`, `trigger_label`, `menu`, `item`, `check`, `icon`, `label`, `shortcut`, `marker` and `separator` [parts](../architecture/styling.md#implemented-widget-parts) restyle it, as rules for the classes of the bar do in C++.

## Wire input

Include [popup.hpp](../../include/kumihimo/input/popup.hpp) and retain a `MenuBarDispatcher` constructed with the bar's ID, together with the ordinary `PointerDispatcher` and `FocusDispatcher`.

1. Refresh the dispatcher on every accepted view, including closed ones and views without the bar, and apply its `focus`. Opening a menu, or switching to another, focuses the menu's first enabled command. A submenu opened from the keyboard focuses its first enabled command, and one closed from the keyboard focuses its item; submenus the pointer opens or closes leave focus where hovering put it. A `dismiss` from refresh means the open menu's trigger or an open submenu's item became ineligible, a Modal covered it or the bar disappeared: close every menu in host state and publish.
2. Dispatch it before ordinary pointer and focus input and before other popups, passing current-snapshot focus. Keep at most one popup open. The dispatcher remembers the last focused control outside every bar and its own menus that has an author ID: its origin.
3. Triggers move like [Toolbar](tabs-toolbar.md) controls: the bar is one Tab stop, entered at its first enabled trigger, and Left/Right move between triggers, wrapping, with Home/End reaching the first and last. Enter, Space, `Activate` and a click request the trigger's ordinary command.
4. While every menu is closed, nonrepeating unmodified F10 returns the first enabled trigger's `focus` and `consumed`, or the origin's focus when focus is already in the bar. On a focused trigger, Down (key or `Navigate`) returns `open` and the trigger's `action`: run the action, which opens the menu. Escape and `Cancel` on a trigger return the origin's focus. With several bars, each dispatcher answers F10: apply only the answer that dismisses, else the one of the bar with the focus, else the first consumed one in document order.
5. While a menu is open, Left/Right (keys or `Navigate`) with focus in the bar or the open menus return the previous or next enabled menu as `open` with its trigger's `action`, wrapping; run it to switch. Hovering another enabled trigger, or a primary press on it, does the same; hovering a command requests its focus. Up/Down, Home/End and command activation stay on the ordinary [Menu](menu-context.md#wire-the-host) path.
6. Submenus return an `action` without `open`: the submenu item's action, which opens or closes its submenu. Run it like a trigger's. On a focused submenu item, Right and `Activate` open its submenu, or focus its first command while it is open; Left in a submenu closes it; Escape and `Cancel` close the innermost submenu before the menu. Right on a command inside a submenu still moves to the next bar menu. Hovering a submenu item shows its submenu; hovering another row, enabled or not, closes the submenu open at that row's level, and hovering a submenu item whose submenu is open closes the ones below it. A primary press on a submenu item opens its submenu, or keeps it open, and is consumed. Up/Down and Home/End beside an open submenu return its closing action **unconsumed**: run it, then route the movement.
7. After an accepted command, including one in a submenu, close the menu in host state, publish and refresh: focus returns to the origin, or to the trigger when the origin is gone. A rejected command must not close the menu.
8. With no submenu open, Escape and `Cancel` return consumed dismissal with the trigger's focus, so a second Escape leaves the bar. A press on the open trigger, a press outside the bar and the open menus, and F10 return consumed dismissal with the origin's focus; reset ordinary pointer presses so later releases cannot click through. Tab/Shift-Tab, `FocusNext` and `FocusPrevious` return **unconsumed** dismissal with the trigger's focus: close, publish and refresh first, then forward the one sequential command, which leaves the bar.

A Windows host receives F10 as `WM_SYSKEYDOWN`; translate it to `KeyDown{Key::f10}` without passing it to `DefWindowProc`, which would enter the system menu loop. Dispatch rejects stale focus handles, decreasing timestamps and IDs that name something other than a MenuBar.

## Build and check

```powershell
cmake --build build --config Debug --target kumihimo_menu_bar_tests kumihimo_inspector_hierarchy
ctest --test-dir build -C Debug -R '^(menu_bar|inspector_hierarchy\..+)$' --output-on-failure --no-tests=error
```

The [owner fixture](../../tests/input/menu_bar_tests.cpp) covers semantics of the bar, triggers and open menu, UI/Semantic JSON, inspection targets and invariants, Replay v1/v2 trigger movement and activation, trigger order, menu placement and width, the open style, paint and hit order, Toolbar-like trigger focus, F10 entry and exit, opening with Down, switching by Left/Right, hover and press, hover focus on commands, every dismissal and its focus, host closure returning to the origin or the trigger, Modal and removal dismissal, rejection of stale focus and out-of-order events, and authoring and document diagnostics. For submenus it covers the expanded item projection and its documents, placement beside the item and inside a narrow window, the arrow, topmost hits, opening, entering and closing from the keyboard at two levels, opening, closing and focus by hovering, presses, closing before vertical movement, closure to the origin, Tab, Modal and disabled-item dismissal, and path, depth and binding diagnostics. Shortcuts line up outside the names and follow a disabled row, and separators show only between commands, take no pointer input or focus and are skipped by the arrows.

A hover delay or a pointer path that keeps a submenu open while the pointer crosses other rows toward it, submenus in a [Menu](menu-context.md) or ContextMenu, access keys (Alt+letter) and their underlines, Alt alone entering the bar, opening on press rather than release, a native platform menu, native accessibility and physical-input validation are not included. [Support](../reference/support-matrix.md) owns validation scope.
