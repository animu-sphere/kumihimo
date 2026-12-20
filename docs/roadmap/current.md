# Current

## v0.9.0 candidate: Application Experience

Shift from widget coverage to making an ordinary desktop application comfortable to build, operate, inspect and verify.

### Widget styling and the UI Kit

Make an ordinary desktop application look refined without application-specific styling, while keeping its appearance replaceable through the same public styling model. Favor quiet surfaces, precise typography and spacing, restrained accents and clear interaction feedback. The contract belongs to [styling](../architecture/styling.md); this section names only outcomes.

- **Parts for every widget.** Expose each generated node a host may want to restyle as a [public part](../architecture/styling.md#implemented-widget-parts) of its widget, listed by `kumihimo_view schema` for view widgets. Move replaceable appearance into widget defaults, leaving what behavior decides as instance declarations. Convert widgets that still hard-code a look, or that can be restyled only through generated IDs, one at a time, each in its own pull request.
- **A coherent, replaceable default look.** The widget defaults read one typed semantic token set: surfaces, text, accent and on-accent colors, borders, focus, interaction states, spacing, corner radius and font roles. The default and dark palettes share the same widget defaults and styling contracts. Overrides use the existing style rules, parts, variants and state rules; there is no second styling engine or renderer-specific widget theme. Changing appearance preserves behavior, identity and semantics.
- **UI Kit reference application.** A [reference application](../guides/development.md#examples) in `examples/ui-kit` presents every default widget in a `.kumihimo` view, with the C++-only widgets beside them. It shows the applicable enabled, hovered, focused, pressed, disabled, selected, empty and invalid states, both themes, and a small composed desktop screen, and includes a brand-token and part-style example that uses only the public styling surface. Each widget is still proven by its owner test and guide, not by an example of its own.

Exit criteria:

- The UI Kit covers every widget kind that `kumihimo_view schema` lists and the C++-only widgets; their applicable states and default appearance can be inspected in one reference application.
- Switching between the default and dark themes changes only token values. Controls and overlays have readable text, discernible focus and selection, and no unintended fixed light surface. Geometry, typography and spacing follow the shared defaults, and a composed screen demonstrates the coherent look.
- A brand palette and a representative part and state override change appearance without changing behavior, command paths or semantic identity. Widgets without classes and both authoring paths use the same contract.
- Named snapshot scenarios of the UI Kit in both themes are checked in CI, so a change to the default look can be reviewed in a [snapshot diff](../guides/inspector-hierarchy.md#snapshot-bundles). Owner tests cover theme replacement and the interaction guarantees it touches.
- The styling page lists, for every widget, its public parts and the tokens its defaults read. Usage, support claims and delivered changes stay with their owners.

### Composition and layout

Let an application lay out a whole screen, not only a left-aligned form, by composing general containers instead of computing coordinates. [Layout](../architecture/layout.md) already places flex rows and columns with wrapping, Grid, Stack, absolute, sticky and anchored boxes, aspect ratios and width layouts; what is missing is one public way to write them. The contracts belong to layout and the [UI model](../architecture/ui-model.md); this section names only outcomes.

- **A public Box.** A general container in the C++ API and `.kumihimo`, the counterpart of a Web `div`, whose style chooses its layout: a flex row or column, wrapping, Grid or Stack. Row, Column, Stack and Grid stay as shorthands for the same node, reusing what the existing compositions lower to, not as separate layout kinds.
- **One way to write layout.** Every property layout reads (direction, wrapping, alignment, grow and shrink, gap, padding and margin, minimum and maximum sizes, aspect ratio, Grid placement and stacking order) is writable from both authoring paths with one name and meaning.
- **Thin helpers only where they read better.** Helpers such as Center or AspectRatio are added only where they are clearer than a styled Box, and each lowers to a Box and its style without a node kind of its own.
- **Surface and Card.** Compositions of a Box and the [widget tokens](../architecture/styling.md#implemented-widget-looks) `surface`, `border`, `surface_radius` and `surface_padding`, restyled through parts and the ordinary style rules like any widget.
- **Overlap, clipping and scrolling together.** Absolute positioning, overlapping Stack children, stacking order, clipping and scroll containers combine within one screen, with paint, hit testing and semantic bounds in agreement.
- **Adaptive screens.** A screen rearranges as the window resizes through width layouts and wrapping, without the host recomputing coordinates.
- **Reference.** The UI Kit's composed desktop screen grows into an application screen with a header, sidebar, toolbar, card grid and footer, so the [examples policy](../guides/development.md#examples) needs no new example.

Exit criteria:

- A screen with a header, sidebar, toolbar, card grid and footer is written in the UI Kit's `.kumihimo` view and in C++ without application coordinate calculation, and both give the same geometry.
- The screen keeps a usable arrangement at narrow, medium and wide window sizes; named snapshot scenarios at those sizes are checked in CI.
- Owner tests cover nesting, resizing, paint order and hit testing of composed containers, including overlapping, clipped and scrolled children.
- Box, the helpers, Surface and Card are listed by `kumihimo_view schema`, shown in the UI Kit and covered by the layout and UI model pages; a parity test shows each layout property with one name and meaning in both authoring paths.

Container queries, custom layout policies and the other extensions remain [backlog candidates](backlog.md#p0--composition-and-layout).

### Next operation

Choose the next bounded editing or observation need from the [Hierarchy / Inspector application](../guides/inspector-hierarchy.md) or the [backlog](backlog.md). [Snapshot bundles](../architecture/inspection.md#implemented-snapshot-bundle-tooling) can now be captured, verified and compared, so a change to an [Inspector scenario](../guides/inspector-hierarchy.md#snapshot-bundles) can be checked from files.

Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
