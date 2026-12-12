# Current

## v0.7.0 candidate: Application Experience

Shift from widget coverage to making an ordinary desktop application comfortable to build, operate, inspect and verify.

### Next operation

Choose the next bounded editing or observation need from the [Hierarchy / Inspector application](../guides/inspector-hierarchy.md) or the [backlog](backlog.md). [Snapshot bundles](../architecture/inspection.md#implemented-snapshot-bundle-tooling) can now be captured, verified and compared, so a change to an [Inspector scenario](../guides/inspector-hierarchy.md#snapshot-bundles) can be checked from files.

### Installed SDK

Extend the [installed core package](../guides/getting-started.md#use-an-installed-kumihimo) to the optional modules and publish it, following slices 4 to 6 of the [installed SDK proposal](../proposals/installed-sdk.md#slices). The reference consumer is the [installed consumer](../guides/development.md#install-workflow), extended to each new component.

Exit criteria:

- `vulkan` and `fonts` package components install and are found alone or together, configuring and linking without a GPU.
- The Vulkan primitive shaders, host shader functions, schemas and the `kumihimo_snapshot` and `kumihimo_view` tools work from a moved prefix.
- Binary SDK archives for the supported environment are attached to GitHub Releases with their extraction checks.

Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
