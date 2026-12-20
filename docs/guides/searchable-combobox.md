# SearchableComboBox

`authoring::SearchableComboBox` picks one value from a long list of choices by typing part of its name, such as a material, a font or a referenced object. The field is an editable query: typing opens a popup list of the options that match, the arrow keys move the active option and Enter chooses it. Focus stays in the field the whole time. The [Inspector](inspector-hierarchy.md#material-searchable-combobox) uses it for each item's Material.

Use a [ComboBox](combobox.md) for a short fixed list that people pick from without typing, and a [SearchBox](search-box.md) to narrow a collection that stays on screen.

## Compose a controlled SearchableComboBox

```cpp
namespace ui = kumihimo::authoring;
std::vector<ui::ComboBoxOption> all{
    {"none", "None", "material.none"}, {"brick", "Brick", "material.brick"},
    {"brushed_metal", "Brushed metal", "material.brushed_metal"}, {"glass", "Glass", "material.glass"}};
auto shown = ui::search_options(all, state.query.text, item.material);
auto material = ui::SearchableComboBox("Material", state.query, item.material, std::move(shown),
                                       {.query = "material.search", .toggle = "material.toggle"},
                                       {.node = {.id = "material"}, .open = state.open, .active = state.active});
auto form = ui::Column({
    std::move(material.field), // In place, like any control.
    /* ordinary content */
    std::move(material.list)   // Directly under the root, after ordinary content.
});
```

`SearchableComboBox(label, query, chosen, options, actions, props)` returns `SearchableComboBoxParts{field, list}`. Compose `field` where the control belongs and `list` anywhere below the root, usually right after `field`, like a [ComboBox](combobox.md) list. The arguments are:

- `query`: a single-line `TextEditState`, the text the field presents. The host owns it and edits it through `actions.query`, as for a [TextInput](text-number-input.md).
- `chosen`: the accepted option's key, marked with a check icon in the list. A key that the shown options leave out marks nothing.
- `options`: the options to show, in order, with the `{key, label, action, disabled}` description of `ListItem`. Pass the matches, not every option: `search_options(options, query, chosen)` returns every option while the query is exactly the chosen option's label, as it is before anyone types, and otherwise the options whose label [`search_matches`](search-box.md#filter-items) the query. An empty list is valid.
- `actions.query`: the field's edit command. `actions.toggle`: the command that opens or closes the list. `actions.active`: the command that makes another option active, which the [runtime facade](#on-the-runtime-facade) requests; leave it empty when the host routes the list itself.

`SearchableComboBoxProps` holds the node props, `list` props (classes, styles and source of the popup; its ID is generated), the `open` flag, `disabled`, the `active` key, a `placeholder` shown while the query is empty, the `empty` text (`No matches`), `list_height` (200 units, after which the list scrolls), `side` and `gap`, and the `active_style`, an instance style of the active option that is empty by default. The active option is the listbox's selected option and takes the selectable row [look](../architecture/styling.md#implemented-widget-looks), which fills it with `selection`; `active_style` and sheet rules replace it. `active_option(shown, preferred)` picks the key to make active: `preferred` while it is shown and enabled, otherwise the first enabled option.

The SearchableComboBox requires a stable nonempty `node.id`, a nonempty label and a toggle action. Keys must be nonempty and unique, every option needs a nonempty label and `active` must name a shown, enabled option. `disabled` disables the field and every option; `ComboBoxOption::disabled` disables one option. Invalid input returns `searchable_combobox_*` diagnostics through `Session::lower`; `searchable_combobox_list_id` is located at the list, the others at the field. A multiple-line query fails with `edit_lines`.

The field is a Row with centered alignment and a 4-unit gap unless `node.style` sets them. Generated IDs:

| ID | Part |
| --- | --- |
| `<id>` | The field, projected as an editable `combobox` |
| `<id>-label` | The display-none label Text naming the field |
| `<id>-field` | A Row that grows and clips, holding `<id>-value`, the presented query, and the muted `<id>-placeholder` while the query is empty |
| `<id>-arrow` | A 20-unit part holding a chevron icon that points down while closed and up while open |
| `<id>-list` | The anchored [Popup](popup-tooltip.md) `listbox`, at least as wide as the field through `popup_match_width`, with a display-none `<id>-list-title` |
| `<id>-option-<key>` | An `option` row with a `*`/blank marker and its `<id>-label-<key>` Text |
| `<id>-empty` | The muted `empty` Text while there are no options |

## Semantics and document vocabulary

The field projects the `combobox` role, named by its label. Its `value` is the presented query, including any IME preedit, and `expanded` is the open flag. While enabled it takes focus and exposes the ordinary `activate` action, which requests `actions.query`, and `expand` while closed or `collapse` while open, both requesting `actions.toggle`. So an agent opens the list with the semantic `expand` action and chooses an option by activating it. The field's Text parts are presentational.

An open list projects `listbox`, named by its title, without an action. Each option projects `option`, named by its label, with one `activate` action while enabled. Options never take focus: the active option is the listbox's one `selected` option. A closed list is display-none and has no entries. No controls or active-descendant relationship is introduced.

In UI JSON v1, the Box-only `edit_role` adds `combobox`. Like the other edit roles it requires `edit_value` and an activate action, reported as `edit_value` and `edit_action`. It also requires `expanded` (`combobox_state`), and it is the only edit role that may carry `expanded` and `expand`/`collapse` bindings; elsewhere they report `collection_state` and `collection_event`. The list uses the [ComboBox](combobox.md#semantics-and-document-vocabulary) listbox and option vocabulary, with `focusable: false` options. Semantic JSON v1 accepts the `expand` or `collapse` action of a combobox's current state; the role, `value`, `expanded` and `selected` round trip there, in Replay v1/v2, snapshot bundles, capability manifests, semantic diffs and inspection/invariant targets. Older readers reject the additions; existing documents keep their encoding.

## Wire input

### On the runtime facade

On the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) the runtime routes the list for a field with an ID and an `actions.active` command; register that command, or the presentation is rejected with `runtime_searchable_combobox`. Make the toggle command flip the open state and make an option active, and the active command set `Change::active()` as the active key:

```cpp
runtime.command(ui::Command("material.active", "Highlight material").run([&](ui::Change& change) {
    if (change.active()) change.set(active, *change.active());
}));
```

The runtime opens and closes the list through the field's `expand` and `collapse` actions and chooses through the option's command, with the keys, presses and hover below; typing reaches `actions.query` as ordinary text input. A host without the runtime wires it as follows.

### With your own dispatcher

Include [popup.hpp](../../include/kumihimo/input/popup.hpp) and retain a `SearchableComboBoxDispatcher` constructed with the field's ID, together with the `PointerDispatcher`, `FocusDispatcher` and [`TextPointerDispatcher`](text-number-input.md#wire-input) the field's editing uses.

1. Refresh the dispatcher on every accepted view, including closed ones and views without the field, and apply its `focus`. A `dismiss` from refresh means the field disappeared or became ineligible while the list was open: close it in host state and publish.
2. Dispatch it before ordinary pointer, text and focus input, passing current-snapshot focus. Keep at most one popup open and offer input to the open one.
3. Route committed text, editing keys, copy/paste and IME composition to the focused field as for a TextInput, through `actions.query`, including while the list is open. When a request changes the committed text, open the list and make the first enabled match active.
4. While the list is closed, Down or Alt+Down on the focused field and a primary press on `<id>-arrow` return `open` and `consumed`: run `actions.toggle`, for example through the field's `expand` action. Opening makes the chosen option active when it is shown.
5. While it is open, Up/Down and gamepad `Navigate` return the next or previous enabled option as `active` without wrapping, starting from the first or the last; pointer hover over an enabled option also returns it. Store the key and publish, keeping the active option in view with `scroll_into_view`. Home/End and Left/Right stay with the field's editing.
6. Enter and `Activate` return the active option's `activate` request as `action`; a pointer click on an option requests the same action through `PointerDispatcher`. After an accepted option command, store the key, close the list and show the chosen label in the query. A rejected command must not close the list.
7. Escape, `Cancel`, Alt+Up, a press on `<id>-arrow` and presses outside the field and list return consumed dismissal; reset ordinary pointer presses so later releases cannot click through. Tab/Shift-Tab, `FocusNext` and `FocusPrevious` return **unconsumed** dismissal: close, publish and refresh first, then forward the one sequential command. A press on the rest of the field stays ordinary input, so the text pointer dispatcher places the caret.

Whenever the list is closed, present the chosen option's label as the query, with a new revision when it changes so requests addressed to the replaced text reject. Selecting the whole label lets typing replace it. The [Inspector](inspector-hierarchy.md#material-searchable-combobox) does this in one function it applies before every presentation.

## Build and check

```powershell
cmake --build build --config Debug --target kumihimo_searchable_combobox_tests kumihimo_inspector_hierarchy
ctest --test-dir build -C Debug -R '^(searchable_combobox|inspector_hierarchy\..+)$' --output-on-failure --no-tests=error
```

The [owner fixture](../../tests/input/searchable_combobox_tests.cpp) covers composition and generated IDs, the placeholder, the chosen marker, the active style and option focusability, popup placement and width, semantics of the closed, open, empty and disabled parts, `search_options` and `active_option`, UI/Semantic JSON, inspection targets, Replay v1/v2 with `collapse` and option activation, opening by Down, Alt+Down and the arrow, caret presses on the query, non-wrapping movement that skips disabled options, choosing with Enter and Activate, hover, every dismissal path, refresh dismissal and lowering/document rejection.

Multiple selection, free text that is not one of the options, creating options, option groups, ranking or fuzzy matching, match highlighting, asynchronous option loading, a controls/active-descendant relationship, native accessibility and physical-input validation are not included. [Support](../reference/support-matrix.md) owns validation scope.
