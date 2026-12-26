# Your first app

Start with the build and copy commands in [Getting Started](getting-started.md). Read the [complete first-app source](../../examples/first-app/main.cpp) in three parts: `Field`/`FirstApp` compose the UI; `run` creates a `ui::Runtime`, mounts the form with its Checkbox bound to state and drives it with scripted input, and `main` runs it on the C++ form and on the same view written in `.kumihimo`. The public [form contract](../architecture/ui-model.md#implemented-c-form-authoring) and [runtime facade contract](../architecture/ui-model.md#implemented-c-runtime-facade) own exact API and lifetime rules.

## Compose a form

`FirstApp` returns an immutable `authoring::Element` made from `Text`, `Checkbox`, `Row` and `Column`. These are ordinary Box/Text compositions lowered into one document. `Field` is a reusable C++ function with typed `FieldProps`, a default gap and ordered child elements. Reusing this function requires no component mounting records, owner registrations or reconciliation tables.

`ui::Value<T>` accepts an exact-type literal, state handle or computed handle; the summary Text receives a computed string. The Checkbox receives `ui::Binding<bool>`, made by `ui::bind(enabled)`, which both presents the state and lets the Checkbox change it. Modifiers such as `.id("toggle")`, `.gap(12)`, `.padding(4, 8)` and `.background(...)` set the element's node props; each returns a new element composed again as if those props had been passed, so the Checkbox's generated label still takes its ID from `toggle`. `Props` passed as the last argument remain equivalent. Gap, padding, background and other declarations resolve through the shared [style cascade](../architecture/styling.md#implemented-prototype-style-resolution). Repeated explicit IDs in one lowered form are invalid.

The binding never writes the state itself: the Checkbox declares the generated activate action `state.enabled`, named after the state. The [Checkbox contract](../architecture/ui-model.md#implemented-c-form-authoring) projects it as a `checkbox` named by its label, with its checked state in `selected`.

## Keep one runtime alive

The source creates the runtime and its named state before composing the form:

```cpp
ui::Runtime app({.viewport = viewport, .text = &text});
const auto enabled = app.state("enabled", false);
const auto summary = app.computed("summary", [enabled] {
    return enabled.read() ? std::string("Feature enabled") : std::string("Feature disabled");
});
```

The state is the UI observation the Checkbox presents, and the pure calculation derives text from it. The runtime borrows the text service, which must outlive it. Named state belongs to the runtime's lifetime, and the returned handles are weak: keeping an Element or handle alive does not keep the runtime alive. Keep the runtime on its creating UI thread for the form's entire use.

`app.mount(FirstApp(ui::bind(enabled), summary))` composes once. Pass a function instead when a C++ branch must change the structure: the runtime then composes again for every replacement. Literal C++ branches are not reactive conditionals. A function that reads only the runtime's states can say so with [`composes_from_state`](../architecture/ui-model.md#implemented-c-runtime-facade), and an update that changes none of them then costs next to nothing.

## Run commands after input dispatch

The bound Checkbox needs no command of its own. When the first presentation shows it, the runtime registers the generated command `state.enabled`, which toggles the state through a `ui::Change`: the runtime writes the new value, prepares the replacement presentation and writes the earlier value back if that fails. The [binding contract](../architecture/ui-model.md#implemented-c-runtime-facade) owns the rules for each bound widget. When the application must validate a value or change its own data only once the replacement is accepted, register a `ui::Command` and pass its action instead, as the [Settings starter](settings-starter.md) does for Apply: `change.set(state, value)` stages an observation and `change.on_accept(...)` defers application work until acceptance.

`app.dispatch(event, source)` consumes normalized logical focus events and pointer events against the accepted presentation. The scripted sequence supplies `FocusNext`, keyboard `Activate`, then gamepad `Activate`. A real host owns physical key/button normalization, monotonic event timestamps and repeat policy; [input](../architecture/input.md#host-boundary) owns that boundary. Merely changing `CommandSource` does not poll a device. `app.activate("toggle")` and `app.invoke("state.enabled")` reach the same command semantically and without a control.

Each requested command runs after dispatch returns, through the ordinary [command execution contract](../architecture/commands.md#implemented-host-execution-and-result-boundary), with eligibility and owner identity checked again and one increasing request sequence. No callback runs during core traversal. The returned `RuntimeUpdate` lists the executions; the example counts them.

## One presentation at a time

For each replacement the runtime lowers the form, applies command eligibility, resolves styles, computes layout, projects semantics and builds paint, then accepts all of them together. Focus is recovered through the stable `toggle` author ID, so the gamepad `Activate` reaches the same Checkbox in the new tree. The [runtime facade contract](../architecture/ui-model.md#implemented-c-runtime-facade) lists what stays with the host, such as replay recording. The [Settings starter](settings-starter.md) uses the same facade for a larger form.

## Inspect and capture

`app.semantic("summary")` resolves the `summary` author ID in the accepted inspection and returns its semantic entry, whose name is the presented text. No private application or runtime state is needed to observe it. The example verifies disabled/enabled/disabled observations and that `app.focused()` stays `toggle` across replacements.

The CPU capture adapter borrows a glyph cache; that cache borrows the host's `SyntheticGlyphs` rasterizer. Declaration order keeps all three alive in that order. Capture uses `app.frame()`, a fixed 480×180 logical viewport, scale one and animation time zero. It returns owned RGBA8 bytes, checks that toggling changes pixels, repeats the changed capture, and checks that restoring state restores pixels. Glyphs are synthetic bit marks over placeholder metrics. Real-font, GPU and native-window examples have separate [development workflows](development.md); the first app captures only in memory.

## Write the same view in `.kumihimo`

[first-app.kumihimo](../../examples/first-app/first-app.kumihimo) writes `FirstApp` as a [`.kumihimo` view](../architecture/ui-model.md#implemented-kumihimo-views). `main` runs its scripted session twice, first on the C++ composition and then on the view, and requires the same captures from both. Loading parses the view; mounting binds its names:

```cpp
const auto view = take(ui::Runtime::load_view(source, "first-app.kumihimo"));
take(app.mount(view));
```

The view's `bind(enabled)` and `summary` name the runtime's `enabled` state and `summary` computed value, so the host passes nothing else, and its Checkbox requests the same `state.enabled`. To point a name elsewhere, bind it on the view before mounting, such as `view.value("summary", other)` or `view.command("apply", handle)` for `on activate: apply`. A name that is missing or of the wrong type, and any other problem in the source, is reported at its bytes in the file, and nothing is mounted. CMake passes the view's path to `main.cpp` as `FIRST_APP_VIEW`.

## Reload an edited view

A host reloads the view when its source changes, such as when the author saves it: it loads the source again, binds any names it bound before, and passes the view to `app.reload`. After its session on the view, `main` edits the source in memory so the summary reads `"Summary: " + summary` and reloads it:

```cpp
take(app.reload(take(ui::Runtime::load_view(source, "first-app.kumihimo"))));
```

The runtime prepares the reloaded view like any [replacement](../architecture/ui-model.md#implemented-kumihimo-views): `enabled` keeps its value, `toggle` keeps focus, and later replacements compose the edited view. A source that does not parse fails in `load_view` before the runtime sees it. A view that parses but cannot be presented is rejected by `reload`: `main` then misspells `bind(enabled)` as `bind(enable)`, and `reload` returns a `view_name` diagnostic whose span `text_position` turns into the misspelled line and column, while the edited view stays on screen and the next `Activate` still toggles the Checkbox. The example keeps its edits in memory; watching the file is up to the host.

## Grow the application

Continue with the copyable [Settings edit/Apply starter](settings-starter.md) for a controlled username field, Checkbox, owned save copies and reusable class styles through the same runtime. Then follow the larger [Settings fixture](development.md#settings-form-fixture) for section choices, scrolling, theme styles and hover/focus/pressed feedback. Its [consumer design](../integrations/settings-app.md) separates application behavior from runtime contracts, and its replay reconstructs accepted views without re-executing the C++ command host. The [testing guide](testing.md) explains how to verify new operations. Proposed API syntax belongs in [proposals](../proposals/cpp-authoring.md); use source-backed contracts when extending this application.
