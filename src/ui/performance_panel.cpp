#include <kumihimo/ui/performance_panel.hpp>
#include <algorithm>
#include <array>
#include <span>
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

std::string summary_text(const ProfilingSnapshot& snapshot, const std::string& name, const DurationSummary& total) {
    std::string text = name + " over " + frames_text(snapshot.frames.size());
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

std::optional<double> plotted(const DurationSample& sample) {
    if (sample.status == SampleStatus::available && sample.nanoseconds) return double(*sample.nanoseconds) / 1e6;
    return std::nullopt;
}

// A byte count in the largest binary unit it reaches.
std::string bytes_text(std::uint64_t bytes) {
    if (bytes < 1024) return std::to_string(bytes) + " B";
    const bool mebibytes = bytes >= 1024 * 1024;
    return format_plot_value(double(bytes) / (mebibytes ? 1024 * 1024 : 1024)) + (mebibytes ? " MiB" : " KiB");
}

struct WorkKind {
    WorkCounter counter;
    const char* label;
    bool bytes = false;
};
constexpr std::array gpu_work{WorkKind{WorkCounter::render_passes, "Render passes"},
                              WorkKind{WorkCounter::draw_calls, "Draw calls"},
                              WorkKind{WorkCounter::primitives, "Primitives"},
                              WorkKind{WorkCounter::upload_bytes, "Uploaded", true},
                              WorkKind{WorkCounter::surfaces, "Surfaces held"},
                              WorkKind{WorkCounter::surface_bytes, "Surface memory", true}};
constexpr std::array glyph_work{WorkKind{WorkCounter::glyph_hits, "Found in the cache"},
                                WorkKind{WorkCounter::glyph_misses, "Rasterized"},
                                WorkKind{WorkCounter::glyph_evictions, "Evicted"},
                                WorkKind{WorkCounter::cached_glyphs, "Cached"},
                                WorkKind{WorkCounter::cached_glyph_bytes, "Cache memory", true},
                                WorkKind{WorkCounter::atlas_glyphs, "Placed in the atlas"},
                                WorkKind{WorkCounter::atlas_pages, "Atlas pages"},
                                WorkKind{WorkCounter::atlas_bytes, "Atlas memory", true},
                                WorkKind{WorkCounter::atlas_used_bytes, "Atlas memory in use", true}};

// The work of these kinds in the shown frames that counted it, one row per counter any of them has.
std::vector<TableRow> work_rows(const std::vector<FrameProfile>& frames, std::span<const WorkKind> kinds) {
    std::vector<TableRow> rows;
    for (const auto& kind : kinds) {
        std::vector<std::uint64_t> values;
        for (const auto& frame : frames)
            if (const auto value = frame.counter(kind.counter)) values.push_back(*value);
        if (values.empty()) continue;
        const auto text = [&](std::uint64_t value) { return kind.bytes ? bytes_text(value) : std::to_string(value); };
        const auto latest = values.back();
        std::sort(values.begin(), values.end());
        rows.push_back({std::string(to_string(kind.counter)),
                        {kind.label, text(latest), text(values[(values.size() - 1) / 2]), text(values.back())}});
    }
    return rows;
}

// A stage keeps its color whichever stages a history ran; neighbors in stage order differ in hue and lightness.
constexpr std::array<Color, cpu_stage_count> stage_colors{{
    {0.00f, 0.45f, 0.70f, 1}, // document_update
    {0.60f, 0.80f, 0.95f, 1}, // reactive
    {0.45f, 0.20f, 0.55f, 1}, // commands
    {0.95f, 0.65f, 0.10f, 1}, // style
    {0.00f, 0.55f, 0.40f, 1}, // layout
    {0.65f, 0.85f, 0.35f, 1}, // text
    {0.80f, 0.35f, 0.10f, 1}, // semantics
    {0.95f, 0.60f, 0.75f, 1}, // paint
    {0.55f, 0.35f, 0.20f, 1}, // render_prepare
    {0.35f, 0.75f, 0.90f, 1}, // command_record
    {0.70f, 0.10f, 0.30f, 1}, // scalar_raster
}};

// What each shown frame spent in the stages any of them ran, by exclusive time, and Other, the rest of its total.
std::vector<PlotSeries> stage_series(const std::vector<FrameProfile>& frames) {
    std::vector<PlotSeries> series;
    PlotSeries other{.key = "other", .label = "Other", .color = {0.6f, 0.6f, 0.6f, 1}};
    for (const auto& frame : frames) other.values.push_back(plotted(frame.total));
    for (std::size_t s = 0; s < cpu_stage_count; ++s) {
        const auto ran = [&](const FrameProfile& frame) {
            const auto status = frame.stages[s].exclusive.status;
            return status != SampleStatus::skipped && status != SampleStatus::not_applicable;
        };
        if (std::none_of(frames.begin(), frames.end(), ran)) continue;
        const auto name = to_string(CpuStage(s));
        PlotSeries stage{.key = std::string(name), .label = phrase(name), .color = stage_colors[s]};
        for (std::size_t i = 0; i < frames.size(); ++i) {
            // A stage that did not run took none of the frame's time; one without a measurement is missing.
            const auto value = ran(frames[i]) ? plotted(frames[i].stages[s].exclusive) : std::optional<double>(0);
            stage.values.push_back(value);
            auto& rest = other.values[i];
            if (rest) rest = value ? std::optional<double>(std::max(*rest - *value, 0.0)) : std::nullopt;
        }
        series.push_back(std::move(stage));
    }
    series.push_back(std::move(other));
    return series;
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
    // A history without a GPU, such as the CPU renderer's, shows nothing about one.
    const bool gpu = std::any_of(frames.begin(), frames.end(), [](const FrameProfile& frame) {
        return frame.gpu.status != SampleStatus::not_applicable;
    });
    std::vector<Element> content;

    content.push_back(Row({Switch("Capture", props.capturing, action("capture"), {.node = part("-capture")}),
                           Switch("Pause display", props.paused, action("pause"), {.node = part("-pause")}),
                           Button("Clear", action("clear"), {.node = button("-clear")})},
                          part("-controls", {.align = Align::center, .gap = 12.f})));
    content.push_back(Text(status_text(snapshot, props), part("-status")));
    content.push_back(Text(summary_text(snapshot, "CPU update", snapshot.total), part("-summary")));
    if (gpu) content.push_back(Text(summary_text(snapshot, "GPU", snapshot.gpu), part("-gpu-summary")));

    {
        std::vector<PlotSeries> series{{.key = "cpu", .label = "CPU update"}};
        if (gpu) series.push_back({.key = "gpu", .label = "GPU", .color = {0.9f, 0.55f, 0.1f, 1}});
        LinePlotProps plot{.node = part("-plot"),
                           .unit = "ms",
                           .width = props.width,
                           .height = props.height,
                           .capacity = props.capacity,
                           .selected = props.selected};
        plot.keys.reserve(frames.size());
        for (const auto& frame : frames) {
            series[0].values.push_back(plotted(frame.total));
            if (gpu) series[1].values.push_back(plotted(frame.gpu));
            plot.keys.push_back(frame.sequence);
        }
        if (props.budget) plot.references.push_back({"Budget", *props.budget});
        auto stages = plot;
        content.push_back(LinePlot("Frame time", std::move(series), std::move(plot)));
        if (props.stage_height != 0) {
            stages.node = part("-stage-plot");
            stages.height = props.stage_height;
            stages.references.clear(); // Its own scale, so stages far below the budget stay visible.
            content.push_back(StackedBarPlot("CPU stages", stage_series(frames), std::move(stages)));
        }
    }

    const auto work_table = [&](const char* label, std::span<const WorkKind> kinds, const char* suffix) {
        if (auto work = work_rows(frames, kinds); !work.empty())
            content.push_back(Table(label,
                                    {{"work", label, GridTrack::fraction()},
                                     {"latest", "Latest", GridTrack::points(80)},
                                     {"median", "Median", GridTrack::points(80)},
                                     {"highest", "Highest", GridTrack::points(80)}},
                                    std::move(work), {.node = part(suffix)}));
    };
    work_table("GPU work", gpu_work, "-gpu-work");
    work_table("Glyphs", glyph_work, "-glyph-work");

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
            std::vector<std::string> cells{std::move(sequence), std::string(to_string(frame->outcome)),
                                           duration_text(frame->total)};
            if (gpu) cells.push_back(duration_text(frame->gpu));
            cells.push_back(optional_text(frame->generation));
            rows.push_back({std::to_string(frame->sequence), std::move(cells)});
        }
        std::vector<TableColumn> columns{{"frame", "Frame", GridTrack::points(128)},
                                         {"outcome", "Outcome", GridTrack::points(88)},
                                         {"cpu", "CPU update", GridTrack::fraction()}};
        if (gpu) columns.push_back({"gpu", "GPU", GridTrack::fraction()});
        columns.push_back({"generation", "Generation", GridTrack::fraction()});
        content.push_back(Table("Frames", std::move(columns), std::move(rows), {.node = part("-frames")}));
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
            if (selected->gpu.status != SampleStatus::not_applicable)
                detail.push_back(Text("GPU: " + duration_text(selected->gpu), part("-detail-gpu")));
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
