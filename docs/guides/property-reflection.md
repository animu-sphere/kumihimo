# Generate an Inspector from a property schema

Property reflection lets an application describe its object's editable properties once and have the Inspector generated from that description. [property_reflection.hpp](../../include/kumihimo/ui/property_reflection.hpp) has two parts that stay separate:

- A `PropertySchema` is static: each `ReflectedProperty` names its stable ID, caption, section, editor, base command, range or choices, reset value and optional hint. Nothing in it depends on a generation.
- `PropertyObservations` are one generation's values, keyed by property ID: the current value and, for numbers, the pending draft text.

`authoring::PropertyFields(schema, observations, props)` turns both into [PropertyGrid](grid.md#compose-property-rows) rows built from the ordinary widgets, so a generated Inspector lowers to the same document as the same widgets written by hand. The schema is also the one place the application reads ranges, choices, reset values and requested actions from, so it keeps no second table of them. The [Hierarchy / Inspector application](inspector-hierarchy.md#reflected-properties) generates both property sections this way.

## Declare the schema

```cpp
namespace ui = kumihimo::authoring;

const ui::PropertySchema schema = take(ui::PropertySchema::create(
    {{"general", "General"}, {"display", "Display"}},
    {{.id = "name", .caption = "Display name", .name = "Name", .section = "general", .command = "item.name"},
     {.id = "amount", .caption = "Amount", .section = "general", .editor = ui::PropertyEditor::slider,
      .command = "item.amount", .slider = {0, 100, 5}, .reset = 50},
     {.id = "position", .caption = "Position", .section = "general", .editor = ui::PropertyEditor::vector,
      .command = "item.position", .number = {-1000, 1000, 0.1}, .components = {{"x", "X"}, {"y", "Y"}, {"z", "Z"}},
      .reset = std::vector<double>{0, 0, 0}, .hint = "Enter applies, Esc reverts."},
     {.id = "purpose", .caption = "Purpose", .section = "display", .editor = ui::PropertyEditor::combo,
      .command = "purpose", .choices = {{"default", "Default"}, {"render", "Render"}},
      .reset = std::string("default")}}));
```

`id` becomes the editor's author ID, so keep it stable: styles, tests, Replay and agents find the editor by it. `caption` is the label in the caption column and `name` the editor's accessible name, which defaults to the caption. Sections are optional; without them every property leaves `section` empty.

The editor decides the widget, the observation alternative and the actions formed from `command`:

| `PropertyEditor` | Widget | Observation | Actions | Metadata |
| --- | --- | --- | --- | --- |
| `text` | [TextInput](text-number-input.md) | single-line `TextEditState` | `command` | |
| `multiline` | [TextEditor](text-editor.md) | multiple-line `TextEditState` | `command` | |
| `checkbox` | [Checkbox](checkbox-switch.md) | `bool` | `command` | |
| `toggle` | [Switch](checkbox-switch.md) | `bool` | `command` | |
| `slider` | Slider | `int` | `command` | `slider` |
| `number` | [NumberInput](text-number-input.md) | `NumberObservation` | `command` | `number` |
| `vector` | [VectorInput](vector-input.md) | one `NumberObservation` per component | `command.<key>` per component | `number`, `components` (2–4) |
| `choice` | [RadioGroup](radio-group.md) | chosen key | `command.<key>` per choice | `choices` |
| `combo` | [ComboBox](combobox.md) | chosen key | `command.toggle`, `command.<key>` per choice | `choices` |
| `color` | [ColorPicker](color-picker.md) | `HsvColor` | `command.toggle`, `command.area`, `command.hue` | |
| `searchable_combo` | [SearchableComboBox](searchable-combobox.md) | chosen key | `command.search`, `command.toggle`, `command.active`, `command.<key>` per choice | `choices` |
| `file_path` | [FilePathInput](file-path-input.md) | single-line `TextEditState` | `command`, `command.browse` | `file` |

`reset` is what Reset restores, of the alternative the editor presents: a string for text, file path, choice, combo and searchable combo, a bool, an int on a slider stop, a double or one double per component within the number range, or a valid `HsvColor`. A property without one, such as a display name, is never reset and never counts as modified.

`create` rejects an invalid schema with diagnostics located under `/sections/<i>` or `/properties/<i>`: empty or repeated IDs, keys and labels (`property_schema_id`, `property_schema_section`, `property_schema_choices`, `property_schema_components`), an empty caption or command, an undeclared section, a slider step that does not divide its range or reversed number bounds (`property_schema_range`), choices, components or file chooser options on an editor that does not use them (`property_schema_metadata`), file chooser options that [`check_file_dialog_options`](file-path-input.md#open-the-hosts-chooser) rejects (`property_schema_file`, located under `/properties/<i>/file`), a combo choice keyed `toggle` or a searchable combo choice keyed `toggle`, `search` or `active`, an action that two properties would request (`property_schema_action`) and a reset value of the wrong alternative or outside the range, stops, choices or components (`property_schema_reset`).

## Observe and compose

Observe the shown object's properties each time you compose:

```cpp
ui::PropertyObservations observe(const Item& item) {
    std::vector<ui::NumberObservation> position;
    for (std::size_t axis = 0; axis < 3; ++axis) position.push_back({item.position[axis], item.position_draft[axis]});
    return {{"name", item.name}, {"amount", item.amount}, {"position", std::move(position)}, {"purpose", item.purpose}};
}

auto fields = take(ui::PropertyFields(schema, observe(item),
                                      {.section = section,
                                       .control_classes = {"control"},
                                       .popup = {.classes = {"popup"}},
                                       .open = purpose_open ? std::optional<std::string>("purpose") : std::nullopt,
                                       .hint_classes = {"muted"}}));
std::vector<ui::Element> root{ui::PropertyGrid(std::move(fields.rows), {.node = {.id = "properties"}})};
for (auto& layer : fields.layers) root.push_back(std::move(layer));
```

Each property gives one row, in declaration order, limited to `section` when it is not empty:

- The caption is a Label `<id>-caption` naming the editor's Tab stop: the editor itself, a vector's first component `<id>-<key>` or a choice group's chosen option `<id>-option-<key>`. A number or vector whose draft differs from its accepted value's text is *pending*, and its caption reads `<caption> *`.
- A property with a `hint` is followed by a wide `<id>-hint` Text with `hint_classes`, spanning both columns.
- `control_classes` go on every editor that is one control box. Vector and choice editors are groups, so their components and options keep only their generated IDs. A file path editor is a group too; it passes them to its `<id>-path` field and `<id>-browse` button, and its caption names `<id>-path`.
- ComboBox and SearchableComboBox lists and ColorPicker panels come back in `layers`. Compose them anywhere below the root, as for the widgets themselves, such as right after the PropertyGrid; `popup` styles them and `open` names the one property whose popup is open.
- A file path presents `statuses[<id>]`, the host's observation of its path such as `File not found.`, as its `<id>-status` Text while it is not empty. The host opens the chooser for `command.browse` from the property's `file` options.
- A searchable combo presents `queries[<id>]`, the field's query, which is view state rather than an observation: the host edits it through `command.search` and shows the chosen label in it while the list is closed. Its list shows `search_options` of the choices for that query, and `active` names the open list's active option, which the runtime facade asks to move through `command.active` with `Change::active()`.

Two hooks change a row without leaving the schema. `captions` replaces a property's generated Label with an authored Element, such as a Row holding a status mark and a Label for the same editor. `styles` sets the instance style of an editor node, such as a choice group laid out in a row; use it for styles a widget sets itself, which a style sheet rule cannot replace. `max_field_height` [limits the height](text-editor.md#limit-its-height) of every multiple-line text field.

`PropertyFields` checks the observations first. It rejects a property without one (`property_observation_missing`), an ID the schema does not declare (`property_observation_unknown`), the wrong alternative (`property_observation_type`) and a vector of the wrong size (`property_observation_components`), all at `/observations/<id>`. It also rejects an undeclared section (`property_fields_section`), a caption or style for an unknown property (`property_fields_caption`, `property_fields_style`) an `open` property that has no popup (`property_fields_open`), a composed searchable combo without a query or a query for any other property (`property_fields_query`), and a status for anything but a file path property (`property_fields_status`). `check_observations` runs the observation checks alone. Values themselves, such as a slider value between stops or an invalid color, are validated by the editors when the form is lowered.

## Derive the rest from the schema

- **Actions.** `schema.actions()` lists every action the generated editors can request; add them to the `ValidationContext` and the command registry instead of listing them again. `property_actions(property)` gives one property's.
- **Modified state.** `modified(schema, observations)` is true when Reset would change any property: a value other than its reset value, or a number draft other than the reset value's canonical text. `modified(property, value)` and `pending(value)` answer for one property.
- **Reset.** Read each reset value from `schema.find(id)->reset` with `std::get` of the editor's alternative.

The host still owns the object, the commands that change it, editing and parsing of drafts, and which section and popup are shown. Executing a requested action is unchanged: route it to the property's command as for any hand-written editor.

## Edit shader parameters

[shader_parameter_editor.hpp](../../include/kumihimo/ui/shader_parameter_editor.hpp) generates the schema from a shader's [reflected manifest and editor metadata](../architecture/rendering.md#implemented-shader-parameter-editor-metadata), so a shader tool edits a [procedural fill or custom shape](../architecture/ui-model.md#implemented-c-form-authoring) request with these editors:

```cpp
auto editor = take(ui::shader_parameter_schema(aurora, {.id = "aurora", .command = "shader", .owner = 1000}));
for (const auto& action : editor.schema.actions()) runtime.command(/* store Change::edited() as drafts[action] */);

auto observed = take(ui::shader_parameter_observations(editor, values, drafts));
ui::Element panel = take(ui::ShaderParameterEditor(editor, observed));
ui::Element preview = ui::Stack({}).fill(ui::Shader("aurora").params(values).fallback(navy));

// On Enter for a field: parse its draft and replace that number or component.
auto next = ui::commit_shader_parameter(editor, values, action, drafts.at(action).text);
```

- **Schema.** `shader_parameter_schema(declaration, {id, command, owner})` gives each parameter a property `<id>-<name>` requesting `<command>.<name>`. A number is a `number` editor within its editor range (the step defaults to a hundredth of it) or within finite float bounds; a point is a `vector` of `x` and `y`; a color a `vector` of linear-light `r`, `g`, `b` and straight `a` in [0, 1]. The editor label is the caption, the description the hint and the default the reset value. Groups become sections keyed and labelled by the group, with ungrouped parameters in `General`; without groups there are no sections. Textures are host-selected images, so they get no editor and are listed in `unsupported`. An invalid declaration is rejected with its own diagnostics.
- **Observations.** `shader_parameter_observations(editor, values, drafts)` observes a request's named values. `drafts` holds pending text by the action that edits it, `<command>.<name>` or `<command>.<name>.<key>`; any other number shows its value's canonical text under one of the text-edit owner IDs counted from `owner`, one per number and component in declaration order. A missing or mistyped value is `shader_parameter_value` at `/values/<name>`, and a draft for another action `shader_parameter_draft` at `/drafts/<action>`.
- **Commit.** `commit_shader_parameter(editor, values, action, text)` parses the text with the property's range and returns the values with that number or component replaced. Unparsable or out-of-range text fails as `parse_number` does, and an action of no edited parameter as `shader_parameter_action`; the caller keeps its values.
- **Composition.** `ShaderParameterEditor(editor, observations, props)` is a Column `<id>` with the `PropertyFields` rows in a PropertyGrid `<id>-grid`, then a `<id>-<name>-unsupported` Text for each unsupported parameter, saying the host supplies it.

Give the runtime the shader's declarations with `RuntimeOptions::shaders` and the preview's request is checked against them, so values that new declarations no longer satisfy are rejected and the last accepted values and paint stay. The [owner checks](../../tests/ui/shader_parameter_editor_tests.cpp) cover the schema, observations and commits, and a shader tool that types, commits and is refused on the runtime; no application uses the editor yet.

## Limits

The schema covers host object properties edited through these twelve editors. It does not describe Kumihimo's own node properties, which [property metadata](../architecture/ui-model.md#implemented-property-metadata) owns. There are no read-only or derived properties, mixed values across several selected objects, per-property reset or override indicators, member-pointer binding, inheritance or source origins of values, and no inspection or capability-manifest record of the schema; the [proposal](../proposals/property-reflection.md) keeps them. [Owner checks](../../tests/ui/property_reflection_tests.cpp) cover schema validation and actions, observation checks, pending and modified states, rejection and equality with hand-written widgets for every editor.
