#include <kumihimo/layout/layout_box.hpp>
#include <kumihimo/style/style_sheet.hpp>
#include "../check.hpp"
#include <iostream>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;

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
UiNode box(std::vector<UiNode> children = {}) {
    UiNode result;
    result.children = std::move(children);
    return result;
}
struct Fixture {
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    explicit Fixture(UiNode root) {
        UiDocument document;
        document.root = std::move(root);
        tree = take(UiTree::create(document));
        styles.resize(tree->size());
    }
    Result<LayoutResult> compute(Size viewport, bool explain = false) {
        LayoutInput input{tree.get(), styles, viewport, &text};
        input.explain = explain;
        return compute_layout(input);
    }
    LayoutResult layout(Size viewport) {
        auto result = take(compute(viewport));
        check(result == take(compute(viewport)), "Width layouts must be deterministic");
        return result;
    }
    Rect at(std::size_t index, Size viewport) { return layout(viewport).boxes[index].border_box; }
};
// A container (node 1) holding two 30x20 boxes, side by side unless a width layout stacks them.
Fixture pair() {
    Fixture f(box({box({box(), box()})}));
    f.styles[1].direction = FlexDirection::row;
    for (const std::size_t child : {2, 3}) {
        f.styles[child].width = Dimension::points(30);
        f.styles[child].height = Dimension::points(20);
    }
    return f;
}

void switching() {
    auto f = pair();
    f.styles[1].width_layouts = {{.below = 100, .direction = FlexDirection::column}};
    check(f.at(3, {200, 200}) == Rect{{30, 0}, {30, 20}} && f.at(1, {200, 200}).size == Size{200, 20},
          "A wide container must keep its own row");
    check(f.at(3, {80, 200}) == Rect{{0, 20}, {30, 20}} && f.at(1, {80, 200}).size == Size{80, 40},
          "A container below the range's end must stack its children and grow to hold them");
    check(f.at(3, {100, 200}).origin == Point{30, 0}, "A width equal to the range's end must be outside it");

    // The first entry whose range holds the width wins; later ones apply only where it does not.
    f.styles[1].width_layouts.push_back({.at_least = 50, .gap = 10.f});
    check(f.at(3, {80, 200}) == Rect{{0, 20}, {30, 20}}, "An earlier matching entry must win over a later one");
    check(f.at(3, {150, 200}).origin == Point{40, 0}, "A later entry must apply where the earlier one does not");
    check(f.at(3, {50, 200}).origin == Point{0, 20}, "A width equal to a range's start must be inside it");
}

void natural_width() {
    // An automatic width is measured with the box's own row, 60 units, and then arranged at that width.
    auto f = pair();
    f.styles[0].direction = FlexDirection::row;
    f.styles[0].align = Align::start;
    f.styles[1].width_layouts = {{.below = 100, .direction = FlexDirection::column}};
    check(f.at(1, {200, 200}).size == Size{60, 40} && f.at(3, {200, 200}).origin == Point{0, 20},
          "A content-sized box must choose by its natural width and keep that width");
}

void grid_columns() {
    Fixture f(box({box({box(), box(), box(), box()})}));
    auto& grid = f.styles[1];
    grid.display = Display::grid;
    grid.grid_columns = {GridTrack::fraction(), GridTrack::fraction()};
    grid.grid_auto_rows = GridTrack{};
    grid.width_layouts = {{.below = 100, .row_gap = 2.f, .grid_columns = std::vector{GridTrack::fraction()}}};
    for (const std::size_t child : {2, 3, 4, 5}) f.styles[child].height = Dimension::points(20);
    check(f.at(1, {200, 200}).size.height == 40 && f.at(3, {200, 200}).origin == Point{100, 0},
          "A wide Grid must keep two columns");
    check(f.at(1, {80, 200}).size.height == 86 && f.at(3, {80, 200}) == Rect{{0, 22}, {80, 20}},
          "A narrow Grid must take one column with its own row gap");

    // The flex arrangement of a Grid's width layout ignores its children's Grid placement.
    grid.width_layouts = {{.below = 100, .display = Display::flex, .gap = 1.f}};
    f.styles[2].grid_column_span = 2;
    check(f.at(5, {80, 200}).origin == Point{0, 63}, "A Grid can stack its children as a column when narrow");
}

void explanations() {
    // Explaining a stacked child judges it against the column its parent was placed as.
    auto f = pair();
    f.styles[1].width_layouts = {{.below = 100, .direction = FlexDirection::column}};
    f.styles[2].width = {};
    const auto layout = take(f.compute({80, 200}, true));
    check(layout.explanations[2].width.source == SizeSource::stretched && layout.explanations[2].width.size == 80,
          "A child of a stacked container must be explained as stretched across the column");
}

void rejection() {
    auto f = pair();
    const auto rejects = [&](std::vector<WidthLayout> layouts, std::string_view code, std::string_view path) {
        f.styles[1].width_layouts = std::move(layouts);
        return has(f.compute({200, 200}).diagnostics, code, path);
    };
    check(rejects({{.at_least = 50, .below = 50}}, "out_of_range", "/styles/1/width_layouts/0/below"),
          "An empty range must be rejected");
    check(rejects({{.at_least = -1}}, "out_of_range", "/styles/1/width_layouts/0/at_least"),
          "A negative start must be rejected");
    check(rejects({{.display = Display::none}}, "out_of_range", "/styles/1/width_layouts/0/display"),
          "A width layout must not remove the box");
    check(rejects({{}, {.gap = -1.f}}, "out_of_range", "/styles/1/width_layouts/1/gap"),
          "A declared field must be checked as it would resolve");
    check(rejects(std::vector<WidthLayout>(max_width_layouts + 1), "width_layout_bound", "/styles/1/width_layouts"),
          "More than 16 width layouts must be rejected");

    // A Grid arrangement is checked against the children it would place.
    f.styles[1].width_layouts = {};
    f.styles[1].display = Display::grid;
    f.styles[1].grid_columns = {GridTrack::fraction(), GridTrack::fraction()};
    f.styles[1].grid_auto_rows = GridTrack{};
    f.styles[2].grid_column_span = 2;
    check(take(f.compute({200, 200})).boxes.size() == 4, "Two columns must hold a span of two");
    check(rejects({{.below = 100, .grid_columns = std::vector{GridTrack::fraction()}}}, "grid_span",
                  "/styles/2/grid_column_span"),
          "A width layout's Grid columns must hold its children's spans");
    check(rejects({{.below = 100, .grid_columns = std::vector<GridTrack>{}}}, "grid_tracks",
                  "/styles/1/width_layouts/0/grid_columns"),
          "A width layout's Grid must keep a column");
}

void cascade() {
    UiDocument document;
    UiNode child;
    child.classes = {"panel"};
    document.root.children.push_back(child);
    const auto tree = take(UiTree::create(document));
    const std::vector<WidthLayout> stacked{{.below = 300, .direction = FlexDirection::column}};
    StyleSheet sheet;
    sheet.rules.push_back({StyleSelector::of_class("panel"), {.width_layouts = stacked}});
    sheet.rules.push_back(
        {StyleSelector::of_class("panel", {.hover = true}), {.width_layouts = std::vector<WidthLayout>{}}});
    auto styles = take(resolve_styles({tree.get(), &sheet}));
    check(styles[1].width_layouts == stacked && styles[0].width_layouts.empty(),
          "A rule must declare a box's width layouts without inheritance");
    styles = take(resolve_styles({tree.get(), &sheet, {.hovered = {{tree->root().tree, 1}}}}));
    check(styles[1].width_layouts.empty(), "A later rule must replace the whole list, and an empty one clears it");
}

} // namespace

int main() {
    try {
        switching();
        natural_width();
        grid_columns();
        explanations();
        rejection();
        cascade();
        std::cout << "Width layouts: switching, ties, precedence, natural widths, Grid columns, explanations, "
                     "rejection and cascade passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
