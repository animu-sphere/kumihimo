# PerformancePanel

`authoring::PerformancePanel` shows a [frame profiler](../architecture/inspection.md#implemented-frame-profiling) history: the CPU update time of each frame against a budget, its summary, capture and display controls, the newest frames and the selected frame's stages and work counters. It is the first panel of the [Performance Inspector](../proposals/performance-inspector.md) and draws its history with a [LinePlot](line-plot.md). The [Hierarchy / Inspector](inspector-hierarchy.md#performance-panel) hosts it.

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
- `width` and `height`: the plot area.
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
- `<id>-plot`: the LinePlot, CPU update, of each frame's total in milliseconds keyed by its sequence, with the budget as `<id>-plot-reference-0` and the selection marked. A frame without a measured total is a gap.
- `<id>-navigation`: a Row with the `<id>-older`, `<id>-newer` and `<id>-latest` Buttons and the `<id>-selected` Text, such as `Frame 104 selected` or `No frame selected`.
- `<id>-frames`: a [Table](table.md), Frames, of the newest frames, newest first, keyed by sequence, with the `frame`, `outcome`, `cpu` and `generation` columns. The selected frame's cell reads `104 (selected)`.
- `<id>-detail`: a Column. For a selected frame the snapshot holds, it holds the `<id>-detail-title` Text (outcome, generation, submission and any dropped scopes), the `<id>-stages` Table of the stages the frame measured, keyed by stage token with the `stage`, `calls`, `inclusive` and `exclusive` columns, and the `<id>-counters` Table of the work counters it observed, keyed by counter token with the `counter` and `value` columns. Otherwise it holds one `<id>-detail-empty` Text saying why nothing is detailed.

A duration that is not available shows its status, such as `dropped` or `pending`, never `0 ms`; a duration with nothing to report shows `none`. Stages that did not run are left out.

## Semantics

Capture and Pause display are `switch` entries with their on state, and Clear and the navigation Buttons are `button` entries, disabled where they change nothing. The plot is a `group` named CPU update whose summary reports the selected frame. The frame and stage tables are ordinary table entries, so each frame and stage is readable on its own.

## Limits

CPU update totals only: no GPU intervals, stacked stage bars, frame interval or rate, hover or pointer selection in the plot, frame table row activation, time-based x positions or export. The host chooses what the profiler records; the panel cannot tell its own updates apart from the rest of a shared runtime.

## Check it

`kumihimo_performance_panel_tests` checks the actions, selection steps, the parts and texts of a recorded history, missing totals, a selection the snapshot no longer holds, an empty history, diagnostics and semantics. The Inspector's `performance` smoke case and snapshot scenario check it inside an application.
