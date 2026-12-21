# Current

## v0.9.0 candidate: Application Experience

Shift from widget coverage to making an ordinary desktop application comfortable to build, operate, inspect and verify.

### Composition and layout

Let an application lay out a whole screen, not only a left-aligned form, by composing general containers instead of computing coordinates. [Layout](../architecture/layout.md) already places flex rows and columns with wrapping, Grid, Stack, absolute, sticky and anchored boxes, aspect ratios and width layouts; what is missing is one public way to write them. The contracts belong to layout and the [UI model](../architecture/ui-model.md); this section names only outcomes.

- **One way to write layout.** Every property layout reads is writable from both authoring paths with one name and meaning. The [public Box](../architecture/ui-model.md#implemented-c-form-authoring) is in place, and every field layout reads has a [`.kumihimo` property](../architecture/ui-model.md#implemented-kumihimo-views) under its C++ name, checked by a parity test, except width layouts, which remain with adaptive screens.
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
