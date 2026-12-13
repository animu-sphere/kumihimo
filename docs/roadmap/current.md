# Current

## v0.9.0 candidate: Application Experience

Shift from widget coverage to making an ordinary desktop application comfortable to build, operate, inspect and verify.

### Widget styling and the UI Kit

Give every widget one styling model, so an application changes its look through theme tokens and `.kumihimo` styles instead of per-widget props or generated IDs. The rules belong on the [styling](../architecture/styling.md) page; this section names only the outcomes.

- **Parts for every widget.** Each generated node a host may want to restyle is a [public part](../architecture/styling.md#implemented-widget-parts) of its widget, listed by `kumihimo_view schema` for view widgets. Its look (colors, sizes, spacing, typography) is a widget default, and only what behavior decides stays an instance declaration. Widgets that still hard-code a look, or that can be restyled only through generated IDs, are converted one at a time, each in its own pull request.
- **Default look from theme tokens.** The widget defaults read one named token set (surfaces, text, accent, borders, focus ring, spacing, corner radius and font roles), so a dark or brand theme restyles every widget by replacing tokens instead of overriding each widget.
- **UI Kit reference application.** A [reference application](../guides/development.md#examples) in `examples/ui-kit` shows every default widget in a `.kumihimo` view, in its enabled, hovered, focused, pressed, disabled, selected, empty and invalid states, and switches between the default and a dark theme. It catalogs the default look; each widget is still proven by its owner test and guide, not by an example of its own.

Exit criteria:

- The UI Kit shows every widget kind that `kumihimo_view schema` lists, and the C++-only widgets beside them.
- Switching the UI Kit to the dark theme changes only token values, and no widget shows a fixed light surface or text that cannot be read on it.
- Named snapshot scenarios of the UI Kit in both themes are checked in CI, so a change to a widget's default look shows in a [snapshot diff](../guides/inspector-hierarchy.md#snapshot-bundles).
- The styling page lists, for every widget, its parts and the tokens its defaults read.

### Next operation

Choose the next bounded editing or observation need from the [Hierarchy / Inspector application](../guides/inspector-hierarchy.md) or the [backlog](backlog.md). [Snapshot bundles](../architecture/inspection.md#implemented-snapshot-bundle-tooling) can now be captured, verified and compared, so a change to an [Inspector scenario](../guides/inspector-hierarchy.md#snapshot-bundles) can be checked from files.

Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
