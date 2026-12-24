# Current

## v0.10.0 candidate: Application Experience

Shift from widget coverage to making an ordinary desktop application comfortable to build, operate, inspect and verify.

### Component and style foundation

Let an application split its UI into components and style files that stay independent of each other, before the [later steps](backlog.md#order-across-areas) build on them. Components with typed props, command and binding props, slots, imports and qualified IDs, and [styles scoped to their file](../architecture/styling.md#implemented-style-scopes) in both authoring paths, are [in place](../architecture/ui-model.md#implemented-kumihimo-views); [instance state](../architecture/ui-model.md#implemented-component-scopes-and-instance-state) belongs to one component instance in both too, and a component passes typed slot props to the content its caller writes; what is missing is a reference application that uses them. The design belongs to the [language](../proposals/kumihimo-language.md#components-props-and-slots) and [C++ authoring](../proposals/cpp-authoring.md#proposed-state-identity-scopes-and-structural-composition) proposals and the contract to the [UI model](../architecture/ui-model.md#state-and-reconciliation); this section names only outcomes. Each slice is its own pull request.

- **Reference.** The [Settings starter](../guides/settings-starter.md), whose components already span several files, and the [UI Kit](../guides/ui-kit.md)'s application screen, which exists in both authoring paths. No new example is needed.

Exit criteria:

- A reference application uses instance state and slot props, and its checks cover them.
- Existing views and examples keep their presentation, or the changelog gives the migration.

### Next operation

Choose the next bounded editing or observation need from the [Hierarchy / Inspector application](../guides/inspector-hierarchy.md) or the [backlog](backlog.md). [Snapshot bundles](../architecture/inspection.md#implemented-snapshot-bundle-tooling) can now be captured, verified and compared, so a change to an [Inspector scenario](../guides/inspector-hierarchy.md#snapshot-bundles) can be checked from files.

Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
