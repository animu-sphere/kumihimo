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

### Next operation

Choose the next bounded editing or observation need from the [Hierarchy / Inspector application](../guides/inspector-hierarchy.md) or the [backlog](backlog.md). [Snapshot bundles](../architecture/inspection.md#implemented-snapshot-bundle-tooling) can now be captured, verified and compared, so a change to an [Inspector scenario](../guides/inspector-hierarchy.md#snapshot-bundles) can be checked from files.

Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
