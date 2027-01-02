# PerformancePanel

`authoring::PerformancePanel` shows a [frame profiler](../architecture/inspection.md#implemented-frame-profiling) history: the CPU update and GPU time of each frame against a budget, the CPU stages each update spent its time in, summaries, capture and display controls, the newest frames and the selected frame's stages and work counters. It is the first panel of the [Performance Inspector](../proposals/performance-inspector.md) and draws its history with a [LinePlot](line-plot.md) and a [StackedBarPlot](line-plot.md#stacked-bars). The [Hierarchy / Inspector](inspector-hierarchy.md#performance-panel) hosts it with its own updates included, and the [Vulkan menu](../architecture/rendering.md#implemented-win32-vulkan-example-host) with GPU intervals and in a runtime of its own, so its cost stays out of the figures.

## Compose the panel

```cpp
#include <kumihimo/ui/performance_panel.hpp>

namespace ui = kumihimo::authoring;
// The host owns the profiler, the shown snapshot, pausing and the selection.
auto panel = ui::PerformancePanel(shown.snapshot, {.node = {.id = "performance"},
                                                   .command = "performance",
                                                   .capacity = 120,
                                                   .capturing = profiler.enabled(),
                                                   .paused = shown.paused,
                                                   .inclusive = true,
                                                   .selected = shown.selected,
                                                   .button = {.classes = {"control"}}});
```

`PerformancePanel` returns a `Result<Element>`. It fails with `performance_panel_id` without a stable nonempty ID, `performance_panel_command` without a command prefix and `performance_panel_rows` for a frame table outside 1 to `max_performance_rows` (64) rows. Lowering reports the plot's [LinePlot diagnostics](line-plot.md#geometry), such as `line_plot_capacity` for a snapshot with more frames than `capacity`.

`PerformancePanelProps` holds:

- `command`: the action prefix. The controls request `<command>.capture`, `.pause`, `.clear`, `.older`, `.newer` and `.latest`; `performance_panel_actions(command)` lists them for the host's validation context and command registry.
- `capacity`: frame positions across the plot, the newest at its right edge, so a filling history keeps its scale. Take the snapshot with the same window, such as `profiler.snapshot(120)`.
- `rows`: the newest frames the frame table lists, 8 by default.
- `budget`: the reference line in milliseconds, `default_frame_budget` (16.67, 60 Hz) by default; absent draws none. It is a reference to compare against, not a guarantee.
- `width` and `height`: the area of the frame time plot.
- `stage_height`: the height of the CPU stages plot, 96 by default; 0 leaves it out.
- `capturing` and `paused`: the states the Capture and Pause display switches show. Capture says whether the profiler records; Pause display says whether the host holds the shown snapshot while the profiler keeps recording.
- `inclusive`: whether the figures include the panel's own updates, as when the panel is composed by the runtime it profiles. The status then says so; nothing is subtracted by estimate.
- `selected`: a frame sequence to mark in the plot and the table and to detail.
- `button`: classes, styles and source for the Clear and navigation Buttons.

## Run the commands

The panel only requests commands; the host carries them out and composes the panel again:

| Command | Host work |
| --- | --- |
| `<command>.capture` | Turn the profiler on or off with `FrameProfiler::enable`; it takes effect at the next frame. |
| `<command>.pause` | Hold the shown snapshot, or resume and show the newest frames. |
| `<command>.clear` | Call `FrameProfiler::clear`, show an empty snapshot and drop the selection. |
| `<command>.older`, `.newer` | `step_frame_selection(snapshot, selected, -1)` or `+1`, which stops at the oldest and newest shown frame. |
| `<command>.latest` | `step_frame_selection(snapshot, std::nullopt, 0)`, the newest shown frame. |

`step_frame_selection` starts from the newest frame when nothing is selected or the snapshot no longer holds the selection, and selects nothing in an empty snapshot. The navigation Buttons are disabled where they would change nothing.

While the display is live, take a new snapshot at a display rate of your own, such as every 100 ms, rather than every measured frame. The panel adds no clock, refresh or recording of its own.

## Parts

Reserve the generated IDs:

- `<id>`: a Column (default gap 8).
- `<id>-controls`: a Row with the `<id>-capture` Switch (Capture), the `<id>-pause` Switch (Pause display) and the `<id>-clear` Button (Clear).
- `<id>-status`: a Text such as `Capturing, display paused. 120 frames shown of 4031 recorded. Figures include this panel's own updates.`
- `<id>-summary`: a Text such as `CPU update over 120 frames: median 3.2 ms, p95 5.1 ms, p99 6 ms, highest 9.2 ms, 2 missing.` from the snapshot's total summary, or `no measured frames`.
- `<id>-gpu-summary`: a Text such as `GPU over 120 frames: median 0.4 ms, p95 0.6 ms, p99 0.7 ms, highest 0.9 ms, 2 missing.`, whose missing count includes results that have not arrived.
- `<id>-plot`: the LinePlot, Frame time, of each frame's total (`cpu`) and GPU interval (`gpu`) in milliseconds keyed by its sequence, with the budget as `<id>-plot-reference-0` and the selection marked. A frame without a measured value is a gap. CPU and GPU work overlap in time, so the panel never adds them.
- `<id>-stage-plot`: the StackedBarPlot, CPU stages, with one series per stage that a shown frame ran, by its stage token, then `other`. A stage counts its exclusive time, so a nested stage is not counted twice, and Other is the rest of the frame's total; together they reach it. A stage that did not run in a frame adds nothing. A dropped stage is missing, and Other with it. The plot has a scale of its own and leaves the budget out, so stages far below it stay visible.
- `<id>-gpu-work`: a [Table](table.md), GPU work, keyed by counter token, of the `render_passes`, `draw_calls`, `primitives` and `upload_bytes` of the submissions and the `surfaces` and `surface_bytes` the renderer holds for [layers and blurs](../architecture/rendering.md#implemented-offscreen-layers), with the `work`, `latest`, `median` and `highest` columns. Statistics cover the shown frames that counted the work, so a frame without a submission is not a zero. Bytes show as B, KiB or MiB. Work no shown frame counted has no row, and a history without any, such as the CPU renderer's, has no table.
- `<id>-glyph-work`: a Table, Glyphs, with the same columns, of the [glyph cache and atlas counters](../architecture/inspection.md#implemented-frame-profiling): glyphs found in the cache, rasterized and evicted, what the cache holds, and the glyphs, pages and memory of the atlas. After a screen's first frame, a growing number of rasterized or evicted glyphs says that the cache does not hold what the screen shows. It is absent when the host passes no profiler to atlas preparation.
- `<id>-navigation`: a Row with the `<id>-older`, `<id>-newer` and `<id>-latest` Buttons and the `<id>-selected` Text, such as `Frame 104 selected` or `No frame selected`.
- `<id>-frames`: a [Table](table.md), Frames, of the newest frames, newest first, keyed by sequence, with the `frame`, `outcome`, `cpu`, `gpu` and `generation` columns. The selected frame's cell reads `104 (selected)`.
- `<id>-detail`: a Column. For a selected frame the snapshot holds, it holds the `<id>-detail-title` Text (outcome, generation, submission and any dropped scopes), the `<id>-detail-gpu` Text, such as `GPU: 0.4 ms`, the `<id>-stages` Table of the stages the frame measured, keyed by stage token with the `stage`, `calls`, `inclusive` and `exclusive` columns, and the `<id>-counters` Table of the work counters it observed, keyed by counter token with the `counter` and `value` columns. Otherwise it holds one `<id>-detail-empty` Text saying why nothing is detailed.

The GPU summary, series, column and detail are present once a shown frame has a [GPU sample](../architecture/inspection.md#implemented-frame-profiling), even one that says why it is missing, so a history from the CPU renderer shows nothing about a GPU. A result can arrive some frames after its frame ended: take a new snapshot and it fills its own frame.

A duration that is not available shows its status, such as `dropped` or `pending`, never `0 ms`; a duration with nothing to report shows `none`. Stages that did not run are left out.

## Semantics

Capture and Pause display are `switch` entries with their on state, and Clear and the navigation Buttons are `button` entries, disabled where they change nothing. The plots are `group` entries named Frame time and CPU stages, whose summaries report the selected frame. The frame and stage tables are ordinary table entries, so each frame and stage is readable on its own.

## Limits

No frame interval or rate, resource plots, hover or pointer selection in the plots, frame table row activation, time-based x positions or export. The host chooses what the profiler records; the panel cannot tell its own updates apart from the rest of a shared runtime.

## Check it

`kumihimo_performance_panel_tests` checks the actions, selection steps, GPU and glyph work statistics, the parts and texts of a recorded history, stage bars that reach the frame's total, GPU results that arrive late and out of order, missing totals, a selection the snapshot no longer holds, an empty history, diagnostics and semantics. The Inspector's `performance` smoke case and snapshot scenario check it inside an application.
