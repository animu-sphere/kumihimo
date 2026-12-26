# Performance Inspector

> Proposed design, partly implemented. The [frame profiler](../architecture/inspection.md#implemented-frame-profiling), its [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) frames, renderer submission records, the [LinePlot](../guides/line-plot.md) and the live [PerformancePanel](../guides/performance-panel.md) of CPU update history are the implemented part; active scope is in [current work](../roadmap/current.md).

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

Each slice is an independent pull request. Slices 1 and 2 complete the first usable version; the rest follow measured demand.

| Slice | Content | Done when |
| --- | --- | --- |
| 1 | Asynchronous Vulkan timestamps | Feature detection, non-blocking reads, several frames in flight, retirement after host-confirmed completion and failure paths are tested |
| 2 | Combined CPU/GPU view and stacked CPU-stage bars in the PerformancePanel, hosted in the [Vulkan menu](../../examples/vulkan-menu/main.cpp) | Late GPU results update the right frame; no CPU stage is counted twice |
| 3 | Benchmark scenarios and regression tooling | The remaining [workloads](#benchmarks-and-export) have recorded conditions, and profiling off/on overhead is measured |
| 4 | Timeline, trace export and histogram | Only what a concrete consumer needs |
| 5 | Invalidation explanation | Follows stage-based invalidation, showing causes and reduced work |

## CPU measurement

A monotonic clock measures wall duration, which is neither the thread's CPU time nor CPU utilization; operating-system scheduler and process telemetry come later. Measure only real processing boundaries and never report a cache or incremental counter that the runtime does not have. Text measurement and reactive evaluation still run inside the document update and layout stages; separating them needs a measured boundary, such as a counting text service. Fine-grained per-node measurement needs its own opt-in sampling design.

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

A frame rate counts declared host frame intervals over their total time and adds no virtual zero-length frames while idle. Pending GPU values are filled in later and show as pending until they arrive. The Inspector's own runtime and renderer cost becomes a separate stream where it can be; until then the [PerformancePanel](../guides/performance-panel.md) labels shared figures inclusive and subtracts nothing by estimate.

Beside the PerformancePanel's CPU update plot, frame table and selected-frame stages and counters, the panel adds the frame interval and GPU interval against the budget, CPU stage bars per frame and GPU and resource plots. New plots draw with the existing paths, rectangles, clips, text, styles and input, without a chart renderer or second widget runtime of their own, and keep each series a bounded owned model rather than a node per sample. Hover and keyboard selection in a plot return a frame, and series are not told apart by color alone.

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
