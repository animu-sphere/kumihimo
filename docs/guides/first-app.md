# Your first app

Start with the build and copy commands in [Getting Started](getting-started.md). Read the [complete first-app source](../../examples/first-app/main.cpp) in two parts: `Field`/`FirstApp` compose the UI; `main` creates a `ui::Runtime`, registers one command, mounts the form and drives it with scripted input. The public [form contract](../architecture/ui-model.md#implemented-c-form-authoring) and [runtime facade contract](../architecture/ui-model.md#implemented-c-runtime-facade) own exact API and lifetime rules.

## Compose a form

`FirstApp` returns an immutable `authoring::Element` made from `Text`, `Checkbox`, `Row` and `Column`. These are ordinary Box/Text compositions lowered into one document. `Field` is a reusable C++ function with typed `FieldProps`, a default gap and ordered child elements. Reusing this function requires no component mounting records, owner registrations or reconciliation tables.

`ui::Value<T>` accepts an exact-type literal, state handle or computed handle. In the source, the Checkbox receives the enabled observation and the summary Text receives a computed string. Modifiers such as `.id("toggle")`, `.gap(12)`, `.padding(4, 8)` and `.background(...)` set the element's node props; each returns a new element composed again as if those props had been passed, so the Checkbox's generated label still takes its ID from `toggle`. `Props` passed as the last argument remain equivalent. Gap, padding, background and other declarations resolve through the shared [style cascade](../architecture/styling.md#implemented-prototype-style-resolution). Repeated explicit IDs in one lowered form are invalid.

The Checkbox's `app.toggle` string declares an activate action. It does not register a callback or change its controlled value. The [Checkbox contract](../architecture/ui-model.md#implemented-c-form-authoring) projects it as a `checkbox` named by its label, with its checked state in `selected`.

## Keep one runtime alive

The source creates the runtime and its named state before composing the form:

```cpp
ui::Runtime app({.viewport = viewport, .text = &text});
const auto enabled = app.state("enabled", feature);
const auto summary = app.computed("summary", [enabled] {
    return enabled.read() ? std::string("Feature enabled") : std::string("Feature disabled");
});
```

`feature` is the application's own boolean; the runtime's state is its UI observation, and the pure calculation derives text from it. The runtime borrows the text service, which must outlive it. Named state belongs to the runtime's lifetime, and the returned handles are weak: keeping an Element or handle alive does not keep the runtime alive. Keep the runtime on its creating UI thread for the form's entire use.

`app.mount(FirstApp(enabled, summary))` composes once. Pass a function instead when a C++ branch must change the structure: the runtime then composes again for every replacement. Literal C++ branches are not reactive conditionals.

## Run commands after input dispatch

`ui::Command("app.toggle", "Toggle feature")` registers the command before mount, and its ID is also the action name the Checkbox requests. Its work receives a `ui::Change`: `change.set(enabled, next)` stages the new observation, and `change.on_accept(...)` defers the write to `feature` until the replacement presentation is accepted. If the replacement fails, the runtime writes the earlier observation back, keeps the accepted presentation and never runs the deferred work. A command's `enabled` observation, when given, disables the controls that request it.

`app.dispatch(event, source)` consumes normalized logical focus events and pointer events against the accepted presentation. The scripted sequence supplies `FocusNext`, keyboard `Activate`, then gamepad `Activate`. A real host owns physical key/button normalization, monotonic event timestamps and repeat policy; [input](../architecture/input.md#host-boundary) owns that boundary. Merely changing `CommandSource` does not poll a device. `app.activate("toggle")` and `app.invoke("app.toggle")` reach the same command semantically and without a control.

Each requested command runs after dispatch returns, through the ordinary [command execution contract](../architecture/commands.md#implemented-host-execution-and-result-boundary), with eligibility and owner identity checked again and one increasing request sequence. No callback runs during core traversal. The returned `RuntimeUpdate` lists the executions; the example counts them.

## One presentation at a time

For each replacement the runtime lowers the form, applies command eligibility, resolves styles, computes layout, captures inspection and builds paint, then accepts all of them together. Focus is recovered through the stable `toggle` author ID, so the gamepad `Activate` reaches the same Checkbox in the new tree. The [runtime facade contract](../architecture/ui-model.md#implemented-c-runtime-facade) lists what stays with the host: scroll offsets, text editing, interaction styles and capture. The [Settings starter](settings-starter.md) still composes those stages itself.

## Inspect and capture

`app.semantic("summary")` resolves the `summary` author ID in the accepted inspection and returns its semantic entry, whose name is the presented text. No private application or runtime state is needed to observe it. The example verifies disabled/enabled/disabled observations and that `app.focused()` stays `toggle` across replacements.

The CPU capture adapter borrows a glyph cache; that cache borrows the host's `SyntheticGlyphs` rasterizer. Declaration order keeps all three alive in that order. Capture uses `app.frame()`, a fixed 480×180 logical viewport, scale one and animation time zero. It returns owned RGBA8 bytes, checks that toggling changes pixels, repeats the changed capture, and checks that restoring state restores pixels. Glyphs are synthetic bit marks over placeholder metrics. Real-font, GPU and native-window examples have separate [development workflows](development.md); the first app captures only in memory.

## Grow the application

Continue with the copyable [Settings edit/Apply starter](settings-starter.md) for a controlled username field, Checkbox, owned save copies and reusable class styles; it composes the presentation stages without the facade. Then follow the larger [Settings fixture](development.md#settings-form-fixture) for section choices, scrolling, theme styles and hover/focus/pressed feedback. Its [consumer design](../integrations/settings-app.md) separates application behavior from runtime contracts, and its replay reconstructs accepted views without re-executing the C++ command host. The [testing guide](testing.md) explains how to verify new operations. Proposed API syntax belongs in [proposals](../proposals/cpp-authoring.md); use source-backed contracts when extending this application.
