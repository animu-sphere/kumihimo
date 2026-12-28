# TextInput and NumberInput

`authoring::TextInput` and `authoring::NumberInput` present a host-owned `TextEditState` as a labelled single-line input. TextInput edits a string directly; NumberInput edits a text draft that the host parses into its own accepted number. The [Inspector](inspector-hierarchy.md#scale-number-input) uses a TextInput for the item name and a NumberInput for Scale. Number inputs can also be [scrubbed with the pointer](#scrub-with-the-pointer). For vec2/vec3/vec4 values, [VectorInput](vector-input.md) composes one compact number input per component.

## Compose an input

```cpp
namespace ui = kumihimo::authoring;
auto name = ui::TextInput("Name", item.name, "item.name", {.node = {.id = "name"}});
auto scale = ui::NumberInput("Scale", item.scale_draft, "item.scale", {.node = {.id = "scale"}});
```

The label is a `Value<std::string>`. The edit state and `TextInputProps::disabled` (`NumberInputProps` is the same type) are a `Value<TextEditState>` and a `Value<bool>`, so literals, state and computed values all work. Register the action in the validation context and command registry. Lowering validates the state with the [logical editor](../architecture/input.md#implemented-logical-string-editing) and never advances its revision. Both inputs present single-line states; a `TextLines::multiple` state fails with `edit_lines`, and multiple-line text uses a [TextEditor](text-editor.md). An open [composition](../architecture/input.md#implemented-ime-composition-state) presents its preedit.

Both inputs require a stable nonempty ID; lowering without one fails with `text_input_id` or `number_input_id`. Reserve the generated IDs:

- **TextInput.** A Column of `<id>-label` and an `<id>-field` Row that holds the `<id>-value` Text (presented text), which grows. By default an unnamed Text also shows `Selection <anchor>:<caret>` or `Composition <begin>:<end> caret <caret>`. Set `show_selection_details = false` for a compact field. The same option applies to TextEditor.
- **NumberInput.** A Row (default gap 6, centered) of `<id>-label`, an `<id>-field` Row that grows and holds the `<id>-value` draft Text, then two 20-unit-wide presentational step parts, `<id>-decrease` (`-`) and `<id>-increase` (`+`). It shows no selection or caret; the host owns any caret presentation.

Other styles, classes and source use `Props`. A malformed or foreign edit state fails at the generated value Text's `text` property, with the caller's source when supplied.

## Restyle its parts

Both inputs, and a [TextEditor](text-editor.md), name `label`, `field` and `value` as [parts](../architecture/styling.md#implemented-widget-parts), so `of_class("Form::field")` styles the field of every input with the class `Form`; a NumberInput's step parts take none. The `field` carries the text field [look](../architecture/styling.md#implemented-widget-looks): a `surface` fill inside a 1-unit `border` border with `control_radius` corners, `control_padding` and at least `control_height`. Its border turns `border_strong` while the input is hovered and `focus` while it is focused, matched on the input, since the input and not the field takes focus; the value keeps the input's text color, so a rule on the input still colors it, and a disabled input's value turns `text_disabled`. A TextInput's label sits `gap_small` above its field. A theme or sheet rule on the part replaces the look as for any widget default, but a rule's `focus` state never matches the part, so restyle the focused border through the `focus` token.

## Semantics and document vocabulary

A TextInput projects the `text_input` role and a NumberInput the `number_input` role. Each is named only by its label through `labelled_by` and carries `value`: the presented text, including any preedit. For a NumberInput this is the draft text, not a parsed or accepted number. While enabled it exposes focus and one ordinary `activate` action. The label, value, selection and step Text are presentational. A disabled input stays exposed with its value but without actions or focus.

In UI JSON v1, the Box-only string `edit_role` is `text_input` or `number_input` (or a [TextEditor](text-editor.md)'s `text_editor`), paired with the Box-only string `edit_value`. Each requires the other and an activate action, and an edit role cannot combine with a toggle or collection role, `modal`, `separator` or `scrollbar`. Both roles and `value` round trip in Semantic JSON v1, Replay v1/v2 and inspection/invariant targets. Older readers reject the additions; existing documents keep their encoding.

This replaces the earlier TextInput projection, in which the field was a button whose content name joined label, value and selection, such as `Username Ada Selection 3:3`. Observe the label name and `value` instead, and the selection Text in the document.

## Parse and step numbers

NumberInput does not own a number. The host keeps the accepted value next to its draft and uses three helpers:

- `parse_number(range, text)` accepts the whole string as locale-independent ASCII `-?(0|[1-9][0-9]*)(\.[0-9]+)?` within the inclusive `NumberRange` bounds. Whitespace, `+`, exponents, leading zeros, NaN/infinity and empty text fail with `number_syntax`; finite values outside the bounds fail with `number_out_of_range`. Negative zero becomes zero.
- `format_number(value)` returns the shortest fixed decimal that round-trips the value, with zero as `0`.
- `step_number(range, value, steps)` adds `steps * step`, clamps to the bounds and keeps the decimal places of the value and step, so `0.2 + 0.1` yields `0.3`. It does not snap direct entry to the step grid.

An invalid range (nonfinite bounds, minimum above maximum or a nonpositive step) fails with `number_range`.

## Bind the draft and the value

On the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade), a NumberInput can be bound to both its draft and its accepted value, and the runtime then runs the commit policy below for you:

```cpp
auto bias_draft = app.state("bias_draft", *app.text_edit_state("0.5").value);
auto bias = app.state("bias", 0.5f);
auto field = ui::NumberInput("Shadow bias", ui::bind(bias_draft), ui::bind(bias), {0, 1, 0.01},
                             {.node = {.id = "bias"}});
```

Seed every draft with `Runtime::text_edit_state`, which gives it an owner of its own, or with `make_text_edit_state` and an owner the host never reuses; a plain `TextEditState{}` has no owner, so `mount` rejects it as `text_edit_state` at its state. Reset a draft the same way. Its generated command `state.bias_draft` edits the draft. For Enter, Up/Down, the step parts and a scrub, it parses the draft (or the scrub's origin) with the range, applies or steps it, then sets the value and the draft's `format_number` text. Escape sets the draft to the value's shortest decimal text, such as `0.3` for `0.3f`. Bind a `double` where a float would round what a person types, such as a time code: `16777217` and `12.1` then arrive as typed, and in a view the limits keep their digits too. A draft that is not a number in the range fails the change and stays as typed. The value is not watched, so a host that sets the value sets the draft's text too. An invalid range fails with `number_range` where the control is lowered. A [`.kumihimo` view](../architecture/ui-model.md#implemented-kumihimo-views) writes the same control as `NumberInput { label draft: bind(...) value: bind(...) min max step }`.

### Apply when focus leaves

`NumberInputProps::apply_on_blur`, or `apply_on_blur: true` in a view, also applies a typed draft when focus leaves the input: by Tab, by a press elsewhere, when a Modal opens or when a change focuses another control. A press on a Button applies the draft before the Button's command runs, and a command that Enter or a shortcut requests without moving focus does not see it.

- A draft that is not a number in the range returns to the value, as with Escape.
- A draft that already holds the value, or that nobody changed since focus arrived, requests nothing. A host that moves the value while the input has focus, such as a playing timeline, therefore keeps its value.
- An open composition is dropped first; the text typed before it is applied.
- Escape and `Cancel` that close the [FloatingPanel](floating-panel.md), [Dialog or Modal](modal-dialog.md) around the input first return its draft to the value, so nothing is applied and the input shows the value when the panel opens again. Its close button and every other way out apply the draft.
- A disabled input, or one that the same change removes, keeps its draft as typed.

A VectorInput's option applies to each of its components, also between them. Without it, the draft stays pending after focus leaves. Only an input bound to its value takes the option; others are rejected with `number_apply_on_blur`, since their host writes the command and decides when to apply a draft.

## Wire input

On the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) the runtime routes a NumberInput's keys and step parts for you. Its command receives editing keys and text as `Change::edited()`, and unmodified Up/Down, Enter and Escape and a primary press on `<id>-decrease` or `<id>-increase` as `Change::adjust()`: a `NumberAdjust` that applies the draft, reverts it or steps it by `steps`. Parse the draft with the field's range, apply or step it with `step_number`, or take the accepted value for a revert, then set the value and its `format_number` text; fail the change for an invalid draft, which then stays as typed. The press focuses the input and its release activates nothing; Enter and Escape repeats are taken without a request. A host without the runtime routes input itself as below.

- Keep the ordinary `PointerDispatcher` and `FocusDispatcher`. Each input is one Tab stop. A press on any part presses the input owner; activating the field supplies no edit payload, so the host treats it as focus only.
- While an input is focused, map committed `TextInput` events and editing keys (Left/Right/Home/End with optional Shift, Backspace/Delete, Control+A) to revision-addressed `TextEditRequest`s before navigation, and execute them through the input's command.
- For a NumberInput, map unmodified Enter to apply (parse the draft, accept it, replace the draft with `format_number` text) and Escape to revert the draft to the accepted text. Up/Down and presses on the step parts parse the draft, call `step_number` and accept the result. An invalid draft rejects apply and step and stays as typed. The host hit-tests `<id>-decrease`/`<id>-increase` on primary press; the parts have no action of their own.
- Execute each request with `CommandSnapshot::resolve_action` and `CommandExecutor`, then recompose. A rejected command leaves the accepted value and draft unchanged.

## Scrub with the pointer

On the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) the runtime routes scrubbing for you. The input's command receives each request as `Change::scrub()`, the draft text when the scrub started and the whole steps from it: parse the origin, apply `step_number(range, origin, steps)`, set the value and its `format_number` text, and fail the change for an invalid origin, which ends the scrub. A host without the runtime routes it itself as below.

Include [number_drag.hpp](../../include/kumihimo/input/number_drag.hpp) and retain one `NumberDragDispatcher` for all number inputs. It adds a horizontal drag to NumberInputs and [VectorInput](vector-input.md) components without changing their parts or semantics.

1. Dispatch it before ordinary pointer routing and refresh it at every accepted view. A primary press on an input's label, field or own padding returns `consumed` and `focus`: focus the input, as a click would. Step parts and other controls are not targets, so their presses keep their ordinary meaning.
2. When a result reports `started`, parse the draft and record that value, with the input that `action` addresses, as the scrub's origin. An invalid draft cannot scrub: call `reset()` and report the rejection, leaving the draft as typed.
3. When a result carries `steps` and `action`, compute `step_number(range, origin, steps)` and, if it differs from the accepted value or the draft is pending, accept it through the input's command, replacing the draft with `format_number` text as a step does. A rejected command should `reset()` the dispatcher.
4. A result with `canceled` carries 0 steps when the value moved, restoring the origin; `ended` clears the origin. Escape before the press becomes a scrub, Tab, typing and other keys end capture without consuming the event, so they reach the input as usual.

By default the press must travel 3 logical units horizontally before it scrubs, and each further 4 units is one step; `NumberDragOptions` sets both. Steps count from the press position, so dragging back returns through the same values, and clamped values repeat without a command. Show a horizontal resize cursor over `number_drag_target` hits and during capture where the platform has one. Pointer scrubbing has no keyboard equivalent beyond Up/Down.

## Build and check

```powershell
cmake --build build --config Debug --target kumihimo_edit_input_tests kumihimo_number_drag_tests kumihimo_inspector_hierarchy
ctest --test-dir build -C Debug -R '^(edit_input|number_drag|inspector_hierarchy\..+)$' --output-on-failure --no-tests=error
```

The [scrubbing fixture](../../tests/input/number_drag_tests.cpp) covers targets, click versus threshold, truncated steps through each input's command, cancellation, replacement and rejection; the [runtime fixture](../../tests/ui/runtime_tests.cpp) covers the same through `Change::scrub()`. The [owner fixture](../../tests/input/edit_input_tests.cpp) covers composition and generated IDs, NumberInput geometry, reactive draft and preedit values, semantics, disabled inputs, Tab and pointer targeting, the number grammar, canonical text and steps, UI/Semantic JSON, inspection/invariant targets, Replay v1/v2 and lowering/document/snapshot rejection.

Multiple-line text (see [TextEditor](text-editor.md)), a generated caret for NumberInput, increment/decrement or numeric range semantics, modifier-scaled or vertical scrubbing, pointer caret placement, locale-aware number formats, native editable accessibility and physical-input validation are not included. [Support](../reference/support-matrix.md) owns validation scope.
