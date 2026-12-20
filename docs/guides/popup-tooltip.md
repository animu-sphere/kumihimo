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
        ui::Tooltip("theme", "Choose the editor color theme",
            {.node = {.id = "theme-help"}, .open = tooltip_visible})
    }, {.style = {.height = kumihimo::Dimension::points(72)}})
}, {.style = {.overflow = kumihimo::Overflow::clip}});
```

Declare registered host actions as usual. Popup and Tooltip are [Portals](portal.md): declare them anywhere below the root, usually right after their anchor, and they are presented outside the anchor's scroll clip, above the content. Their controls follow the anchor in Tab order and their semantic entries stay at the declaration. Give the popup and trigger stable IDs. Content keeps ordinary identities and semantic buttons/text; no menu/tooltip accessibility role or description relationship is inferred.

`PopupProps` controls `open`, preferred `side` and `gap`; node props supply sizes, styles, classes and source. A Popup carries the popup surface [look](../architecture/styling.md#implemented-widget-looks), a `surface` card inside a 1-unit `border` border with `surface_radius` corners, 4 units of padding, `text` text and a soft shadow; a Tooltip carries the same card with `control_radius` corners, 4 by 8 units of padding and the `caption` role's text. Node styles and theme and sheet rules replace them. Auto dimensions use content measurement, including width-wrapped text. Placement flips when the preferred side lacks space and the opposite has more, then shifts into the root-content/viewport boundary. Minima can exceed that boundary; use suitable limits and clip/scroll policies. Overflow defaults to clip; a tall choice list can explicitly request scroll and use the ordinary host scroll routing. `Tooltip` contains nonfocusable text and is pointer-transparent without being semantically disabled.

## Wire the host

1. Retain `PopupDispatcher("theme-popup")`, `TooltipDispatcher("theme")`, ordinary pointer/focus dispatchers and controlled application values.
2. Resolve a coherent tree/styles/layout view. Refresh pointer and focus, then refresh Popup; apply its optional focus target through `FocusDispatcher`. Refresh Tooltip with that current focus and publish its `visible` value, typically gated off while the Popup is open.
3. Before ordinary event routing, dispatch Popup. Apply `dismiss` to the controlled open value. On `consumed`, do not route the event again and reset/cancel ordinary pointer presses to prevent click-through on release.
4. Route inside pointer events and keyboard/gamepad navigation/activation through existing dispatchers, action resolution and command execution. An open command changes only host state; a selection command updates the selected value and closes the Popup.
5. Dispatch Tooltip with normalized pointer events and current focus; refresh after focus changes. Help appears immediately on hover or focus. Cancel/Escape and presses suppress it until both hover and focus leave. Optional delay timers belong to the host.
6. Recompose and refresh after accepted updates, scroll offsets or viewport changes. A hidden, unmounted or fully clipped anchor removes popup geometry; honor Popup's dismissal request. Focus recovers only to a surviving eligible trigger.

Ordinary pointer dispatch cancels presses when a new `UiTree` identity replaces its snapshot. The scripted example stages transient hover/help changes across a press/release pair rather than rebuilding between them; a native host must preserve its own accepted press/capture policy or intentionally cancel on replacement. Do not retain runtime handles across tree replacement: use stable IDs or each dispatcher's recovery result.

Refresh closed views too, so selection, external closure and reopening have distinct transitions. Tooltip is noninteractive and does not consume Cancel itself; the host arbitrates overlapping transient UI. Popup is non-modal: Tab/directional movement uses ordinary global focus candidates, with no trap or newly introduced focus scope.

## Check it

```powershell
cmake --build build --config Debug --target kumihimo_popup_tests --parallel 4
ctest --test-dir build -C Debug -R '^popup$' --output-on-failure --no-tests=error
```

The fixture checks pointer selection, keyboard opening, gamepad navigation/selection/Cancel, outside-click consumption, scroll/resize placement and anchor removal. The owner fixture additionally checks four sides, flip/shift, CPU background pixels against hit order, Tooltip transparency, suppression, stale input and serialized property validation.

No native window/device, real-font capture, automatic Tooltip timer, modal, popup anchoring inside another layer or controller-specific replay event format is included. Dedicated [Menu/ContextMenu compositions](menu-context.md) add menu roles, ordered navigation and context triggers separately; ordinary Popup buttons do not acquire that policy implicitly.
