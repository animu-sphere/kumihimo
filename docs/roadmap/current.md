# Current

## v0.7.0 candidate: Application Experience

Shift from widget coverage to making an ordinary desktop application comfortable to build, operate, inspect and verify.

### Next operation

Choose the next bounded editing or observation need from the [Hierarchy / Inspector application](../guides/inspector-hierarchy.md) or the [backlog](backlog.md). [Snapshot bundles](../architecture/inspection.md#implemented-snapshot-bundle-tooling) can now be captured, verified and compared, so a change to an [Inspector scenario](../guides/inspector-hierarchy.md#snapshot-bundles) can be checked from files.

### Installed SDK

Make Kumihimo usable as an installed CMake package beside source consumption, following slices 1 to 3 of the [installed SDK proposal](../proposals/installed-sdk.md#slices). The reference consumer is an independent project that finds an installed, moved prefix with `find_package(kumihimo CONFIG REQUIRED)` alone.

Exit criteria:

- The consumer gets `kumihimo::core` from `find_package`, builds and runs core-only after the prefix is moved, and no installed file names the source or build tree.
- Existing `add_subdirectory` and FetchContent consumers keep working, and an embedded configure registers no install rules.
- A version mismatch, a missing dependency and an unknown or uninstalled component produce diagnostics.
- Debug and Release installed into one prefix do not collide.
- CI runs the installed consumer, and a guide documents installed consumption.

Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
