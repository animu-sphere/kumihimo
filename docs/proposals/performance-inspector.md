# Performance Inspector

> Proposed design, partly implemented. The [frame profiler](../architecture/inspection.md#implemented-frame-profiling) is the implemented part; active scope is in [current work](../roadmap/current.md).

## Goal

Let Kumihimo observe its own CPU and GPU work, so the effect of incremental evaluation, caching, uploads and drawing optimizations can be checked against representative workloads. A frame rate alone is not the goal: an observation says which work ran, how much of it, and how long it took, associated with the frame and generation it belongs to. The first consumer is a Performance Inspector panel next to the [Hierarchy / Inspector](../guides/inspector-hierarchy.md) and the [renderer telemetry](../guides/renderer-diagnostics.md) examples; games, the Shader Playground, external hosts and agents can later read the same model.

## Design rules

- The host keeps owning application state, devices, queues, command buffers, frame scheduling and synchronization. Core stays free of Vulkan; each of core, backends and hosts measures what it owns.
- Profiling is opt-in. Disabled, it reads no clock, allocates no records and writes no GPU query.
- Observation is read-only: it adds no reactive evaluation, layout, paint or GPU wait.
- Deterministic work counters stay separate from wall-clock durations, and no duration enters replay equality or snapshot bundle bytes.
- Unknown, unsupported, pending, dropped, failed and zero are distinct.
- Histories, events, strings and query slots are bounded. A full bound drops the measurement, never the UI's correctness.
- Small slices extend existing APIs; no general tracing engine comes first.

## Identities

One generation can be drawn by several submissions, and one host frame can hold several runtime updates, so the identities stay distinct: the profiling session, the host's logical frame (absent when undeclared), the accepted generation, the update attempt (recorded whether accepted, unchanged or rejected), the renderer's successful submission number and the history's sequence. Renderers and queues are separate streams. A GPU result joins its record by session, renderer and submission, never by arrival order; a result for an evicted record is discarded and counted.

## Remaining slices

Each slice is an independent pull request. Slices 1 to 5 make the first usable version; the rest follow measured demand.

| Slice | Content | Done when |
| --- | --- | --- |
| 1 | [Runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) instrumentation: an optional host-owned profiler records each public update as a frame with its stages, outcome, generation and work counters | Inspector workloads report stage durations and counters; accepted, unchanged and rejected attempts stay apart |
| 2 | Renderer statistics and scalar CPU raster timing | Statistics join the successful submission they describe; a rejected submission never reuses the last successful `submission_stats()` |
| 3 | A reusable line plot and a live Performance Inspector panel | Fixed-sample and live CPU history with a budget line, gaps for missing samples, pause and semantic selection |
| 4 | Asynchronous Vulkan timestamps | Feature detection, non-blocking reads, several frames in flight, retirement after host-confirmed completion and failure paths are tested |
| 5 | Combined CPU/GPU view and stacked CPU-stage bars | Late GPU results update the right frame; no CPU stage is counted twice |
| 6 | Benchmark scenarios and regression tooling | Repeatable workloads with recorded conditions, work-counter comparison and profiling off/on overhead |
| 7 | Timeline, trace export and histogram | Only what a concrete consumer needs |
| 8 | Invalidation explanation | Follows stage-based invalidation, showing causes and reduced work |

## CPU measurement

A monotonic clock measures wall duration, which is neither the thread's CPU time nor CPU utilization; operating-system scheduler and process telemetry come later. Measure only real processing boundaries and never report a cache or incremental counter that the runtime does not have. Fine-grained per-node measurement needs its own opt-in sampling design.

Update reasons the runtime can already tell apart, such as a document replacement, host change, input, theme, resize, scale, animation or shader reload, are recorded as such; anything else is unknown. No dirty graph is reconstructed ahead of stage-based invalidation.

## GPU measurement

Timestamp queries measure a coarse GPU execution interval of the UI commands, which differs from the CPU time of `submit()` and from a fence wait.

- Check the queue family's `timestampValidBits` and the device's `timestampPeriod`; without support the UI still runs and the sample is unsupported.
- Allocate a fixed number of query slots, two per submission at first. A slot moves from free to reserved, recorded, submitted, completed and collected, and back to free. Without a free slot the frame's sample is dropped and drawing continues.
- Reset slots outside a render pass and only after their previous use completed; use host query reset only when the feature is enabled. Use `vkCmdWriteTimestamp2` only with synchronization2, else `vkCmdWriteTimestamp`.
- Read results with availability only after the host confirmed completion through its fence or timeline semaphore, never with `VK_QUERY_RESULT_WAIT_BIT`, and handle wraparound under `timestampValidBits`. No wait or `vkDeviceWaitIdle` is added for measurement.
- Link a slot to a submission only once the queue submission succeeded; abandoned command buffers, submit failure, device loss, resize, session reset and renderer destruction each release their slots safely. Clearing the history never shortens an in-flight query's lifetime.
- Do not compare CPU and GPU clocks directly or add intervals of different queues. Layer, blur, transfer and procedural-fill intervals come later at boundaries that are actually separable; per-draw timestamps are not the default.

## Aggregation and display

Summaries use available samples only, with nearest-rank percentiles and their sample count and window. A frame rate counts declared host frame intervals over their total time and adds no virtual zero-length frames while idle. Pending GPU values are filled in later, and missing samples are gaps in a plot. Pausing the display and stopping capture are separate controls. The Inspector's own runtime and renderer cost is a separate stream where it can be; where it cannot, the figures are labelled inclusive and nothing is subtracted by estimate. The display refreshes at about 10 Hz independently of measurement and does not rebuild its whole tree every frame.

The panel shows the frame interval, CPU update and GPU interval with a budget line, CPU stage bars per frame, GPU and resource plots, a frame table and the selected frame's stages and counters. Plots draw with the existing paths, rectangles, clips, text, styles and input, without a chart renderer or second widget runtime of their own. A series is a bounded owned model, not a node per sample; long series downsample by per-pixel minimum and maximum so spikes survive. Axis, grid and label computation is independent of the backend and handles empty series, equal values, non-finite input, narrow viewports and scale. Hover and keyboard selection return a frame, and the semantic tree carries the chart's name, unit, summary and selection, with the frame table as an alternative view. Series are not told apart by color alone, and the 16.67 ms budget is a configurable reference, not a guarantee.

## Benchmarks and export

Live profiling and repeatable benchmarks stay separate. Benchmark workloads extend the [Inspector benchmark](../guides/development.md#performance-benchmark-suite): idle UI, focus and hover transitions, local edits in large collections, scrolling, resize and scale, mixed Japanese text, Slang animation and hot reload, layers and backdrop blur, and the scalar CPU backend against Vulkan as work counts and per-backend time rather than an equal-performance claim. A run records its commit, scenario, build, compiler, operating system, device and driver, backend, viewport, scale, locale and fonts, warmup and sample counts, method, profiling level and missing-sample counts, and measures profiling off and on.

JSON export comes first, with its own format and version; CSV and Chrome Trace Event or Perfetto export follow consumer demand. Tools and hosts own file output, so core gains no filesystem dependency, and exports contain no user input, application secrets or addresses by default.

## Acceptance

- CPU and Vulkan measurements appear in one view, and CPU observation works without GPU support.
- Waiting for GPU results never blocks the UI, and host ownership is unchanged.
- Durations and counters join the right frame and generation; missing, failed and pending samples never show as 0 ms.
- Histories, query slots and display geometry are bounded, and profiling on or off changes neither the accepted UI's meaning nor its pixels.
- Fixed-sample UI tests and measurements from real workloads exist.

Exact GPU milliseconds are never a fixed threshold in required CI. Deterministic checks use fixed clocks and synthetic query results; device checks cover availability, lifetime and validation. Overhead targets, not guarantees: the disabled path adds no allocation, clock reading or query, and coarse CPU profiling adds at most the larger of 2 % or 0.1 ms to the median of representative Release workloads, reported with p95 and absolute values per workload.
