# Modal and Dialog

Modal and Dialog confirm a destructive operation with public `kumihimo::core` APIs. The [settings-reset fixture](../../tests/render/latest_ui/modal_dialog.cpp) of the [latest-UI GPU regression](development.md#latest-ui-gpu-regression) scripts that operation, the [game UI](../integrations/game-ui.md#reference-application) uses Dialogs for its menus, and the [command palette](command-palette.md) builds on Modal. [Authoring](../architecture/ui-model.md#implemented-c-form-authoring), [layout](../architecture/layout.md#implemented-modal-placement), [input](../architecture/input.md#implemented-modal-interaction) and [semantics](../architecture/semantics.md#implemented-prototype-projection) own the contracts.

## Compose a controlled confirmation

```cpp
namespace ui = kumihimo::authoring;
auto form = ui::Column({
    ui::Button("Reset settings...", "settings.open_reset",
        {.node = {.id = "reset"}}),
    ui::Dialog("Reset settings?", {
        ui::Text("Restore defaults?"),
        ui::Button("Cancel", "settings.cancel_reset",
            {.node = {.id = "cancel"}}),
        ui::Button("Reset", "settings.confirm_reset",
            {.node = {.id = "confirm"}})
    }, {.node = {.id = "reset-dialog"}, .open = reset_open})
});
```

Register the three ordinary host actions. Open only changes `reset_open`; Cancel closes without changing settings; confirmation resets settings and closes through the ordinary command registry/executor. Put safe Cancel first so opening chooses it.

Compose a Modal or Dialog anywhere below the root, such as beside the button that opens it. It is a [Portal](portal.md) presented above the content and every other layer, wherever it is declared, except a Modal that [stacks](#stack-a-confirmation) above it; a Portal or Popup declared inside it is presented above it and stays in its scope. Give it a stable ID. `Dialog` generates `<id>-panel`, which carries the panel [look](../architecture/styling.md#implemented-widget-looks) (a `surface` card inside a 1-unit `border` border with `surface_radius` corners, `surface_padding`, `gap` between its children, `text` text and a soft shadow), and `<id>-title`, in the `heading` role's size and weight, labels its semantic `dialog` entry with that title and accepts ordinary children. `DialogProps::panel` supplies panel styles/classes/source and optionally a replacement panel ID. Default content is centered, maximum width 360 and scrollable; normal theme/instance styles can change appearance. `Modal(children, ModalProps)` exposes the same full-boundary layer for custom content, without a generated panel/title. Give custom dialogs an appropriate `labelled_by` relationship through the document vocabulary when needed.

Both use controlled `open` (default false). The layer forces Stack/none display and clip overflow, with a default translucent black backdrop. Its border box fills the root-content/viewport intersection rather than using its own dimensions or margins. Its padding controls the content area. Automatic direct-child dimensions fit that area subject to their own minima and border/padding; explicit dimensions or impossible minima may overflow and are clipped. No automatic child scaling occurs.

## On the runtime facade

On the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) the runtime routes a Modal or Dialog given a close command; register it, or the presentation is rejected with `runtime_modal`:

```cpp
ui::Dialog("Reset settings?", std::move(content),
           {.node = {.id = "reset-dialog"}, .open = reset_open.read(), .close = "settings.cancel_reset"});
```

The close command clears the open state, and the safe button can request the same one. The runtime then:

- focuses the first control when the dialog opens, or the one the opening change names with `Change::focus`, and keeps focus, presses and the wheel inside it;
- requests the close command for Escape and `Cancel`, with `Change::control()` naming the dialog, after any drag inside the dialog that Escape ends first. What was typed into a focused input that [applies when focus leaves](text-number-input.md#apply-when-focus-leaves) is taken back before. A press on the backdrop closes nothing;
- keeps the dialog open while that command is disabled, such as during a save;
- returns focus to the control focused when it opened, whether the dialog stays composed with `open` false or is composed only while open;
- requests the close command when the dialog's owner is hidden or disabled while it is open.

A dialog without a close command is presented and blocks its background all the same, but Escape and `Cancel` do nothing and focus does not return to the opener. A host without the runtime wires it as below.

### In a `.kumihimo` view

A view writes the same Dialog with its close command as `on close`:

```text
style Menu {
    part panel { width: 320 }
}

view Game {
    input paused: bool
    command game.resume

    Stack {
        id: game
        if paused {
            Dialog {
                id: pause
                style: Menu
                title: "Paused"
                open: true
                on close: game.resume
                Button { id: resume  label: "Resume"  on activate: game.resume }
            }
        }
    }
}
```

`id`, `title`, `open` and `on close` are required. `open` reads a bool, so `open: paused` without the `if` keeps the dialog composed while closed. The command is requested without arguments. The Dialog's own style and layout properties apply to the layer and its backdrop; a style's `part panel` and `part title` blocks style the card, whose maximum width is 360 unless the panel part gives another. Its place in the center and its scrolling are fixed in a view; `DialogProps::panel` changes them in C++. A Dialog cannot be the view's root.

### Stack a confirmation

A dialog may open above another, such as "Quit to title?" above a pause menu. Declare it after the menu, or inside it:

```cpp
root.push_back(ui::Dialog("Paused", std::move(menu),
                          {.node = {.id = "pause"}, .open = paused.read(), .close = "game.resume"}));
root.push_back(ui::Dialog("Quit to title?", std::move(answers),
                          {.node = {.id = "confirm"}, .open = asking.read(), .close = "game.stay"}));
```

The order in the tree decides which is on top, not the order they open in. Only the top one takes input, so each `Cancel` closes one dialog and returns focus to the control that opened it. A command that clears both states closes both, and focus returns to what opened the first. Close the upper dialog before or together with the lower one. Each backdrop darkens what is below it; give the upper one a transparent `background` to avoid that.

## Wire the host

1. Retain `ModalDispatcher("reset-dialog")`, `FocusDispatcher`, `PointerDispatcher` and controlled application state.
2. Resolve a coherent accepted tree/styles/layout view. Refresh pointer and focus, then call `modal.refresh(hit, focused)` on **closed views too**, including after pointer/programmatic focus changes. This remembers the opener's stable author ID before opening.
3. Apply returned `focus` with `FocusDispatcher::focus` in that snapshot. Opening focuses the first eligible dialog control; compatible replacements preserve focus. With no controls, ordinary focus recovery clears focus. Tab/Shift-Tab wrap within the Modal; directional gamepad navigation cannot select background controls.
4. On `reset_pointer`, reset/cancel ordinary pointer presses. Dispatch Modal before ordinary input. On `consumed`, do not route the event again. `dismiss` requests controlled closure; publish the closed view and refresh before applying the returned opener focus. Cancel/unmodified Escape closes; backdrop clicks do **not** close or confirm.
5. Route inside pointer events and normalized keyboard/gamepad commands through existing dispatchers, action resolution and command execution. Shared eligibility blocks background hits, focus, wheel bubbling and semantic actions. `active` lets the host arbitrate global shortcuts, world input and other transient UI; core cannot suppress host commands that bypass UI owners.
6. Route panel wheel input through `route_scroll`; store its offsets under a stable panel ID and project them into `LayoutInput::scroll_offsets`. Reveal changed focus through `scroll_into_view`. Recompute before paint and hit testing; keep unchanged focus from undoing intentional wheel scrolling.
7. Recompose/refresh on closure, resize, eligibility changes or unmount. An unavailable open owner requests dismissal. Restore only a surviving eligible opener; otherwise retain ordinary focus recovery. Do not retain node handles across replacement.

The example preserves its accepted press snapshot until release; replacing a `UiTree` intentionally cancels ordinary pointer presses. Opening/closing also requests reset for compatible same-tree changes, preventing deferred activation across the modal boundary.

## Check it

```powershell
cmake --build build --config Debug --target kumihimo_modal_tests --parallel 4
ctest --test-dir build -C Debug -R '^modal$' --output-on-failure --no-tests=error
```

The fixture checks pointer cancellation/confirmation, keyboard opening, gamepad navigation/confirmation/Cancel, Escape, background blocking, resize, scroll/focus reveal and opener recovery. The [runtime test](../../tests/ui/runtime_tests.cpp) checks the routing above. The [owner fixture](../../tests/input/modal_tests.cpp) adds CPU pixel/hit agreement, empty scope, replacement/unmount/hidden-owner recovery, invalid/stale input and UI/Semantic JSON and Replay v1/v2 preservation.

No native window/device, accessibility adapter, real-font capture, focus animation or automatic host-global command capture is included. The optional [latest-UI Vulkan regression](development.md#latest-ui-gpu-regression) captures the fixture's opening, confirmation and narrow scrolled dialog. Replay uses ordinary scope eligibility and explicit reload/host updates for controlled visibility; it does not instantiate the host-owned dismissal dispatcher. [Support](https://github.com/animu-sphere/kumihimo/blob/cf86d0992d0f81f606b557e46ad0ddcba758eaf7/docs/reference/support-matrix.md#modal-and-dialog-evidence--2026-11-04) owns configuration/evidence limits.
