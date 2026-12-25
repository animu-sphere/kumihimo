# Startup and footprint

> Proposed design. Nothing here is implemented, and no startup time has been measured. The [backlog](../roadmap/backlog.md#startup-and-footprint) lists the candidates.

## Goal

An application built on Kumihimo is ready to work in as soon as it opens. The measure is not how soon a window appears but how soon the first correct UI is shown, takes input and shows the result of an operation. Adding features should not quietly make startup, memory or the shipped size worse.

## Where startup stands

- The [benchmark suite](../guides/development.md#performance-benchmark-suite)'s `launch` workload times constructing an Inspector through its first published view, in process and with placeholder text. Process startup, file input, real fonts, the window, the GPU and presentation are outside it.
- The [frame profiler](../architecture/inspection.md#implemented-frame-profiling) already times the stages of an update, including the first.
- Optional modules are separate targets. The [default fonts](../architecture/text.md#implemented-default-fonts) are registered only when a host asks, and the [agent adapter](../architecture/agent-api.md#implemented-json-rpc-adapter) opens a connection only when a host calls it. What an application links, and what runs before its first frame, has not been surveyed.
- The [Vulkan renderer](../../backends/vulkan/renderer.cpp) creates its built-in pipelines when it is constructed, without a pipeline cache. Their share of startup is unknown.

No bottleneck is known yet, so measurement comes first.

## Design rules

- The first frame is an ordinary accepted generation. An empty window or a partial UI does not count as started, and the text, layout, semantics, focus and commands that the first operation needs are never skipped.
- A faster startup uses the same runtime. Preview, Replay, inspection and agents see the same document, layout, semantics, paint and results as without the optimization.
- The host keeps owning the window, device, application state, scheduling and external services. Core creates none of them to start faster and depends on no platform's startup facility.
- A module the application does not use initializes nothing, starts no thread and opens no connection. A local UI needs no network to start.
- Work moved out of startup must not reappear as a slow first operation, higher memory use or slower later frames.
- A cache is optional. A missing, stale or corrupt one falls back to the ordinary path.

## What to prepare when

| Kind | Examples | When |
| --- | --- | --- |
| Required | The first view, input, its text and drawing resources | Before the first operation |
| Deferrable | Hidden panels, fonts and images not shown yet | Before first use, and only what that use needs |
| Host opt-in | Agent connections, extra inspection records | When the host asks |
| Development only | Tests, command-line tools, file watching, detailed diagnostics | Never a required dependency of a shipped application |

Deferring is not always better: where the first use would stall, measurement may favor preparing early. Asynchronous preparation follows the [async resources](async-resources.md) rules, so the host owns its lifetime, its result arrives at an ordinary update, and failure, cancellation, disposal and retry are defined.

## Measurement

Measure the [Settings starter](../guides/settings-starter.md) and the [Hierarchy / Inspector](../guides/inspector-hierarchy.md), a minimal UI such as the [first app](../guides/first-app.md) as the floor, and the [Vulkan menu](../../examples/vulkan-menu/main.cpp) for device and pipeline cost, each with a fixed view, fonts, backend and first operation. Extend the benchmark suite and frame profiler rather than adding a startup subsystem that always runs.

### Points

| Point | Meaning |
| --- | --- |
| Process launch | An external launcher requests the process. A clock inside the application misses the operating system's loader |
| Entry, host, device, runtime and document ready | Each owner has finished its preparation |
| First update | Start and end of its style, layout, semantics and paint stages |
| First submit and first present | The CPU hands over the frame, then requests presentation. Unless the platform reports when the frame was displayed, the result says that the present call stands in for it |
| Input ready | The first UI accepts input |
| First operation complete | A known operation ran and its expected result was accepted in a later generation. Any delay the test itself adds is reported apart |

Say which intervals contain others so that no time is counted twice, and compare times from two processes only on a shared clock. Break out font preparation, image decoding, pipeline creation, file input and allocations when an interval needs explaining. Record the shipped file size, the working set at the first frame and after the first operation, and the peak memory beside the times.

### Conditions

- Use Release builds and record what the [Performance Inspector](performance-inspector.md#benchmarks-and-export) proposal requires of a run, plus storage and build options. Keep the raw samples with their count, median and p95.
- A warm start has the operating system's file cache filled; 30 or more runs are a reasonable start. A cold start states how the file and GPU caches were emptied; restarting the process alone is not cold. Do not rely on a p95 from a few cold runs.
- Shared CI checks what does not vary: that the report is complete, the first operation succeeds and unused modules stay uninitialized. Time limits wait for a dedicated machine whose variation is known.

### Provisional targets

These starting points are neither measurements nor promises. The first baselines replace them, separately for each application, because a large Inspector and a small form do not share a budget.

| Interval | Target for a small native application |
| --- | --- |
| Core initialization | Under 1 ms |
| Building the first view | Under 5 ms |
| First style, layout, semantics and paint on the CPU | Under 5 ms |
| Warm start, launch to first operation possible | Under 50 ms |
| Cold start, launch to first operation possible | Under 150 ms |

Regressions are judged apart from these targets. A median more than 10 % and 2 ms slower than the baseline is a first candidate for a warning, to be adjusted to the measured noise.

## Slices

Each slice is an independent pull request.

| Slice | Content | Done when |
| --- | --- | --- |
| 1 | Startup measurement and baseline: the points above, a documented procedure and a machine-readable report | Someone else can repeat the measurement, the first operation is checked, and warm and cold baselines separate host, GPU and core, or are stated as not taken |
| 2 | Remove the largest unnecessary work found: an initialization, a linked dependency or a resource prepared too early | The same conditions before and after show the gain, and tests cover both the unused case and the first use. Without such a finding the slice is dropped |
| 3 | Targeted optimizations below, and regression limits | Each has a measured cause and pays for its complexity |

### Later optimizations

- **Views prepared at build time.** The `.kumihimo` proposal's [ahead-of-time compilation](kumihimo-language.md#runtime-loading-ahead-of-time-compilation-and-code-generation) owns the design. For startup it is chosen only if loading views proves expensive. Bindings, locale, scale, font metrics and host state still resolve at runtime.
- **Pipeline cache.** Only where pipeline creation proves expensive. It is checked against the device and driver, and a failed write or a rejected cache creates the pipelines again.
- **Fonts and images.** Prepare what the first view shows, without changing shaping, fallback or layout. The [dynamic atlas](fonts.md#dynamic-font-atlas) owns glyph preparation.
- **Allocation and file input.** Only the concentrations that measurement shows.
- **Smaller builds.** First see whether the existing targets and options express a minimal application, and add a preset only for a clear benefit to its users. Compare static linking, link-time optimization and dead-code removal by size and by startup separately; a smaller file is not by itself a faster start.

## Open questions

Which present-time signal each host can offer, how to empty the caches reproducibly for a cold start, and whether the external launcher belongs with the benchmark or in a script. Slice 1 decides them.
