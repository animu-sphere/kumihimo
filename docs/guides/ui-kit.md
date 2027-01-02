# UI Kit

The [UI Kit](../../examples/ui-kit/main.cpp) is a reference application that shows every widget in the default look on one screen, and an application screen composed from containers. Use it to see how a change to a widget's default appearance looks next to every other widget, and to compare that look before and after the change in a [snapshot diff](inspector-hierarchy.md#snapshot-bundles). Each widget's behavior is proven by its owner test and described in its own guide, not here.

## What the screen shows

- **Title.** The [Kumihimo mark](../assets/README.md#logo) stands beside the screen's name. It is an [SVG icon](vector-image.md) in the accent color, so it changes with the theme.
- **View widgets.** [ui-kit.kumihimo](../../examples/ui-kit/ui-kit.kumihimo) shows every widget kind that `kumihimo_view schema` lists, grouped into cards by family. Each kind's sample has the kind's name in kebab case as its ID, such as `combo-box` for ComboBox. An open Dialog covers the screen, and a FloatingPanel, a Tooltip, a DragPreview, a Menu and a ContextMenu lie over it, so their samples are composed only on the screens of the `dialog`, `panel` and `overlays` [scenarios](#snapshot-scenarios), which the `view_overlays` table names.
- **C++-only widgets.** The cards below the view show the public widgets of the [C++ authoring API](../architecture/ui-model.md#implemented-c-form-authoring) that a view cannot write, such as ListView, DataGrid, Breadcrumb and StatusBar. The host composes them with the same runtime, beside the composed view, and they use the view's card styles. The `cpp_widgets` table in `main.cpp` lists them. The overlays are composed only while open, so each is shown on the screen of the [snapshot scenario](#snapshot-scenarios) that opens it, which the table names: Popup and Portal in `overlays`, and Modal and CommandPalette, which each cover the screen, in `modal` and `palette`.

- **Application screen.** [app-screen.kumihimo](../../examples/ui-kit/app-screen.kumihimo) is an ordinary desktop application's screen: a header, a sidebar, a toolbar, a grid of [Cards](../architecture/ui-model.md#implemented-c-form-authoring) and a footer, laid out by containers alone, without coordinates. Below 640 units the body stacks the sidebar above the main area and the sidebar lays its links out in a row, through [`width_layout` blocks](../architecture/ui-model.md#implemented-kumihimo-views); the card grid repeats columns at least 220 units wide as its width fits; the main area scrolls the cards it cannot show; the application's name is [letter-spaced](../architecture/text.md#implemented-letter-spacing); and the footer's project path ends with an [ellipsis](../architecture/text.md#implemented-ellipsis) where it does not fit. `AppScreen` in `main.cpp` composes the same screen in C++, writing each layout field under the same name. Both forms take their paint from one [style module](../architecture/ui-model.md#implemented-kumihimo-views), [app-screen.style.kumihimo](../../examples/ui-kit/app-screen.style.kumihimo), which the view imports and the C++ form loads by itself.

Only the gallery frame is styled: the canvas, the cards and the headings read the [widget tokens](../architecture/styling.md#implemented-widget-looks) `canvas`, `surface`, `border`, `text`, `text_secondary` and `text_muted` for color and `gap`, `gap_large`, `surface_radius` and `surface_padding` for spacing, and the canvas sets the `ui` font role's 14 units as the body size every widget inherits. The widgets carry no style of their own, so the screen shows the look that their widget defaults give them. The one exception is the `button-primary` sample, whose `Primary` style reads `accent` and `on_accent` to show how an application builds a variant on the tokens. The `table-striped` sample beside the Table turns on the widget's own `striped: true` option, the one row decoration that is off by default.

[reference.png](../../examples/ui-kit/reference.png) is a reference image of the look the default theme aims for, in dark and light, with its tokens and type scale. It is a design target, not a screenshot: the screen does not reproduce it, and no check compares against it.

[themes.kumihimo](../../examples/ui-kit/themes.kumihimo) declares the kit's brand in a light and a dark appearance as [authored themes](../architecture/styling.md#implemented-authored-themes). `main.cpp` loads the file and holds no color of its own.

## Run it

Build Release, then run it without arguments to check the inventory and focus:

```powershell
cmake --build build --config Release --target kumihimo_ui_kit
& .\build\Release\kumihimo_ui_kit.exe
```

It fails when the screen does not show a kind that the schema lists, or the screen a table names does not show its widget, and names the ID to add. A new view widget kind therefore fails the UI Kit until a sample of it is added to the view. It prints where each C++-only widget is shown.

It then focuses each control the screen exposes as focusable, one at a time, on a fresh screen in the default theme and again in the dark theme, and then each control that a scenario's screen adds, such as an open menu's items. A control the scenario already focused, such as an opened menu's first item, is compared with focus on another control. It fails when focusing a control changes no resolved style, and names every control whose focus is not visible, so a widget that can take focus must show it.

It then lays out the application screen at the three window sizes of its scenarios, from the view and from C++, and fails unless both give every box the same geometry. One view runtime is also resized from the widest size to the narrowest and must match a fresh runtime at each, so the screen rearranges without the host recomputing anything. At each size the header must be at the top and the footer at the bottom, no box may be wider than the window, the sidebar must be 200 units wide beside the main area or, below 640 units, above it with its links in a row, and the cards must be in the number of columns the size names.

Then it switches the running application screen from `Brand` to `BrandDark` and back, in the view and in C++, and fails unless both forms take the same styles each time and no box moves.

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
| `brand` | The `Brand` theme of `themes.kumihimo`: the default palette with a teal `accent` and `focus` and a 12-unit `control_radius` |
| `brand-dark` | Its `BrandDark` theme: the same brand over the dark palette |
| `states` | The `button` sample focused, `button-cancel` hovered and the toolbar's `toolbar-add` pressed, beside the disabled `button-disabled`; the view's `button-off`, `checkbox-disabled`, `radio-group-option-print` and `slider-disabled` are disabled with `disabled: true` |
| `rows` | The ListView's unselected `list-view-item-overlay` hovered below its selected row, and the TreeView's selected `tree-view-item-cube` focused, so hover, selection and focus show side by side |
| `overlays` | The MenuBar's File menu open with its first item focused, a `popup` below the Spinner, a `tooltip` beside `button-primary`, a `menu` beside the ListView with a disabled item, a `context-menu` with check and radio items at the TreeTable's center, a `drag-preview` card at the center of the ListView with virtual rows and a `portal` card at the top right |
| `choices` | The `dropdown` expanded and the `combo-box` and `searchable-combo-box` lists open, each with its chosen option checked, and the MenuBar's File menu open with its Open Recent submenu beside it |
| `modal` | A `modal` holding a progress card over the scrim |
| `dialog` | A `dialog` with a title, a message and Discard and Save buttons |
| `panel` | A `floating-panel` with a title, a close button and a body that scrolls, dragged by its header from the top right |
| `palette` | A `command-palette` with categories, shortcuts, a disabled row, the active row and a detail line |
| `app-narrow` | The application screen at 480 by 800: the sidebar's links in a row above one column of cards, which the main area scrolls |
| `app-medium` | The application screen at 800 by 700: the sidebar beside two columns of cards |
| `app-wide` | The application screen at 1280 by 800: the sidebar beside four columns of cards |
| `edges` | The [edge board](#edge-board) in the default theme, at scales 1, 1.25, 1.5, 2 and 3 |
| `edges-dark` | The edge board in the dark theme, at the same scales |

The gallery is 1360 by 1540 logical units at scale 1, the application screen is the size its scenario names, and the edge board is 640 by 756. Without `--fonts`, text uses the placeholder shaper's metrics. On Windows, the glyphs come from installed fixed-pitch fonts, as in the [Inspector's bundles](inspector-hierarchy.md#snapshot-bundles); elsewhere they are synthetic marks. Equal builds write byte-identical bundles. Usage and exit statuses are in `kumihimo_ui_kit --help`.

### Real fonts

Add `--fonts <backend>` to measure and draw the scenario's text with pinned real fonts, to judge typography, or a change that moves text:

```powershell
& .\build\Release\kumihimo_ui_kit.exe --snapshot baseline build\ui-kit\fonts --fonts builtin
```

The fonts are the [default fonts](../architecture/text.md#implemented-default-fonts), Inter and JetBrains Mono, with the [Japanese pack](../architecture/text.md#implemented-japanese-font-pack) from `third_party/fonts`, and every theme the screen shows carries their [font roles](../architecture/text.md#implemented-font-roles). No system font is read, so equal builds write byte-identical bundles on any machine. A run fails when shown text has a character that no pinned font has.

| Backend | Text service | Build |
| --- | --- | --- |
| `builtin` | The [builtin font shaper](../architecture/text.md#implemented-builtin-font-shaper), named `reference-fonts-builtin` in the manifest | The default build |
| `profile` | A sealed [font profile](../architecture/text.md#implemented-in-process-font-profile) over HarfBuzz and FreeType, whose digest the recording declares as `font-profile:reference-fonts` | `KUMIHIMO_BUILD_FONTS=ON`, in the [fonts workflow](development.md#optional-fonts-workflow) |

The manifest's `font_backend` names the libraries that drew the text and their versions. `kumihimo_snapshot diff` compares bundles of one backend and version, and refuses to judge bundles of different ones.

### Edge board

`EdgeBoard` in `main.cpp` shows how the shared primitives draw edges, for a change to [fills, borders, strokes, shadows or clips](../architecture/rendering.md#implemented-draw-list-contract): corner radii with and without a border, border widths down to half a unit and past the box, boxes a quarter, half and three quarters of a unit off a whole position, two of them with a focus ring, translucent paint, shadows, gradient borders with a ring and a gauge's arc, a gradient outline, clips that share an edge, masks that fade a box with its content, a color matrix that grays one, a blur that softens one, and a few widgets in their default look with one focused. The samples set no antialiasing, so they show what an application gets without asking.

Its bundles hold one generation per scale, in the order above; the first line of each `g<n>/tree.txt` names the scale. Compare the images before and after a change as for any scenario, magnified without smoothing. They come from the CPU renderer; agreement with Vulkan is checked by the [rendering owners](testing.md#look-and-effect-verification).

### Add a scenario

Add it to the `scenarios` table in `main.cpp`, or a window size of the application screen to its `app_sizes` table, and to `KUMIHIMO_UI_KIT_SCENARIOS` in [ExampleTests.cmake](../../cmake/testing/ExampleTests.cmake); the [testing guide](testing.md#verification-ownership) lists the checks.
