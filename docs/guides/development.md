# Development

Start with [current work](../roadmap/current.md) and the code/docs near the change. Consult [architecture](../architecture/overview.md) for structural changes and the affected contract, such as [UI model](../architecture/ui-model.md), before changing its boundary. Adopted tool/dependency requirements are owned by [dependencies](../reference/dependencies.md); validated configurations and results are owned by [support](../reference/support-matrix.md).

For a copyable application project, begin with [Getting Started](getting-started.md) and the [first-app walkthrough](first-app.md). The repository workflow below is for core development and broader fixtures.

## Core build workflow

Run these PowerShell commands from the repository root, with the toolchain recorded in support installed:

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
& .\build\Debug\kumihimo_first_app.exe
& .\build\Debug\kumihimo_tool_panel.exe
```

The default configuration enables the core, tests, and examples. Build output is under `build/Debug`; CTest logs are under `build/Testing/Temporary`. Examples describe their own output and placeholders. [CMakeLists.txt](../../CMakeLists.txt) connects the [options](../../cmake/KumihimoOptions.cmake), [core/compiler settings](../../cmake/KumihimoCore.cmake), [examples](../../cmake/KumihimoExamples.cmake), [runtime test registration](../../cmake/KumihimoTesting.cmake) and [independent consumers](../../tests/cmake/register.cmake); do not mirror their complete inventory here. These modules are included at the root to preserve existing target output and test working directories.

On the documented Windows x64 Visual Studio 2026 toolchain, the optional [core-dev preset](../../CMakePresets.json) provides the same core-only development configuration:

```powershell
cmake --preset core-dev
cmake --build --preset core-dev
ctest --preset core-dev
```

The `ninja-debug` and `ninja-release` presets configure the same options as single-configuration Ninja builds with the MSVC compiler `cl`, in `build-ninja-debug` and `build-ninja-release`, and write `compile_commands.json` there. Ninja does not set up the compiler environment itself: run them from a Developer PowerShell for x64, or import that environment into the current session first with the [MSVC environment script](../../scripts/import-msvc-environment.ps1), which keeps a session that already targets x64 and otherwise runs `vcvarsall.bat x64` from the newest Visual Studio installation with the C++ x64 tools:

```powershell
./scripts/import-msvc-environment.ps1
cmake --preset ninja-debug
cmake --build --preset ninja-debug
ctest --preset ninja-debug
& .\build-ninja-debug\kumihimo_first_app.exe
```

A Ninja build places executables directly in its build directory, not in a `Debug` or `Release` subdirectory; the paths elsewhere in this guide are those of the Visual Studio generator. Presets need CMake 3.21 or later; configuring without them keeps the declared 3.20 minimum.

`ninja-debug-sccache` and `ninja-release-sccache` are the same builds compiled through [sccache](#compiler-cache), which must be on PATH, in `build-ninja-debug-sccache` and `build-ninja-release-sccache`. They embed Debug debug information in each object file (`/Z7`) instead of a shared compiler PDB (`/Zi`), which sccache cannot cache; the linker still writes each program's PDB.

The presets are a local convenience, not a platform support claim. Project option defaults live in [KumihimoOptions.cmake](../../cmake/KumihimoOptions.cmake); the [measurement script](../../scripts/measure-core-ci.ps1) remains the authority for CI configuration, suite selection and parallelism and chooses the installed default Visual Studio generator unless given `-Generator ninja`. The `core-dev` preset pins the documented local Visual Studio generator; no preset selects a CI suite, and each runs the full inventory. Use ordinary configure arguments for other toolchains or optional modules.

The [tool-panel example](../../examples/tool-panel/main.cpp) is a scripted, core-only component/command host with placeholder text. Its source demonstrates keyed rows, reactive updates, explicit cleanup/publication and inspection; it opens no window.

## Examples

[examples](../../examples/) holds three kinds of program, each with an owning page and a CTest:

- The getting-started path: the [first app](first-app.md) and the copyable [Settings starter](settings-starter.md).
- Reference applications that grow with the library: the [Hierarchy / Inspector](inspector-hierarchy.md), the [UI Kit](ui-kit.md), which shows every widget in the default look and an application screen composed from containers, the [game UI](../integrations/game-ui.md#reference-application), and the consumer fixtures that the [integration pages](../integrations/) own, such as Settings, the tool panel, the editor prototype and the [renderer telemetry panel](renderer-diagnostics.md).
- Host integrations, which show what a host owns around a backend: the [Vulkan menu](../../examples/vulkan-menu/main.cpp) and the [external texture host](external-texture.md).

A widget or feature is shown by its contract test, its guide's code and its use in a reference application, not by an example of its own. Add an example only for a host, process or lifetime that no existing one can express; extend a reference application otherwise. The applications that the [latest-UI GPU regression](#latest-ui-gpu-regression) compares are [test fixtures](../../tests/render/latest_ui/fixtures.hpp), compiled only into that suite.

## Editor panel fixture

The [editor prototype](../../examples/editor-prototype/main.cpp) is a scripted core-only consumer of ordinary components, inspection and commands. Its [consumer boundary](../integrations/path-finder.md#implemented-in-process-panel-fixture) describes the panels, string Inspector and bounded source label reload. The preview loads the committed JSON path supplied by CMake, so execution does not depend on the working directory.

After the core build above, run it directly or through CTest:

```powershell
& .\build\Debug\kumihimo_editor_prototype.exe
ctest --test-dir build -C Debug -R '^editor_prototype$' --output-on-failure
```

Use `Release` for the other configuration. The executable checks panel invariants, schema/value/source observations, metadata preservation, shared eligibility, scalar editing, gesture history/cancellation, label Undo/Redo and branch truncation, label edit/removal/type replacement/restoration, parse/validation/layout/paint rejection, keyed state/focus retention, stale targets, async removal/recreation/shutdown and deterministic replay/CPU comparison. It prints a compact result and exits nonzero on a failed assertion. Source edits and images stay in memory; it opens no window and changes no fixture file. Evidence and configuration limits belong to [support](https://github.com/animu-sphere/kumihimo/blob/cf86d0992d0f81f606b557e46ad0ddcba758eaf7/docs/reference/support-matrix.md#editor-label-history-evidence--2026-10-16).

## Settings form fixture

The [Settings example](../../examples/settings/main.cpp) uses the [C++ form authoring API](../architecture/ui-model.md#implemented-c-form-authoring) for composition, named state and derived text. The application form and reusable row function are separate from its scripted host/verification code. Every scenario runs on the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade), which executes commands after normalized input dispatch and accepts a replacement only after preparing the complete presentation.

Run it through the ordinary core build:

```powershell
& .\build\Debug\kumihimo_settings.exe
ctest --test-dir build -C Debug -R '^(authoring|settings)$' --output-on-failure
```

Use `Release` for the other configuration. The executable prints its command/frame observations and exits nonzero on a failed check. It uses placeholder text and synthetic glyph coverage, captures in memory, and opens no window. The [consumer boundary](../integrations/settings-app.md#implemented-form-skeleton-boundary) owns its operations and replay limits; [support](https://github.com/animu-sphere/kumihimo/blob/cf86d0992d0f81f606b557e46ad0ddcba758eaf7/docs/reference/support-matrix.md#c-form-authoring-evidence--2026-10-16) owns configuration/results.

## Settings starter native host

The [copyable Settings starter](settings-starter.md#run-in-a-windows-window) also has a Windows desktop mode, using the Windows SDK with the ordinary CPU renderer. Build `kumihimo_settings_starter` and run it with `--native` for interaction or `--native-smoke` for an automated window/input/presentation check. The no-argument smoke remains window-free. Configure with `-DKUMIHIMO_TEST_NATIVE_HOST=ON` to register `settings_starter_native` under the `native` label; run it in a desktop session. The starter guide owns the complete copy/build/run commands and host limitations; [support](https://github.com/animu-sphere/kumihimo/blob/cf86d0992d0f81f606b557e46ad0ddcba758eaf7/docs/reference/support-matrix.md#settings-native-host-evidence--2026-11-03) records executed checks.

## Hierarchy / Inspector reference application

The [Inspector guide](inspector-hierarchy.md) owns the build/run commands and interaction scope for `kumihimo_inspector_hierarchy`. Its window-free `inspector_hierarchy.<case>` smokes check the select/edit/return operation and shared inspection/semantic/replay outcomes. Windows `--native` reuses the Settings CPU host; the opt-in `inspector_hierarchy_native` CTest checks injected window messages in a desktop session. No engine or OpenUSD dependency is required.

## Focused checks and timing

Use the [verification ownership and selection policy](testing.md#verification-ownership) to choose checks. After configuring the core build above, an authoring/Diagnostics change can build and run just the affected executables:

```powershell
cmake --build build --config Debug --target kumihimo_authoring_tests kumihimo_renderer_diagnostics kumihimo_renderer_diagnostics_tests
ctest --test-dir build -C Debug -R '^(authoring|renderer_diagnostics|renderer_diagnostics_contract\..*)$' --output-on-failure --no-tests=error -j 2
```

The Diagnostics fixture registers one `renderer_diagnostics_contract.<scenario>` check per independent scenario so `ctest -j` spreads its Debug cost; `kumihimo_renderer_diagnostics_tests` without arguments runs every scenario in one process, and it accepts scenario names (for example `msaa outlines`) to run a subset directly.

Choose other target/test names from [runtime registration](../../cmake/KumihimoTesting.cmake), including [independent consumers](../../tests/cmake/register.cmake), rather than copying this selection for every change. `ctest -R` selects execution only; an unrestricted build still compiles all enabled targets. The suite targets below restrict the build as well. An automatic source-import CTest configures/builds its own add_subdirectory host project. Use Release when that configuration is affected or collecting wider integration/release evidence; documentation-only changes use the [documentation checks](#documentation-checks).

For a baseline, configure/build with the ordinary workflow and collect the inventory and complete test results in each configuration, without adding the focused regex:

```powershell
ctest --test-dir build -C Debug -N
ctest --test-dir build -C Debug --output-on-failure --no-tests=error --output-junit "$PWD/build/ctest-debug.xml" --output-log "$PWD/build/ctest-debug.log"
ctest --test-dir build -C Release -N
ctest --test-dir build -C Release --output-on-failure --no-tests=error --output-junit "$PWD/build/ctest-release.xml" --output-log "$PWD/build/ctest-release.log"
```

Build each configuration before its run. Time configure, build and CTest as separate invocations, for example with PowerShell `Measure-Command`, retaining command output and native exit codes. Record fresh versus reused build/cache conditions, toolchain, enabled options and parallelism. Keep JUnit, `Testing/Temporary/CTestCostData.txt`, failure logs and consumer phase logs as artifacts; do not interpret the independent consumers' 600-second timeout as elapsed time. Serial execution is a starting measurement, not evidence for safe maximum parallelism.

Compare available hosted queue/job/step durations separately from local timing, stating conditions and sample count; no fixed sample count gates adoption or release. Put baseline statistics, artifacts and missing observations in the PR, following the [measurement policy](testing.md#measurement-and-safe-reduction); the [support matrix](../reference/support-matrix.md) records only the validated scope they establish and links the PR. A documentation update or source inventory is not a measured CI baseline.

### CI scopes and reproducible measurements

The [PR workflow](../../.github/workflows/ci.yml) reports documentation/metadata and the existing `Core / windows-x64 / Debug` job on every PR. Its [scope selector](../../scripts/select-ci.ps1) skips configure/build/test for documentation-only changes: Markdown anywhere, `docs/`, issue templates, the documentation checker and the license. `VERSION` counts as documentation too, so a release pull request builds nothing here: the metadata job checks it against the changelog, and the integration and release workflows build that version. Other changes first run `core`: examples OFF, only runtime/widget `contract` checks, built with Ninja + MSVC at build parallelism four, four CTest workers. Selection stays inside the reporting job so documentation-only changes cannot leave a required check pending.

Public headers under `include/`, CMake/build/consumer files, scripts/workflows, unknown paths or an unavailable diff additionally run `consumer` in the same build directory. It keeps examples OFF and selects only `source_consumer_add_subdirectory`: an independent minimal host linking `kumihimo::core`, not a copied sample application. Core objects are reused; the host retains its isolated build and serial execution.

There is no example-specific change detection or PR example build/run, even when examples or their fixtures change. Example compilation, all smokes and Diagnostics/Settings fixtures belong to main integration; regressions specific to those applications may therefore first appear after merge. The [selector regression checks](../../scripts/test-select-ci.ps1) cover ordinary/mixed changes, missing input and conservative core-consumer fallback. Optional Vulkan/font/native-host changes still require their dedicated checks; a core-only run does not validate those modules. FetchContent remains manual only.

The [integration workflow](../../.github/workflows/integration.yml) runs every registered check in Release, and every check except the extended ones in Debug, on main pushes or manual dispatch. Its `Suite / <suite> / windows-x64 / <configuration>` jobs run the `core`, `examples`, `inspector` and `fixtures` suites, each building only its own suite target; together they hold every check except the source imports. Each add_subdirectory source consumer (`core`, `first-app`, `settings-starter`, `renderer-diagnostics`) and the [installed consumer](#install-workflow) (`installed`) runs as its own `Consumer / <consumer> / windows-x64 / <configuration>` job through the [driver](../../tests/cmake/run-consumer.cmake) directly, without configuring the parent repository, and uploads its own phase record and logs. The [Nightly workflow](../../.github/workflows/nightly.yml) and the [release workflow](../../.github/workflows/release.yml) call the integration workflow with full Debug coverage, so every check still runs in Debug; the release workflow retains tag/manual release verification and publication. None of these workflows runs FetchContent; automatic coverage no longer detects regressions specific to that import branch. Optional GPU/font/native evidence follows its separate procedures. Cancel superseded PR/integration runs; do not cancel tag publication through their concurrency groups.

A check is *extended* when its Debug cost is large and other checks of its suite already reach its behavior in Debug. `kumihimo_mark_extended_checks(<name>...)` in [test registration](../../cmake/testing/TestRegistration.cmake) adds the `extended` CTest label. The extended checks run in every Release run and, in Debug, only with full coverage:

| Workflow | Trigger | Debug | Release | Consumers |
| --- | --- | --- | --- | --- |
| [Integration](../../.github/workflows/integration.yml) | Main push, manual | Without extended checks (`representative`) | Every check | Debug and Release |
| [Nightly](../../.github/workflows/nightly.yml) | 18:30 UTC daily, manual | Every check (`full`) | Not run | Not run |
| [Release](../../.github/workflows/release.yml) | `v*.*.*` tag, manual | Every check (`full`) | Every check | Debug and Release |

Currently the extended checks are 3 of the 43 [Inspector smoke cases](../../cmake/testing/InspectorTests.cmake), `history`, `notes` and `material`: every case that took 60 s or more in hosted Debug except the end-to-end `workflow` case. The other cases and every Inspector export, which replay its menus, palette, drags and docking, stay in Integration Debug. A scheduled Nightly run is skipped when its commit already passed Nightly, so it costs nothing on days without main pushes. A Debug-only failure of an extended check therefore shows up in the next Nightly run rather than on the push; repair it before the next release, whose workflow runs the same checks.

Run the same measured phases locally from PowerShell:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-select-ci.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\measure-core-ci.ps1 -BuildDirectory build-ci -Configuration Debug -Suite core -TestParallelism 4
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\measure-core-ci.ps1 -BuildDirectory build-ci -Configuration Debug -Suite consumer -TestParallelism 4
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/measure-core-ci.ps1 -BuildDirectory build-ci-examples -Configuration Debug -Suite examples -TestParallelism 4
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/measure-core-ci.ps1 -BuildDirectory build-ci-inspector -Configuration Debug -Suite inspector -TestParallelism 4
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/measure-core-ci.ps1 -BuildDirectory build-ci-inspector -Configuration Debug -Suite inspector -Coverage representative -TestParallelism 4
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/measure-core-ci.ps1 -BuildDirectory build-ci-fixtures -Configuration Debug -Suite fixtures -TestParallelism 4
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/measure-core-ci.ps1 -BuildDirectory build-ci -Configuration Debug -Suite full
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/measure-core-ci.ps1 -BuildDirectory build-ci -Configuration Release -Suite full
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/measure-core-ci.ps1 -BuildDirectory build-ci -Configuration Debug -Suite pr
```

The measurement script configures Windows x64 with the installed default Visual Studio generator, or with `-Generator ninja` a single-configuration Ninja build of `-Configuration` with `cl` after [importing the x64 MSVC environment](../../scripts/import-msvc-environment.ps1), with testing ON and Vulkan/fonts OFF. Examples are OFF for both PR suites (`core` and `consumer`), ON otherwise. The `pr`/`imports`/`wide`/`full` meanings remain available for manual use; `fixtures` now selects only the fixture suite rather than `pr` plus fixtures. `integration` is `full` without the source imports. `-Coverage representative` additionally leaves out the `extended` label from any suite's selection without changing its build; the default, `full`, leaves it in. Build selection and CTest selection correspond as follows:

| Suite | Examples | Parent build target | CTest selection |
| --- | --- | --- | --- |
| `core` | OFF | `kumihimo_suite_core` | `suite_core` |
| `consumer` | OFF | `kumihimo_core` | Only `source_consumer_add_subdirectory` |
| `examples` | ON | `kumihimo_suite_examples` | `suite_examples` |
| `inspector` | ON | `kumihimo_suite_inspector` | `suite_inspector` |
| `fixtures` | ON | `kumihimo_suite_fixtures` | `suite_fixtures` |
| `pr` | ON | `kumihimo_pr_tests` | `contract` + `smoke` |
| `imports` | ON | `kumihimo_pr_tests` | `pr` + `import` |
| `wide` | ON | `kumihimo_wide_tests` | No filter |
| `integration` | ON | Default build (all enabled targets) | Everything except `import` |
| `full` | ON | Default build (all enabled targets) | No filter |

[Test registration](../../cmake/testing/TestRegistration.cmake) gives each check a kind label (`contract`, `smoke`, `fixture`, `native` or `import`) and exactly one CI suite in one place. `kumihimo_add_check(<name> <target> <kind> <suite> [arguments...])` runs a built target, and `kumihimo_add_command_check(<name> <kind> <suite> <command> [arguments...])` runs a command that needs nothing built, such as a `cmake -P` driver. The suite adds its `suite_<suite>` label and, for a target, makes the suite target `kumihimo_suite_<suite>` build it; suite targets do not depend on each other. Each kind belongs only to the suites listed for it, and configure fails on any other pairing, on a name with characters other than letters, digits, `_`, `.` and `-`, and on a name registered twice. [KumihimoTesting.cmake](../../cmake/KumihimoTesting.cmake) includes one file per suite from [cmake/testing](../../cmake/testing), then the consumer registration; the optional modules register their own checks the same way. Hosted suites run in Integration; opt-in suites need a desktop session, a GPU or SDKs the hosted runners lack, and follow their own procedures:

| CI suite | Build target | Registered in | Checks | Integration |
| --- | --- | --- | --- | --- |
| `core` | `kumihimo_suite_core` | [ContractTests](../../cmake/testing/ContractTests.cmake) | Runtime/widget contracts and the snapshot bundle/CLI checks (`contract`) | Suite job |
| `examples` | `kumihimo_suite_examples` | [ExampleTests](../../cmake/testing/ExampleTests.cmake) | Example application smokes other than the Inspector (`smoke`) | Suite job |
| `inspector` | `kumihimo_suite_inspector` | [InspectorTests](../../cmake/testing/InspectorTests.cmake) | Inspector smoke cases, snapshot, capabilities, semantic-diff and invoke exports (`smoke`) | Suite job |
| `fixtures` | `kumihimo_suite_fixtures` | [FixtureTests](../../cmake/testing/FixtureTests.cmake) | Renderer Diagnostics scenarios and the Settings fixture (`fixture`) | Suite job |
| `consumers` | None: each builds its own host | [Consumer registration](../../tests/cmake/register.cmake) | add_subdirectory source consumers (`import`) | One job per consumer |
| `native` | `kumihimo_suite_native` | [NativeTests](../../cmake/testing/NativeTests.cmake) | Opted-in `KUMIHIMO_TEST_NATIVE_HOST` desktop checks (`native`) | Opt-in |
| `vulkan` | `kumihimo_suite_vulkan` | [Vulkan backend](../../backends/vulkan/CMakeLists.txt), consumer registration | GPU fixtures (`fixture`), shader-parameter rejections (`contract`), the Vulkan menu smoke (`native`) and the Vulkan source consumer (`import`) | Opt-in |
| `fonts` | `kumihimo_suite_fonts` | [Fonts module](../../modules/fonts/CMakeLists.txt) | Shaping and profile contracts, the glyph raster fixture and the fonts menu smoke | Opt-in |

The earlier targets remain as aggregates: `kumihimo_pr_tests` builds `core`, `examples` and `inspector`, `kumihimo_fixture_tests` adds `fixtures`, and `kumihimo_wide_tests` adds `native`. Once every check is registered, configure fails if any test in Kumihimo's directories was added with a plain `add_test`, and writes the suite manifest `<build>/ci-suites/<configuration>.json`: each suite with its build target and whether Integration runs it, and each check with its kind, suite, whether it is extended, target and the program CTest starts.

After configure and before building, the measurement script copies that manifest to `suites.json`, writes the complete inventory to `inventory-all.json`, and the [suite check](../../scripts/check-ci-suites.ps1) fails the run unless the two agree: every test is a registered check that still carries its kind label and only its registered `suite_*` label (a later `set_tests_properties(... LABELS ...)` replaces both), carries the `extended` label exactly when it was marked extended, no test is disabled, no registered check is missing, each fixture a test requires is set up within its own suite and, unless the test is itself extended, by a check that is not extended, and the [Integration workflow](../../.github/workflows/integration.yml) runs every hosted suite in Debug and Release, with a consumer job for each consumers-suite host. The Nightly and release workflows must each call the integration workflow with `debug_coverage: full`, and one of them must run on a schedule. `phases.json` records the count per suite as `suite_tests`. After building, the check runs again on the selected inventory: CTest lists a test's command only once its program exists, so a selected check whose executable the suite target did not build fails before any test starts. After testing, a selected test that was disabled, skipped (for example through `SKIP_RETURN_CODE`), not run or never started fails the run, although CTest itself exits 0 for disabled and skipped tests. The check's [regression checks](../../scripts/test-check-ci-suites.ps1) run with the documentation checks. The script configures Vulkan and fonts OFF, so their suites are checked only by configurations that enable them. Imports configure/build their own isolated hosts during CTest. The PR `consumer` suite selects only the minimal core host; copied application imports remain in the legacy `imports`/`wide`/`full` selections, not PR CI. Selecting a narrow suite does not delete executables left by an earlier wide build, and such leftovers also satisfy the after-build check; use a fresh directory to verify that no examples were built, that a suite target builds everything its checks run, or to measure avoided compilation.

It saves configure/build/test commands, start and end times, durations, exit codes and status in `<build>/ci-<configuration>-<suite>/phases.json`, alongside phase logs, selected CTest inventory, JUnit and cost data. The record is rewritten when each phase starts and ends: a phase is `running`, then `completed`, `failed` or `time_limit`, and the run's own `status` takes the same values, so a killed or cancelled job still shows the phase that was running. Phase logs are written line by line as the command prints them. The JSON also records suite, coverage with the names of the extended checks it left out (`extended_not_selected`), examples ON/OFF, selected build targets (an empty array means the default build), fresh/reused cache, local/GitHub Actions execution, runner image and run, OS, logical processor count, physical memory and parallelism, the generator requested (`generator`) and the one CMake used (`cmake_generator`) with its compiler (`cxx_compiler`), and for Ninja the MSVC environment's source, installation, tools and SDK versions (`msvc_environment`) and the Ninja version, and the [compiler cache](#compiler-cache) (`compiler_cache`) with, for sccache, the build's cache statistics. Once the test phase has run, even unsuccessfully, it also lists the failed or timed-out tests and the ten slowest tests, counts the selected tests CTest never started, and names in `tests_not_run` every selected test without a pass or fail result. Core and consumer phases have separate artifact directories even when they share the build cache. Native failures stop the run with a nonzero exit while retaining every phase record.

`-TimeLimitMinutes` sets an internal limit counted from the script's start (0, the default, sets none). No phase starts after it, and CTest receives it as `--stop-time`, which ends running tests at the limit and still writes JUnit. The [summary script](../../scripts/summarize-ci-phases.ps1) renders these records and the consumer driver's in each job summary and states how the run ended: completed, failed in a phase, stopped at the internal limit, killed while a phase was running (normally by the step limit), cancelled at the job limit, or cancelled as superseded or by hand. The last three leave a `running` phase; the job status and the job's recorded start time tell them apart. Its [checks](../../scripts/test-summarize-ci-phases.ps1) run with the documentation checks. In the PR job, CTest stops at 20 minutes for `core` and 12 for `consumer`, inside 22- and 14-minute step limits of the 40-minute job. Integration stops CTest at 40 minutes inside a 42-minute step limit of each 45-minute suite job; each consumer step has a 26-minute limit over the driver's eight-minute phase limit, inside a 30-minute job. Manual Integration dispatches take `build_parallelism` (default 4) and `test_parallelism` (default 4), each 2, 4 or 8; consumer jobs use the build value. They also take `debug_coverage` (`representative` or `full`) and `debug_only`, which runs only the Debug suite jobs as Nightly does; Release suite jobs always run full coverage. Every suite and consumer job builds with Ninja + MSVC unless the run takes `generator: visual-studio`: main pushes, the release workflow and dispatches use Ninja, and Nightly uses the Visual Studio generator, which keeps it checked ([comparison](https://github.com/animu-sphere/kumihimo/blob/fde66994902f2bdb8b98570944db60b6402bbadc/docs/reference/support-matrix.md#hosted-generator-comparison-2026-11-30)). With `generator: ninja`, `compiler_cache: sccache` compiles through the [compiler cache](#compiler-cache) in a `compiler_cache_namespace` (default `v1`). Dispatches with different values on one ref run side by side instead of cancelling each other, and the calling workflow's name keeps Nightly and release runs apart from main pushes.

The measurement script defaults to build parallelism two and two test workers. The PR workflow and Integration build with Ninja and request four of each, following the hosted [parallelism](https://github.com/animu-sphere/kumihimo/blob/fde66994902f2bdb8b98570944db60b6402bbadc/docs/reference/support-matrix.md#hosted-ci-parallelism-2026-11-30) and [generator](https://github.com/animu-sphere/kumihimo/blob/fde66994902f2bdb8b98570944db60b6402bbadc/docs/reference/support-matrix.md#hosted-generator-comparison-2026-11-30) comparisons. Build parallelism means different things per generator: Visual Studio builds that many projects at once, each compiling its files one at a time, while Ninja runs that many compiler and linker processes at once across targets, so compare the generators at each parallelism rather than assume one value suits both. Import checks remain `RUN_SERIAL` in CTest, so nested builds never overlap each other or runtime checks. These settings are measurement conditions, not universal speed guarantees. Record hosted and local timings separately; Debug PR feedback does not replace full Debug/Release integration. [Support](https://github.com/animu-sphere/kumihimo/blob/cf86d0992d0f81f606b557e46ad0ddcba758eaf7/docs/reference/support-matrix.md#core-pr-separation-evidence--2026-11-04) records the fresh before/after comparison and its limits.

### Compiler cache

[sccache](https://github.com/mozilla/sccache) is a compiler cache for Ninja builds. No build needs it; Integration uses it on main pushes, and local builds only when asked. `-CompilerCache sccache` makes the measurement script configure the sccache executable from `$env:SCCACHE_PATH`, or else from PATH, as `CMAKE_CXX_COMPILER_LAUNCHER`. The Visual Studio generator ignores compiler launchers, so the script refuses `-CompilerCache sccache` without `-Generator ninja`:

```powershell
./scripts/import-msvc-environment.ps1
./scripts/measure-core-ci.ps1 -BuildDirectory build-ci-sccache -Configuration Debug -Suite integration `
    -Generator ninja -CompilerCache sccache -BuildParallelism 4 -TestParallelism 4
```

sccache cannot cache an object that writes its debug information into a compiler PDB shared with other objects (`/Zi`, the Debug default). With the cache, the script therefore also sets policy CMP0141 to NEW and `CMAKE_MSVC_DEBUG_INFORMATION_FORMAT` to embed Debug and RelWithDebInfo debug information in each object (`/Z7`); the linker still writes each program's PDB, and Release, which has no debug information, compiles with the same flags as without the cache. Flags cached by a build directory's first configure, such as `/Zi`, survive later configures, so a build directory keeps the cache setting it was first configured with: the script refuses to switch it either way, and refuses a run without the cache when CMake took a launcher from the `CMAKE_CXX_COMPILER_LAUNCHER` environment variable.

The script zeroes the sccache server's statistics before the build phase, which also starts the server, so configure's compiler checks are not counted. After the build phase, even a failed one, `phases.json` records under `compiler_cache` the executable, version, cache location and mode, the backend and namespace, compile requests, hits, misses, the hit rate among them, requests sccache could not cache with its reasons, cache errors and writes; the job summary shows the version, location, hits, hit rate, uncacheable requests and cache errors. sccache keys each object by the compiler executable, its arguments and the preprocessed source, so operating system, architecture, compiler and SDK versions, configuration and flags each produce separate entries without a key of their own. Only objects are cached: no run caches or restores a build directory or its `CMakeCache.txt`. sccache compiles locally when a cache read or write fails and counts it as a miss; with `SCCACHE_IGNORE_SERVER_IO_ERROR=1`, as Integration sets, it also compiles locally when its server cannot be reached, and statistics that cannot be read are recorded as `statistics_error` instead of failing the run.

In Integration, main pushes and manual dispatches with `compiler_cache: sccache` compile through the cache; Nightly, the release workflow, which validates from clean builds, and the PR workflow never read or write it. With the Visual Studio generator a dispatch takes `compiler_cache: none`. Each suite and consumer job of a cached run installs sccache 0.20.1 with the pinned [sccache action](https://github.com/mozilla-actions/sccache-action) and uses the GitHub Actions cache as its backend, under the namespace `kumihimo-<compiler_cache_namespace>`, `kumihimo-v1` for main pushes. A job whose setup fails warns and builds without the cache, and a consumer job refuses `compiler_cache` with the Visual Studio generator. GitHub keeps Actions caches per branch: a run reads its own branch's entries and the default branch's, and writes only its own branch's, so a branch dispatch never changes what a main dispatch reads, and untrusted pull-request code never writes an entry. A dispatch in a new namespace starts from an empty cache and measures a cold build; dispatching the same revision again in that namespace measures a warm one. The jobs of one run compile the same changed sources at about the same time, and the cache service keeps only one write of each object, so the job summaries report the other writes as cache errors; those objects were compiled anyway, and the next run hits them ([measurement](https://github.com/animu-sphere/kumihimo/blob/fde66994902f2bdb8b98570944db60b6402bbadc/docs/reference/support-matrix.md#hosted-compiler-cache-on-a-later-revision-2026-11-30)).

The [consumer driver](../../tests/cmake/run-consumer.cmake) takes the same launcher as `COMPILER_LAUNCHER` for generators other than Visual Studio and Xcode and then also embeds Debug debug information; registered consumer checks inherit the parent configure's launcher and debug information format. With sccache, its `phases.json` records the same `compiler_cache` statistics for the host build. Support records cold and warm [local](https://github.com/animu-sphere/kumihimo/blob/fde66994902f2bdb8b98570944db60b6402bbadc/docs/reference/support-matrix.md#local-compiler-cache-measurement-2026-11-30) and [hosted](https://github.com/animu-sphere/kumihimo/blob/fde66994902f2bdb8b98570944db60b6402bbadc/docs/reference/support-matrix.md#hosted-compiler-cache-measurement-2026-11-30) measurements.

### Precompiled headers

`-DKUMIHIMO_PRECOMPILE_HEADERS=std` precompiles the standard library headers Kumihimo uses most: `kumihimo_core` compiles its own precompiled header, and every other target of the parent project compiled with the same options reuses one shared header; targets with their own compile options or definitions, such as the Inspector, keep their own compilation. `OFF`, the default, builds without them, and the CI workflows do not use them. A local Ninja build of every target took 18-22 % less time with them ([measurement](https://github.com/animu-sphere/kumihimo/blob/fde66994902f2bdb8b98570944db60b6402bbadc/docs/reference/support-matrix.md#local-precompiled-header-measurement-2026-11-30)), but sccache cannot cache a compilation that uses a precompiled header, so use one or the other. A build with precompiled headers no longer shows a missing standard include; the ordinary build still does.

## Scalar CPU capture workflow

The [CPU renderer and capture adapter](../architecture/rendering.md#implemented-scalar-cpu-reference-backend) are part of `kumihimo::core`, with no optional dependency discovery. Run their pixel/resource/runner checks through the ordinary core workflow, or isolate them:

```powershell
cmake -S . -B build-v030-cpu -G "Visual Studio 18 2026" -A x64 `
    -DKUMIHIMO_BUILD_VULKAN=OFF -DKUMIHIMO_BUILD_FONTS=OFF
cmake --build build-v030-cpu --config Debug --parallel 2
ctest --test-dir build-v030-cpu -C Debug -R '^cpu_renderer$' --output-on-failure
```

Use `Release` for the other configuration. `CpuRenderer` borrows host target bytes; `CpuFrameCapture` returns owned RGBA8 images with an optional borrowed glyph cache. Supply `frames.backend()` and `&frames` to `run_offscreen` explicitly. A glyph list without an injected cache fails; applications choose the rasterizer and image assets.

To compare both Vulkan paths with CPU output, use the [optional Vulkan workflow](#optional-vulkan-workflow) and its `vulkan` CTest check. `cpu-compare-{reference,batch}-{1,2,3,4}.ppm` and the premultiplied-image scene's `cpu-compare-premultiplied-{reference,batch}-{1,2,3,4}.ppm` appear in `<build>/backends/vulkan/artifacts`. The fixture fixes bilinear clamp sampling, target format, scales, glyph data and boundary conditions; it requires a real eligible GPU and does not replace a failing device with CPU rendering. Recorded configuration and tolerances are in [support](https://github.com/animu-sphere/kumihimo/blob/cf86d0992d0f81f606b557e46ad0ddcba758eaf7/docs/reference/support-matrix.md#scalar-cpu-rendering-evidence--2026-10-12).

## Snapshot bundle workflow

`KUMIHIMO_BUILD_TOOLS` builds the [snapshot bundle library](../architecture/inspection.md#implemented-snapshot-bundle-tooling) `kumihimo::snapshot` and the `kumihimo_snapshot` CLI. It is ON for standalone development builds and OFF when Kumihimo is embedded. Examples link the library, so enabling examples without tools is a configure error. A bundle is a directory to read or attach to a review: `g<n>/tree.txt` holds a compact node list, `g<n>/frame.png` the pixels, and the JSON members the exact values.

To capture a placeholder-text Replay JSON recording, here the CLI's committed fixture:

```powershell
cmake --build build --config Release --target kumihimo_snapshot_cli
& .\build\Release\kumihimo_snapshot.exe capture tests\tools\fixtures\menu.replay.json --out build\snapshots\menu --generation all
ctest --test-dir build -C Release -R '^(snapshot_bundle|snapshot_cli)$' --output-on-failure --no-tests=error
```

Applications with their own text or glyph services write bundles in-process instead; the [Inspector's scenarios](inspector-hierarchy.md#snapshot-bundles) are the reference. Writing into a directory replaces an earlier bundle there and refuses any other content. The [owner test](../../tests/tools/snapshot_bundle_tests.cpp) rejects a CLI fixture that no longer matches its fixture recording. After changing that recording, regenerate the file with `kumihimo_snapshot_bundle_tests --write-fixture tests/tools/fixtures/menu.replay.json`.

## Library-only workflow

Use a fresh build directory for a clean library-only check:

```powershell
cmake -S . -B build-core -G "Visual Studio 18 2026" -A x64 -DBUILD_TESTING=OFF -DKUMIHIMO_BUILD_EXAMPLES=OFF -DKUMIHIMO_BUILD_TOOLS=OFF
cmake --build build-core --config Debug
```

This produces `build-core/Debug/kumihimo_cored.lib`; Debug libraries take a `d` postfix while [install rules](#install-workflow) are registered. Test and tool options are independently selectable; examples require `KUMIHIMO_BUILD_TOOLS`. Build directories are ignored by Git.

## Install workflow

`KUMIHIMO_INSTALL` registers install rules for the static core. It defaults ON in a standalone configure and OFF when embedded or when `BUILD_SHARED_LIBS` is ON; setting it ON with a shared core fails configure, since no public symbol carries an export annotation. [KumihimoInstall.cmake](../../cmake/KumihimoInstall.cmake) owns the rules. Install each built configuration into the same prefix:

```powershell
cmake --build build --config Debug --target kumihimo_core
cmake --install build --config Debug --prefix C:/sdk/kumihimo
```

The prefix receives the public headers under `include/kumihimo`, the library under `lib` (`kumihimo_cored.lib` for Debug), the `kumihimo::core` export targets under `lib/cmake/kumihimo` with their paths relative to the prefix, and `LICENSE`, `THIRD_PARTY_NOTICES.md` and `licenses/unicode.txt` under `share/kumihimo`; directory names follow `GNUInstallDirs`. `lib/cmake/kumihimo` also holds `kumihimoConfig.cmake` and its version file, so a host finds the prefix through `CMAKE_PREFIX_PATH`:

```cmake
find_package(kumihimo 0.12.3 EXACT CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE kumihimo::core)
```

The version must match exactly: 0.x releases promise no compatibility between versions, and a request without a version accepts any. Core is always loaded and searches for no optional dependency. A configure with `KUMIHIMO_BUILD_VULKAN` or `KUMIHIMO_BUILD_FONTS` also installs that module as a package component, with its headers under `include/kumihimo/vulkan` or `include/kumihimo/fonts`:

```cmake
find_package(kumihimo 0.12.3 EXACT CONFIG REQUIRED COMPONENTS vulkan fonts)
target_link_libraries(my_app PRIVATE kumihimo::vulkan kumihimo::fonts)
```

Only a requested component searches for its dependencies. `vulkan` needs CMake 3.23, `find_package(Vulkan 1.3)` and `find_package(Threads)` to succeed; give it the SDK as the [Vulkan workflow](#optional-vulkan-workflow) does. `fonts` needs HarfBuzz 10.2.0 through `find_package(harfbuzz CONFIG)` and FreeType 2.13.3, the versions the library was built with, because the static library links both privately and the consumer's link supplies them; with the [vcpkg acquisition](#optional-fonts-workflow), configure the consumer through the same toolchain file, which also copies their DLLs beside its executables. A prefix that [bundles them](#bundled-font-dependencies) searches for neither. `KUMIHIMO_BUILD_FONTS_BUILTIN`, ON by default in every configure, installs the `fonts_builtin` component: `kumihimo::fonts_builtin`, the [builtin font shaper](../architecture/text.md#implemented-builtin-font-shaper) with its headers under `include/kumihimo/fonts_builtin` and stb_truetype compiled in, which needs nothing beyond core. `KUMIHIMO_BUILD_DEFAULT_FONTS`, also ON by default, installs the `default_fonts` component: `kumihimo::default_fonts`, the [default fonts](../architecture/text.md#implemented-default-fonts) compiled into the library with `register_default_fonts`, which needs nothing beyond core, with their manifest at `share/kumihimo/fonts/manifest.json` and their license texts under `share/kumihimo/licenses/fonts`, which an application that ships the fonts ships too. `KUMIHIMO_INSTALL_JAPANESE_FONTS`, OFF by default, also installs the [Japanese pack](../architecture/text.md#implemented-japanese-font-pack)'s files and license under `share/kumihimo/font-packs/japanese` for an application to ship as assets. `KUMIHIMO_BUILD_AGENT_RPC`, also ON by default, installs the `agent_rpc` component: `kumihimo::agent_rpc`, the [JSON-RPC adapter](../architecture/agent-api.md#implemented-json-rpc-adapter), which needs nothing beyond core. With `KUMIHIMO_BUILD_TOOLS`, the default standalone, the `tools` component holds the `kumihimo::snapshot` library and the `kumihimo_snapshot` and `kumihimo_view` executables in `bin` as the imported executables `kumihimo::snapshot_cli` and `kumihimo::view_cli`, which a host can run from `add_test`, `add_custom_command` or `$<TARGET_FILE:...>`; it needs nothing beyond core. A requested component that is unknown, was not installed, or whose dependency is missing fails with a message naming the reason. `OPTIONAL_COMPONENTS` never fails the package and sets `kumihimo_<component>_FOUND` instead.

The `vulkan` component also carries the backend's shader assets. The primitive SPIR-V a host loads into `RendererConfig` is installed under `share/kumihimo/shaders` (`primitive.vertex.spv`, `primitive.batch.spv`, `primitive.fragment.spv`, `primitive.image.spv`, `primitive.backdrop.spv`), and the component sets `kumihimo_VULKAN_SHADER_DIR` to that directory in the moved prefix; the host reads or copies the files from there. Requesting the component also defines the host shader functions of [KumihimoShaders.cmake](../../backends/vulkan/cmake/KumihimoShaders.cmake), `kumihimo_add_shader_set` for a host's [fills, shapes and their combinations, and layer effects](../architecture/rendering.md#implemented-shader-sets) and `kumihimo_add_procedural_fill`, `kumihimo_add_custom_shape`, `kumihimo_add_shaped_fill` and `kumihimo_add_layer_effect` for one artifact each, which compile the host's Slang modules against the shader ABI installed under `share/kumihimo/slang` and run the installed `kumihimo::shader_parameter_manifest` for editor metadata:

```cmake
find_package(kumihimo 0.12.3 EXACT CONFIG REQUIRED COMPONENTS vulkan)
kumihimo_add_shader_set(my_shaders OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/shaders"
    FILLS aurora.slang mosaic.slang SHAPES blob.slang IDENTITY_PREFIX my_app.
    CPP_NAMESPACE my_app::shaders)
add_dependencies(my_app my_shaders)
target_include_directories(my_app PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/shaders") # For my_shaders.hpp.
```

The shaders can [share modules](../architecture/rendering.md#implemented-shared-shader-modules), which the build tracks.

The host then loads `my_shaders.json` and registers what it lists:

```cpp
const auto set = kumihimo::load_shader_set(*read(shader_dir / "my_shaders.json"));
kumihimo::ShaderCatalog catalog; // For RuntimeOptions::shaders.
for (const auto& entry : set.value->shaders) {
    const auto shader = kumihimo::load_compiled_shader(
        entry, [&](std::string_view file) { return read(shader_dir / std::string(file)); });
    kumihimo::declare_shader(catalog, *shader.value);
    renderer.register_shader(*shader.value);
}
```

`CPP_NAMESPACE` also writes `my_shaders.hpp`, whose [typed handles](../architecture/rendering.md#implemented-typed-shader-parameter-handles) make a misspelled parameter or a value of the wrong kind a compile error:

```cpp
#include "my_shaders.hpp"
using Aurora = my_app::shaders::fills::aurora;
const auto backdrop = kumihimo::authoring::ShaderOf<Aurora>()
                          .param(Aurora::top, navy)
                          .param(Aurora::cycles, 1.5)
                          .time_rate(.8f)
                          .fallback(navy);
const auto screen = kumihimo::authoring::Column({}).fill(backdrop);
```

In the loading code above, `read` returns a file's bytes as `std::optional<std::string>`. A real host handles the diagnostics that `set`, `shader` and `register_shader` carry. Slang stays a build-time dependency of the host's shaders only: the first function call finds `slangc` 2026.8 through `KUMIHIMO_SLANGC`, `PATH` or `$ENV{VULKAN_SDK}/Bin` and fails configure on another version, and a host that compiles no shaders never needs it.

The `tools` component, and a source build with `KUMIHIMO_BUILD_TOOLS`, also define `kumihimo_add_documents` from [KumihimoDocuments.cmake](../../cmake/KumihimoDocuments.cmake), which checks a host's `.kumihimo` views at build time:

```cmake
find_package(kumihimo 0.12.3 EXACT CONFIG REQUIRED COMPONENTS tools)
kumihimo_add_documents(my_app FILES ui/main.kumihimo ui/settings.kumihimo)
target_compile_definitions(my_app PRIVATE MY_APP_VIEWS="$<TARGET_PROPERTY:my_app,KUMIHIMO_DOCUMENT_DIR>")
```

Before `my_app` builds, `kumihimo_view check` checks each view, or [style module](../architecture/ui-model.md#implemented-kumihimo-views) the host loads by itself, with every file it imports, resolved within `ROOT` (default: the current source directory), and writes the views and their imports under `OUTPUT_DIRECTORY` (default: `<current binary directory>/kumihimo/<target>`) at their paths within `ROOT`. The target's `KUMIHIMO_DOCUMENT_DIR` property names that directory, from which the host loads, [installs](#install-checked-documents) or [embeds](#embed-checked-documents) them. A problem fails the build with `<file>:<line>:<column>: <code>: <message>` and writes nothing; a warning, such as a shader fill without a fallback, is printed and does not. `SHADERS <file>=<manifest>...` names, for each shader a view imports by its path within `ROOT`, the parameter manifest the build wrote for it, relative to the current binary directory, such as `ui/shaders/aurora.slang=procedural.aurora.parameters.json`; the views' shader instances are then checked against the manifests, a shader import without one fails, and a changed manifest checks the documents again. `SHAPED_FILLS <shape>+<fill>=<shape manifest>,<fill manifest>...` names, for a shape shader and a fill shader a view gives one element together, the two manifests the build wrote for their [shaped fill](../architecture/rendering.md#implemented-shaped-fills), such as `ui/shaders/blob.slang+ui/shaders/aurora.slang=shaped.blob-aurora.shape.parameters.json,shaped.blob-aurora.fill.parameters.json`; such an element is checked against them instead of the standalone manifests. List only views in `FILES`: a file of components, styles or tokens is checked with each view that imports it, and listed itself it fails with a `view_syntax` diagnostic that says so. The check also writes a dependency file naming every import, so a build checks the documents again only when a view or a file it imports changes, or when the copy of one is missing; Visual Studio and Xcode read it from CMake 3.21. The check runs `kumihimo::view_cli` on the build machine. When cross compiling, that executable is built for the target, so `KUMIHIMO_VIEW_EXECUTABLE` must name a `kumihimo_view` built for the build machine. The `view_documents` check builds a host with the build's own generator and `kumihimo_view`, and checks that its view and import are written, that an unchanged build checks nothing, that an edited, a mistaken and a corrected import are each checked again, the mistake failing the build at its line and column, that a missing copy is written again and the copy of a dropped import deleted, that installing the directory installs exactly the rest, and that a manifest renaming a shader parameter checks the view again and fails it at the stale value.

### Install checked documents

The directory holds the views and everything they import, and nothing else: the check deletes the copy of a file that no view imports any more. Install it as a whole, without naming the imports:

```cmake
install(DIRECTORY "$<TARGET_PROPERTY:my_app,KUMIHIMO_DOCUMENT_DIR>/" DESTINATION share/my_app/views)
```

Each file keeps its path within `ROOT`. Give each target an `OUTPUT_DIRECTORY` of its own that nothing else writes to. The check knows what earlier builds left from `<current binary directory>/kumihimo/<target>.files`, a list it writes since 0.11.11, so copies left by an earlier version go when you delete the directory once.

### Embed checked documents

A host can carry its views in the executable and run from any directory without view files. Copy [embed-views.cmake](../../tests/cmake/embedded-views/embed-views.cmake) and [embedded_views.hpp](../../tests/cmake/embedded-views/embedded_views.hpp) into the project, and give the documents a target of their own that embeds the checked copies:

```cmake
set(embedded_source "${CMAKE_CURRENT_BINARY_DIR}/embedded_views.cpp")
add_custom_target(my_app_views
    COMMAND "${CMAKE_COMMAND}" "-DDIRECTORY=$<TARGET_PROPERTY:my_app_views,KUMIHIMO_DOCUMENT_DIR>"
        "-DOUTPUT=${embedded_source}" -P "${CMAKE_CURRENT_SOURCE_DIR}/embed-views.cmake"
    BYPRODUCTS "${embedded_source}"
    VERBATIM)
kumihimo_add_documents(my_app_views FILES views/main.kumihimo)

add_executable(my_app main.cpp "${embedded_source}")
add_dependencies(my_app my_app_views)
```

The script writes each file as bytes, so its text needs no safe delimiter, and `embedded_view(file)` returns one by its path within `ROOT`. That function is a `ViewSources`: pass it on, with the same path as the view's name, so that imports resolve and diagnostics name the original file:

```cpp
#include "embedded_views.hpp"
constexpr auto name = "views/main.kumihimo";
const auto view = kumihimo::authoring::Runtime::load_view(*embedded_view(name), name, embedded_view);
```

Changes need no list of imports in CMake. The check runs when a view or anything it imports changes, and a mistake fails the build there, at its own path, before anything is embedded. The embedding runs in every build, because only the check knows the imports, but it rewrites the source only when a document changed, came or went, so an unchanged build compiles and links nothing. The directory holds exactly the checked documents, so a dropped import leaves the executable with the next build. It holds views, their imported files and `.svg` icons; images, fonts and compiled shaders that a view names stay the host's to supply.

The [complete host](../../tests/cmake/embedded-views/CMakeLists.txt) is built by the `embedded_views` check against an installed Kumihimo.

### Installed package checks

The `install_core` check installs the tested configuration into `<build>/install-checks/<configuration>`. The `installed_consumer` check runs the [consumer driver](../../tests/cmake/run-consumer.cmake) with `CONSUMER=installed`: it configures and builds a fresh Kumihimo, core, tools, fonts_builtin, default_fonts and agent_rpc, with the same toolchain in the run's configuration and the other of Debug and Release (one multi-config build, or two single-configuration builds), installs both into one staging prefix, packs it into the binary SDK archive, deletes the Kumihimo builds and the staging prefix, extracts the archive and moves the extracted prefix. Against the moved prefix it checks the [diagnostics](../../tests/cmake/installed-diagnostics/CMakeLists.txt) for unknown, uninstalled and optional components and other versions, then configures the [installed host](../../tests/cmake/installed-consumer/CMakeLists.txt), which also runs both executables and the tooling library and loads a view and its import that the installed `kumihimo_add_documents` checked, and a copy of the [first app](../../examples/first-app/CMakeLists.txt) with that prefix as the only package location and both package registries off, fails if their build files name the source headers or the deleted build, builds them and runs them. Linking the run's configuration against a prefix holding both proves the configurations do not collide: MSVC rejects a Debug runtime mixed with a Release one. Run it directly as Integration does:

```powershell
cmake -DCONSUMER=installed -DCONFIG=Debug -P tests/cmake/run-consumer.cmake
```

Its phases and logs are under `build/source-consumers/installed/<configuration>`, and the archive under `package/` there: `kumihimo-<version>-<environment>.zip` with its `.zip.sha256`. [pack-sdk.cmake](../../cmake/pack-sdk.cmake) writes the archive, whose only top-level entry is the prefix directory of the same name. The executables keep one name in both configurations, so the driver installs Release last and the script rejects an executable that imports the MSVC debug runtime, which machines without Visual Studio lack; install Release last into a prefix of your own for the same reason. `KUMIHIMO_PACKAGE_ENVIRONMENT` names the environment; left empty it is `<system>-<architecture>-<compiler>`, such as `windows-x64-msvc`. `PACKAGE_OUTPUT=<directory>` writes the archive elsewhere, and `ARCHIVE=<zip>` checks a core and tools archive already packed, without building Kumihimo:

```powershell
cmake -DCONSUMER=installed -DCONFIG=Debug -DARCHIVE=C:/sdk/kumihimo-0.11.5-windows-x64-msvc.zip -P tests/cmake/run-consumer.cmake
```

The driver's Kumihimo build embeds Debug debug information in the libraries (`/Z7`, through `CMAKE_POLICY_DEFAULT_CMP0141=NEW` and `CMAKE_MSVC_DEBUG_INFORMATION_FORMAT`), and the host build fails on LNK4099, so a Debug consumer of the archive misses no PDB. A local install configured without those two settings leaves the compiler PDB in its build tree, and Debug consumers then warn LNK4099. A configure with the optional modules also registers `installed_consumer_vulkan` (vulkan suite), `installed_consumer_fonts` (fonts suite) and, with both, `installed_consumer_vulkan_fonts` (vulkan suite): they install the components, check that a missing Vulkan or HarfBuzz is reported, and link and run a host of each component without a GPU or font file, under `installed-vulkan`, `installed-fonts` and `installed-vulkan-fonts`. The Vulkan host compiles a fill with editor metadata and a shaped fill through the installed shader functions, then checks the primitive SPIR-V it found through `kumihimo_VULKAN_SHADER_DIR`, the merged editor metadata and each manifest's artifact digest.

### Bundled font dependencies

With `KUMIHIMO_BUNDLE_FONT_DEPENDENCIES`, which needs `KUMIHIMO_BUILD_FONTS` and `KUMIHIMO_INSTALL`, the `fonts` component carries the static HarfBuzz and FreeType libraries it was built with, so its consumer needs neither package nor toolchain. [KumihimoFontBundle.cmake](../../cmake/KumihimoFontBundle.cmake) owns the rules. Configure from static libraries of the [adopted versions](../reference/dependencies.md#adopted-text-choices), such as vcpkg's `x64-windows-static-md` triplet; a fresh vcpkg checkout installs them as that page records, with the older commit's `freetype` and `harfbuzz` ports passed as `--overlay-ports`:

```powershell
& <vcpkg-root>\vcpkg.exe install --overlay-ports=<old-vcpkg>\ports\freetype --overlay-ports=<old-vcpkg>\ports\harfbuzz `
    "freetype[core]:x64-windows-static-md" "harfbuzz[core]:x64-windows-static-md"
cmake -S . -B build-sdk-fonts -DKUMIHIMO_BUILD_FONTS=ON -DKUMIHIMO_BUNDLE_FONT_DEPENDENCIES=ON `
    -DCMAKE_TOOLCHAIN_FILE=<vcpkg-root>/scripts/buildsystems/vcpkg.cmake `
    -DVCPKG_TARGET_TRIPLET=x64-windows-static-md
```

Configure walks the link closure of `harfbuzz::harfbuzz` and `Freetype::Freetype` and fails unless every library in it is an imported static library with Debug and Release files, built against the dynamic MSVC runtime that configuration uses (`/MDd` or `/MD`, as Kumihimo's own libraries), and with a license text: vcpkg's `share/<port>/copyright`, or `KUMIHIMO_FONT_LICENSE_<NAME>` for another acquisition. Install puts the libraries under `lib/kumihimo-fonts/debug` and `lib/kumihimo-fonts/release` and the licenses under `share/kumihimo/licenses/<name>.txt`. The installed `fonts` component then searches for nothing: it defines the imported `kumihimo::font_dependencies` from those files, which `kumihimo::fonts` links, and sets `kumihimo_fonts_BUNDLED` to `TRUE` (`FALSE` for a prefix that searches). A consumer links no other HarfBuzz or FreeType beside it, since both copies would define the same symbols. The archive is named `kumihimo-<version>-<environment>-fonts`.

The consumer driver builds and checks such an archive when run directly with `WITH_FONTS=ON`. `FONTS_TOOLCHAIN` and `FONTS_TRIPLET` reach the Kumihimo build only; the host configures without a toolchain and with `find_package` of HarfBuzz and FreeType disabled, checks that the component is bundled and its licenses are in the prefix, and links and runs the text services. `ARCHIVE` with `WITH_FONTS=ON` checks a packed fonts archive:

```powershell
cmake -DCONSUMER=installed -DCONFIG=Release -DWITH_FONTS=ON `
    -DFONTS_TOOLCHAIN=<vcpkg-root>/scripts/buildsystems/vcpkg.cmake -DFONTS_TRIPLET=x64-windows-static-md `
    -DCONSUMER_ROOT=build/sdk-fonts -P tests/cmake/run-consumer.cmake
```

## Source-consumption workflow

Use an existing checkout from an independent CMake project under the [source-consumption boundary](../integrations/path-finder.md#implemented-source-consumption-boundary). For direct inclusion:

```cmake
cmake_minimum_required(VERSION 3.20)
project(MyHost LANGUAGES CXX)
add_subdirectory("${KUMIHIMO_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/kumihimo")
add_executable(my_host main.cpp)
target_link_libraries(my_host PRIVATE kumihimo::core)
```

Set `KUMIHIMO_SOURCE_DIR` to the checkout's absolute path at configure time. For FetchContent, replace `add_subdirectory` with:

```cmake
include(FetchContent)
FetchContent_Declare(kumihimo SOURCE_DIR "${KUMIHIMO_SOURCE_DIR}")
FetchContent_MakeAvailable(kumihimo)
```

These forms use local source without a network fetch. Consumers can acquire and pin a source revision under their own policy. Enable `KUMIHIMO_BUILD_VULKAN=ON` before inclusion to link `kumihimo::vulkan`, using the installed [optional backend prerequisites](#optional-vulkan-workflow). The backend target builds its shader artifacts; the host supplies shader words and Vulkan objects under the [renderer contract](../architecture/rendering.md#implemented-vulkan-primitive-boundary).

`KUMIHIMO_BUILD_TESTING`, `KUMIHIMO_BUILD_EXAMPLES`, `KUMIHIMO_BUILD_TOOLS` and `KUMIHIMO_INSTALL` default ON in a standalone configure and OFF when embedded. Host cache values set before inclusion override these defaults. Kumihimo tests require both `BUILD_TESTING` and `KUMIHIMO_BUILD_TESTING`; an embedded host opting into them enables CTest in its own root. `BUILD_TESTING=OFF` continues to exclude all Kumihimo checks in standalone library-only builds. Fonts and Vulkan retain their explicit OFF defaults in either mode. [CMakeLists.txt](../../CMakeLists.txt) owns these controls; they do not modify the host's testing option.

The [minimal consumer fixture](../../tests/cmake/consumer/CMakeLists.txt) has no manually supplied public include paths, C++ language settings or transitive dependencies. To run it separately:

```powershell
cmake -S tests/cmake/consumer -B build-source-consumer -G "Visual Studio 18 2026" -A x64 `
    -DKUMIHIMO_SOURCE_DIR=C:/dev/kumihimo -DKUMIHIMO_IMPORT_MODE=add_subdirectory
cmake --build build-source-consumer --config Debug --parallel 2
ctest --test-dir build-source-consumer -C Debug --output-on-failure
```

Use `-DKUMIHIMO_IMPORT_MODE=FetchContent` in a separate build directory for the other import. To exercise optional backend linkage, add `-DCONSUMER_WITH_VULKAN=ON` and the explicit SDK/Slang cache overrides from the optional workflow below. The backend fixture rejects an empty host context and requires no GPU or native window. Use the same build and CTest commands with `Release` for that configuration.

Automatic CTest imports use add_subdirectory only, including when Vulkan is enabled. The [registration](../../tests/cmake/register.cmake) retains each application's independent copied-project check rather than relying on the minimal host for application behavior:

| Consumer | Verification responsibility |
| --- | --- |
| `source_consumer` | Public alias compile/link requirements, embedded development defaults including no install rules, host project/testing ownership, no core-only Vulkan/Slang discovery, document/tree use |
| `first_app_consumer` | Copied three-file CMake application and its state/composition/input/CPU smoke |
| `settings_starter_consumer` | Copied four-file application with its view, Windows host libraries and window-free edit/Apply/Cancel smoke on the C++ composition and the view |
| `renderer_diagnostics_consumer` | Copied panel/host/sample sources and synthetic telemetry/settings smoke |
| `source_consumer_vulkan` (optional) | Backend alias linkage and empty-context rejection without a GPU/window |

The [driver](../../tests/cmake/run-consumer.cmake) forwards the configured generator, platform, toolset, toolchain and optional SDK paths into isolated host builds. Per-phase logs, executables and libraries are under `<build>/source-consumers/<import>[-vulkan]/<configuration>` (copied applications add their starter name before the import); fixture tests are separate from runtime GPU tests. Imports remain `RUN_SERIAL`; this change does not establish safe concurrency. Each run writes `phases.json` beside its logs when each phase starts and ends, with consumer, configuration, generator, build parallelism and each phase's status, whole seconds and result, so a timed-out run still shows the phase that was running.

Run one consumer without configuring the parent repository, as Integration does. `CONSUMER` is `core` (the default), `installed`, `first-app`, `settings-starter` or `renderer-diagnostics`; `PARALLEL` sets the nested build parallelism (default 2); `CONSUMER_ROOT` defaults to `build/source-consumers`; `GENERATOR`, `PLATFORM`, `TOOLSET` and `TOOLCHAIN` are optional and otherwise follow CMake's defaults, and `CXX_COMPILER` selects the compiler and `COMPILER_LAUNCHER` a [compiler cache](#compiler-cache) for generators other than Visual Studio and Xcode. The Vulkan consumer still needs the registered CTest entry from a Vulkan-enabled configure.

```powershell
cmake -DCONSUMER=first-app -DCONFIG=Debug -DPLATFORM=x64 -DPARALLEL=2 -P tests/cmake/run-consumer.cmake
```

With Ninja, as Integration runs it by default, import the MSVC environment first and leave out `PLATFORM`, which Ninja does not take. A consumer directory already configured with another generator cannot be reused, so give Ninja runs their own `CONSUMER_ROOT`:

```powershell
./scripts/import-msvc-environment.ps1
cmake -DCONSUMER=first-app -DCONFIG=Debug -DGENERATOR=Ninja -DCXX_COMPILER=cl -DPARALLEL=4 `
    -DCONSUMER_ROOT=build/source-consumers-ninja -P tests/cmake/run-consumer.cmake
```

FetchContent support, its local-source project options and the manual configure/build/test commands above remain available, but no default, PR, integration or release CTest run exercises it. Run the affected consumer manually when changing or certifying that import path, including copied applications through their own guides. Removing those automatic checks reduces repeated independent builds; it is not evidence that FetchContent itself is intrinsically slower. Historical configuration evidence and current limits belong to [support](https://github.com/animu-sphere/kumihimo/blob/cf86d0992d0f81f606b557e46ad0ddcba758eaf7/docs/reference/support-matrix.md#source-consumption-evidence--2026-10-11).

## Optional Vulkan workflow

Install the [adopted tools](../reference/dependencies.md#adopted-vulkan-choices) first. The option defaults OFF. To reproduce the explicit SDK/compiler selection on Windows:

```powershell
cmake -S . -B build-vulkan -G "Visual Studio 18 2026" -A x64 `
    -DKUMIHIMO_BUILD_VULKAN=ON `
    -DVulkan_INCLUDE_DIR=C:/VulkanSDK/1.4.350.0/Include `
    -DVulkan_LIBRARY=C:/VulkanSDK/1.4.350.0/Lib/vulkan-1.lib `
    -DKUMIHIMO_SLANGC=C:/VulkanSDK/1.4.350.0/Bin/slangc.exe
cmake --build build-vulkan --config Debug
ctest --test-dir build-vulkan -C Debug --output-on-failure
```

Use the actual installed paths; explicit overrides avoid mixing an older `VULKAN_SDK` environment value with another compiler on PATH. CMake rejects compiler versions outside the adoption record. `kumihimo_vulkan_shaders` generates `build-vulkan/backends/vulkan/shaders/primitive.{vertex,batch,fragment,image,backdrop}.spv`; the backend target depends on these artifacts. Shaders are build artifacts and are not loaded from implicit filesystem paths by the renderer: the host passes their words at construction. `kumihimo_add_procedural_fill(<target> <source.slang> <output.spv>)` compiles a host [procedural fill](../architecture/rendering.md#implemented-procedural-fills) against `backends/vulkan/shaders/procedural.slang`; the test fixture builds `procedural.{solid,probe}.spv` and the menu host `procedural.aurora.spv` in the same shader directory, each with its [reflected parameter manifest](../architecture/rendering.md#implemented-shader-parameter-reflection) `procedural.<name>.parameters.json`, and hosts pass the words and the loaded manifest to `register_procedural_fill`. `kumihimo_add_custom_shape(<target> <source.slang> <output.spv>)` likewise compiles a [custom shape](../architecture/rendering.md#implemented-custom-shapes) against `shape.slang`; the fixture builds `shape.{ellipse,rounded,probe}.spv`, the menu host `shape.blob.spv`, each with `shape.<name>.parameters.json`, and hosts pass them to `register_custom_shape`. `kumihimo_add_shaped_fill(<target> <shape.slang> <fill.slang> <output.spv>)` compiles one unchanged shape source and one unchanged fill source into a single-pass [shaped fill](../architecture/rendering.md#implemented-shaped-fills) against `shaped_fill.slang`, writing `<stem>.shape.parameters.json` and `<stem>.fill.parameters.json` beside it; the fixture builds `shaped.{ellipse-solid,ellipse-texture,probe-probe}.spv`, the menu host `shaped.blob-aurora.spv`, and hosts pass the words and both manifests to `register_shaped_fill`. Editing a [module that several shaders share](../architecture/rendering.md#implemented-shared-shader-modules) compiles again only the artifacts that use it, which the `vulkan_shader_dependencies` CTest checks in a host project with the build's generator. A `Parameters` field that is not a slot type fails that artifact's build step; the `vulkan_shader_parameters` CTest checks those rejections with `slangc` and no device.

The offscreen fixture requires an eligible Vulkan 1.1 graphics device, RGBA8 sRGB attachment/blending/sampling/transfer capabilities, coherent readback memory, and the installed Khronos validation layer. It enables synchronization validation and fails on validation errors. PPM images appear under `build-vulkan/backends/vulkan/artifacts`, including `glyph-scale-{1,2,3,4}.ppm`, `glyph-transforms.ppm`, `glyph-mixed.ppm`, `glyph-rejected.ppm`, `glyph-blank.ppm`, `placeholder-menu.ppm`, `procedural-<scene>-{reference,batch}-<width>.ppm`, `shape-<scene>-{reference,batch}-<width>.ppm`, `shaped-fill-<scene>-{reference,batch}-<width>.ppm`, and offscreen runner frames `runner-<run>-<generation>.ppm`; logs are under `build-vulkan/Testing/Temporary`. Placeholder marks need no installed fonts. This procedure does not open a window or run a native menu.

For standalone SPIR-V environment checks with the selected SDK:

```powershell
foreach ($stage in 'vertex', 'batch', 'fragment', 'image', 'backdrop') {
    & C:/VulkanSDK/1.4.350.0/Bin/spirv-val.exe --target-env vulkan1.1 `
        "build-vulkan/backends/vulkan/shaders/primitive.$stage.spv"
    if ($LASTEXITCODE -ne 0) { throw "SPIR-V validation failed: $stage" }
}
foreach ($fill in 'solid', 'probe', 'texture', 'aurora', 'mosaic') {
    & C:/VulkanSDK/1.4.350.0/Bin/spirv-val.exe --target-env vulkan1.1 `
        "build-vulkan/backends/vulkan/shaders/procedural.$fill.spv"
    if ($LASTEXITCODE -ne 0) { throw "SPIR-V validation failed: $fill" }
}
foreach ($shape in 'ellipse', 'rounded', 'probe', 'blob') {
    & C:/VulkanSDK/1.4.350.0/Bin/spirv-val.exe --target-env vulkan1.1 `
        "build-vulkan/backends/vulkan/shaders/shape.$shape.spv"
    if ($LASTEXITCODE -ne 0) { throw "SPIR-V validation failed: $shape" }
}
foreach ($effect in 'shift', 'probe', 'interference') {
    & C:/VulkanSDK/1.4.350.0/Bin/spirv-val.exe --target-env vulkan1.1 `
        "build-vulkan/backends/vulkan/shaders/effect.$effect.spv"
    if ($LASTEXITCODE -ne 0) { throw "SPIR-V validation failed: $effect" }
}
```

For a fresh core-only independence check after backend changes:

```powershell
cmake -S . -B build-vulkan-core -G "Visual Studio 18 2026" -A x64 `
    -DBUILD_TESTING=OFF -DKUMIHIMO_BUILD_EXAMPLES=OFF -DKUMIHIMO_BUILD_VULKAN=OFF
cmake --build build-vulkan-core --config Debug
```

That configuration performs no Vulkan/Slang dependency discovery or shader compilation. Actual results/configurations belong in [support](https://github.com/animu-sphere/kumihimo/blob/cf86d0992d0f81f606b557e46ad0ddcba758eaf7/docs/reference/support-matrix.md#vulkan-primitive-evidence--2026-10-05).

The same CTest workflow exercises reference and adjacent-batch paths. Use the core-only configuration above to check backend independence.

### Latest UI GPU regression

With examples enabled, `vulkan_ui` runs the ordinary operations of seven scripted applications: the Stack toolbar, Grid Inspector, Popup/Tooltip, Modal/Dialog, TreeView/ListView and Menu/ContextMenu [fixtures](../../tests/render/latest_ui/fixtures.hpp), and the Settings starter (Dropdown, Slider and SplitPane). They expose synchronous borrowed-frame observers to the fixture build. The six fixtures have no entry point of their own, and the copyable Settings starter stays independent of Vulkan.

The fixture captures 31 named accepted states at scales 1, 1.25, 1.5 and 2: 124 cases in RGBA8 sRGB over opaque white. Procedural, scaled 5x7 marks use placeholder metrics, not real font shaping. Every case compares both Vulkan paths over the whole frame within 2/255 encoded channels, repeats the batch capture byte-for-byte, and compares the reference path with scalar CPU outside explicitly recorded raster-boundary pixels: within 1/255 with the whole frame in one [layer](../architecture/rendering.md#implemented-offscreen-layers), which blends without rounding and encodes once, and within 3/255 painted straight onto the target, where every overlapping blend is encoded and rounded, by a device within its own precision. Those exclusions are only pixel centers within one device subpixel unit of an axis-aligned outer/inner edge and, for hard rounded fills and borders (such as the Settings scrollbar thumb), centers within the larger of that unit and 2^-10 device pixels of the clamped rounded boundary (the inner border radius reduced by the widest side), or, for smooth ones, pixels with a sample that near the arc, restricted by the active clip; more than 95% of CPU pixels must remain. Translations move the recorded edges, and soft outer shadows, vector outlines and strokes exclude no pixel. Other transforms, ellipse and procedural fills, and inset or hard shadows require extending this oracle, rather than silently relaxing it. Each operation must change the initial capture.

Run just that fixture after building `kumihimo_vulkan_tests`:

```powershell
ctest --test-dir build-vulkan -C Debug -R '^vulkan_ui$' --output-on-failure --no-tests=error
```

For local Windows automation, use the [driver](../../scripts/test-vulkan-ui.ps1). It configures both optional modules and examples, builds only the GPU test, menu and game UI executables, checks that all seven expected tests are registered and enabled, then runs `vulkan`, `vulkan_ui`, `vulkan_menu_smoke`, `vulkan_menu_fonts_smoke`, `vulkan_menu_hot_reload`, `vulkan_menu_ui_reload` and `vulkan_game_ui_hot_reload` serially in Debug and Release. An interactive desktop, a hardware Vulkan device, validation layers and the installed font dependencies are required; do not move the mouse over the smoke window. There is no CPU/software-device substitution, skip or automatic retry.

```powershell
.\scripts\test-vulkan-ui.ps1 -BuildDirectory build-ui-vulkan -CMakeArguments @(
    '-DCMAKE_TOOLCHAIN_FILE=C:\dev\vcpkg\scripts\buildsystems\vcpkg.cmake',
    '-DVCPKG_TARGET_TRIPLET=x64-windows',
    '-DVulkan_INCLUDE_DIR=C:\VulkanSDK\1.4.350.0\Include',
    '-DVulkan_LIBRARY=C:\VulkanSDK\1.4.350.0\Lib\vulkan-1.lib',
    '-DKUMIHIMO_SLANGC=C:\VulkanSDK\1.4.350.0\Bin\slangc.exe'
)
```

Use the installed paths. A previously configured combined directory can instead be passed without `CMakeArguments`; `-Configuration Debug` selects only that configuration. No dependencies are installed or fetched. Each invocation gets a distinct `gpu-regression-<UTC>-<id>` directory under the build, containing commands/exit codes/revision/worktree status in `run.json`, the CMake cache, configure/build logs, per-configuration CTest inventory/log/JUnit, original/native captures and `latest-ui.tsv`. UI artifacts include CPU/reference/batch/repeat PPMs and a PGM boundary mask for each case. Failed runs retain their own evidence and report `failed`; later runs cannot overwrite them. `KUMIHIMO_GPU_OUTPUT` redirects the two GPU hosts into this directory and is restored afterward. Hosted CI remains core-only; this is a local hardware suite, not a provisioned GPU runner.

The driver has window/GPU-free failure-path checks:

```powershell
.\scripts\test-vulkan-ui-driver.ps1
```

Executed configurations, measurements and limitations belong to [support](https://github.com/animu-sphere/kumihimo/blob/cf86d0992d0f81f606b557e46ad0ddcba758eaf7/docs/reference/support-matrix.md#latest-ui-vulkan-regression-evidence--2026-11-05).

### Win32 Vulkan menu host

With `KUMIHIMO_BUILD_VULKAN=ON` and examples enabled on Windows, the build above also produces the [example host](../architecture/rendering.md#implemented-win32-vulkan-example-host); CTest registers its smoke as `vulkan_menu_smoke`. Run it from the repository root:

```powershell
& .\build-vulkan\backends\vulkan\Debug\kumihimo_vulkan_menu.exe          # interactive; click Quit or close the window
& .\build-vulkan\backends\vulkan\Debug\kumihimo_vulkan_menu.exe --smoke  # scripted; exits 0 on success
```

Add `--performance` to see the menu's CPU and GPU time in a [performance view](../architecture/rendering.md#implemented-win32-vulkan-example-host) beside it. It needs `KUMIHIMO_BUILD_FONTS_BUILTIN` and `KUMIHIMO_BUILD_DEFAULT_FONTS`, both on by default. Use a Release build for times worth comparing.

```powershell
& .\build-vulkan\backends\vulkan\Release\kumihimo_vulkan_menu.exe --performance
```

Add `--record-clock` with an output file in an existing directory to save a [live clock recording](../architecture/replay.md#implemented-live-animation-clock-recording) when the menu closes. Use the default placeholder text. The recording holds the scene's initial styles and the presented frames' clock, viewport and scale. The snapshot command below exports the last generation using the scalar CPU renderer's shader fallbacks.

```powershell
& .\build-vulkan\backends\vulkan\Release\kumihimo_vulkan_menu.exe --record-clock build-vulkan\menu-clock.json
& .\build-vulkan\Release\kumihimo_snapshot.exe capture build-vulkan\menu-clock.json --out build-vulkan\menu-clock-bundle
```

CTest runs the placeholder smoke with clock recording enabled. It writes `vulkan-menu-clock-<config>.json` to `build-vulkan/backends/vulkan` after checking the Replay JSON round trip and matching the reproduced animated draw requests to the live frames.

The executable loads the SPIR-V artifacts, including its aurora procedural backdrop, blob badge shape, blob-aurora badge pair and textured mosaic emblem, from the build tree's shader directory. The menu needs a device presenting an sRGB swapchain with transfer-source usage, from which the glass's backdrop blur copies. The smoke also needs an interactive desktop session and the Khronos validation layer. It writes `vulkan-menu-{1,…,6}.ppm` presentation captures to `build-vulkan/backends/vulkan/artifacts` and fails after 30 seconds if the sequence stalls. It keeps its window topmost. To check the paused clock, it briefly minimizes, covers, cloaks and locks the window, then shows it again each time. The interactive menu's aurora, badge and emblem glint move with its clock. They pause while the window is minimized, cloaked on another virtual desktop, fully covered by other windows, on a locked session or on a display that is off. Physical mouse activity over the window during the smoke can perturb it; the smoke reads no game controller.

To edit the menu's shaders while it runs, start it with `--hot-reload` from a configured build tree and save an aurora, blob or mosaic `.slang` source or its `.editor.json` metadata. The menu builds `kumihimo_vulkan_menu_shaders` in the same build directory and configuration, prints the build output and compiler errors in its console and swaps in the changed shaders. Each changed manifest is checked against the menu's view first: a parameter the view gives that the shader no longer declares, a value of another kind or a missing value without a default is printed at its line and column in the view. A failed build, a refused manifest or a rejected artifact keeps the current shaders. Run it in the configuration you built, and leave other builds of that tree idle while it runs. [Shader hot reload](../architecture/rendering.md#implemented-shader-hot-reload) describes what a reload checks. CTest registers `vulkan_menu_hot_reload`, which replaces the aurora's artifact in a copy under `build-vulkan/backends/vulkan/hot-reload-<config>` and needs the same desktop session as the smoke.

The same `--hot-reload` run also reloads the menu's [`.kumihimo` view](../architecture/ui-model.md#implemented-kumihimo-views), [menu.kumihimo](../../examples/vulkan-menu/menu.kumihimo), whenever you save it, with no build. Edit elements, their order, styles, the shader instances with their parameters, shape and `animate` tracks, or which of the three registered commands a button requests. Focus, a held press and the list's scroll position stay on elements that keep their `id`. A view that does not parse or compose, or whose presentation is rejected, leaves the current UI on screen, and the console names the stage and prints each error as `file(line,column): error <code> at '<pointer>': <message>`. The host's font rule and theme are C++ and need a rebuild. [Menu view reload](../architecture/rendering.md#implemented-menu-view-reload) describes the transaction. CTest registers `vulkan_menu_ui_reload`, which edits a copy under `build-vulkan/backends/vulkan/ui-reload-<config>` and needs the same desktop session. It holds a captured mouse press for most of its three seconds, so moving the physical mouse anywhere while it runs can make it fail.

```powershell
& .\build-vulkan\backends\vulkan\Debug\kumihimo_vulkan_menu.exe --hot-reload
```

For the original Bluetooth Joy-Con L/R pair, run the interactive executable with `--joycons` and bring the menu window to the foreground. Both sides must be connected; use the left directions/stick to move, right A to activate, and right B to cancel. This explicitly selects the pair even when a DualSense or XInput controller is also attached. Device mapping and limits belong to the [input contract](../architecture/input.md#host-boundary).

### Win32 Vulkan game UI

The same configuration builds the [game UI in a window](../integrations/game-ui.md#in-a-window):

```powershell
cmake --build build-vulkan --config Release --target kumihimo_vulkan_game_ui
& .\build-vulkan\backends\vulkan\Release\kumihimo_vulkan_game_ui.exe
& .\build-vulkan\backends\vulkan\Release\kumihimo_vulkan_game_ui.exe --hot-reload
```

With `--hot-reload`, saving [cooldown.slang](../../examples/game-ui/ui/shaders/cooldown.slang) or [interference.slang](../../examples/game-ui/ui/shaders/interference.slang) builds `kumihimo_vulkan_game_ui_shaders` in the same tree and configuration and replaces the shader in the running game. A failed build or a refused shader is printed and leaves the HUD as it is; a parameter that the HUD gives and the shader lost is reported at its line in `hud.kumihimo`. As with the menu, leave other builds of that tree idle meanwhile. CTest registers `vulkan_game_ui_hot_reload`, which replaces the cooldown in a copy under `build-vulkan/backends/vulkan/game-ui-hot-reload-<config>`, needs an interactive desktop and the validation layer, and writes `vulkan-game-ui-{1,…,8}.ppm` beside the other captures.

A separate fresh directory reproduces the host slice's independence check:

```powershell
cmake -S . -B build-host-core -G "Visual Studio 18 2026" -A x64 `
    -DBUILD_TESTING=OFF -DKUMIHIMO_BUILD_EXAMPLES=OFF -DKUMIHIMO_BUILD_VULKAN=OFF
cmake --build build-host-core --config Debug
```

A separate fresh directory reproduces the placeholder Text slice's independence check:

```powershell
cmake -S . -B build-glyph-core -G "Visual Studio 18 2026" -A x64 `
    -DBUILD_TESTING=OFF -DKUMIHIMO_BUILD_EXAMPLES=OFF -DKUMIHIMO_BUILD_VULKAN=OFF
cmake --build build-glyph-core --config Debug
```

## Optional fonts workflow

Install the [adopted text libraries](../reference/dependencies.md#adopted-text-choices) once, before configuring. With a local vcpkg checkout whose ports provide the pinned versions, in classic mode:

```powershell
& <vcpkg-root>\vcpkg.exe install "freetype[core]:x64-windows" "harfbuzz[core]:x64-windows"
```

Then configure a separate build directory through the vcpkg toolchain file. The option defaults OFF:

```powershell
cmake -S . -B build-fonts -G "Visual Studio 18 2026" -A x64 `
    -DKUMIHIMO_BUILD_FONTS=ON `
    -DCMAKE_TOOLCHAIN_FILE=<vcpkg-root>/scripts/buildsystems/vcpkg.cmake `
    -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build build-fonts --config Debug
ctest --test-dir build-fonts -C Debug --output-on-failure
```

CMake requires the pinned HarfBuzz and FreeType versions; the text service also checks the FreeType runtime version. The toolchain copies their DLLs beside `build-fonts/modules/fonts/<config>/kumihimo_{font_shaper,font_profile,glyph_raster}_tests.exe`; with another acquisition, put the runtime libraries on `PATH`. These tests read the committed fonts from `tests/fixtures/fonts`, with no installed or system fonts. `font_profile` checks sealed [profile services](../architecture/text.md#implemented-in-process-font-profile), repeat real-font replay/session inspection, and atlas preparation at explicit scales without a window or renderer. Raster checks compare the independent PGM references in `tests/fixtures/glyphs`, then write actual images and a wrapped mixed-script contact image to `build-fonts/modules/fonts/artifacts`; the test sets a conflicting CFF stem-darkening environment default to check the fixed per-face policy. The core `glyph_cache` test uses an injected rasterizer without FreeType. A fresh configure with the option OFF and no toolchain file, as in the library-only workflow, confirms that the core discovers no font library.

### Combined font and Vulkan glyph workflow

Enable both modules to include the real atlas image fixtures in `vulkan`. Use the same installed font dependencies and Vulkan/Slang prerequisites as above:

```powershell
cmake -S . -B build-atlas-vulkan -G "Visual Studio 18 2026" -A x64 `
    -DKUMIHIMO_BUILD_FONTS=ON -DKUMIHIMO_BUILD_VULKAN=ON `
    -DCMAKE_TOOLCHAIN_FILE=<vcpkg-root>/scripts/buildsystems/vcpkg.cmake `
    -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build build-atlas-vulkan --config Debug --parallel 4
ctest --test-dir build-atlas-vulkan -C Debug --output-on-failure
cmake --build build-atlas-vulkan --config Release --parallel 4
ctest --test-dir build-atlas-vulkan -C Release --output-on-failure
```

The vcpkg toolchain places font DLLs beside the Vulkan test and menu executables. The offscreen fixture host uploads prepared pages as white RGBA with coverage in alpha and a linear sampler, reads completed frames back, and writes `real-glyph-{reference,batch}-{4,5,6,8}.ppm` under `build-atlas-vulkan/backends/vulkan/artifacts`. Its real-font offscreen runner adapter prepares atlas pages per generation and writes `runner-real-<run>-<generation>.ppm` beside them. The two paths use different page sizes to challenge placement independence. Tests preserve the primitive/placeholder and original native smoke fixtures. The `glyph_atlas` core test requires neither optional module.

On Windows with examples enabled, the combined configuration also registers `vulkan_menu_fonts_smoke`, passing the committed Noto assets explicitly. It requires the same desktop/validation/presentation capabilities as the original smoke, plus linearly sampled RGBA8 UNORM transfer destinations and coherent upload memory. It writes `vulkan-menu-real-{1,2,3,4,5}.ppm` beside the original `vulkan-menu-{1,2,3,4,5}.ppm` captures. Both native smokes share a CTest resource lock to avoid overlapping foreground focus and mouse capture. Run the real menu directly from the repository root:

```powershell
& .\build-atlas-vulkan\backends\vulkan\Debug\kumihimo_vulkan_menu.exe --fonts `
    tests/fixtures/fonts/NotoSans-Regular.ttf tests/fixtures/fonts/NotoSansJP-Regular.otf
& .\build-atlas-vulkan\backends\vulkan\Debug\kumihimo_vulkan_menu.exe --smoke --fonts `
    tests/fixtures/fonts/NotoSans-Regular.ttf tests/fixtures/fonts/NotoSansJP-Regular.otf
```

Paths may include Unicode characters and spaces (quote them as usual). Omitting `--fonts` selects the placeholder menu even in a combined build. The smoke's mixed-script wrapping/image expectations require the [declared fixture profile](../architecture/text.md#declared-grayscale-fixture-profile); interactive use can provide other scalable faces subject to the shaper's limitations. Unavailable or rejected explicit assets fail with a diagnostic. A fresh library-only independence check uses:

```powershell
cmake -S . -B build-atlas-core -G "Visual Studio 18 2026" -A x64 `
    -DBUILD_TESTING=OFF -DKUMIHIMO_BUILD_EXAMPLES=OFF `
    -DKUMIHIMO_BUILD_FONTS=OFF -DKUMIHIMO_BUILD_VULKAN=OFF
cmake --build build-atlas-core --config Debug --parallel 4
```

## Release workflow

[VERSION](../../VERSION) holds the single `MAJOR.MINOR.PATCH` value; CMake reads it as the project version. A release is cut only after the active milestone's exit criteria are accepted against [support](../reference/support-matrix.md); 0.x versions carry no API/ABI compatibility guarantee. Patch releases fix defects in released scope; otherwise development continues on `main` without maintenance branches.

1. Rerun full core Debug/Release, including the extended checks, and independent add_subdirectory consumers in fresh build directories, plus manual FetchContent checks when that import path is affected or recertified and the optional Vulkan/font/native workflows needed by the release's claims. Keep executed results in the release PR/CI and update support only for changed claims or limits. Resolve persistent integration/periodic-suite failures before acceptance; the [tier policy](testing.md#validation-tiers) owns gate responsibilities.
2. In the release pull request, set `VERSION` and turn the changelog's `## Unreleased` section into `## vX.Y.Z — YYYY-MM-DD`. Start the section with a one-paragraph summary, which becomes the release notes when the section is too long for them. Add `docs/releases/vX.Y.Z.md` with links to that entry and the published release, and link it from the [release index](../releases/README.md).
3. Before merging, check the metadata locally:

   ```powershell
   cmake -P cmake/release.cmake
   ```

4. After merging, tag the merge commit and push the tag:

   ```powershell
   git tag -a vX.Y.Z -m "Kumihimo vX.Y.Z"
   git push origin vX.Y.Z
   ```

The [release workflow](../../.github/workflows/release.yml) then checks that the tag matches `VERSION` and has a dated changelog section, runs the [integration workflow](../../.github/workflows/integration.yml) with full Debug coverage (every hosted suite and add_subdirectory consumer in Debug and Release, including the extended checks), builds the binary SDK archive of core and tools with the [installed consumer](#install-workflow) in Release, checks the same archive in Debug, does the same for the [fonts archive](#bundled-font-dependencies) from static HarfBuzz and FreeType that it installs through vcpkg at the [pinned commits](../reference/dependencies.md#adopted-text-choices), and publishes a GitHub Release whose notes are that changelog section (or, past GitHub's 125,000-character limit, its first paragraph and a link to it), with `kumihimo-<version>-windows-x64-msvc.zip`, `kumihimo-<version>-windows-x64-msvc-fonts.zip` and their `.zip.sha256` files attached as public assets. 0.x releases are marked as pre-releases. Hosted runners have no GPU or interactive session, so the GPU fixtures and native menu smoke are not part of this gate; their evidence comes from step 1. Manual dispatch performs the same verification and keeps the archives as the `kumihimo-sdk` and `kumihimo-sdk-fonts` workflow artifacts without publishing. PR metadata/core checks use the [PR workflow](../../.github/workflows/ci.yml). FetchContent remains manual only.

The archive holds what the [install workflow](#install-workflow) installs for core, fonts_builtin, default_fonts, agent_rpc and tools in Debug and Release, built by the runner image's MSVC; link it with that toolset or a newer one. The fonts archive holds the same and the bundled `fonts` component. Neither holds the `vulkan` component: hosted runners have no pinned Slang. The [backlog](../roadmap/backlog.md#installed-sdk) owns further packaging scope.

## Adding workflows

When a backend, native host, real-font fixture, or package/export consumer lands, add the concrete procedure here. Record required tools, commands and output locations. Keep actual results in PR/CI; update support when the supported scope or limits change.

Each example should prove one boundary and identify placeholder behavior. Scheduled examples/features belong in current or backlog, rather than a second proposed directory list here. Follow [testing](testing.md) for verification and [documentation checks](#documentation-checks) for docs-only changes.

## Performance Benchmark Suite

Two reference applications have a window-free benchmark mode: the [Hierarchy / Inspector application](inspector-hierarchy.md) for editing a desktop tool, and the [game UI](../integrations/game-ui.md#reference-application) for sequences of frames. Build them in Release. Both use their ordinary host and a placeholder text service, and the Inspector can use [real fonts](#benchmark-with-real-fonts) instead, as can the Vulkan benchmark below.

```powershell
cmake --build build --config Release --target kumihimo_inspector_hierarchy kumihimo_game_ui
$benchmark = '.\build\Release\kumihimo_game_ui.exe'
& $benchmark --benchmark --list
$processor = (Get-ItemPropertyValue 'HKLM:\HARDWARE\DESCRIPTION\System\CentralProcessor\0' ProcessorNameString).Trim()
$revision = git rev-parse --short HEAD
& $benchmark --benchmark all --machine $processor --revision $revision --out build\before.json
```

Pass a workload name in place of `all` to repeat just that case. Defaults are three warmups and 20 recorded samples per workload. `--warmup` accepts 0–1000 and `--samples` accepts 1–1000. `--machine` and `--revision` are optional UTF-8 labels. For a dirty checkout, label the revision with the local changes as well. Without `--out` the report goes to stdout.

A sample is one run of a workload, which times one operation or a sequence of them, such as one per frame. The report counts what each sample did in `counters`, and in `allocations` what the timed operations requested from `operator new`. Both should repeat exactly; `allocations.repeated` says whether the latter did.

`--profile` gives the application's runtimes a [frame profiler](../architecture/inspection.md#implemented-frame-profiling) that records only the frames starting within each timed operation. Each workload that runs the runtime then reports `profile.work`, the frame count, outcomes, stage calls and work counters of one sample, which must repeat in every sample, and `profile.stage_exclusive_ns`, the median, p95 and p99 of each stage's exclusive time per operation, over the operations in which it ran. The time outside every stage, such as acceptance and recording, is not reported. `cpu-render` profiles its capture as one frame of its own, with the scalar raster time, target pixels and submission. Compare a profiled run with an unprofiled one to see the profiler's own cost.

The Inspector's workloads each time one operation:

| Workload | Timed operation |
| --- | --- |
| `launch` | Construct a fresh 17-item Inspector through publication of its first view. |
| `name-edit`, `name-edit-128` | Commit a single text input through the normal keyboard and command path with the Cube name already focused and selected. The scenes have 17 and 128 items, respectively. |
| `name-edit-mixed` | Commit `立方体 Cube` where all 17 items have names of Japanese and Latin text and the Cube has notes of both that wrap. |
| `hover` | Move the pointer from the Cube row to the Sphere row of the default Inspector, which restyles both rows within the accepted tree. |
| `narrow-resize` | Resize the default Inspector to 492 × 384 logical units and publish the resulting view. |
| `narrow-resize-mixed` | The same resize with the mixed names and notes of `name-edit-mixed`. |
| `layout` | Run full-tree layout on the initial Inspector's resolved styles and scroll offsets. `text_measurements` counts the measurements the pass asks of the text service. |
| `replay` | Play the existing `edit-name` recording in memory, from the launch view through the renamed, focused Sphere. |
| `cpu-render` | Capture the initial paint list with the scalar CPU renderer at scale 1, using synthetic glyph rasterization, or that of the real fonts, and a fresh glyph cache. The timed capture includes glyph atlas preparation and target allocation. |

### Benchmark with real fonts

A trailing `--fonts builtin` or `--fonts profile` runs the Inspector's workloads with the [pinned real fonts](ui-kit.md#real-fonts), and `text_service` names the font libraries with their versions:

```powershell
$inspector = '.\build\Release\kumihimo_inspector_hierarchy.exe'
& $inspector --benchmark all --profile --out build\fonts.json --fonts builtin
```

With `--profile` the cost of text then has figures of its own. The `text` stage is measuring and shaping, which the `layout` and `paint` times leave out, and `text_calls` counts them. `render_prepare` is rasterizing glyphs and preparing the atlas in the updates that accept a frame, and the [glyph counters](../architecture/inspection.md#implemented-frame-profiling) say how many glyphs the cache held or had to rasterize and how large the atlas is. `launch` starts with an empty glyph cache; the edits, `hover` and the resizes start with a filled one. `layout` and `replay` time no stages. Uploading glyphs to a GPU is measured by the [Vulkan benchmark](#glyph-uploads).

### Frame workloads

The game UI's time a frame at 60 frames per second: the world's new values projected into the HUD, both runtimes advanced and their draw lists ready.

| Workload | Timed operations |
| --- | --- |
| `first-frame` | Construct the game with its styles and views, read from files, through the title screen. |
| `hud-idle`, `hud-idle-cpp` | 360 frames in which the world changes nothing the HUD shows, written as a view and composed in C++. |
| `hud-active` | 360 frames from the start of a game, with two cooldowns that change in every one, falling health and notices that come and go. |
| `hud-active-cpp` | The same frames of the HUD composed in C++. |
| `pause-open` | The press that opens the pause menu, then each frame of its fade. |
| `pack-open` | The press that opens the pack of 2,000 slots, then each frame of its fade. |
| `pack-scroll` | 60 frames that each scroll the open pack by 48 logical units. |

The Vulkan benchmark draws the reference applications' screens and the Vulkan menu offscreen, without a window or presentation. It needs a Windows build with `KUMIHIMO_BUILD_VULKAN` and examples, and a Vulkan 1.1 GPU:

```powershell
cmake --build build-vulkan --config Release --target kumihimo_vulkan_benchmark
$benchmark = '.\build-vulkan\backends\vulkan\Release\kumihimo_vulkan_benchmark.exe'
& $benchmark --benchmark all --profile --machine $processor --revision $revision --out build\vulkan.json
```

Its workloads each time 60 frames, a frame being the UI update and the recording of the renderer's commands:

| Workload | Timed operations |
| --- | --- |
| `ui-kit-idle` | The [UI Kit](ui-kit.md)'s unchanged launch screen, 1360 × 1500 pixels, recorded again. |
| `ui-kit-hover` | The pointer moves between two buttons of that screen. |
| `ui-kit-theme` | The screen switches between the dark and the default theme. |
| `inspector-hover` | The pointer moves between two rows of the [Inspector](inspector-hierarchy.md)'s Hierarchy, at device scale 1.5. |
| `game-hud` | The [game UI](../integrations/game-ui.md#in-a-window)'s HUD at 1920 × 1080 pixels while the world runs: the game's own shaders draw two cooldowns and shake the failing readout of health. |
| `slang-menu` | The [Vulkan menu](../architecture/rendering.md#implemented-win32-vulkan-example-host) at 1920 × 1080 pixels, with its moving Slang shaders, layers and backdrop blur. |

The benchmark waits for the GPU after each frame, outside the timed interval. With `--profile` the report adds `profile.gpu_ns`, the median, p95 and p99 of the frames' [GPU intervals](../architecture/rendering.md#implemented-vulkan-gpu-timing) with how many were `measured` and `missing` over all samples, and `profile.work` counts draw calls, render passes and uploads. What the renderer and the glyph cache hold, such as surfaces and their memory, is reported as a sample's highest value rather than a sum. `device` names the GPU and its driver. A leading `--validate` enables the Khronos validation layer and fails on its errors; leave it out when timing. The [recorded baseline](../architecture/rendering.md#recorded-frame-cost) is with the renderer.

#### Glyph uploads

A trailing `--fonts builtin` or `--fonts profile` draws the UI Kit and the Inspector with the pinned real fonts. The game HUD and the menu are left out, and two workloads with the names and notes of `name-edit-mixed` join:

| Workload | Timed operations |
| --- | --- |
| `inspector-mixed-cold` | One frame of the Inspector, already laid out, with an empty glyph cache: every glyph is rasterized, uploaded and drawn. |
| `inspector-mixed-hover` | The 60 frames of `inspector-hover` with that text and the Notes focused. |

```powershell
& $benchmark --benchmark all --profile --out build\vulkan-fonts.json --fonts builtin
```

The [glyph atlas](../architecture/rendering.md#implemented-persistent-glyph-atlas) lasts from frame to frame, so a frame uploads only the glyphs that are new to it; creating a page's image is timed and destroying it is not. The counters `glyph_uploads`, the areas uploaded, and `glyph_upload_bytes` sum the sample's timed frames and are 0 once every glyph is there. They are apart from the profile's `upload_bytes`, which is what the renderer uploads for its primitives. With `--profile`, `render_prepare` is preparing the atlas, and `profile.host_ns` has the two parts of the upload: `glyph_upload`, the CPU time of filling the staging memory, creating the images and recording the copies, and `glyph_copy_gpu`, the GPU time of the copies, which `gpu_ns` leaves out and a frame without uploads does not have.

Each sample prepares its starting state outside the timed interval. The Inspector's benchmark checks the published name, focus, history and resized geometry. It compares layout and Replay results with the reference fixtures and checks repeated CPU pixels. The game UI's checks that every active frame differs, that the idle HUD stays as it is without being presented again and that the screens open and scroll. The Vulkan benchmark's checks which frames change and that no shader falls back. The versioned JSON report writes deterministic workload counters separately from wall-clock times. `timing_ns` contains every operation in collection order, minimum, median, nearest-rank p95 and p99 and maximum. A percentile needs enough operations to mean something: p99 of 20 is their maximum. For a sequence, `slowest_operation` names the one with the highest median over the samples, which is slow every time, unlike a maximum that the machine caused once. The process publishes a report after all selected checks succeed and returns a nonzero status on invalid arguments or a failed workload.

Compare the reports of two builds:

```powershell
& $benchmark --benchmark --compare build\before.json build\after.json
```

It prints each count that differs, allocations included, then the change of median, p95 and p99, and of the GPU's and the glyph uploads' when both reports have them. It exits with 0 when both did the same work, 1 when the work differs and 2 when it cannot read a report. Times never decide the status. They are compared only between runs that agree on build, machine label, GPU, text service and profiling, and allocations only between equal builds.

For before/after measurements, keep the compiler, build configuration, machine, warmup, sample count and workload inputs fixed. Use the counters to identify workload changes, such as an edited item against a larger document tree, and compare repeated runs when shifts are close to the observed timing spread. The suite measures in-process host and core work plus scalar CPU capture. Only the Vulkan benchmark executes on a GPU. The suite's reporting excludes native presentation, file IO and process startup.

## Documentation checks

From the repository root:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\check-docs.ps1
```

The [checker](../../scripts/check-docs.ps1) reads every Markdown file Git tracks or would track and fails on broken local links, anchors and reference links, links whose case differs from the tracked path, unclosed fences, documents unreachable from the [documentation index](../README.md), architecture pages without core invariants and missing ownership links. External URLs are not checked. After changing the checker, run its fixtures with `scripts\test-check-docs.ps1`.

`-Duplicates` adds an advisory report of sentences repeated across pages and of similar paragraphs, table cells and list items, with file, line and section. It never fails the check and takes longer. Use it during review to find a second copy that should become a link; short introductions, examples and normative quotations can stay.
