#include <kumihimo/layout/layout_box.hpp>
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
// With the placeholder shaper at 16 units per em, each scalar is 8 units wide and each line 20 units tall.
UiNode label(std::string text) {
    UiNode result;
    result.kind = NodeKind::text;
    result.properties["text"] = std::move(text);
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
    Result<LayoutResult> compute(Size viewport) { return compute_layout({tree.get(), styles, viewport, &text}); }
    LayoutResult layout(Size viewport = {200, 200}) {
        auto result = take(compute(viewport));
        check(result == take(compute(viewport)), "Intrinsic layout must be deterministic");
        return result;
    }
    Size size(std::size_t index, Size viewport = {200, 200}) { return layout(viewport).boxes[index].border_box.size; }
};

void text_widths() {
    // A stretching column would give the label the full 200 units.
    Fixture f(box({label("abcd")}));
    f.styles[1].padding = Edges{0, 2, 0, 2};
    f.styles[1].width = Dimension::max_content();
    check(f.size(1) == Size{36, 20}, "A max-content width must keep the unwrapped text width without stretching");
    f.styles[1].width = Dimension::min_content();
    check(f.size(1) == Size{12, 80}, "A min-content width must wrap the text as narrow as it goes");
    f.styles[1].width = Dimension::fit_content();
    check(f.size(1) == Size{36, 20}, "A fit-content width must stretch no wider than max-content");
    check(f.size(1, {24, 200}) == Size{24, 40}, "A fit-content width must take narrower available space and wrap");
    check(f.size(1, {4, 200}) == Size{12, 80}, "A fit-content width must not go below min-content");

    // The box's own limits clamp the intrinsic widths.
    f.styles[1].width = Dimension::max_content();
    f.styles[1].max_width = 20;
    check(f.size(1) == Size{20, 40}, "max_width must clamp a max-content width, which then wraps");
    f.styles[1].max_width = std::numeric_limits<float>::infinity();
    f.styles[1].width = Dimension::fit_content();
    f.styles[1].min_width = 30;
    check(f.size(1, {4, 200}) == Size{30, 40}, "min_width must win over a fit-content minimum");

    // Heights take the intrinsic kinds as automatic.
    f.styles[1].min_width = 0;
    f.styles[1].width = {};
    f.styles[1].height = Dimension::min_content();
    check(f.size(1) == Size{200, 20}, "An intrinsic height must be the automatic content height");
}

void nested_boxes() {
    // A row of two labels: side by side at max-content, each wrapped narrow at min-content.
    Fixture f(box({box({label("abc"), label("de")})}));
    auto& row = f.styles[1];
    row.direction = FlexDirection::row;
    row.gap = 4;
    row.border = Edges{1, 1, 1, 1};
    row.align = Align::start;
    row.width = Dimension::max_content();
    for (const std::size_t child : {2, 3}) {
        f.styles[child].width = Dimension::fit_content();
        f.styles[child].shrink = 1;
    }
    check(f.size(1) == Size{46, 22}, "A max-content row must hold its children unwrapped");
    row.width = Dimension::min_content();
    check(f.size(1) == Size{22, 62}, "A min-content row must add its children's min-content widths and gaps");
    f.styles[2].margin.left = 5;
    check(f.size(1).width == 27, "Margins must add to a child's min-content contribution");
    f.styles[2].margin.left = 0;
    f.styles[3].width = Dimension::points(30);
    check(f.size(1).width == 44, "A fixed child must contribute its fixed width");
    f.styles[3].width = Dimension::max_content();
    check(f.size(1).width == 30, "A max-content child must contribute its max-content width");
    f.styles[3].width = {};
    row.flex_wrap = FlexWrap::wrap;
    check(f.size(1).width == 10, "A wrapping row's min-content width must be its widest child's");
    row.flex_wrap = FlexWrap::no_wrap;
    row.direction = FlexDirection::column;
    row.width = Dimension::max_content();
    check(f.size(1) == Size{26, 46}, "A max-content column must be as wide as its widest child");

    // A Grid sizes each column to its children's min-content widths, and a span spreads its excess.
    Fixture g(box({box({label("abcd"), label("e"), label("fghijk")})}));
    auto& grid = g.styles[1];
    grid.display = Display::grid;
    grid.grid_columns = {GridTrack{}, GridTrack::fraction(1, 2)};
    grid.grid_auto_rows = GridTrack{};
    grid.column_gap = 6;
    grid.width = Dimension::min_content();
    check(g.size(1).width == 22, "A min-content Grid must add its columns' min-content widths and gaps");
    grid.width = Dimension::max_content();
    check(g.size(1).width == 62, "A max-content Grid must size its columns to unwrapped content");
    g.styles[4].grid_column_span = 2;
    grid.width = Dimension::min_content();
    check(g.size(1).width == 22, "A span narrower than its columns must not widen them");
    g.styles[2].width = Dimension::points(40);
    check(g.size(1).width == 54, "A fixed child must widen its Grid column");
}

void flexing_and_stretch() {
    // In a 30-unit row, a shrinking fit-content child stops at its min-content width.
    Fixture f(box({label("abcdef"), box()}));
    f.styles[0].direction = FlexDirection::row;
    f.styles[1].width = Dimension::fit_content();
    f.styles[1].shrink = 1;
    f.styles[2].width = Dimension::points(26);
    auto result = f.layout({30, 100});
    check(result.boxes[1].border_box.size.width == 8, "A shrinking fit-content child must keep its min-content width");
    f.styles[2].width = Dimension::points(10);
    result = f.layout({30, 100});
    check(result.boxes[1].border_box.size.width == 20, "A fit-content child must shrink to the space left");

    // Stack and Grid stretch keep a fit-content child at most max-content wide.
    Fixture s(box({label("ab")}));
    s.styles[0].display = Display::stack;
    s.styles[1].width = Dimension::fit_content();
    check(s.size(1) == Size{16, 200}, "Stack stretch must stop at max-content");
    s.styles[1].width = Dimension::min_content();
    s.styles[0].display = Display::flex;
    s.styles[0].direction = FlexDirection::row;
    s.styles[1].grow = 1;
    check(s.size(1).width == 200, "Growing must still change a min-content basis");
}

void rejection() {
    Fixture f(box({box()}));
    f.styles[1].width.kind = static_cast<Dimension::Kind>(9);
    auto result = f.compute({100, 100});
    check(!result && has(result.diagnostics, "unknown_value", "/styles/1/width/kind"),
          "An unknown dimension kind must reject");
}
} // namespace

int main() {
    try {
        text_widths();
        nested_boxes();
        flexing_and_stretch();
        rejection();
        std::cout << "Intrinsic min-content, max-content and fit-content widths of text, rows, columns and Grids, "
                     "limits, heights, flexing, stretch and rejection passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
