# Checkbox and Switch

`authoring::Checkbox` and `authoring::Switch` compose one controlled Boolean from ordinary Boxes and Text. They share a contract and differ only in presentation. The [Inspector](inspector-hierarchy.md#shadows-switch) uses a Checkbox for Enabled and a Switch for Cast shadows.

## Compose a controlled Boolean

```cpp
namespace ui = kumihimo::authoring;
auto enabled = ui::Checkbox("Enabled", item.enabled, "item.enabled", {.node = {.id = "enabled"}});
auto shadows = ui::Switch("Cast shadows", item.shadows, "item.shadows", {.node = {.id = "shadows"}});
```

The label is a `Value<std::string>`. The checked value and `CheckboxProps::disabled` (`SwitchProps` is the same type) are `Value<bool>`, so literals, state and computed values all work. The host owns the value and its command. Register the action in the validation context and command registry. Activation requests the command and never writes the value; the host inverts its observation and recomposes, or the next lowering reads the updated state.

Both controls require a stable nonempty ID; lowering without one fails with `checkbox_id` or `switch_id`. Generated IDs are `<id>-label` for both, plus `<id>-marker` for a Checkbox and `<id>-track` and `<id>-thumb` for a Switch. The owner is a Row with an 8-unit gap that centers its parts vertically unless `Props::style` sets `gap` or `align`. Other styles, classes and source use `Props`.

- **Checkbox.** A 16-unit marker Box, `<id>-marker`, followed by the label Text. The marker has a 1-unit edge and 4-unit corners and paints a check mark in its text color, which stays transparent until the Checkbox is checked. A checked marker fills with the accent color and paints the check in the on-accent color. The marker and label are the [parts](../architecture/styling.md#implemented-widget-parts) `marker` and `label`: each takes the class `<class>::marker` or `<class>::label` for each class of the Checkbox. Their look reads the [widget tokens](../architecture/styling.md#implemented-widget-looks), so a theme recolors them and a `selected` rule on the marker gives the checked marker its own face.
- **Switch.** A 32×18 track with 3-unit padding and a 9-unit corner radius, then the label. The track's 12-unit circular thumb sits at the start while off and at the end while on. The track fills with `border_strong` while off and `accent` while on, and the thumb with `knob`, light in both palettes; a disabled track keeps its look at half opacity. The track, thumb and label are [parts](../architecture/styling.md#implemented-widget-parts) `track`, `thumb` and `label`, and these looks are widget defaults, chosen by the value, so a rule for `<class>::track` replaces them and a rule with the `selected` state gives the checked track its own look. A `.kumihimo` view writes `Switch { id: snap  label: "Snap"  on: bind(snap) }` and restyles it with a style's `part track { ... selected { ... } }` blocks.

A checked read from a foreign or expired reference fails at the owner's `selected` property, with the caller's source when supplied.

## In a `.kumihimo` view

A [view](../architecture/ui-model.md#implemented-kumihimo-views) binds a state with `checked: bind(<state>)`, or `on: bind(<state>)` on a Switch, and activation toggles that state. Where the host decides, such as for a command that can be refused, or for one control per record, give the value to show and the command to request instead:

```kumihimo
for setting in settings {
    Checkbox {
        key: setting.key
        id: "setting-" + setting.key
        label: setting.label
        checked: setting.on
        on activate: settings.set(key: setting.key)
    }
}
```

The value is a bool, or a name or an expression that reads one, and the presented value changes only when the host's data does. `on activate` with a bound state, and a value that is neither bound nor has `on activate`, are reported.

## Semantics and document vocabulary

A Checkbox projects the `checkbox` role and a Switch the `switch` role. Each is named by its label, or by `CheckboxProps::accessible_name` in its place, through `labelled_by` and carries `selected` as its checked/on state. While enabled, it exposes one ordinary `activate` action and focus. The marker, track and thumb are presentational. A disabled control stays exposed with its state but without actions or focus.

In UI JSON v1, the Box-only string `toggle_role` is `checkbox` or `switch`. A toggle requires a `selected` boolean and an activate action, and cannot combine with a collection role, `modal`, `separator` or `scrollbar`. `selected` on any other Box still requires a list/tree item or radio. Both roles are serialized like every [semantic role](../architecture/semantics.md#implemented-prototype-projection). Older readers reject the additions; existing documents keep their encoding.

This replaces the earlier Checkbox projection, in which the control was a button whose content name included the marker, such as `[x] Enabled`. Observe the label name and checked state instead.

## Wire input

- Keep the ordinary `PointerDispatcher` and `FocusDispatcher`. As for other controls, the host focuses the pressed control; a press and release on any part, including the track, thumb or label, requests its action once.
- Each control is one ordinary Tab stop. `Activate` (map Enter/Space and gamepad A) requests the focused control's action. Arrows do not toggle.
- Execute returned requests with `CommandSnapshot::resolve_action` and `CommandExecutor`, then recompose with the new value. A rejected command leaves the accepted value unchanged.

Replay plays normalized activation and semantic action steps through the same dispatchers; host-built replacement views carry the accepted value.

## Build and check

```powershell
cmake --build build --config Debug --target kumihimo_toggle_tests kumihimo_inspector_hierarchy
ctest --test-dir build -C Debug -R '^(toggle|inspector_hierarchy\..+)$' --output-on-failure --no-tests=error
```

The [owner fixture](../../tests/input/toggle_tests.cpp) covers composition, reactive and literal values, Switch thumb geometry and track color, semantics, disabled controls, keyboard and pointer activation on every Switch part, UI/Semantic JSON, inspection/invariant targets, Replay v1/v2 and lowering/document rejection.

A mixed/indeterminate state, checkbox groups, automatic toggling without a host command, thumb drag or animation, native accessibility and physical-input validation are not included. [Support](../reference/support-matrix.md) owns validation scope.
