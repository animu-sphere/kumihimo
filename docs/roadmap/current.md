# Current

## v0.7.0 candidate: Application Experience

Shift from widget coverage to making an ordinary desktop application comfortable to build, operate, inspect and verify.

### Next operation

Choose the next bounded editing or observation need from the [Hierarchy / Inspector application](../guides/inspector-hierarchy.md) or the [backlog](backlog.md). [Snapshot bundles](../architecture/inspection.md#implemented-snapshot-bundle-tooling) can now be captured, verified and compared, so a change to an [Inspector scenario](../guides/inspector-hierarchy.md#snapshot-bundles) can be checked from files.

### CI and build throughput

Integration Debug was cancelled at its 45-minute job limit while Release took about 27 minutes ([run 46281507293](https://github.com/animu-sphere/tessera/actions/runs/46281507293)). Keep every existing check: remove repeated work first, build once where possible and run tests independently. Record elapsed time and total runner time separately, and judge each step from [measurements](../guides/development.md#ci-scopes-and-reproducible-measurements) on the same revision and runner type.

In order:

1. Profile the slowest Debug Inspector smoke cases and exports (scenario construction, replay, layout, paint, CPU raster, image encoding, JSON) and remove the cause instead of raising timeouts. With four test workers, Debug `Full core` tests took 1252 s on one hosted runner and did not finish in 1715 s on slower ones ([comparison](../reference/support-matrix.md#hosted-ci-parallelism-2026-11-30)).
2. Replace the cumulative `tessera_wide_tests` → `tessera_fixture_tests` → `tessera_pr_tests` targets with independent suite targets and CTest labels, keeping the existing names as aggregates, and check from the `--show-only=json-v1` inventory that every test belongs to exactly one CI suite.
3. Share one scenario run across each Inspector scenario's snapshot, capabilities and semantic-diff exports, with outputs shown to be identical.
4. Add a Nightly workflow before moving any heavy Debug check out of Integration.
5. Compare Ninja with MSVC through `CMakePresets.json`, then opt-in `sccache`, keeping the Visual Studio generator in a scheduled job.
6. Measure precompiled headers, include reduction, test executable consolidation and build-once/test-many separately, and adopt only what measurably helps.

Exit criteria: Integration Debug and Release complete every existing check without a test or job timeout, every check's new location is traceable, and each suite runs alone locally and in CI.

Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
