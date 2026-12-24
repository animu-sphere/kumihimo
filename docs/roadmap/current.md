# Current

## v0.10.0 candidate: Application Experience

Shift from widget coverage to making an ordinary desktop application comfortable to build, operate, inspect and verify.

### Component and style foundation

Let an application split its UI into components and style files that stay independent of each other, before the [later steps](backlog.md#order-across-areas) build on them. Components with typed props, command and binding props, slots, imports and qualified IDs are [in place](../architecture/ui-model.md#implemented-kumihimo-views), and an imported file can already hold only styles and tokens; what is missing is loading such a file without a view, keeping its names to itself, and state that belongs to one component instance. The design belongs to the [language](../proposals/kumihimo-language.md#style-modules-and-scopes) and [C++ authoring](../proposals/cpp-authoring.md#proposed-state-identity-scopes-and-structural-composition) proposals and the contracts to [styling](../architecture/styling.md#proposed-style-scopes) and the [UI model](../architecture/ui-model.md#state-and-reconciliation); this section names only outcomes. Each slice is its own pull request, in this order.

- **Style modules.** A `.kumihimo` file of styles and tokens loads without a view, so a C++ UI and a `.kumihimo` view share one file.
- **Scoped styles.** A style belongs to the file that declares it. Two files can use one style name, sharing across files is explicit, and a component is restyled from outside through its public parts, tokens and variants.
- **Component identity and state.** Instances of one component keep their IDs, commands and local UI state apart in both authoring paths, through C++ identity scopes and keyed `ForEach`, `.kumihimo` component-local state, and slot props that pass a value back to the caller.
- **Reference.** The [Settings starter](../guides/settings-starter.md), whose components already span several files, and the [UI Kit](../guides/ui-kit.md)'s application screen, which exists in both authoring paths. No new example is needed.

Exit criteria:

- The UI Kit's application screen takes its styles from one style module in its `.kumihimo` view and its C++ twin, and both resolve to the same styles and geometry.
- Two imported files that declare one style name style only their own elements; a host class of that name takes neither. Owner tests fix the order among theme, host sheet, scoped style, state and instance values.
- `kumihimo_view check` accepts a style module by itself and locates missing files, import cycles, repeated names and wrong types in it.
- Reordering keyed instances keeps focus, an uncommitted edit and local state with their item; removing and adding one again, changing its key or changing its kind starts fresh; repeated keys are diagnosed. Owner tests cover both authoring paths.
- Existing views and examples keep their presentation, or the changelog gives the migration.

### Next operation

Choose the next bounded editing or observation need from the [Hierarchy / Inspector application](../guides/inspector-hierarchy.md) or the [backlog](backlog.md). [Snapshot bundles](../architecture/inspection.md#implemented-snapshot-bundle-tooling) can now be captured, verified and compared, so a change to an [Inspector scenario](../guides/inspector-hierarchy.md#snapshot-bundles) can be checked from files.

Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
