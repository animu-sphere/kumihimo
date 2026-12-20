# FilePathInput

`authoring::FilePathInput` presents a host-owned file or folder path as an editable field with a Browse button. Kumihimo opens no dialog and reads no file system: the Browse button requests a host command, the host opens its platform chooser from a `FileDialogRequest`, and the host checks the path and reports what it found. The [Inspector](inspector-hierarchy.md#texture-file-path) uses it for each item's Texture.

## Compose a file path input

```cpp
namespace ui = kumihimo::authoring;
auto texture = ui::FilePathInput("Texture", state.texture, {.edit = "texture.edit", .browse = "texture.browse"},
                                 {.node = {.id = "texture"},
                                  .placeholder = "No file",
                                  .status = state.texture_status,
                                  .part_classes = {"control"}});
```

The label is a `Value<std::string>` and the path a `Value<TextEditState>` created with `TextLines::single`. `FilePathInputActions` names the path field's edit command and the Browse button's command; register both in the validation context and command registry. `FilePathInputProps` holds the node props, a `Value<bool>` disabled flag for both parts, the `placeholder` text, the `browse_label` (default `Browse…`), the host's `status` text and `part_classes`, appended to the path field and the Browse button so they can share a control style.

The input requires a stable nonempty ID; lowering without one fails with `file_path_input_id`. A multiple-line state fails at the value Text with `edit_lines`, and other malformed observations fail there with the [logical editor's](../architecture/input.md#implemented-logical-string-editing) diagnostics. Reserve the generated IDs:

- `<id>`: a Column (default gap 2) holding the parts below.
- `<id>-label`: the label Text. It is `display: none`; it names the group and the field without taking space.
- `<id>-row`: a Row (gap 4, centered) holding the field and the button.
- `<id>-path`: the path field, a Row that grows and clips and carries the text field [look](../architecture/styling.md#implemented-widget-looks). It holds the `<id>-path-value` Text with the presented path and, with a nonempty `placeholder`, the `<id>-placeholder` Text in `text_muted`, shown while the presented path is empty.
- `<id>-browse`: an ordinary Button holding the `browse_label` Text. It does not shrink, so a long path clips inside the field instead of pushing it out.
- `<id>-status`: a Text holding `status`, composed below the row only while `status` is not empty. It has no style of its own; style it by ID.

## Semantics and document vocabulary

The input projects a `group` named by its label through `labelled_by`, without actions or value. Inside it, `<id>-path` is a `text_input` named by the same label whose `value` is the presented path, including any preedit, and `<id>-browse` is a `button` named by its text. The path field and the button are separate Tab stops. A disabled input disables both; the path stays exposed as the field's value. No new role or document vocabulary is added, so UI JSON, Semantic JSON, Replay, snapshot bundles, capability manifests and semantic diffs carry it as a group, a text input and a button.

## Wire input

- Edit the path as a [TextInput](text-number-input.md#wire-input): while `<id>-path` is focused, map committed text and editing keys to revision-addressed `TextEditRequest`s through `actions.edit`. Copy, paste, IME composition and `TextPointerDispatcher` caret placement work the same way. `text_pointer_target` places the caret for presses on the field but not on the Browse button.
- Run `actions.browse` like any Button command. Its handler should not open the chooser itself: record a request and open the chooser after dispatch returns, outside core traversal.
- Recompute `status` from the committed path before each presentation, for example by checking the file type and whether the file exists.

## Open the host's chooser

`FileDialogOptions` describes the chooser: a `FileDialogMode` (`open_file`, `save_file` or `choose_folder`), a `title` and `FileTypeFilter`s, each a label and extensions without the leading dot, such as `{"Images", {"png", "jpg"}}`. An empty extension list matches every file. `check_file_dialog_options` rejects a filter without a label (`file_dialog_filter`), an empty extension or one holding a dot, a path separator, a wildcard or a control byte (`file_dialog_extension`), and filters on a folder chooser (`file_dialog_folder_filters`).

```cpp
// After the browse command published its generation:
pending = ui::file_dialog_request(state.texture, options);
// After dispatch returned, in the host:
auto answer = host_open_chooser(pending);                       // the platform chooser; nullopt on Cancel
if (answer && *answer) {
    auto chosen = ui::apply_file_dialog_choice(state.texture, pending, **answer);
    if (chosen) state.texture = std::move(*chosen.value);       // or run a command with chosen.value->text
}
```

`file_dialog_request(path, options)` copies the options and the path's committed text, owner and revision. The host maps the mode, title and filters to its chooser and may start it at `initial_path`; it can open the chooser synchronously or later.

`apply_file_dialog_choice(path, request, chosen)` replaces the path with the chosen one under a new revision, with the caret at its end and nothing selected. It rejects an answer for a path state other than the one the request was made against with `file_dialog_stale`: an edit, an open composition or another owner while the chooser was open changes nothing. It rejects an embedded NUL with `file_dialog_nul`, and a line break, malformed UTF-8 or more than 4096 bytes with the editor's `multiline_text`, `invalid_utf8` and `text_too_long`. A cancelled chooser needs no call.

`file_type_accepts(filters, path)` is the lexical check a host can show as status: it accepts a path when there are no filters, when a filter has no extensions, or when an extension equals the text after the last dot of the last path component, compared ASCII case-insensitively. Both `/` and `\` separate components. It reads no file system, so whether the file exists remains the host's check.

## Limits

There is no multiple selection, recent-path list, drag and drop of files, path completion, path normalization or relative-path resolution, and no chooser of Kumihimo's own: a host without a platform chooser leaves Browse to its own UI. Paths are UTF-8 text in the single-line editor's 4096-byte limit. The status is presentational text, not a semantic validity state.

## Build and check

```powershell
cmake --build build --config Debug --target kumihimo_file_path_input_tests kumihimo_property_reflection_tests kumihimo_inspector_hierarchy
ctest --test-dir build -C Debug -R '^(file_path_input|property_reflection|inspector_hierarchy\.texture|inspector_hierarchy_export\.texture)$' --output-on-failure --no-tests=error
```

The [owner fixture](../../tests/input/file_path_input_tests.cpp) covers generated IDs and sources, placeholder and status presence, part classes, field and button geometry with long paths, composing paths, group, text input and button semantics, separate Tab stops, pointer targets, semantic Browse activation, disabled inputs, option validation, requests, applied, stale and rejected answers, file type matching and lowering rejection.
