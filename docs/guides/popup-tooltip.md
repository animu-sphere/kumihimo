# Popup and Tooltip

Popup and Tooltip show a theme selection and an explanation with public `kumihimo::core` APIs. The [theme fixture](../../tests/render/latest_ui/popup_tooltip.cpp) of the [latest-UI GPU regression](development.md#latest-ui-gpu-regression) scripts both; the menus and combo boxes build on Popup. [UI model](../architecture/ui-model.md#implemented-c-form-authoring), [layout](../architecture/layout.md#implemented-anchored-popups) and [input](../architecture/input.md#implemented-popup-and-tooltip-interaction) own the contracts; [support](https://github.com/animu-sphere/kumihimo/blob/cf86d0992d0f81f606b557e46ad0ddcba758eaf7/docs/reference/support-matrix.md#popup-and-tooltip-evidence--2026-11-04) owns validation limits.

## Compose beside the anchor

```cpp
namespace ui = kumihimo::authoring;
auto form = ui::Column({
    ui::ScrollView({
        ui::Button("Theme", "theme.open", {.node = {.id = "theme"}}),
        ui::Popup("theme", {
            ui::Button("Dark", "theme.dark", {.node = {.id = "dark"}}),
            ui::Button("Light", "theme.light", {.node = {.id = "light"}})
        }, {.node = {.id = "theme-popup"}, .open = popup_open}),
        ui::Tooltip("theme", "Choose the editor color theme", {.node = {.id = "theme-help"}})
    }, {.style = {.height = kumihimo::Dimension::points(72)}})
}, {.style = {.overflow = kumihimo::Overflow::clip}});
```

Declare registered host actions as usual. Popup and Tooltip are [Portals](portal.md): declare them anywhere below the root, usually right after their anchor, and inside the Dialog or other layer that holds the anchor, if one does, and they are presented outside the anchor's scroll clip, above the content. Their controls follow the anchor in Tab order and their semantic entries stay at the declaration. Give the popup and trigger stable IDs. Content keeps ordinary identities and semantic buttons/text; no menu/tooltip accessibility role or description relationship is inferred.

`PopupProps` controls `open`, preferred `side` and `gap`; node props supply sizes, styles, classes and source. A Popup carries the popup surface [look](../architecture/styling.md#implemented-widget-looks), a `surface` card inside a 1-unit `border` border with `surface_radius` corners, 4 units of padding, `text` text and a soft shadow; a Tooltip carries the same card with `control_radius` corners, 4 by 8 units of padding and the `caption` role's text. Node styles and theme and sheet rules replace them. Auto dimensions use content measurement, including width-wrapped text. Placement flips when the preferred side lacks space and the opposite has more, then shifts into the root-content/viewport boundary. Minima can exceed that boundary; use suitable limits and clip/scroll policies. Overflow defaults to clip; a tall choice list can explicitly request scroll and use the ordinary host scroll routing. `Tooltip` contains nonfocusable content and is pointer-transparent without being semantically disabled.

## Explain a control

On the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) a Tooltip needs nothing but its anchor's ID. It shows while the control is hovered, or focused by keyboard or gamepad, and [input](../architecture/input.md#implemented-popup-and-tooltip-interaction) owns the rules: one at a time, hidden by a press, Cancel, a drag or an open menu.

```cpp
ui::Button("Save", save).id("save"),
ui::Tooltip("save", "Writes the scene to disk", {.delay = 0.5f}),
ui::Button("Staff", use).id("staff"),
ui::Tooltip("staff", {ui::Text("Staff"), ui::Text("Ash wood with an iron foot.")}),
```

A `delay` runs on the runtime's clock, so keep calling `advance` while `transitioning()` is true. A `TooltipProps::open` value takes the decision back: the runtime then leaves the Tooltip alone, as for a coach mark or for a host that keeps its own dispatcher. The text is not part of the anchor's semantics: a control still needs a label that names it.

### In a .kumihimo view

```text
Button { id: save  label: "Save"  on activate: file.save }
Tooltip { anchor: save  text: "Writes the scene to disk"  delay: 0.5 }
for item in items {
    Tooltip {
        key: item.slot
        anchor: "slot-" + item.slot
        Text { text: item.name }
        Text { text: item.about }
    }
}
```

`anchor` takes an ID as a [menu's does](menu-context.md#in-a-kumihimo-view): `(name)` reads one from the interface. `distance` is the C++ `gap` to the anchor, since `gap` spaces the children of any element. The [pack](../integrations/game-ui.md#pack) of the game UI describes its items this way.

## Wire the host

A host without the runtime facade routes both itself:

1. Retain `PopupDispatcher("theme-popup")`, `TooltipDispatcher("theme")`, ordinary pointer/focus dispatchers and controlled application values.
2. Resolve a coherent tree/styles/layout view. Refresh pointer and focus, then refresh Popup; apply its optional focus target through `FocusDispatcher`. Refresh Tooltip with that current focus and publish its `visible` value, typically gated off while the Popup is open.
3. Before ordinary event routing, dispatch Popup. Apply `dismiss` to the controlled open value. On `consumed`, do not route the event again and reset/cancel ordinary pointer presses to prevent click-through on release.
4. Route inside pointer events and keyboard/gamepad navigation/activation through existing dispatchers, action resolution and command execution. An open command changes only host state; a selection command updates the selected value and closes the Popup.
5. Dispatch Tooltip with normalized pointer events and current focus; refresh after focus changes. Help appears immediately on hover or focus. Cancel/Escape and presses suppress it until both hover and focus leave. Delay timers belong to such a host; `TooltipProps::delay` is the runtime facade's.
6. Recompose and refresh after accepted updates, scroll offsets or viewport changes. A hidden, unmounted or fully clipped anchor removes popup geometry; honor Popup's dismissal request. Focus recovers only to a surviving eligible trigger.

Ordinary pointer dispatch cancels presses when a new `UiTree` identity replaces its snapshot. The scripted example stages transient hover/help changes across a press/release pair rather than rebuilding between them; a native host must preserve its own accepted press/capture policy or intentionally cancel on replacement. Do not retain runtime handles across tree replacement: use stable IDs or each dispatcher's recovery result.

Refresh closed views too, so selection, external closure and reopening have distinct transitions. Tooltip is noninteractive and does not consume Cancel itself; the host arbitrates overlapping transient UI. Popup is non-modal: Tab/directional movement uses ordinary global focus candidates, with no trap or newly introduced focus scope.

## Check it

```powershell
cmake --build build --config Debug --target kumihimo_popup_tests --parallel 4
ctest --test-dir build -C Debug -R '^popup$' --output-on-failure --no-tests=error
```

The fixture checks pointer selection, keyboard opening, gamepad navigation/selection/Cancel, outside-click consumption, scroll/resize placement and anchor removal. The owner fixture additionally checks four sides, flip/shift, CPU background pixels against hit order, Tooltip transparency, suppression, stale input and serialized property validation.

The runtime's own routing is checked in the [runtime tests](../../tests/ui/runtime_tests.cpp). No native window/device, real-font capture, modal, accessibility description relationship or controller-specific replay event format is included. Dedicated [Menu/ContextMenu compositions](menu-context.md) add menu roles, ordered navigation and context triggers separately; ordinary Popup buttons do not acquire that policy implicitly.
