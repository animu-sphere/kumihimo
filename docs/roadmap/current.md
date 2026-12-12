# Current

## v0.7.0 candidate: Application Experience

Shift from widget coverage to making an ordinary desktop application comfortable to build, operate, inspect and verify.

### Next operation

Choose the next bounded editing or observation need from the [Hierarchy / Inspector application](../guides/inspector-hierarchy.md) or the [backlog](backlog.md). [Snapshot bundles](../architecture/inspection.md#implemented-snapshot-bundle-tooling) can now be captured, verified and compared, so a change to an [Inspector scenario](../guides/inspector-hierarchy.md#snapshot-bundles) can be checked from files.

### `.kumihimo` Phase 1: shared types and checks

Check the [Settings starter](../guides/settings-starter.md)'s and the first app's views and a [LinePlot](../guides/line-plot.md) against shared types, as [language Phase 1](../proposals/kumihimo-language.md#reference-phases) states. Built-in kinds are already [published as descriptors](../architecture/ui-model.md#implemented-kumihimo-views).

- [Typed view interface](../proposals/kumihimo-language.md#typed-view-interface): a view declares the read inputs, writable bindings and commands it needs, with a migration from implicit name resolution. Done when mount rejects a missing or mismatched host contract before publication and the Settings starter's view declares its own.
- [Check command](../proposals/kumihimo-language.md#cli): parse, resolution and type checks of a view and its imports, the widget descriptors as JSON, machine-readable diagnostics and CI exit statuses, beside `kumihimo_view format`. Done when CI checks every repository view and reports a mistake at its file, line and column.

Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
