#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/semantics/semantic_snapshot.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include "../check.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;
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

constexpr auto nan = std::numeric_limits<double>::quiet_NaN();
constexpr auto infinity = std::numeric_limits<double>::infinity();

ui::PlotSeries line(std::vector<std::optional<double>> values, std::string key = "cpu",
                    std::string label = "CPU update") {
    return {.key = std::move(key), .label = std::move(label), .values = std::move(values)};
}

ui::LinePlotGeometry geometry(std::vector<ui::PlotSeries> series, ui::LinePlotProps props = {}) {
    return take(ui::line_plot_geometry(series, props));
}

bool near(float a, float b) { return std::abs(a - b) < 1e-3f; }
bool near(Point a, Point b) { return near(a.x, b.x) && near(a.y, b.y); }

// One LinePlot under a Column root, built through every stage up to semantics.
struct Fixture {
    ui::Session session;
    ui::Presentation authored;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutResult layout;
    Fixture(std::vector<ui::PlotSeries> series, ui::LinePlotProps props, const Theme* theme = nullptr,
            const StyleSheet& sheet = {}) {
        props.node.id = "frames";
        authored = take(session.lower(
            ui::Column({ui::LinePlot("Frame time", std::move(series), std::move(props))},
                       {.id = "root", .style = {.align = Align::start, .padding = Edges{10, 10, 10, 10}}})));
        tree = take(UiTree::create(authored.document));
        styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles, theme, authored.defaults}));
        layout = take(compute_layout({tree.get(), styles, {480, 240}, &text}));
    }
    SemanticInput semantic() const { return {tree.get(), styles, &layout}; }
    const ResolvedStyle& style(std::string_view id) const { return styles[tree->find(id)->index]; }
    const UiNode& node(std::string_view id) const { return *tree->get(*tree->find(id)); }
    std::string text_of(std::string_view id) const { return std::get<std::string>(node(id).properties.at("text")); }
    const LayoutBox& box(std::string_view id) const {
        const auto target = *tree->find(id);
        return *std::find_if(layout.boxes.begin(), layout.boxes.end(),
                             [&](const LayoutBox& box) { return box.node == target; });
    }
};

void automatic_range() {
    check(geometry({line({3.2, 9.1})}, {.references = {{"Budget", 16.67}}}).range == ui::PlotRange{0, 20},
          "The automatic range rounds up to a step above the highest value or reference");
    check(geometry({line({0.4, 0.9})}).range == ui::PlotRange{0, 1} &&
              geometry({line({120, 260})}).range == ui::PlotRange{0, 500} &&
              geometry({line({1, 2.4})}).range == ui::PlotRange{0, 2.5},
          "Steps are 1, 2, 2.5 or 5 times a power of ten");
    check(geometry({line({-3, 4})}).range == ui::PlotRange{-3, 7},
          "A negative value lowers the bottom; the step spans from there");
    check(geometry({line({})}).range == ui::PlotRange{0, 1} && geometry({line({0, 0})}).range == ui::PlotRange{0, 1} &&
              geometry({}).range == ui::PlotRange{0, 1} &&
              geometry({line({std::nullopt, nan, infinity})}).range == ui::PlotRange{0, 1},
          "Empty, all-zero and all-missing series fall back to [0, 1]");
    check(geometry({line({5, 5})}, {.range = ui::PlotRange{-2, 2}}).range == ui::PlotRange{-2, 2},
          "A fixed range is kept as declared");
}

void positions_and_gaps() {
    // Four samples across a 300-wide area: x 0, 100, 200, 300; range [0, 10] over 100 units of height.
    const ui::LinePlotProps props{.width = 300, .height = 100, .range = ui::PlotRange{0, 10}};
    const auto whole = geometry({line({0, 5, 10, 2.5})}, props).series.front();
    check(whole.verbs == std::vector{PathVerb::move, PathVerb::line, PathVerb::line, PathVerb::line} &&
              near(whole.points[0], {0, 100}) && near(whole.points[1], {100, 50}) && near(whole.points[2], {200, 0}) &&
              near(whole.points[3], {300, 75}),
          "Samples spread across the width and map the range from the bottom to the top");

    const auto broken = geometry({line({1, 2, std::nullopt, 4, nan, 6, 7})}, props).series.front();
    check(broken.verbs == std::vector{PathVerb::move, PathVerb::line, PathVerb::move, PathVerb::line, PathVerb::move,
                                      PathVerb::line} &&
              near(broken.points[2], broken.points[3]) && near(broken.points[2], {150, 60}),
          "Missing and non-finite samples break the line, and an isolated sample is a zero-length dot");

    const auto filling =
        geometry({line({1, 2})}, {.width = 300, .height = 100, .range = ui::PlotRange{0, 10}, .capacity = 4})
            .series.front();
    check(near(filling.points[0].x, 200) && near(filling.points[1].x, 300),
          "A filling history keeps the newest sample at the right edge without stretching");
    const auto single = geometry({line({4})}, props).series.front();
    check(single.verbs == std::vector{PathVerb::move, PathVerb::line} && near(single.points[0], {300, 60}),
          "A single sample is a dot at the right edge");

    const auto clamped = geometry({line({-5, 20})}, props).series.front();
    check(near(clamped.points[0].y, 100) && near(clamped.points[1].y, 0), "Values outside a fixed range saturate");
}

void downsampling() {
    // 1000 samples across 100 units: ten samples per column, one spike in the middle.
    std::vector<std::optional<double>> values(1000, 1.0);
    values[505] = 9;
    const auto path =
        geometry({line(values)}, {.width = 100, .height = 100, .range = ui::PlotRange{0, 10}}).series.front();
    check(path.points.size() <= 2 * 101, "Samples sharing a column collapse to at most two points");
    check(std::any_of(path.points.begin(), path.points.end(), [](Point p) { return near(p.y, 10); }),
          "The spike survives downsampling");
    check(std::is_sorted(path.points.begin(), path.points.end(), [](Point a, Point b) { return a.x < b.x; }),
          "Collapsed points stay in sample order");

    values[300] = std::nullopt;
    const auto gapped =
        geometry({line(values)}, {.width = 100, .height = 100, .range = ui::PlotRange{0, 10}}).series.front();
    check(std::count(gapped.verbs.begin(), gapped.verbs.end(), PathVerb::move) == 2,
          "A missing sample still breaks a downsampled line");
}

void references_and_selection() {
    const auto g = geometry({line({1, 2, 3})}, {.width = 200,
                                                .height = 100,
                                                .range = ui::PlotRange{0, 20},
                                                .keys = {10, 11, 12},
                                                .selected = 11,
                                                .references = {{"Budget", 16.67}, {"Far", 50}}});
    check(g.references.size() == 2 && g.references[0] && near(*g.references[0], 100 * (1 - 16.67f / 20)) &&
              !g.references[1],
          "A reference inside the range has its y; one outside has none");
    check(g.selected && near(*g.selected, 100), "The selected key marks its position");
    check(!geometry({line({1, 2})}, {.keys = {1, 2}, .selected = 7}).selected, "A key no longer present marks nothing");
    check(geometry({line({1, 2})}, {.width = 100, .selected = 2}).selected == 100.f,
          "Without keys samples are numbered from 1");
}

void diagnostics() {
    const auto fails = [](std::vector<ui::PlotSeries> series, ui::LinePlotProps props, std::string_view code) {
        return has(ui::line_plot_geometry(series, props).diagnostics, code, "");
    };
    check(fails({line({1})}, {.width = 0}, "line_plot_size") &&
              fails({line({1})}, {.height = float(infinity)}, "line_plot_size"),
          "The area needs a finite size of at least 1");
    check(fails({line({1}, "a b")}, {}, "line_plot_series") && fails({line({1}, "")}, {}, "line_plot_series") &&
              fails({line({1}), line({2})}, {}, "line_plot_series") &&
              fails({line({1}, "a"), line({1, 2}, "b")}, {}, "line_plot_series") &&
              fails(std::vector<ui::PlotSeries>(9, line({1})), {}, "line_plot_series") &&
              fails({line(std::vector<std::optional<double>>(ui::max_line_plot_samples + 1, 1.0))}, {},
                    "line_plot_series"),
          "Series keys are unique segments, lengths agree and counts are bounded");
    check(fails({line({1, 2})}, {.keys = {1}}, "line_plot_keys"), "Keys match the samples");
    check(fails({line({1, 2, 3})}, {.capacity = 2}, "line_plot_capacity") &&
              fails({line({1})}, {.capacity = ui::max_line_plot_samples + 1}, "line_plot_capacity"),
          "The capacity holds the samples within the bound");
    check(fails({line({1})}, {.range = ui::PlotRange{2, 2}}, "line_plot_range") &&
              fails({line({1})}, {.range = ui::PlotRange{0, nan}}, "line_plot_range"),
          "A fixed range is finite and increasing");
    check(fails({line({1})}, {.references = {{"", 1}}}, "line_plot_reference") &&
              fails({line({1})}, {.references = {{"Budget", nan}}}, "line_plot_reference"),
          "References are labelled and finite");

    ui::Session session;
    check(has(session.lower(ui::Column({ui::LinePlot("Frames", {line({1})})})).diagnostics, "line_plot_id",
              "/root/children/0"),
          "The LinePlot requires an ID");
    check(has(session.lower(ui::Column({ui::LinePlot("", {line({1})}, {.node = {.id = "p"}})})).diagnostics,
              "line_plot_label", "/root/children/0"),
          "The LinePlot requires a label");
    check(has(session.lower(ui::Column({ui::LinePlot("Frames", {line({1})}, {.node = {.id = "p"}, .width = -1})}))
                  .diagnostics,
              "line_plot_size", "/root/children/0"),
          "Geometry diagnostics reject the LinePlot");
}

ui::LinePlotProps live_props() {
    return {.unit = "ms",
            .width = 300,
            .height = 100,
            .capacity = 6,
            .keys = {41, 42, 43, 44, 45},
            .selected = 43,
            .references = {{"Budget", 16.67}}};
}
std::vector<ui::PlotSeries> live_series() {
    return {line({4, 6.5, 30, std::nullopt, 5}),
            {.key = "gpu",
             .label = "GPU",
             .values = {2, 3, std::nullopt, 3, std::nullopt},
             .color = {0.9f, 0.6f, 0.1f, 1}}};
}

void composition() {
    Fixture f(live_series(), live_props());
    for (const auto* id :
         {"frames-label", "frames-body", "frames-axis", "frames-maximum", "frames-minimum", "frames-area",
          "frames-legend", "frames-series-cpu", "frames-series-cpu-mark", "frames-series-cpu-label",
          "frames-series-gpu", "frames-reference-0", "frames-reference-0-label", "frames-summary"})
        check(f.tree->find(id).has_value(), std::string("The LinePlot generates ") + id);
    check(f.text_of("frames-maximum") == "50 ms" && f.text_of("frames-minimum") == "0 ms",
          "The axis presents the range with its unit");
    check(f.text_of("frames-series-gpu-label") == "GPU" && f.text_of("frames-reference-0-label") == "Budget 16.67 ms",
          "The legend names each series and reference");
    check(f.text_of("frames-summary") ==
              "CPU update: 5 samples, latest 5 ms, highest 30 ms, 1 missing; GPU: 5 samples, latest missing, highest "
              "3 ms, 2 missing. Selected 43: CPU update 30 ms, GPU missing",
          "The summary reports latest, highest and missing values and the selected key's values");
    const auto area = f.box("frames-area").content_box();
    check(near(area.size.width, 300) && near(area.size.height, 100), "The area has its declared size");
    const auto svg = std::get<std::string>(f.node("frames-area").properties.at("vector_image"));
    check(svg.starts_with("<svg viewBox=\"0 0 300.00 100.00\" preserveAspectRatio=\"none\">") &&
              svg.find(format_hex_color({0.9f, 0.6f, 0.1f, 1})) != std::string::npos &&
              svg.find("M60.00 92.00 L120.00 87.00") != std::string::npos,
          "The area paints the geometry in its own logical units");

    Fixture empty({}, {.node = {}, .width = 100, .height = 40});
    check(!empty.node("frames-area").properties.contains("vector_image") &&
              empty.text_of("frames-summary") == "No series",
          "A plot with nothing to draw paints no image");
}

void semantics() {
    Fixture f(live_series(), live_props());
    const auto projected = build_semantic_tree(f.semantic());
    check(projected.value && projected.diagnostics.empty(), "A named LinePlot projects without warnings");
    const auto& nodes = projected.value->nodes;
    const auto plot =
        std::find_if(nodes.begin(), nodes.end(), [](const SemanticNode& node) { return node.id == "frames"; });
    check(plot != nodes.end() && plot->role == SemanticRole::group && plot->name == "Frame time" &&
              plot->name_source == NameSource::relationship && !plot->focusable && plot->actions.empty(),
          "The LinePlot projects a named, unfocusable group");
    const auto summary =
        std::find_if(nodes.begin(), nodes.end(), [](const SemanticNode& node) { return node.id == "frames-summary"; });
    check(summary != nodes.end() && summary->role == SemanticRole::text &&
              summary->parent == std::uint32_t(plot - nodes.begin()) &&
              summary->name.find("Selected 43") != std::string::npos,
          "Its summary, with the selection, is readable text inside the group");
    check(std::none_of(nodes.begin(), nodes.end(), [](const SemanticNode& node) { return node.id == "frames-area"; }),
          "The drawn area adds no entry of its own");
}

// The plot's looks read the tokens: the area is the canvas color with muted text, which the selection marker paints
// as currentColor, and the axis values are muted; a theme switch moves nothing, and rules on the parts replace the
// looks.
void look() {
    const auto color = [](WidgetToken token, bool dark = false) {
        return std::get<Color>(dark ? dark_token_value(token) : default_token_value(token));
    };
    Fixture light(live_series(), live_props());
    check(light.style("frames-area").background == color(WidgetToken::canvas) &&
              light.style("frames-area").color == color(WidgetToken::text_muted) &&
              light.style("frames-maximum").color == color(WidgetToken::text_muted) &&
              light.style("frames-summary").color != color(WidgetToken::text_muted),
          "The area is the canvas color and the axis values are muted; the summary keeps the body text");
    check(light.style("frames").gap == std::get<float>(default_token_value(WidgetToken::gap_small)) &&
              light.style("frames-body").gap == std::get<float>(default_token_value(WidgetToken::control_gap)) &&
              light.style("frames-legend").gap == 12.f &&
              light.style("frames-series-cpu").gap == light.style("frames").gap,
          "The gaps come from the looks");
    const auto svg = std::get<std::string>(light.node("frames-area").properties.at("vector_image"));
    check(svg.find("stroke=\"currentColor\"") != std::string::npos, "The selection marker paints currentColor");

    const auto dark_theme_value = dark_theme();
    Fixture dark(live_series(), live_props(), &dark_theme_value);
    check(dark.style("frames-area").background == color(WidgetToken::canvas, true) &&
              dark.style("frames-area").color == color(WidgetToken::text_muted, true),
          "The dark theme changes the area's colors");
    for (const auto* id : {"frames", "frames-axis", "frames-area", "frames-legend", "frames-summary"})
        check(dark.box(id).border_box == light.box(id).border_box,
              std::string("Switching themes keeps ") + id + " in place");

    StyleSheet sheet;
    sheet.rules.push_back(
        {.selector = StyleSelector::of_class("Chart::area"), .declarations = {.background = Color{0, 0, 1, 1}}});
    sheet.rules.push_back(
        {.selector = StyleSelector::of_class("Chart::entry_label"), .declarations = {.color = Color{1, 0, 0, 1}}});
    auto props = live_props();
    props.node.classes = {"Chart"};
    Fixture styled(live_series(), props, &dark_theme_value, sheet);
    check(styled.style("frames-area").background == Color{0, 0, 1, 1} &&
              styled.style("frames-series-gpu-label").color == Color{1, 0, 0, 1},
          "Rules on the area and entry label parts replace their looks");
    check(styled.node("frames-series-cpu-mark").classes == std::vector<std::string>{"Chart::mark"} &&
              styled.node("frames-summary").classes == std::vector<std::string>{"Chart::summary"},
          "The generated nodes are parts of the plot's classes");
}

// The CPU reference backend draws the series over the area and leaves missing samples unpainted.
void cpu_frame() {
    Fixture f({line({5, 5, std::nullopt, std::nullopt, 5, 5})},
              {.width = 300, .height = 100, .range = ui::PlotRange{0, 10}});
    auto list = take(build_paint_list({f.tree.get(), f.styles, &f.layout, &f.text}));
    std::erase_if(list.commands,
                  [](const DrawCommand& command) { return std::holds_alternative<DrawGlyphRun>(command); });
    check(std::count_if(list.commands.begin(), list.commands.end(),
                        [](const DrawCommand& command) { return std::holds_alternative<DrawPath>(command); }) == 1,
          "The series paints as one path");
    std::vector<std::uint8_t> target(480 * 240 * 4);
    CpuRenderer renderer;
    renderer.set_target({{480, 240}, target});
    check(renderer.submit({1, {480, 240}, 1}, list).empty(), "The frame submits");
    const auto pixel = [&](float x, float y) {
        const auto at = (std::size_t(y) * 480 + std::size_t(x)) * 4;
        return std::array<std::uint8_t, 4>{target[at], target[at + 1], target[at + 2], target[at + 3]};
    };
    const auto area = f.box("frames-area").content_box();
    const float y = area.origin.y + 50;
    const auto drawn = pixel(area.origin.x + 30, y), gap = pixel(area.origin.x + 150, y),
               blank = pixel(area.origin.x + 30, area.origin.y + 20);
    check(drawn[2] > drawn[0] && drawn != blank, "The line paints its color over the area");
    check(gap == blank, "A gap leaves the area's background");
}

// The rectangles of one series, as left, top, right and bottom.
std::vector<std::array<float, 4>> bars(const VectorPath& path) {
    std::vector<std::array<float, 4>> rects;
    check(path.points.size() % 4 == 0, "A bar segment has four corners");
    for (std::size_t i = 0; i < path.points.size(); i += 4)
        rects.push_back({path.points[i].x, path.points[i + 1].y, path.points[i + 2].x, path.points[i].y});
    return rects;
}
bool near(const std::array<float, 4>& a, const std::array<float, 4>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), [](float x, float y) { return near(x, y); });
}

void stacked_geometry() {
    const auto stack = [](std::vector<ui::PlotSeries> series, ui::LinePlotProps props) {
        return take(ui::stacked_bar_plot_geometry(series, props));
    };
    // Five positions of 20 units, the first two still empty; bars keep half a unit clear on each side.
    const auto g = stack(
        {line({2, 4, 1}, "a"), line({3, std::nullopt, 0}, "b"), line({5, 1, 1}, "c")},
        {.width = 100, .height = 100, .capacity = 5, .keys = {7, 8, 9}, .selected = 8, .references = {{"Budget", 5}}});
    check(g.range == ui::PlotRange{0, 10}, "The range covers the highest total, not the highest value");
    const auto a = bars(g.series[0]), b = bars(g.series[1]), c = bars(g.series[2]);
    check(a.size() == 3 && near(a[0], {40.5f, 80, 59.5f, 100}) && near(a[2], {80.5f, 90, 99.5f, 100}),
          "The first series stands on the bottom, in its share of the width");
    check(b.size() == 1 && near(b[0], {40.5f, 50, 59.5f, 80}), "Missing and zero values add no segment");
    check(c.size() == 3 && near(c[0], {40.5f, 0, 59.5f, 50}) && near(c[1], {60.5f, 50, 79.5f, 60}),
          "Each series stands on the ones before it");
    check(near(*g.references[0], 50) && near(*g.selected, 70), "References and the marker share the bars' scale");

    const auto cut =
        stack({line({6}, "a"), line({9}, "b")}, {.width = 10, .height = 100, .range = ui::PlotRange{0, 10}});
    check(near(bars(cut.series[1]).at(0), {0.5f, 0, 9.5f, 40}), "A bar past the range is cut at its edge");

    // 1000 samples in 100 columns: a spike hidden inside a column survives, with all of its parts.
    std::vector<std::optional<double>> low(1000, 1.0), more(1000, 1.0);
    low[555] = 3;
    more[555] = 5;
    const auto dense = stack({line(low, "a"), line(more, "b")}, {.width = 100, .height = 80});
    check(dense.range.maximum == 10 && bars(dense.series[0]).size() == 100 &&
              near(bars(dense.series[0])[55], {55, 56, 56, 80}) && near(bars(dense.series[1])[55], {55, 16, 56, 56}) &&
              near(bars(dense.series[0])[54], {54, 72, 55, 80}),
          "Each unit column shows its highest bar");
    check(stack({}, {}).series.empty() && stack({line({})}, {}).series[0].verbs.empty() &&
              stack({line({std::nullopt})}, {}).series[0].verbs.empty(),
          "Nothing to stack draws nothing");

    const auto fails = [](std::vector<ui::PlotSeries> series, ui::LinePlotProps props, const char* code) {
        return has(ui::stacked_bar_plot_geometry(series, props).diagnostics, code, "");
    };
    check(fails({line({1, -1})}, {}, "stacked_bar_plot_value"), "A stack takes no negative value");
    check(fails({line({1, 2})}, {.capacity = 1}, "stacked_bar_plot_capacity") &&
              fails({line({1}, "a"), line({1}, "a")}, {}, "stacked_bar_plot_series"),
          "The LinePlot's checks apply under the plot's own codes");
    std::vector<ui::PlotSeries> many;
    for (std::size_t i = 0; i < ui::max_stacked_bar_plot_series; ++i)
        many.push_back(line({1}, "s" + std::to_string(i)));
    check(bool(ui::stacked_bar_plot_geometry(many, {})), "The series bound is inclusive");
    many.push_back(line({1}, "last"));
    check(fails(many, {}, "stacked_bar_plot_series"), "The series are bounded");
}

void stacked_composition() {
    ui::Session session;
    const auto lower = [&](std::string label, ui::LinePlotProps props) {
        return session.lower(ui::Column(
            {ui::StackedBarPlot(std::move(label),
                                {line({1, 2, std::nullopt}, "layout", "Layout"),
                                 {.key = "paint", .label = "Paint", .values = {0.5, 1.5, 1}, .color = {1, 0, 0, 1}}},
                                std::move(props))},
            {.id = "root", .style = {.align = Align::start}}));
    };
    const auto authored = take(lower("Stages", {.node = {.id = "stages", .classes = {"Chart"}},
                                                .unit = "ms",
                                                .keys = {4, 5, 6},
                                                .selected = 5,
                                                .references = {{"Goal", 1}}}));
    const auto tree = take(UiTree::create(authored.document));
    const auto node = [&](std::string_view id) -> const UiNode& { return *tree->get(*tree->find(id)); };
    check(
        std::get<std::string>(node("stages-summary").properties.at("text")) ==
            "3 samples, latest total 1 ms, highest total 3.5 ms, 1 missing values. Selected 5: Layout 2 ms, Paint 1.5 "
            "ms, total 3.5 ms",
        "The summary reports totals and the selected key's parts");
    check(std::get<std::string>(node("stages-series-paint-label").properties.at("text")) == "Paint" &&
              node("stages-area").classes == std::vector<std::string>{"Chart::area"},
          "The plot has the LinePlot's parts");
    const auto svg = std::get<std::string>(node("stages-area").properties.at("vector_image"));
    const auto fill = svg.rfind("fill=\"#"), goal = svg.find("stroke=\"#");
    check(fill != std::string::npos && goal != std::string::npos && fill < goal && svg.find("currentColor") > goal,
          "References and the marker paint over the bars");
    check(has(lower("", {.node = {.id = "s"}}).diagnostics, "stacked_bar_plot_label", "/root/children/0") &&
              has(lower("Stages", {}).diagnostics, "stacked_bar_plot_id", "/root/children/0"),
          "The plot requires an ID and a label");
}
} // namespace

int main() {
    try {
        automatic_range();
        positions_and_gaps();
        stacked_geometry();
        stacked_composition();
        downsampling();
        references_and_selection();
        diagnostics();
        composition();
        semantics();
        look();
        cpu_frame();
        std::cout << "LinePlot range, positions, gaps, downsampling, references, selection, diagnostics, composition, "
                     "semantics, look and CPU frame checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
