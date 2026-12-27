# VectorInput

`authoring::VectorInput` presents a labelled vec2, vec3 or vec4 of numbers. Each component is a compact number input with its own host-owned draft and command, so a host edits X, Y and Z exactly as it edits a [NumberInput](text-number-input.md). The [Inspector](inspector-hierarchy.md#position-vector-input) uses one for each item's Position.

## Compose a vector

```cpp
namespace ui = kumihimo::authoring;
auto position = ui::VectorInput("Position",
                                {{"x", "X", item.position_draft[0], "item.position.x"},
                                 {"y", "Y", item.position_draft[1], "item.position.y"},
                                 {"z", "Z", item.position_draft[2], "item.position.z"}},
                                {.node = {.id = "position"}});
```

Supply two to four `VectorComponent` records. Each has a `key`, unique and nonempty within the vector, a `Value<std::string>` label, a `Value<TextEditState>` draft and an action. Register every component action in the validation context and command registry. `VectorInputProps` (the same type as `NumberInputProps`) supplies node props, a `Value<bool>` disabled flag that disables every component and, for [bound components](#bind-the-components), `apply_on_blur`. Lowering validates each draft with the [logical editor](../architecture/input.md#implemented-logical-string-editing) and never advances its revision.

The vector requires a stable nonempty ID. Lowering rejects a missing ID with `vector_input_id`, fewer than two or more than four components with `vector_input_components`, and empty or duplicate keys with `vector_input_keys`. A malformed draft fails at its component's generated value Text. Reserve the generated IDs:

- `<id>`: a Row holding `<id>-label` and `<id>-fields`.
- `<id>-fields`: a growing Row holding the components in declared order.
- `<id>-<key>`: a centered component Row of `<id>-<key>-label` and an `<id>-<key>-field` Row that grows, clips its content and holds the `<id>-<key>-value` draft Text.

Components have a zero width basis and equal grow, so they share the fields row equally whatever their drafts' lengths. Give the vector an assigned or stretched width, such as a Grid column; its natural width does not include the components. The row direction, centered alignment and 6-unit gap of `<id>` and the 4-unit gaps of `<id>-fields` and each component are widget defaults, which rules and props replace. There are no step parts. Each component's field carries the [text field look](text-number-input.md#restyle-its-parts). Style the parts by ID, or by the [part](../architecture/styling.md#implemented-widget-parts) classes `label`, `fields` and `component`, whose own `label`, `field` and `value` take `<class>::component::<part>`; for example, hide `<id>-label` when a neighboring label already names the vector, as the Inspector does. A hidden label still names the group.

## Fit a narrow panel

The label and the fields share one row, which leaves three components little room in a panel around 300 units wide. Stack the label above the fields and tighten the parts from a rule, or from a `.kumihimo` style:

```kumihimo
style Setting {
    direction: column
    align: start
    part component {
        gap: 2
        part field { padding: 4 6 }
    }
}
```

`align: start` moves the label to the leading edge; the fields fill the width of the vector in either direction. Put `direction` and `align` in a [`width_layout`](../architecture/layout.md#implemented-width-layouts) block to stack only below a width. In C++ the same rules select `Setting` and `Setting::component::field`, or `VectorInputProps::node.style` sets the direction. A host that calls `resolve_styles` itself passes `Presentation::defaults`, which hold the default arrangement.

## Semantics and document vocabulary

The owner projects the additive `group` role from the Box-only `collection_role: group`, named by `<id>-label` and without actions, value or selection. Each component projects a `number_input` under it, named by its own label (X, Y, Z) and carrying its draft text as `value`; while enabled it exposes focus and one ordinary `activate` action. Component labels and drafts are presentational. A disabled vector keeps its components exposed with their values but without actions or focus.

In UI JSON v1 a group carries no activate action, and no collection role, including a group, may appear inside a toolbar. Components use the ordinary `edit_role: number_input` vocabulary. The role is serialized like every [semantic role](../architecture/semantics.md#implemented-prototype-projection).

## Wire input

On the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) each component's command receives its edits as `Change::edited()` and its Up/Down, Enter and Escape as `Change::adjust()`, as a [NumberInput's](text-number-input.md#wire-input) do. A host without the runtime routes input itself:

- Keep the ordinary `PointerDispatcher` and `FocusDispatcher`. Each component is its own Tab stop in declared order. A press on any part of a component presses that component; the group label is not a press target. Activating a component supplies no edit payload, so the host treats it as focus only.
- While a component is focused, route committed text, editing keys, Enter, Escape and Up/Down to that component's draft and command exactly as for a [NumberInput](text-number-input.md#wire-input), using `parse_number`, `format_number` and `step_number` with the component's range.
- Execute each request with `CommandSnapshot::resolve_action` and `CommandExecutor`, then recompose. A rejected command leaves every accepted value and draft unchanged.
- To scrub, route pointers through the same `NumberDragDispatcher` as NumberInputs; see [Scrub with the pointer](text-number-input.md#scrub-with-the-pointer). A press on a component's label (such as X) or field scrubs that component only, through its own command and range.

## Bind the components

On the runtime facade, a VectorInput can bind each component's draft and value, sharing one `NumberRange`:

```cpp
auto direction = ui::VectorInput("Key direction",
                                 {{"x", "X", ui::bind(x_draft), ui::bind(x)},
                                  {"y", "Y", ui::bind(y_draft), ui::bind(y)},
                                  {"z", "Z", ui::bind(z_draft), ui::bind(z)}},
                                 {-1, 1, 0.05}, {.node = {.id = "key"}});
```

Each component's generated command commits its own draft to its own float or double value, as a [NumberInput bound to its draft and value](text-number-input.md#bind-the-draft-and-the-value) does. Enter, Up/Down, Escape and a scrub on one component change only that component, and a draft that is not a number stays as typed. A [`.kumihimo` view](../architecture/ui-model.md#implemented-kumihimo-views) writes the same control as a `VectorInput` with `min`, `max` and `step` and one `Component { key label draft: bind(...) value: bind(...) }` per component. Seed each draft with `Runtime::text_edit_state`, as for a [NumberInput](text-number-input.md#bind-the-draft-and-the-value): an unseeded draft is rejected at mount, even inside a collapsed section that does not show it yet.

## Build and check

```powershell
cmake --build build --config Debug --target kumihimo_vector_input_tests kumihimo_inspector_hierarchy
ctest --test-dir build -C Debug -R '^(vector_input|inspector_hierarchy\..+)$' --output-on-failure --no-tests=error
```

The [owner fixture](../../tests/input/vector_input_tests.cpp) covers two, three and four components, generated IDs and sources, equal component geometry and clipped fields, group and component semantics, reactive drafts, disabled vectors, Tab order and pointer targeting, UI/Semantic JSON, inspection/invariant targets, Replay v1/v2 and lowering/document/snapshot rejection.

Linked or uniform editing across components, per-component step parts, a generated caret and native editable accessibility are not included. [Support](../reference/support-matrix.md) owns validation scope.
