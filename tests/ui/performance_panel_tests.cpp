#include <kumihimo/ui/performance_panel.hpp>
#include <kumihimo/semantics/semantic_snapshot.hpp>
#include "../check.hpp"
#include <algorithm>
#include <iostream>

using namespace kumihimo;
using kumihimo::test::check;
namespace ui = kumihimo::authoring;

namespace {
template<class T> T take(Result<T> result) {
    if (!result) {
        std::string message;
        for (const auto& error : result.diagnostics)
            message += error.code + " at " + error.path + ": " + error.message + "\n";
        throw std::runtime_error(message);
    }
    return std::move(*result.value);
}

bool has(const std::vector<Diagnostic>& diagnostics, std::string_view code) {
    return std::any_of(diagnostics.begin(), diagnostics.end(), [&](const Diagnostic& diagnostic) {
        return diagnostic.code == code && diagnostic.severity == Severity::error && !diagnostic.message.empty();
    });
}

// A clock that advances a fixed step at every reading, so each frame and stage has a known duration.
class SteppingClock final : public ProfileClock {
public:
    explicit SteppingClock(std::uint64_t step) : step(step) {}
    std::uint64_t now() noexcept override { return time += step; }
    std::uint64_t step;
    std::uint64_t time = 0;
};

// Five frames: each reads the clock at begin, at a layout scope's start and end, and at end, so a frame's total is
// three steps of 1 ms and its layout one; the third is rejected and the fifth counts paint commands.
ui::PerformancePanelProps live() { return {.node = {.id = "perf"}, .command = "performance", .capturing = true}; }
ProfilingSnapshot recorded(SteppingClock& clock, std::size_t frames = 5) {
    auto profiler = take(FrameProfiler::create({.enabled = true, .history_capacity = 8, .clock = &clock}));
    for (std::size_t i = 1; i <= frames; ++i) {
        profiler.begin();
        {
            auto scope = profiler.stage(CpuStage::layout);
            profiler.count(WorkCounter::layout_passes);
        }
        if (i == 5) profiler.set(WorkCounter::draw_commands, 42);
        (void)profiler.end(i == 3 ? FrameOutcome::rejected : FrameOutcome::accepted,
                           i == 3 ? std::nullopt : std::optional<std::uint64_t>(10 + i));
    }
    return profiler.snapshot();
}

ValidationContext panel_actions() {
    const auto actions = ui::performance_panel_actions("performance");
    return {{actions.begin(), actions.end()}};
}

// One PerformancePanel under a Column root, built through every stage up to semantics.
struct Fixture {
    ui::Session session;
    ui::Presentation authored;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutResult layout;
    Fixture(const ProfilingSnapshot& snapshot, ui::PerformancePanelProps props) {
        authored = take(session.lower(ui::Column({take(ui::PerformancePanel(snapshot, std::move(props)))},
                                                 {.id = "root", .style = {.padding = Edges{10, 10, 10, 10}}}),
                                      panel_actions()));
        tree = take(UiTree::create(authored.document, panel_actions()));
        const StyleSheet sheet;
        styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles}));
        layout = take(compute_layout({tree.get(), styles, {640, 900}, &text}));
    }
    const UiNode& node(std::string_view id) const { return *tree->get(*tree->find(id)); }
    std::string text_of(std::string_view id) const { return std::get<std::string>(node(id).properties.at("text")); }
    bool has_node(std::string_view id) const { return tree->find(id).has_value(); }
    std::string cell(std::string_view table, std::string_view row, std::string_view column) const {
        const auto id = ui::table_cell_id(table, row, column);
        for (const auto child : tree->children(*tree->find(id)))
            if (const auto* text = std::get_if<std::string>(&tree->get(child)->properties.at("text"))) return *text;
        return text_of(id);
    }
};

void actions() {
    check(ui::performance_panel_actions("perf") == std::vector<std::string>{"perf.capture", "perf.pause", "perf.clear",
                                                                            "perf.older", "perf.newer", "perf.latest"},
          "The panel's actions follow its command prefix");
}

void selection_steps() {
    SteppingClock clock(1'000'000);
    const auto snapshot = recorded(clock);
    check(ui::step_frame_selection(snapshot, std::nullopt, -1) == 5,
          "Without a selection, stepping selects the newest");
    check(ui::step_frame_selection(snapshot, 4, -2) == 2 && ui::step_frame_selection(snapshot, 4, 1) == 5,
          "Steps move older and newer by frame");
    check(ui::step_frame_selection(snapshot, 2, -5) == 1 && ui::step_frame_selection(snapshot, 4, 9) == 5,
          "Steps stop at the oldest and the newest frame");
    check(ui::step_frame_selection(snapshot, 99, -1) == 5, "A selection the snapshot no longer holds restarts newest");
    check(!ui::step_frame_selection(ProfilingSnapshot{}, 3, 1), "A snapshot without frames selects nothing");
}

void composition() {
    SteppingClock clock(1'000'000);
    auto props = live();
    props.selected = 5;
    props.rows = 3;
    props.inclusive = true;
    Fixture f(recorded(clock), props);
    for (const auto* id :
         {"perf-controls", "perf-capture", "perf-pause", "perf-clear", "perf-status", "perf-summary", "perf-plot",
          "perf-plot-reference-0", "perf-stage-plot", "perf-navigation", "perf-older", "perf-newer", "perf-latest",
          "perf-selected", "perf-frames", "perf-detail", "perf-detail-title", "perf-stages", "perf-counters"})
        check(f.has_node(id), std::string("The PerformancePanel generates ") + id);
    check(f.text_of("perf-status") ==
              "Capturing. 5 frames shown of 5 recorded. Figures include this panel's own updates.",
          "The status reports capture, the frames shown and recorded, and inclusive figures");
    check(f.text_of("perf-summary") == "CPU update over 5 frames: median 3 ms, p95 3 ms, p99 3 ms, highest 3 ms.",
          "The summary reports the shown frames' CPU update statistics");
    check(f.text_of("perf-plot-reference-0-label") == "Budget 16.67 ms", "The plot draws the frame budget");
    check(f.text_of("perf-plot-summary").ends_with("Selected 5: CPU update 3 ms"),
          "The plot marks and reports the selected frame");
    check(f.text_of("perf-selected") == "Frame 5 selected", "The navigation names the selection");
    check(f.has_node(ui::table_cell_id("perf-frames", "5", "frame")) &&
              f.has_node(ui::table_cell_id("perf-frames", "3", "frame")) &&
              !f.has_node(ui::table_cell_id("perf-frames", "2", "frame")),
          "The frame table lists the newest frames up to its row count");
    check(f.cell("perf-frames", "5", "frame") == "5 (selected)" &&
              f.cell("perf-frames", "3", "outcome") == "rejected" &&
              f.cell("perf-frames", "3", "generation") == "none" && f.cell("perf-frames", "4", "cpu") == "3 ms",
          "Each row shows its frame, outcome, CPU update and generation");
    check(f.text_of("perf-detail-title") == "Frame 5: accepted, generation 15, submission none",
          "The detail names the selected frame");
    check(f.cell("perf-stages", "layout", "stage") == "Layout" && f.cell("perf-stages", "layout", "calls") == "1" &&
              f.cell("perf-stages", "layout", "inclusive") == "1 ms" &&
              !f.has_node(ui::table_cell_id("perf-stages", "paint", "stage")),
          "The stage table lists the stages the frame measured");
    check(f.cell("perf-counters", "draw_commands", "counter") == "Draw commands" &&
              f.cell("perf-counters", "draw_commands", "value") == "42" &&
              f.cell("perf-counters", "layout_passes", "value") == "1" &&
              !f.has_node(ui::table_cell_id("perf-counters", "nodes", "counter")),
          "The work table lists the counters the frame observed");
}

// The stages stack to the frame's total, each counted once, and GPU results join later.
void stages_and_gpu() {
    SteppingClock clock(1'000'000);
    auto profiler = take(FrameProfiler::create({.enabled = true, .clock = &clock}));
    std::vector<std::uint64_t> tickets;
    const auto frame = [&](std::uint64_t submission) {
        profiler.begin();
        {
            auto update = profiler.stage(CpuStage::document_update);
            auto layout = profiler.stage(CpuStage::layout); // Nested: 1 of the update's 3 ms.
        }
        profiler.submitted(submission);
        tickets.push_back(profiler.gpu_pending());
        profiler.end(FrameOutcome::accepted, submission);
    };
    frame(1);
    frame(2);
    auto props = live();
    props.selected = 1;
    Fixture waiting(profiler.snapshot(), props);
    check(waiting.text_of("perf-stage-plot-summary") ==
              "2 samples, latest total 5 ms, highest total 5 ms, 0 missing values. Selected 1: Document update 2 ms, "
              "Layout 1 ms, Other 2 ms, total 5 ms",
          "Exclusive stage times and the rest stack to the frame's total");
    check(!waiting.has_node("perf-stage-plot-series-paint"), "A stage no shown frame ran has no series");
    check(waiting.text_of("perf-gpu-summary") == "GPU over 2 frames: no measured frames, 2 missing." &&
              waiting.cell("perf-frames", "2", "gpu") == "pending" &&
              waiting.text_of("perf-detail-gpu") == "GPU: pending" &&
              waiting.text_of("perf-plot-summary").ends_with("Selected 1: CPU update 5 ms, GPU missing"),
          "A GPU result that has not arrived shows as pending, never 0 ms");

    // The second frame's result arrives first; each fills its own frame.
    check(profiler.gpu_result(tickets[1], DurationSample::measured(0)) &&
              profiler.gpu_result(tickets[0], DurationSample::measured(1'500'000)),
          "Both results join");
    Fixture arrived(profiler.snapshot(), props);
    check(arrived.cell("perf-frames", "1", "gpu") == "1.5 ms" && arrived.cell("perf-frames", "2", "gpu") == "0 ms" &&
              arrived.cell("perf-frames", "1", "cpu") == "5 ms" &&
              arrived.text_of("perf-detail-gpu") == "GPU: 1.5 ms" &&
              arrived.text_of("perf-gpu-summary") ==
                  "GPU over 2 frames: median 0 ms, p95 1.5 ms, p99 1.5 ms, highest 1.5 ms.",
          "Late GPU results update their own frames and no CPU figure");
    check(arrived.text_of("perf-stage-plot-summary") == waiting.text_of("perf-stage-plot-summary"),
          "GPU time never enters the CPU stages");

    auto snapshot = profiler.snapshot();
    snapshot.frames[0].stages[std::size_t(CpuStage::layout)].exclusive = DurationSample::missing(SampleStatus::dropped);
    Fixture dropped(snapshot, props);
    check(dropped.text_of("perf-stage-plot-summary")
              .ends_with("Selected 1: Document update 2 ms, Layout missing, Other missing, total 2 ms"),
          "A dropped stage is missing, and so is the rest it belongs to");

    props.stage_height = 0;
    Fixture without(profiler.snapshot(), props);
    check(!without.has_node("perf-stage-plot") && without.has_node("perf-plot"), "The stages plot can be left out");
    SteppingClock cpu(1'000'000);
    Fixture none(recorded(cpu), live());
    check(!none.has_node("perf-gpu-summary") && !none.has_node("perf-plot-series-gpu") &&
              !none.has_node(ui::table_cell_id("perf-frames", "5", "gpu")),
          "A history without a GPU shows nothing about one");
}

// Work statistics cover the frames that counted them; a frame without a submission is not a zero.
void gpu_work() {
    SteppingClock clock(1'000'000);
    auto profiler = take(FrameProfiler::create({.enabled = true, .clock = &clock}));
    const auto frame = [&](std::uint64_t draws, std::uint64_t upload, std::uint64_t memory) {
        profiler.begin();
        profiler.count(WorkCounter::render_passes, 4);
        profiler.count(WorkCounter::draw_calls, draws);
        profiler.count(WorkCounter::upload_bytes, upload);
        profiler.set(WorkCounter::surface_bytes, memory);
        profiler.end(FrameOutcome::accepted);
    };
    frame(10, 6016, 1024 * 1024);
    frame(30, 0, 1024 * 1024 * 5 / 2);
    frame(12, 512, 1024 * 1024 * 5 / 2);
    profiler.begin();
    profiler.end(FrameOutcome::unchanged);
    Fixture f(profiler.snapshot(), live());
    const auto row = [&](std::string_view key) {
        return f.cell("perf-gpu-work", key, "latest") + "/" + f.cell("perf-gpu-work", key, "median") + "/" +
               f.cell("perf-gpu-work", key, "highest");
    };
    check(f.cell("perf-gpu-work", "draw_calls", "work") == "Draw calls" && row("draw_calls") == "12/12/30" &&
              row("render_passes") == "4/4/4",
          "GPU work shows the latest, median and highest count");
    check(row("upload_bytes") == "512 B/512 B/5.88 KiB" && row("surface_bytes") == "2.5 MiB/2.5 MiB/2.5 MiB",
          "Byte counts show their unit: " + row("upload_bytes") + " " + row("surface_bytes"));
    check(!f.has_node(ui::table_cell_id("perf-gpu-work", "primitives", "latest")),
          "Work that no shown frame counted has no row");
    SteppingClock cpu(1'000'000);
    check(!Fixture(recorded(cpu), live()).has_node("perf-gpu-work"), "A history without GPU work has no table");
    check(!f.has_node("perf-glyph-work"), "A history without glyph work has no table");
    profiler.begin();
    profiler.count(WorkCounter::glyph_misses, 7);
    profiler.count(WorkCounter::atlas_bytes, 65536);
    profiler.end(FrameOutcome::accepted);
    Fixture glyphs(profiler.snapshot(), live());
    check(glyphs.cell("perf-glyph-work", "glyph_misses", "work") == "Rasterized" &&
              glyphs.cell("perf-glyph-work", "glyph_misses", "latest") == "7" &&
              glyphs.cell("perf-glyph-work", "atlas_bytes", "highest") == "64 KiB" &&
              !glyphs.has_node(ui::table_cell_id("perf-gpu-work", "glyph_misses", "latest")),
          "Glyph cache and atlas work has a table of its own");
}

void missing_and_empty() {
    SteppingClock clock(1'000'000);
    auto snapshot = recorded(clock);
    snapshot.frames[1].total = DurationSample::missing(SampleStatus::dropped);
    snapshot.total.available = 4;
    snapshot.total.missing = 1;
    auto props = live();
    props.capturing = false;
    props.paused = true;
    props.selected = 1;
    Fixture f(snapshot, props);
    check(f.cell("perf-frames", "2", "cpu") == "dropped", "A missing total shows its status, never 0 ms");
    check(f.text_of("perf-plot-summary").find("1 missing") != std::string::npos, "The plot leaves a gap for it");
    check(f.text_of("perf-summary").ends_with(", 1 missing."), "The summary counts it as missing");
    check(f.text_of("perf-status").starts_with("Capture stopped, display paused."), "The status reports both states");

    Fixture gone(snapshot, [] {
        auto p = live();
        p.selected = 99;
        return p;
    }());
    check(gone.text_of("perf-detail-empty") == "Frame 99 is no longer among the shown frames." &&
              !gone.has_node("perf-stages"),
          "A selection outside the shown frames details nothing and says why");

    Fixture empty(ProfilingSnapshot{}, live());
    check(empty.text_of("perf-summary") == "CPU update over 0 frames: no measured frames." &&
              empty.text_of("perf-selected") == "No frame selected" &&
              empty.text_of("perf-detail-empty") == "Select a frame to see its stages and work.",
          "An empty history composes with nothing measured or selected");
}

void diagnostics() {
    SteppingClock clock(1'000'000);
    const auto snapshot = recorded(clock);
    check(has(ui::PerformancePanel(snapshot, {.command = "performance"}).diagnostics, "performance_panel_id"),
          "The panel requires an author ID");
    check(has(ui::PerformancePanel(snapshot, {.node = {.id = "perf"}}).diagnostics, "performance_panel_command"),
          "The panel requires a command prefix");
    auto rows = live();
    rows.rows = 0;
    check(has(ui::PerformancePanel(snapshot, rows).diagnostics, "performance_panel_rows"),
          "The frame table lists at least one frame");
    rows.rows = ui::max_performance_rows + 1;
    check(has(ui::PerformancePanel(snapshot, rows).diagnostics, "performance_panel_rows"),
          "The frame table is bounded");
    auto narrow = live();
    narrow.capacity = 2;
    ui::Session session;
    check(has(session.lower(ui::Column({take(ui::PerformancePanel(snapshot, narrow))}), panel_actions()).diagnostics,
              "line_plot_capacity"),
          "More frames than the plot's capacity report the LinePlot's diagnostic");
}

void semantics() {
    SteppingClock clock(1'000'000);
    auto props = live();
    props.selected = 5;
    Fixture f(recorded(clock), props);
    const auto projected = build_semantic_tree({f.tree.get(), f.styles, &f.layout});
    check(projected.value && projected.diagnostics.empty(), "The panel projects without warnings");
    const auto& nodes = projected.value->nodes;
    const auto find = [&](std::string_view id) {
        const auto found =
            std::find_if(nodes.begin(), nodes.end(), [&](const SemanticNode& node) { return node.id == id; });
        check(found != nodes.end(), std::string("The panel projects ") + std::string(id));
        return *found;
    };
    const auto capture = find("perf-capture"), pause = find("perf-pause");
    check(capture.role == SemanticRole::switch_ && capture.name == "Capture" && capture.selected == true &&
              capture.actions == std::vector<SemanticAction>{{"activate", "performance.capture"}},
          "Capture is a switch that shows the profiler's state and requests the capture command");
    check(pause.role == SemanticRole::switch_ && pause.name == "Pause display" && pause.selected == false,
          "Pause display is a separate switch");
    check(!find("perf-newer").enabled && !find("perf-latest").enabled && find("perf-older").enabled &&
              find("perf-older").actions == std::vector<SemanticAction>{{"activate", "performance.older"}},
          "At the newest frame only Older can change the selection");
    check(find("perf-plot").role == SemanticRole::group && find("perf-plot").name == "Frame time" &&
              find("perf-stage-plot").role == SemanticRole::group && find("perf-stage-plot").name == "CPU stages",
          "The plots are named groups");
}
} // namespace

int main() {
    try {
        actions();
        selection_steps();
        composition();
        stages_and_gpu();
        gpu_work();
        missing_and_empty();
        diagnostics();
        semantics();
        std::cout
            << "PerformancePanel actions, selection, composition, missing samples, diagnostics and semantics checks "
               "passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
