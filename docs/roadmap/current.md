# Current

## v0.7.0 candidate: Application Experience

Shift from widget coverage to making an ordinary desktop application comfortable to build, operate, inspect and verify.

### Next operation

Choose the next bounded editing or observation need from the [Hierarchy / Inspector application](../guides/inspector-hierarchy.md) or the [backlog](backlog.md). [Snapshot bundles](../architecture/inspection.md#implemented-snapshot-bundle-tooling) can now be captured, verified and compared, so a change to an [Inspector scenario](../guides/inspector-hierarchy.md#snapshot-bundles) can be checked from files.

### Installed SDK

Release the [installed package](../guides/development.md#install-workflow): the [release workflow](../guides/development.md#release-workflow) builds the binary SDK archive, checks it with the [installed consumer](../guides/development.md#install-workflow) and attaches it to the release. What remains is the release itself.

Exit criteria:

- Binary SDK archives for the supported environment are attached to GitHub Releases with their extraction checks.

Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
