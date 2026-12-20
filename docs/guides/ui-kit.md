# UI Kit

The [UI Kit](../../examples/ui-kit/main.cpp) is a reference application that shows every widget in the default look on one screen. Use it to see how a change to a widget's default appearance looks next to every other widget, and to compare that look before and after the change in a [snapshot diff](inspector-hierarchy.md#snapshot-bundles). Each widget's behavior is proven by its owner test and described in its own guide, not here.

## What the screen shows

- **View widgets.** [ui-kit.kumihimo](../../examples/ui-kit/ui-kit.kumihimo) shows every widget kind that `kumihimo_view schema` lists, grouped into cards by family. Each kind's sample has the kind's name in kebab case as its ID, such as `combo-box` for ComboBox.
- **C++-only widgets.** The cards below the view show the public widgets of the [C++ authoring API](../architecture/ui-model.md#implemented-c-form-authoring) that a view cannot write, such as ListView, DataGrid, MenuBar and StatusBar. The host composes them with the same runtime, beside the composed view, and they use the view's card styles. The `cpp_widgets` table in `main.cpp` lists them. A widget that the screen does not show yet, such as an overlay that needs an open-state scenario of its own, is marked pending with the reason.

Only the gallery frame is styled: the canvas, the cards and the headings read the [widget tokens](../architecture/styling.md#implemented-widget-looks) `canvas`, `surface`, `border`, `text`, `text_secondary` and `text_muted` for color and `gap`, `gap_large`, `surface_radius` and `surface_padding` for spacing, and the canvas sets the `ui` font role's 14 units as the body size every widget inherits. The widgets carry no style of their own, so the screen shows the look that their widget defaults give them. The one exception is the `button-primary` sample, whose `Primary` style reads `accent` and `on_accent` to show how an application builds a variant on the tokens.

[reference.png](../../examples/ui-kit/reference.png) is a reference image of the look the default theme aims for, in dark and light, with its tokens and type scale. It is a design target, not a screenshot: the screen does not reproduce it, and no check compares against it.

## Run it

Build Release, then run it without arguments to check the inventory and focus:

```powershell
cmake --build build --config Release --target kumihimo_ui_kit
& .\build\Release\kumihimo_ui_kit.exe
```

It fails when the screen does not show a kind that the schema lists, or a C++-only widget that the table does not mark pending, and names the ID to add. A new view widget kind therefore fails the UI Kit until a sample of it is added to the view. It prints which C++-only widgets are shown and which are pending.

It then focuses each control the screen exposes as focusable, one at a time, on a fresh screen in the default theme and again in the dark theme. It fails when focusing a control changes no resolved style, and names every control whose focus is not visible, so a widget that can take focus must show it.

## Snapshot scenarios

`--snapshot <scenario> <directory>` writes a [snapshot bundle](../architecture/inspection.md#implemented-snapshot-bundle-tooling) of the scenario's screen without opening a window. Read `g0/tree.txt` first, then `g0/frame.png`:

```powershell
& .\build\Release\kumihimo_ui_kit.exe --snapshot baseline build\ui-kit\before
# Change a widget's default look, rebuild, then:
& .\build\Release\kumihimo_ui_kit.exe --snapshot baseline build\ui-kit\after
& .\build\Release\kumihimo_snapshot.exe diff build\ui-kit\before build\ui-kit\after
```

| Scenario | Screen |
| --- | --- |
| `baseline` | The launch state in the default theme |
| `dark` | The launch state in `dark_theme()`: every color token switches and every box stays where it is |
| `brand` | `default_theme()` with a teal `accent` and `focus` and a 12-unit `control_radius`, as a host brand would set them |
| `states` | The `button` sample focused, `button-cancel` hovered and the toolbar's `toolbar-add` pressed, beside the disabled `button-disabled`; the view's `button-off`, `checkbox-disabled`, `radio-group-option-print` and `slider-disabled` are disabled with `disabled: true` |

The screen is 1360 by 1500 logical units at scale 1. Text uses the placeholder shaper's metrics. On Windows, the glyphs come from installed fixed-pitch fonts, as in the [Inspector's bundles](inspector-hierarchy.md#snapshot-bundles); elsewhere they are synthetic marks. Equal builds write byte-identical bundles. Usage and exit statuses are in `kumihimo_ui_kit --help`.

To add a scenario, add it to the `scenarios` table in `main.cpp` and to `KUMIHIMO_UI_KIT_SCENARIOS` in [ExampleTests.cmake](../../cmake/testing/ExampleTests.cmake); the [testing guide](testing.md#verification-ownership) lists the checks.
