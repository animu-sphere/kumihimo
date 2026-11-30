# Current

## v0.7.0 candidate: Application Experience

Shift from widget coverage to making an ordinary desktop application comfortable to build, operate, inspect and verify.

### Next operation

Choose the next bounded editing or observation need from the [Hierarchy / Inspector application](../guides/inspector-hierarchy.md) or the [backlog](backlog.md). [Snapshot bundles](../architecture/inspection.md#implemented-snapshot-bundle-tooling) can now be captured, verified and compared, so a change to an [Inspector scenario](../guides/inspector-hierarchy.md#snapshot-bundles) can be checked from files.

### CI and build throughput

Integration Debug was cancelled at its 45-minute job limit while Release took about 27 minutes ([run 46281507293](https://github.com/animu-sphere/tessera/actions/runs/46281507293)). Keep every existing check: remove repeated work first, build once where possible and run tests independently. Record elapsed time and total runner time separately, and judge each step from [measurements](../guides/development.md#ci-scopes-and-reproducible-measurements) on the same revision and runner type.

In order:

1. Profile the slowest Debug Inspector smoke cases and exports (scenario construction, replay, layout, paint, CPU raster, image encoding, JSON) and remove the cause instead of raising timeouts; a case whose Debug cost falls returns from the [extended checks](../guides/development.md#ci-scopes-and-reproducible-measurements) to Integration Debug. With four test workers, Debug `Full core` tests took 1252 s on one hosted runner and did not finish in 1715 s on slower ones ([comparison](../reference/support-matrix.md#hosted-ci-parallelism-2026-11-30)).
2. Dispatch Integration with `generator: ninja` beside a Visual Studio dispatch of the same revision, at build parallelism 2 and 4, and make Ninja the default for main pushes only if it shortens the suite and consumer jobs; Nightly then keeps the Visual Studio generator. A warm [`compiler_cache: sccache`](../guides/development.md#compiler-cache) cut hosted Ninja build time to 21 % and job time from 69.5 to 30.2 minutes ([measurement](../reference/support-matrix.md#hosted-compiler-cache-measurement-2026-11-30)). If Ninja becomes the default, measure the cache on a later revision and enable it for main pushes only if it still shortens the jobs; also find out whether the cold run's cache write errors come from concurrent writes and how to reduce them.
3. Measure precompiled headers, include reduction, test executable consolidation and build-once/test-many separately, and adopt only what measurably helps.

Exit criteria: Integration Release and the full-coverage Debug runs of Nightly and release complete every existing check, and Integration Debug every check that is not extended, without a test or job timeout, every check's new location is traceable, and each suite runs alone locally and in CI.

Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
