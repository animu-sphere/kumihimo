# Select, scroll, edit, Apply and Cancel Settings

Extend [your first app](first-app.md) with the [Settings starter](../../examples/settings-starter/main.cpp), its [view](../../examples/settings-starter/settings.kumihimo), [CMake project](../../examples/settings-starter/CMakeLists.txt), [Windows host](../../examples/settings-starter/native_win32.hpp) and [view watch](../../examples/settings-starter/view_watch.hpp). `Field` and `Settings` compose the application; `run` creates a `ui::Runtime`, registers the commands, mounts the form and drives it with scripted input or the Windows host, and `main` runs the scripted sequence on the C++ composition and then on the [same form written as a view](#write-the-form-as-a-view). The [form API](../architecture/ui-model.md#implemented-c-form-authoring), [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) and [Settings consumer](../integrations/settings-app.md#implemented-copyable-editapply-starter-boundary) own their contracts.

## Copy, build and run

Use the compiler and CMake prerequisites from [Getting Started](getting-started.md#prerequisites). From the repository root:

```powershell
New-Item -ItemType Directory -Path build-settings-starter-source -Force | Out-Null
Copy-Item examples/settings-starter/main.cpp, examples/settings-starter/settings.kumihimo, examples/settings-starter/field.kumihimo, examples/settings-starter/CMakeLists.txt, examples/settings-starter/native_win32.hpp, examples/settings-starter/view_watch.hpp -Destination build-settings-starter-source
Copy-Item examples/settings-starter/stacked -Destination build-settings-starter-source -Recurse -Force
cmake -S build-settings-starter-source -B build-settings-starter -G "Visual Studio 18 2026" -A x64 `
    -DKUMIHIMO_SOURCE_DIR=C:/dev/kumihimo
cmake --build build-settings-starter --config Debug --parallel 4 -- /nodeReuse:false
& .\build-settings-starter\Debug\settings_starter.exe
ctest --test-dir build-settings-starter -C Debug --output-on-failure --no-tests=error
cmake --build build-settings-starter --config Release --parallel 4 -- /nodeReuse:false
ctest --test-dir build-settings-starter -C Release --output-on-failure --no-tests=error
```

Replace `C:/dev/kumihimo` with the absolute checkout path. The copied files are self-contained application sources; they may live outside the checkout. The project consumes only the public `kumihimo::core` target, and `kumihimo::agent_rpc` for `--agent-stdio`, `--agent-mcp` and `--agent-local` when the build has it, inherits C++20 and public includes, and disables optional fonts/Vulkan. On Windows the application also links the Windows SDK's `user32` and `gdi32`. Embedded Kumihimo defaults exclude its tests/examples; the copied project's own default CTest runs the window-free `settings_starter` sequence.

For local-source FetchContent, configure a separate directory with the same source:

```powershell
cmake -S build-settings-starter-source -B build-settings-starter-fetch -G "Visual Studio 18 2026" -A x64 `
    -DKUMIHIMO_SOURCE_DIR=C:/dev/kumihimo -DKUMIHIMO_IMPORT_MODE=FetchContent
cmake --build build-settings-starter-fetch --config Debug --parallel 4 -- /nodeReuse:false
ctest --test-dir build-settings-starter-fetch -C Debug --output-on-failure --no-tests=error
cmake --build build-settings-starter-fetch --config Release --parallel 4 -- /nodeReuse:false
ctest --test-dir build-settings-starter-fetch -C Release --output-on-failure --no-tests=error
```

No network fetch is needed for either import. Independent checks copy these exact files through the [consumer driver](../../tests/cmake/run-consumer.cmake). Actual configurations and results belong to [support](https://github.com/animu-sphere/kumihimo/blob/cf86d0992d0f81f606b557e46ad0ddcba758eaf7/docs/reference/support-matrix.md#settings-native-host-evidence--2026-11-03).

## Run in a Windows window

From the copied project built above:

```powershell
& .\build-settings-starter\Debug\settings_starter.exe --native
& .\build-settings-starter\Debug\settings_starter.exe --native-smoke
& .\build-settings-starter\Debug\settings_starter.exe --watch
```

For the repository target, use `build/Debug/kumihimo_settings_starter.exe` with the same arguments. `--native` opens an interactive window; `--native-smoke` opens it, exercises the window procedure, verifies application values and presentation, then closes it. `--watch` opens the window on the [view](#write-the-form-as-a-view) and [reloads it](#reload-an-edited-view) whenever `settings.kumihimo` or a file it imports is saved. Both require a Windows desktop session. Other platforms report that the native host requires Windows; running without arguments keeps the deterministic window-free sequence described below.

- Click a category or control. A primary press focuses it; a press on Username's text places the caret there, dragging selects, and a double click selects a word. The runtime paints the selection and the caret, which blinks at the rate of the Windows setting. A dotted outline marks fully visible logical focus.
- Tab and Shift+Tab traverse all controls and reveal them inside each pane. Enter or Space activates buttons, Checkboxes and Dropdown choices. In Username, Space inserts text and Enter leaves the draft unchanged.
- Type in Username. Control+A selects the whole field; Left/Right, Home/End, Shift-selection, Backspace and Delete, and Control with Left/Right/Backspace/Delete by word, use the revisioned editing command. Committed UTF-16 `WM_CHAR` pairs become one UTF-8 insertion. A Japanese IME composes in the field: the host attaches the IME while `app.editing()` is true, passes each normalized step to `app.ime()` and places the candidate window beside `app.candidate_anchor()`, the clause being converted or the caret, so the preedit shows in Username until its result commits once. Moving focus, such as clicking a category, cancels an uncompleted preedit. Control+C, Control+X and Control+V copy, cut and paste through the [runtime](../architecture/ui-model.md#implemented-c-runtime-facade) and the Windows clipboard, so text goes to and from other applications, and Control+Z and Control+Y [undo and redo](text-editor.md#undo-and-redo). A clipboard without text, or with more than 4096 bytes, changes nothing and is reported on standard error. The scripted sequence and `--native-smoke` keep an in-memory clipboard instead.
- Wheel over either pane to scroll independently; horizontal wheel messages scroll horizontally. Choose Theme inline, or Escape to dismiss its choices. On Volume, arrows step and Home/End select limits; drag its track to adjust it.
- Apply appends one in-memory settings copy. Cancel restores the most recently applied copy while retaining the selected category. Saves last only for this process.

The host presents the ordinary CPU capture through a GDI DIB and supplies readable fixed-cell GDI glyph coverage for the existing placeholder scalar metrics. Client size divided by the window's DPI scale defines the logical viewport; resizing recomputes layout, clamps the sidebar and uses that same scale for pointer input. It does not perform native text shaping or make portable font-image claims. Native pointer capture continues Slider and SplitPane drags outside the window; capture loss, focus loss, cancellation and resize end the gesture while retaining its last accepted value. Every UI mutation uses the same `input`, staging and command path as the scripted example. Win32 types remain in the application's host header.

Drag the sidebar/editor boundary or Tab to its separator and use Left/Right or Home/End. The host displays a horizontal resize cursor over the enabled handle and during its capture. Resizing the window preserves the accepted logical sidebar width unless the editor minimum requires a clamp; growing again keeps that clamped width.

To register the native smoke with CTest, configure either the copied project or repository build with `-DKUMIHIMO_TEST_NATIVE_HOST=ON`, rebuild, then run:

```powershell
ctest --test-dir build-settings-starter -C Debug -R '^settings_starter_native$' --output-on-failure --no-tests=error
```

This opt-in test has the `native` label and a 60-second timeout. It checks window presentation, pointer focus, committed text including a surrogate pair, Tab reachability, independent wheel scrolling, Dropdown choice, keyboard and captured Slider editing, capture loss, Apply/Cancel retention, activation repeat suppression and resized pointer mapping. Default headless/import tests do not require a desktop.

`--clipboard-smoke` pastes and copies through the Windows clipboard, and refuses to run where that is the user's. In the repository, CTest's `settings_starter_clipboard` runs it from [another process](../../tests/native/clipboard_exchange.cpp) in a window station with a clipboard of its own, without a desktop session.

## Run the scripted sequence

The program supplies normalized input itself. Each checkpoint prints `Section <id>`, the `User ...` summary and the saved result, in this order:

| Checkpoint | Section | Username / feature | Saved result |
| --- | --- | --- | --- |
| Edit and toggle before first Apply | feature | Adadiscard日😀 / enabled | Not saved |
| Keyboard Cancel | feature | Ada / disabled | Not saved |
| Initial | account | Ada / disabled | Not saved |
| Insert `本` | account | Ada本 / disabled | Not saved |
| Select Feature | feature | Ada本 / disabled | Not saved |
| Toggle | feature | Ada本 / enabled | Not saved |
| Gamepad Apply | feature | Ada本 / enabled | Saved 1: Ada本; feature enabled; theme system; volume 50 |
| Select About | about | Ada本 / enabled | Saved 1: Ada本; feature enabled; theme system; volume 50 |
| Return to Account | account | Ada本 / enabled | Saved 1: Ada本; feature enabled; theme system; volume 50 |
| Insert `!` | account | Ada本! / enabled | Saved 1: Ada本; feature enabled; theme system; volume 50 |
| Keyboard Apply | account | Ada本! / enabled | Saved 2: Ada本!; feature enabled; theme system; volume 50 |
| Control+A | account | Ada本! / enabled, selection 0:7 | Saved 2: Ada本!; feature enabled; theme system; volume 50 |
| Replace with `日😀` | account | 日😀 / enabled | Saved 2: Ada本!; feature enabled; theme system; volume 50 |
| Keyboard Apply | account | 日😀 / enabled | Saved 3: 日😀; feature enabled; theme system; volume 50 |
| Edit and toggle after Apply | feature | 日😀! / disabled | Saved 3: 日😀; feature enabled; theme system; volume 50 |
| Gamepad Cancel | feature | 日😀 / enabled | Saved 3: 日😀; feature enabled; theme system; volume 50 |
| Return to Account | account | 日😀 / enabled | Saved 3: 日😀; feature enabled; theme system; volume 50 |
| Wheel each pane to both limits | account | 日😀 / enabled | Saved 3: 日😀; feature enabled; theme system; volume 50 |
| Pointer About then Account | account | 日😀 / enabled | Saved 3: 日😀; feature enabled; theme system; volume 50 |
| Pending username and Dark preference | account | 日😀? / enabled | Saved 3: 日😀; feature enabled; theme system; volume 50 |
| About, pointer Light, Apply | about | 日😀? / enabled | Saved 4: 日😀?; feature enabled; theme light; volume 50 |
| Select Dark, then Cancel | about | 日😀? / enabled | Saved 4: 日😀?; feature enabled; theme light; volume 50 |

The numeric sequence then focuses Volume, checks endpoints/steps and pointer dragging, Applies volume 75, edits both volume and username across categories, and Cancels back to that fifth save. Earlier saves remain unchanged. Back in Account, a press at the start of Username's text places the caret, a drag selects its first character, Control+C copies it to the starter's in-memory clipboard, Control+V pastes it at the end, and Cancel restores the applied name. It ends with:

```text
6 owned saves; 88 host commands; 640x240 RGBA8 capture in memory (placeholder text, synthetic glyphs; no window); 695 replay steps reach 337 accepted frames
settings.kumihimo presents the same 337 frames, then reloads an edit and rejects a mistake
```

The runtime [records](../architecture/ui-model.md#implemented-c-runtime-facade) the sequence from the first presentation on with `app.record()`. At the end the starter plays `app.recording()` back and requires every frame the sequence left accepted to appear in order, ending at the final one. `--record <file>` runs the same sequence and also saves the recording as [Replay JSON](../architecture/replay.md#implemented-replay-json-v1), which `kumihimo_snapshot capture` [turns into a snapshot bundle](../architecture/inspection.md#implemented-snapshot-bundle-tooling).

The process exits nonzero with diagnostics on failure. Running without arguments is window-free and uses placeholder text and synthetic glyph marks; the Windows modes above supply the window, physical input normalization and display services.

## Operate it from another process

`--agent-stdio` serves the form over standard input and output instead of running the script, so a program can fill it in, save it and see what changed, and `--agent-mcp` does so as tools for an AI model. `--agent-local <name>` lets programs connect by name, and `--native --agent-local <name>` to the open window. [Operate an application from another process](agent-rpc.md) has a client to copy.

## Write the form as a view

[settings.kumihimo](../../examples/settings-starter/settings.kumihimo) writes `Settings` as a [`.kumihimo` view](../architecture/ui-model.md#implemented-kumihimo-views). It imports the `Field` component from [field.kumihimo](../../examples/settings-starter/field.kumihimo), which takes the caption as a typed prop and places the control written inside it at its `Slot`. The Volume and Scale Sliders sit under a caption in the `Field` of [stacked/field.kumihimo](../../examples/settings-starter/stacked/field.kumihimo), whose name collides with the first, so the view imports it under another name with `import { Field as StackedField } from "stacked/field.kumihimo"`; that file marks its `Field` with `export`, keeping the `Caption` it composes to itself. Each Slider is a `Level` component whose `prop value: binding<number>` takes the state it changes, `value: bind(volume)` or `value: bind(scale)`, and binds the Slider to that state itself with `bind(value)`, so the runtime's int and float states are stepped as the C++ Sliders step them. `Level { id: volume ... }` names the Slider, which is the component's root, so the host addresses it as `volume` as before. `main` reads the files from the folder of `settings.kumihimo`. A `Categories` component owns the category list: `for section in sections` repeats over records of an `id` and a `label`, `if selected == section.id` marks the selected one, and its [slot props](../architecture/ui-model.md#implemented-kumihimo-views), declared as `slot row(section: string, label: string)`, pass each section to the Button the view writes in `slot row(section, label) { ... }`, which requests the one section command with `settings.select(id: section)`. The Slot's `key: section.id` keeps each Button's ID with its section, `categories/account/select`, as `ForEach` and `row.id("select")` do in C++. A `DensityChoice` component declares `state open: bool = false`, so whether the Density list is open belongs to that instance and neither the view's interface nor the host names it; the C++ form keeps the same [instance state](../architecture/ui-model.md#implemented-component-scopes-and-instance-state) with `scope.child("density").state("open", false)`. The view's `if`/`else if`/`else` chooses the Account, Feature or About branch, and an `Actions` component holds the Apply and Cancel Buttons, which request the commands its invocation gives with `on apply: settings.apply` and `on cancel: settings.cancel`. The scrollbar names its target, and the runtime supplies the form's scroll box. The view opens with its [interface](../architecture/ui-model.md#implemented-kumihimo-views): `input`, `binding` and `command` lines naming every state, list, text and command it reaches, with `command settings.select(id: string)` for the section command and the argument it takes, so a host that supplies less is rejected before the form is composed, and a name the view uses without declaring it is reported where it stands.

```cpp
// read_view returns a file of the view's folder by its path there, such as "field.kumihimo".
auto view = take(ui::Runtime::load_view(*read_view("settings.kumihimo"), "settings.kumihimo", read_view));
const auto bound = [&](ui::LoadedView view) {
    view.value("saved", saved)
        .list("sections", section_records()) // {"id", "account"}, {"label", "Account"}, ...
        .bind("scrollbar_hovered", bar_hovered)
        .bind("scrollbar_focused", bar_focused);
    return view;
};
take(app.mount(bound(view)));
```

The runtime binds every other name to its state, the `summary` computed value or the command of that name. `saved`, `sections` and the scrollbar flags are bound explicitly, because the runtime's names for them are not view identifiers or the list is not a runtime state. The runtime composes the view again for every replacement, as it calls the C++ composition function again. `main` runs the scripted sequence a second time on the view and requires the same accepted frames, in order, and the same printed observations as the C++ run; the Windows modes and `--record` use the C++ composition.

## Reload an edited view

When a file of the view is saved, the host loads `settings.kumihimo` again with everything it imports, binds the same names and passes the result to `app.reload`. Core opens no file, so [view_watch.hpp](../../examples/settings-starter/view_watch.hpp) does the watching for the starter. A `ViewWatch` reads the view's folder, loads the view and then watches every file it reads, the view's own and those `LoadedView::files()` lists as imported, so adding an import starts watching that file. `poll(now)` offers the view loaded again once the watched files have changed and then stayed the same for 300 ms, so a save written in several steps is read once; bytes already offered, accepted or not, are not offered again. A file that stops the load, such as an imported file with a syntax error, is watched until it is fixed. `describe` prints each diagnostic as compilers do, `file(line,column): code: message`, located in the file where it stands:

```cpp
if (auto loaded = watch.poll(settings_watch::ViewWatch::Clock::now())) {
    if (!*loaded)
        std::cout << watch.describe(loaded->diagnostics);
    else if (auto reloaded = app.reload(bound(std::move(*loaded->value))); !reloaded)
        std::cout << watch.describe(reloaded.diagnostics);
}
```

The [runtime](../architecture/ui-model.md#implemented-kumihimo-views) prepares the reloaded view like any other replacement, so the draft, the saved copies, focus and the form's scroll offset stay. `--watch` polls about every 100 ms in the window, prints `Reloaded settings.kumihimo: revision <n>` for each accepted save, the warnings a loaded view comes with and the diagnostics for each rejected one, and keeps showing the last accepted view. The window's polling has no automated check.

After the view run, `main` checks the same loop without a window: it writes the view's files to a folder of its own, focuses Volume, which scrolls the form, and drives the watch with a clock of its own, so each save is offered only after it settles and only once. A save to `field.kumihimo` that widens the `Field` gap reloads: the Account field's control moves, while focus, the draft and the offset do not. A save that misspells Apply's command is rejected with a `view_name` diagnostic located in `settings.kumihimo`, and one that breaks the syntax of `field.kumihimo` is reported there before the runtime sees it; the accepted view, frame and offset stay through both. Once both files are fixed the view reloads as it was, and the Right key still steps Volume through it.

## Compose the application and its styles

`Settings` accepts its `ui::Scope`, the selected section, the form's scroll box with the thumb's hover and focus flags, the username edit state, enabled boolean, theme key, expansion flag, integer volume, decimal scale, logical sidebar size, About tab key and density key as `ui::Binding` values, and two observations: the derived summary string and the saved-result string. Iteration over the fixed `account`, `feature`, `about` list creates ordinary Buttons with `categories/<id>/select` identities; `* ` marks the selected choice and `selected-section` names it. A C++ branch composes only Account's TextInput, Feature's Checkbox or About's bound `about` Tabs, whose Help and Version tabs show the `section-help` or `section-version` Text. A title sits above a 144-unit-high `HorizontalSplitPane` containing two `ScrollView` panes: the initially 140-unit-wide, 64-unit-high category sidebar and the remaining-width, 144-unit-high form. The form contains the selected-section label, conditional branch, Theme Dropdown, summary, Apply/Cancel Row, saved result, Volume Slider, Scale Slider and the Density ComboBox's field; the ComboBox's list follows the split pane directly under the root. Both scrolling panes use 12-unit content gaps; the splitter replaces the former inter-pane gap with an 8-unit handle. The scripted viewport remains 640×240. `Field` is a reusable typed function with a default gap and ordered children. Constructor arguments give each control its meaning, value and command; [modifiers](../architecture/ui-model.md#implemented-c-form-authoring) such as `.id()`, `.classes()`, `.height()` and `.gap()` give it an identity, classes and layout, and widget-specific settings such as the scrollbar's `target` or the splitter's `limits` stay typed props. Explicit IDs identify controls across full-tree replacement.

`application_styles` keeps reusable form, control and status class declarations separate from composition. `.classes()` attaches them; Apply's `.background()` supplies an instance background override. `RuntimeOptions::sheet` lends the sheet to the runtime, which resolves it with the lowered instance declarations through the shared cascade. Change that palette to restyle the application. Theme switching and interaction-state rules are demonstrated in the [larger Settings fixture](development.md#settings-form-fixture).

One `ui::Runtime` owns named states. `username`, `enabled`, `theme`, `volume`, `scale`, `density` and `save-result` hold the draft and the saved result; `selected`, `about`, `theme_open`, `sidebar` and the two scrollbar flags hold UI state. A pure computed summary reads username and enabled. The form holds weak handles that expire with the runtime, which runs on its creating UI thread. `mount` takes a composition function that reads these states and calls `Settings` again for every replacement, so the C++ branch changes the structure. Removing a branch removes no state. Only whether the Density list is open is not the application's: it is [instance state](../architecture/ui-model.md#implemented-component-scopes-and-instance-state) of the `density` scope inside the `ui::Scope` that `mount` passes.

## Own the draft and saved copies in the host

`username` holds the `TextEditState`: a never-reused nonzero owner, revision, committed UTF-8 bytes and byte anchor/caret. `draft()` reads `{username, feature, theme, volume, scale, density}` from the states, and `selected` holds section selection independently of text selection. These states span all branch replacements, so returning to Account restores the exact edit owner, revision and selection.

The application's own data are `applied`, the last applied copy, and `saves`, the owned copies. Each command proposes its change through `ui::Change`: `set` stages a state write, and the runtime writes every staged value back if the replacement presentation fails. Username, the feature Checkbox, the Theme Dropdown, Volume, Scale, the sidebar, the About tabs and the Density ComboBox are bound with `ui::bind`, so they need no command of their own. Their generated commands, as the [binding contract](../architecture/ui-model.md#implemented-c-runtime-facade) states, are `state.username`, which sets the state the runtime edited from a key or text, which a click or Activate on the field does not carry; `state.enabled`, which toggles the feature; `state.theme_open` and `state.theme.<key>`, described [below](#pick-a-theme-preference); `state.volume`; `state.scale`, described [below](#adjust-a-numeric-preference); `state.sidebar`; `state.about.help` and `state.about.version`, which select an About tab; and `local.density.open` and `state.density.<key>`, described [below](#choose-a-density). Section commands set their state. Apply stages the next saved result and defers appending an owned `SettingsData` copy to `saves` with `on_accept`, so the copy is made only once the presentation that shows it is accepted. Section changes append no save, and further draft edits cannot mutate an earlier record or its displayed result. This synchronous in-memory operation has no persistence or asynchronous/fallible save protocol.

Two [state rules](../architecture/ui-model.md#implemented-c-runtime-facade) act on the bound states without a hand-written command. `app.validate(username, ...)` rejects any change that stages a username longer than 24 UTF-8 bytes, so typing past the limit is a failed `state.username` execution that keeps the field, the draft and the saves. `app.on_accept(volume, ...)` copies every accepted volume to `output_volume`, the host's audio output, which previews the volume while Apply saves the draft; Cancel's restore reaches it too, and after every input the starter checks that it equals the presented volume.

`applied` starts with the initial draft and changes only when an Apply presentation is accepted. Cancel restores that copy, preserving the selected section, saved copies and saved-result Text. Two pure `edit_text` transforms select all current bytes and replace them with the applied username; the owner stays the same, revision advances twice, and selection collapses at the restored buffer end. A rejected transform fails the change with `Change::fail`. Cancel therefore also works while Account is absent.

Every other command is a `ui::Command` registered before `mount`: Apply/Cancel, section selection and the form scrollbar. Each registration returns a `ui::CommandHandle`, and `Settings` receives them in `SettingsCommands`, so the Buttons and scrollbar request their commands without spelling an action name again. Section selection is one `settings.select` command whose `id` parameter is an enumeration of the section IDs: each category Button requests it with `select.with({{"id", id}})`, and the view's with `settings.select(id: section.id)`, so the parameter's choices validate the section either way. The runtime resolves each request against the accepted command generation and runs the command after dispatch returns; the starter counts the executions each `RuntimeUpdate` lists. The [runtime facade contract](../architecture/ui-model.md#implemented-c-runtime-facade) owns registration, staging and rejection.

## Route editing before navigation

`input` validates a normalized event and passes it to `Runtime::dispatch`, which offers it to drags, the Slider, wheels, pointer and logical routing, then to the focused Username, as the [facade contract](../architecture/ui-model.md#implemented-c-runtime-facade) orders them. Committed `kumihimo::TextInput` inserts text. Left/Right/Home/End move, Shift extends selection, Control moves and erases by word, Backspace/Delete erase, and exact Control+A without repeat selects byte range `0:text.size()`, all through the field's generated `state.username` command. Without a focused Username these keys and text change nothing. The starter routes one input itself: while the theme choices are open and no drag holds the pointer, normalized `Cancel` or an unmodified, non-repeating Escape activates the trigger, whose command closes them. After every input, `settle` brings the states the form is composed from in line with the accepted presentation, as [resizing](#resize-the-sidebar) and [scrolling](#scroll-the-sidebar-and-form) describe.

The script first edits both fields and reaches Cancel by traversing through Apply; keyboard activation restores initial values while Feature remains selected. It returns to Account by keyboard before the following edit/Apply sequence. Four `FocusNext` events pass the other two choices and the splitter to reach username; committed text inserts `本` after `Ada`. Three `FocusPrevious` events reach Feature, and keyboard `Activate` selects it. Three `FocusNext` events pass About and the splitter to reach Checkbox; activation toggles true. Two focus steps pass Theme and reach Apply for logical gamepad activation. Four previous steps pass Theme, Checkbox and the splitter to reach About for gamepad selection. Committed text and supported editing keys while Feature or About holds focus leave observations and command count unchanged. Two previous steps and `Activate` return to Account, retaining the edit lifetime and 6:6 selection. Four next steps pass the other choices and splitter to username, `!` changes only the draft, and two next steps pass Theme to reach Apply. Each activated choice retains its author-ID focus after replacement. A real host maps Tab/D-pad and Enter/A into logical events and owns the monotonic clock/repeat policy; changing `CommandSource` does not poll a device.

After the second Apply, the script returns to username, uses Shift+Home for reversed selection 7:0, then Control+A for 0:7. Committed `日😀` replaces the entire value and keyboard navigation through Theme reaches Apply to save it. Selection alone preserves draft bytes; both selection and replacement preserve the two earlier owned saves and saved result until Apply. Checks also send Control+A with a section choice or Apply focused and with Account absent, plus repeated or additionally modified chords while username is focused, requiring an unchanged presentation, command count and observations for these ignored inputs.

After the third Apply, another username edit and feature toggle create `日😀!` / false across category changes. Logical gamepad activation of Cancel restores `日😀` / true, retaining Feature selection and all three saves. Returning to Account exposes the restored username at byte selection 7:7 with the same owner and a newer revision.

Offsets are UTF-8 bytes at scalar boundaries: `Ada本` ends at byte 6; `Ada本!` and `日😀` each end at byte 7. Each accepted text edit or caret/byte-selection command advances the edit revision; section selection preserves it. The [logical editing contract](../architecture/input.md#implemented-logical-string-editing) owns bounds and rejection rules. TextInput exposes label, committed bytes and selection as ordinary Text/button semantics; it supplies no native editable accessibility adapter or caret geometry.

## Pick a theme preference

The Theme Dropdown sits after the selected category's field and before the summary and Apply/Cancel buttons. Its `system`, `light` and `dark` keys are ordinary saved preferences. The `theme` state starts at `system`; the application palette remains defined by `application_styles`.

```cpp
ui::Dropdown("Theme", theme, {{"system", "System"}, {"light", "Light"}, {"dark", "Dark"}}, theme_open)
    .id("theme")
    .classes({"control"});
```

`theme` and `theme_open` are the bound selected key and open state. `theme-trigger` names the current value and reports whether the choices are open as its expanded state; its chevron points down while closed and up while open. Activation runs the generated `state.theme_open`, which toggles the open state. Expanded options appear inline as ordinary buttons with IDs such as `theme-option-dark`; the selected label has a `* ` prefix. `FocusNext`/`FocusPrevious` traverse them, and focus moves reveal them. Keyboard/gamepad `Activate` or pointer release runs the option's generated `state.theme.<key>`, which selects it and closes the choices; closing the choices focuses `theme-trigger`, so the trigger takes focus and is revealed in the same replacement, rather than the control after the removed option. Normalized `Cancel` or an unmodified, non-repeating Escape closes the choices the same way without changing the draft. There is no focus trap or overlay; normal navigation can reach the other application controls while choices are open.

A choice's command sets only `theme` and `theme_open`, preserving username editing, feature state, category and saved copies. Category replacement and scrolling retain the pending preference. Apply copies the whole draft and appends `; theme <key>` to the saved result. The Cancel button restores the last applied theme along with username and feature.

The script adds `?` to the username, opens/dismisses the Dropdown through normalized Cancel and raw Escape (ignoring modified/repeated Escape), selects Dark by logical gamepad activation, switches to About, selects Light by pointer release and Applies once. It then selects Dark and uses the Cancel button to restore Light. Inspection and repeated CPU captures check accepted checkpoints; earlier owned saves stay unchanged. `DropdownProps::disabled` disables its trigger and every option; `DropdownOption::disabled` disables one choice. Invalid selected keys and empty/duplicate option keys return source-located lowering diagnostics, as defined by the [form contract](../architecture/ui-model.md#implemented-c-form-authoring).

## Adjust a numeric preference

Volume sits at the end of the form, after the saved result, and remains present across category changes. Its integer draft starts at 50, with range 0 through 100 in steps of 5:

```cpp
constexpr ui::SliderRange volume_range{0, 100, 5};
ui::Slider("Volume", volume, volume_range).id("volume").classes({"control"});
```

Focus navigation reveals the complete control. While Volume holds focus, unmodified Left/Down decrease one step, Right/Up increase one step, and Home/End select the endpoints. Repeated keys follow the same step policy. Bounds clamp without executing redundant commands; modified keys and keys focused elsewhere do not edit volume. Ordinary logical or semantic activation increases one step up to maximum.

A primary press on the visible track immediately selects the nearest stop and focuses Volume, and the runtime captures that pointer under the Slider's author ID, so moves and the primary release keep requesting stops across full-tree replacements and clamp outside the track. `Runtime::captured()` names the Slider while it holds the pointer. Other pointers, secondary buttons and additional presses cannot modify that capture. `PointerCancel` ends capture while retaining the last accepted draft; its later release does nothing. Non-pointer navigation and editing also end capture. A native host must supply OS capture/loss events; this script only supplies normalized events.

`volume` is the bound integer state. Each changed value runs the generated `state.volume`, which sets the stop that `Change::value()` carries; an activation without one steps up one increment. Invalid ranges, off-step or out-of-range values reject with actionable diagnostics before candidate acceptance. The smoke stages volume 101 through `update` and checks that accepted values, saves and presentation remain unchanged. The owner tests cover source locations, invalid ranges, step snapping, nonfinite positions and full integer endpoints.

Apply copies volume with the rest of the draft and appends `; volume <value>` to the result. Cancel restores it from the applied copy, retaining category selection and saved records. Category/Dropdown changes and numeric editing preserve the independent username edit owner/revision/selection. The final sequence checks keyboard limits/repeat/modifiers, visible pixel changes, primary drag across replacements, outside-track clamping, foreign-pointer/secondary-release rejection, capture cancellation, fifth Apply at 75 and Cancel of pending numeric/text edits.

Scale follows Volume. It is a decimal Slider bound to the `scale` float state, from 0.75 through 2 in steps of 0.25:

```cpp
constexpr ui::NumberRange scale_range{.75, 2, .25};
ui::Slider("Scale", scale, scale_range).id("scale").classes({"control"});
```

It takes the same keys, pointer capture and activation as Volume, moving between the stops `0.75 + n * 0.25`, and its caption shows the stop as `format_number` writes it, such as `Scale: 1.25`. The generated `state.scale` sets the stop's decimal value. Apply saves the scale with the draft, although the saved result does not name it, and Cancel restores it. The script moves it to 1.5 with Right and a gamepad Activate, then Cancels it back to 1.

## Choose a density

Density is a select-only [ComboBox](combobox.md) bound to the `density` key. Whether its list is open is state of its own, `open` in the `density` scope, which vanishes with it. Its field is the form's last control; its list is composed directly under the root, after the split pane, so it opens over the form:

```cpp
const std::vector<ui::ComboBoxOption> densities{
    {"compact", "Compact"}, {"comfortable", "Comfortable"}, {"spacious", "Spacious"}};
const auto density_scope = scope.child("density");
auto density_parts = ui::ComboBox("Density", density, densities, ui::bind(density_scope.state("open", false)),
                                  {.node = {.id = density_scope.path(), .classes = {"control"}}});
```

The field requests the generated `local.density.open`, which toggles the list and returns focus to the field when it closes, and each option requests `state.density.<key>`, which selects it, closes the list and focuses the field. The [runtime](../architecture/ui-model.md#implemented-c-runtime-facade) routes the list without host code: opening focuses the selected option, Alt+Down opens from the field, and Escape or a press outside closes the list through `local.density.open` without reaching anything under the press. Apply saves the density with the draft, although the saved result does not name it, and Cancel restores it.

After the About tabs, the script opens the list with Activate on the selected Comfortable option, chooses Spacious with a gamepad `Navigate` down and `Activate`, opens it with Alt+Down and closes it with Escape, chooses Compact with two clicks, closes it with a press on the summary that reaches nothing else, and Cancels the density back to Comfortable.

## Resize the sidebar

The title's two-pane region uses public `HorizontalSplitPane`, with ID `settings-panes`, initial first size 140, minima 96/240 and an 8-unit logical handle. The `sidebar` state holds the logical size separately from the draft; resizing never changes a setting or saves a copy. The [short usage guide](split-pane.md) describes composition and reusable input APIs.

The runtime keeps a `SplitPaneDispatcher` for `settings-panes`. A primary handle press focuses the handle without a size jump and captures the pointer; changed pointer, keyboard and gamepad adjustments run the generated `state.sidebar`, which sets `Change::size()` on the bound `sidebar`. Matching moves and the release use resolved logical geometry and preserve capture across replacements. Cancellation keeps the last accepted size and suppresses a later release; modifiers, other pointers and secondary releases do not resize.

While the separator is focused, Left/Right move 8 logical units and Home/End select the limits. The same axis Navigate events provide logical gamepad parity. When the window narrows, layout clamps the presented size to the pane minima. `settle` then reads the clamped size with `Runtime::split` and writes it back to `sidebar` with `update`, so the handle's hidden label names the width shown and a wider window keeps it. The write-back costs one more replacement, only when a resize clamps. Root padding, pane minima and parent-size changes share Flex's geometry. Windows client/DPI changes recompute the logical viewport and cancel active capture.

The scripted smoke creates independent pending text, drags to 172, cancels a deferred release, checks keyboard/gamepad parity and unchanged category/edit/save/scroll observations, shrinks the parent to clamp at 148 with the handle naming 148, then grows without restoring 172. Apply saves the independent draft once; a later Cancel retains the 148-unit sidebar. The native smoke additionally checks OS capture/loss, resize cursor, logical pointer mapping and cancellation/clamping on actual window-size messages. Numeric accessibility range fields and a native screen-reader adapter are not implemented.

## Stage, accept and observe

The runtime stages and accepts each replacement whole. Lowering, command eligibility, tree creation, style resolution, layout, inspection and paint must all succeed. Otherwise the runtime writes the staged states back, keeps the accepted presentation and returns the stage's diagnostics, and Apply's deferred copy never runs. Allocation failures and arbitrary exceptions have no general rollback guarantee; rejection/retry injection belongs to the [Settings regression fixture](../../examples/settings/main.cpp) and stale owners to the [command tests](../../tests/commands/commands_tests.cpp).

The runtime borrows the sheet and shaper for its lifetime. `frame()`, `inspection()`, `semantic`, `focused`, `captured`, `scroll` and `split` observe the accepted presentation; a reference into it lasts until the next accepted replacement. Focus is recovered by author ID in each replacement.

`observe` resolves author IDs in `inspection()` and compares selected markers/name, the conditional branch, username/byte selection or Checkbox when present, summary, saved result, the Density ComboBox's value, open state and selected option and the handle's label with the states. It checks nonempty geometry outside display-none parts such as the closed list and that keyboard focus lies inside its pane's clip in the 640×240 logical viewport, repeats CPU captures at accepted checkpoints, and checks visible branch and draft changes. Offscreen content retains geometry and semantics; an Apply result below the form clip is checked through inspection rather than an expected pixel change. Capture fixes scale one and time zero. The rasterizer outlives its borrowed glyph cache, and the cache outlives the capture adapter; capture returns owned RGBA8 bytes in memory. The [larger fixture](../integrations/settings-app.md) demonstrates dynamic section-list mutation, constrained scrolling, richer styles and replay of accepted views; it still composes the presentation stages itself.

## Scroll the sidebar and form

`ui::ScrollView(children)` composes a Column with scroll overflow. Set its width and height with `.width()` and `.height()` in logical units; its viewport clips descendants. The [controlled vertical scrollbar](scrollbar.md) is a separate sibling composition; ScrollView itself supplies neither that control nor a native input adapter.

The runtime keeps the offsets of `categories` and `settings-form` under their author IDs, independently of transient node indices, and stores layout's clamped offsets when it accepts a replacement. Logical focus moves and command replacements reveal the focused control before acceptance, so moving from the sidebar to a field or Apply/Cancel reaches controls outside the initial clip.

The form reserves a sibling `VerticalScrollbar` with ID `settings-scrollbar` and `target` `settings-form`. The composition function builds it from `Runtime::scroll("settings-form")`, and the runtime composes it again until it matches the box that the same replacement laid out, so the thumb moves with a wheel, reveal or drag. No-overflow tracks retain their width so measurement cannot change content wrapping.

The runtime routes thumb input before ordinary pointer and focus dispatch and requests the form's offset before `settings.scroll` runs, so the command accepts it by doing nothing. A primary press focuses without jumping, matching moves preserve capture across replacements, and release/cancellation cannot duplicate the accepted command. Focused Up/Down, logical gamepad Navigate, Home/End and Activate share this command. The thumb's distinct default hover and focus colors are composition inputs: `settle` reads the element under the last pointer position from inspection and the focused control, and recomposes through `update` when either changes. The final smoke focuses and hovers the thumb, drags it, verifies exactly one command across replacement and release, reaches the limit by keyboard, and retains drafts, saves and category selection.

Wheel events move the pane under the pointer only when its offset changes; they keep logical focus without revealing it and run no command. Button pointer dispatch uses the same clipped geometry, focuses its owner on a primary press and activates only on release; Slider track input follows the numeric policy above. The Windows adapter supplies physical events and frame scheduling.

The smoke traverses every control by keyboard while checking that it is revealed, retains all edit/Apply/Cancel checks, and sends oversized positive/negative wheel deltas to each pane. It checks independent offsets, clamping, unchanged focus and application values. After wheel-revealing About, pointer press/release selects and focuses About; scrolling the sidebar back reveals Account for the return click. Both commands retain the draft and three saved copies. This checkpoint has 24 commands; the Dropdown sequence brings the count to 38 and numeric editing/Apply/Cancel to 53. SplitPane adjustment and its independent draft/Apply/Cancel checks reach 61 commands and six owned saves, the scrollbar checks reach 64, the rejected username edit past the limit reaches 65, and the Scale steps and their Cancel, then selecting About and its Version and Help tabs by a gamepad focus move and a click, reach 71, and the Density ComboBox's openings, choices, closings and Cancel finish at 80. Wheel scrolling, hover and ordinary focus traversal add no application commands; changed thumb/key adjustments do.
