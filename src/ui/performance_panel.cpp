#include <kumihimo/ui/performance_panel.hpp>
#include <algorithm>
#include <cctype>
#include <iterator>

namespace kumihimo::authoring {
namespace {

std::string milliseconds(std::uint64_t nanoseconds) { return format_plot_value(double(nanoseconds) / 1e6) + " ms"; }

// A duration, or why it has none, so a missing sample never reads as 0 ms.
std::string duration_text(const DurationSample& sample) {
    if (sample.status == SampleStatus::available && sample.nanoseconds) return milliseconds(*sample.nanoseconds);
    if (sample.status == SampleStatus::not_applicable) return "none";
    return std::string(to_string(sample.status));
}

// A profiling token as a phrase: document_update becomes Document update.
std::string phrase(std::string_view token) {
    std::string text(token);
    std::replace(text.begin(), text.end(), '_', ' ');
    if (!text.empty()) text.front() = char(std::toupper(static_cast<unsigned char>(text.front())));
    return text;
}

std::string frames_text(std::uint64_t count) { return std::to_string(count) + (count == 1 ? " frame" : " frames"); }

std::string status_text(const ProfilingSnapshot& snapshot, const PerformancePanelProps& props) {
    std::string text = props.capturing ? "Capturing" : "Capture stopped";
    if (props.paused) text += ", display paused";
    text +=
        ". " + frames_text(snapshot.frames.size()) + " shown of " + std::to_string(snapshot.recorded) + " recorded.";
    if (props.inclusive) text += " Figures include this panel's own updates.";
    return text;
}

std::string summary_text(const ProfilingSnapshot& snapshot) {
    const auto& total = snapshot.total;
    std::string text = "CPU update over " + frames_text(snapshot.frames.size());
    if (total.available == 0)
        text += ": no measured frames";
    else
        text += ": median " + milliseconds(*total.median) + ", p95 " + milliseconds(*total.p95) + ", p99 " +
                milliseconds(*total.p99) + ", highest " + milliseconds(*total.max);
    if (total.missing > 0) text += ", " + std::to_string(total.missing) + " missing";
    return text + ".";
}

const FrameProfile* find_frame(const ProfilingSnapshot& snapshot, std::optional<std::uint64_t> sequence) {
    if (!sequence) return nullptr;
    const auto found = std::find_if(snapshot.frames.begin(), snapshot.frames.end(),
                                    [&](const FrameProfile& frame) { return frame.sequence == *sequence; });
    return found == snapshot.frames.end() ? nullptr : &*found;
}

std::string optional_text(const std::optional<std::uint64_t>& value) {
    return value ? std::to_string(*value) : std::string("none");
}

} // namespace

std::vector<std::string> performance_panel_actions(std::string_view command) {
    std::vector<std::string> actions;
    for (const auto* name : {"capture", "pause", "clear", "older", "newer", "latest"})
        actions.push_back(std::string(command) + "." + name);
    return actions;
}

std::optional<std::uint64_t> step_frame_selection(const ProfilingSnapshot& snapshot,
                                                  std::optional<std::uint64_t> selected, std::ptrdiff_t steps) {
    if (snapshot.frames.empty()) return std::nullopt;
    const auto* frame = find_frame(snapshot, selected);
    if (!frame) return snapshot.frames.back().sequence;
    const auto last = std::ptrdiff_t(snapshot.frames.size()) - 1;
    const auto at = std::clamp(std::ptrdiff_t(frame - snapshot.frames.data()) + steps, std::ptrdiff_t(0), last);
    return snapshot.frames[std::size_t(at)].sequence;
}

Result<Element> PerformancePanel(const ProfilingSnapshot& snapshot, PerformancePanelProps props) {
    std::vector<Diagnostic> diagnostics;
    const auto prefix = props.node.id.value_or("");
    if (prefix.empty())
        diagnostics.push_back(
            {"performance_panel_id", Severity::error, {}, "Give the PerformancePanel a stable nonempty author ID."});
    if (props.command.empty())
        diagnostics.push_back(
            {"performance_panel_command", Severity::error, {}, "Give the PerformancePanel a nonempty command prefix."});
    if (props.rows < 1 || props.rows > max_performance_rows)
        diagnostics.push_back({"performance_panel_rows",
                               Severity::error,
                               {},
                               "List 1 to " + std::to_string(max_performance_rows) + " frames in the frame table."});
    if (!diagnostics.empty()) return {std::nullopt, std::move(diagnostics)};

    const auto id = [&](std::string_view suffix) { return prefix + std::string(suffix); };
    const auto part = [&](std::string_view suffix, StyleDeclarations style = {}) {
        return Props{.id = id(suffix), .style = std::move(style), .source = props.node.source};
    };
    const auto action = [&](std::string_view name) { return props.command + "." + std::string(name); };
    const auto button = [&](std::string_view suffix) {
        auto node = props.button;
        node.id = id(suffix);
        return node;
    };
    const auto& frames = snapshot.frames;
    const auto* selected = find_frame(snapshot, props.selected);
    std::vector<Element> content;

    content.push_back(Row({Switch("Capture", props.capturing, action("capture"), {.node = part("-capture")}),
                           Switch("Pause display", props.paused, action("pause"), {.node = part("-pause")}),
                           Button("Clear", action("clear"), {.node = button("-clear")})},
                          part("-controls", {.align = Align::center, .gap = 12.f})));
    content.push_back(Text(status_text(snapshot, props), part("-status")));
    content.push_back(Text(summary_text(snapshot), part("-summary")));

    {
        PlotSeries series{.key = "cpu", .label = "CPU update"};
        LinePlotProps plot{.node = part("-plot"),
                           .unit = "ms",
                           .width = props.width,
                           .height = props.height,
                           .capacity = props.capacity,
                           .selected = props.selected};
        series.values.reserve(frames.size());
        plot.keys.reserve(frames.size());
        for (const auto& frame : frames) {
            series.values.push_back(frame.total.status == SampleStatus::available && frame.total.nanoseconds
                                        ? std::optional{double(*frame.total.nanoseconds) / 1e6}
                                        : std::nullopt);
            plot.keys.push_back(frame.sequence);
        }
        if (props.budget) plot.references.push_back({"Budget", *props.budget});
        content.push_back(LinePlot("CPU update", {std::move(series)}, std::move(plot)));
    }

    {
        const bool oldest = selected && selected == &frames.front();
        const bool newest = selected && selected == &frames.back();
        std::vector<Element> navigation;
        navigation.push_back(
            Button("Older", action("older"), {.node = button("-older"), .disabled = frames.empty() || oldest}));
        navigation.push_back(
            Button("Newer", action("newer"), {.node = button("-newer"), .disabled = frames.empty() || newest}));
        navigation.push_back(
            Button("Latest", action("latest"), {.node = button("-latest"), .disabled = frames.empty() || newest}));
        navigation.push_back(Text(props.selected ? "Frame " + std::to_string(*props.selected) + " selected"
                                                 : std::string("No frame selected"),
                                  part("-selected")));
        content.push_back(Row(std::move(navigation), part("-navigation", {.align = Align::center, .gap = 8.f})));
    }

    {
        std::vector<TableRow> rows;
        const auto listed = std::min(frames.size(), props.rows);
        for (auto frame = frames.rbegin(); frame != frames.rbegin() + std::ptrdiff_t(listed); ++frame) {
            auto sequence = std::to_string(frame->sequence);
            if (&*frame == selected) sequence += " (selected)";
            rows.push_back({std::to_string(frame->sequence),
                            {std::move(sequence), std::string(to_string(frame->outcome)), duration_text(frame->total),
                             optional_text(frame->generation)}});
        }
        content.push_back(Table("Frames",
                                {{"frame", "Frame", GridTrack::points(128)},
                                 {"outcome", "Outcome", GridTrack::points(88)},
                                 {"cpu", "CPU update", GridTrack::fraction()},
                                 {"generation", "Generation", GridTrack::fraction()}},
                                std::move(rows), {.node = part("-frames")}));
    }

    {
        std::vector<Element> detail;
        if (selected) {
            detail.push_back(Text(
                "Frame " + std::to_string(selected->sequence) + ": " + std::string(to_string(selected->outcome)) +
                    ", generation " + optional_text(selected->generation) + ", submission " +
                    optional_text(selected->submission) +
                    (selected->dropped_scopes > 0 ? ", " + std::to_string(selected->dropped_scopes) + " dropped scopes"
                                                  : std::string()),
                part("-detail-title")));
            std::vector<TableRow> stages;
            for (std::size_t i = 0; i < cpu_stage_count; ++i) {
                const auto& stage = selected->stages[i];
                // A stage that did not run is left out; one that ran without a measurement shows why.
                if (stage.calls == 0 && (stage.inclusive.status == SampleStatus::not_applicable ||
                                         stage.inclusive.status == SampleStatus::skipped))
                    continue;
                const auto name = to_string(CpuStage(i));
                stages.push_back({std::string(name),
                                  {phrase(name), std::to_string(stage.calls), duration_text(stage.inclusive),
                                   duration_text(stage.exclusive)}});
            }
            detail.push_back(Table("Stages",
                                   {{"stage", "Stage", GridTrack::fraction()},
                                    {"calls", "Calls", GridTrack::points(56)},
                                    {"inclusive", "Inclusive", GridTrack::points(88)},
                                    {"exclusive", "Exclusive", GridTrack::points(88)}},
                                   std::move(stages), {.node = part("-stages")}));
            std::vector<TableRow> counters;
            for (std::size_t i = 0; i < work_counter_count; ++i)
                if (const auto value = selected->counters[i]) {
                    const auto name = to_string(WorkCounter(i));
                    counters.push_back({std::string(name), {phrase(name), std::to_string(*value)}});
                }
            detail.push_back(
                Table("Work", {{"counter", "Work", GridTrack::fraction()}, {"value", "Count", GridTrack::points(88)}},
                      std::move(counters), {.node = part("-counters")}));
        } else {
            detail.push_back(Text(props.selected ? "Frame " + std::to_string(*props.selected) +
                                                       " is no longer among the shown frames."
                                                 : std::string("Select a frame to see its stages and work."),
                                  part("-detail-empty")));
        }
        content.push_back(Column(std::move(detail), part("-detail", {.gap = 6.f})));
    }

    auto root = props.node;
    root.style.gap = root.style.gap.value_or(8.f);
    return {Column(std::move(content), std::move(root)), {}};
}

} // namespace kumihimo::authoring
