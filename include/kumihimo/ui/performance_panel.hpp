#pragma once

#include <kumihimo/inspection/profiling.hpp>
#include <kumihimo/ui/authoring.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// A live view of a FrameProfiler history: the CPU update and GPU time of each frame against a budget, the CPU stages
// each update spent its time in, their summary, capture
// and display controls, the newest frames and the selected frame's stages and work counters.
namespace kumihimo::authoring {

// Milliseconds per frame at 60 Hz: a reference to compare against, not a guarantee.
inline constexpr double default_frame_budget = 16.67;
inline constexpr std::size_t max_performance_rows = 64;

struct PerformancePanelProps {
    Props node;          // Required stable ID; generated parts use it as a prefix.
    std::string command; // Required action prefix: <command>.capture, .pause, .clear, .older, .newer and .latest.
    // Frame positions across the plot, the newest at its right edge, as LinePlotProps::capacity; at least the
    // snapshot's frames. 0 means the number of frames.
    std::size_t capacity = 120;
    std::size_t rows = 8; // The newest frames the frame table lists, 1 to max_performance_rows.
    std::optional<double> budget = default_frame_budget; // A reference line in milliseconds; absent draws none.
    float width = 320;                                   // The plot area in logical units.
    float height = 96;
    float stage_height = 96; // The CPU stages plot's area; 0 leaves that plot out.
    bool capturing = false;  // Whether the host's profiler records: the Capture switch's state.
    bool paused = false;     // Whether the host holds the shown snapshot: the Pause display switch's state.
    // Whether the figures include the panel's own updates, as when it is composed by the runtime it profiles.
    bool inclusive = false;
    std::optional<std::uint64_t> selected; // A frame sequence to mark in the plot and table, and detail.
    Props button; // Classes, styles and source for the Clear and navigation Buttons; IDs are generated.
};

// Controlled observation of a profiling snapshot, oldest frame first, such as FrameProfiler::snapshot(capacity). A
// Column <id> holding:
// - the <id>-controls Row: the <id>-capture Switch (Capture, requesting <command>.capture), the <id>-pause Switch
//   (Pause display, <command>.pause) and the <id>-clear Button (Clear, <command>.clear);
// - the <id>-status Text: whether capture runs, whether the display is paused, the frames shown and recorded, and
//   whether the figures include the panel's own updates;
// - the <id>-summary Text: the median, p95, p99 and highest CPU update time of the shown frames, with the missing
//   count;
// - the <id>-gpu-summary Text: the same for the GPU intervals, when a shown frame has one or says why it has none;
// - the <id>-plot LinePlot, Frame time, of each frame's total and, beside it, its GPU interval in milliseconds keyed
//   by its sequence, with the budget reference and the selection; a frame without a measured value is a gap. The two
//   overlap in time and are never added;
// - the <id>-stage-plot StackedBarPlot, CPU stages, of the stages the shown frames ran: each stage's exclusive time,
//   so nothing is counted twice, then Other, the rest of the frame's total. A dropped stage or total leaves Other
//   missing;
// - the <id>-gpu-work Table, GPU work, when a shown frame counted any: the render passes, draw calls, primitives and
//   uploaded bytes of the submissions, and the renderer's intermediate surfaces and their memory, each with its latest,
//   median and highest value over the shown frames that counted it;
// - the <id>-navigation Row: the <id>-older, <id>-newer and <id>-latest Buttons, requesting <command>.older,
//   .newer and .latest and disabled where they would change nothing, then the <id>-selected Text;
// - the <id>-frames Table, Frames, of the newest frames, newest first, keyed by sequence, with frame, outcome,
//   CPU update, GPU when the summary has it, and generation columns;
// - the <id>-detail Column: for a selected frame the snapshot holds, the <id>-detail-title Text, the
//   <id>-detail-gpu Text when the frame has a GPU interval or says why it has none, the <id>-stages
//   Table of the stages it measured and the <id>-counters Table of the work it counted; otherwise one
//   <id>-detail-empty Text saying why nothing is detailed.
// The host owns the profiler, the snapshot, its refresh rate, pausing and the selection; it composes the panel
// again when they change, such as at 10 Hz while the display is live. Missing durations show their status, never
// 0 ms. Fails with performance_panel_id, performance_panel_command or performance_panel_rows; lowering reports the
// LinePlot's diagnostics, such as line_plot_capacity for more frames than the capacity.
Result<Element> PerformancePanel(const ProfilingSnapshot&, PerformancePanelProps);

// The actions a panel with this command prefix requests, in control order: capture, pause, clear, older, newer and
// latest, each after the prefix and a dot.
std::vector<std::string> performance_panel_actions(std::string_view command);

// The sequence of the frame `steps` frames newer (positive) or older (negative) than `selected` among the
// snapshot's frames, stopping at the newest and the oldest. Without a selection the snapshot still holds, the
// newest frame; nothing for a snapshot without frames.
std::optional<std::uint64_t> step_frame_selection(const ProfilingSnapshot&, std::optional<std::uint64_t> selected,
                                                  std::ptrdiff_t steps);

} // namespace kumihimo::authoring
