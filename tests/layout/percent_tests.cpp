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
UiNode text(std::string value) {
    UiNode result;
    result.kind = NodeKind::text;
    result.properties["text"] = std::move(value);
    return result;
}
struct Fixture {
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper shaper;
    explicit Fixture(UiNode root) {
        UiDocument document;
        document.root = std::move(root);
        tree = take(UiTree::create(document));
        styles.resize(tree->size());
    }
    Result<LayoutResult> compute(Size viewport) { return compute_layout({tree.get(), styles, viewport, &shaper}); }
    LayoutResult layout(Size viewport) {
        auto result = take(compute(viewport));
        check(result == take(compute(viewport)), "Percentage layout must be deterministic");
        return result;
    }
};
Rect rect(float x, float y, float width, float height) { return {{x, y}, {width, height}}; }
constexpr auto percent = Dimension::percent;
constexpr auto points = Dimension::points;

// Root column (0) holding a 220x60 row (1) with a 10-unit border, so its content box is 200x40, and two
// children (2, 3).
Fixture row() {
    Fixture f(box({box({box(), box()})}));
    auto& parent = f.styles[1];
    parent.direction = FlexDirection::row;
    parent.width = points(220);
    parent.height = points(60);
    parent.border = Edges{10, 10, 10, 10};
    parent.align = Align::start;
    return f;
}

void definite_parents() {
    auto f = row();
    f.styles[2].width = percent(25);
    f.styles[2].height = percent(50);
    f.styles[3].width = percent(100);
    f.styles[3].height = points(10);
    f.styles[3].max_width = 80;
    auto result = f.layout({400, 400});
    check(result.boxes[2].border_box == rect(10, 10, 50, 20),
          "A percentage must resolve against the parent's content box on its own axis");
    check(result.boxes[3].border_box == rect(60, 10, 80, 10), "A resolved percentage must be clamped to its limits");

    f.styles[2].width = percent(60);
    f.styles[3].width = percent(60);
    f.styles[3].max_width = std::numeric_limits<float>::infinity();
    f.styles[2].shrink = 1;
    f.styles[3].shrink = 1;
    result = f.layout({400, 400});
    check(result.boxes[2].border_box.size.width == 100 && result.boxes[3].border_box == rect(110, 10, 100, 10),
          "A percentage must be a flex basis that shrink can change");
    f.styles[2].width = percent(150);
    f.styles[2].shrink = 0;
    f.styles[3].width = percent(0);
    result = f.layout({400, 400});
    check(result.boxes[2].border_box.size.width == 300 && result.boxes[3].border_box == rect(310, 10, 0, 10),
          "Percentages above 100 must overflow safely");

    f = row();
    f.styles[1].align = Align::stretch;
    f.styles[2].height = percent(25);
    result = f.layout({400, 400});
    check(result.boxes[2].border_box.size.height == 10 && result.boxes[3].border_box.size.height == 40,
          "A resolved percentage must not stretch");

    Fixture root(box({box()}));
    root.styles[0].width = percent(50);
    root.styles[0].height = percent(25);
    root.styles[1].height = percent(100);
    result = root.layout({400, 200});
    check(result.boxes[0].border_box == rect(0, 0, 200, 50) && result.boxes[1].border_box == rect(0, 0, 200, 50),
          "The root must resolve percentages against the viewport");
}

// Root column (0) holding a column (1) that starts its children: a 32-wide Text (2) and a box (3) declaring
// half its parent's width and height. A 5-unit sibling (4) follows.
void indefinite_parents() {
    Fixture f(box({box({text("abcd"), box()}), box()}));
    f.styles[1].align = Align::start;
    f.styles[3].width = percent(50);
    f.styles[3].height = percent(50);
    f.styles[4].height = points(5);
    auto result = f.layout({400, 400});
    check(result.boxes[1].border_box.size.height == 20 && result.boxes[4].border_box.origin.y == 20,
          "A percentage must contribute its automatic size while its parent is measured");
    check(result.boxes[3].border_box == rect(0, 20, 200, 10),
          "A percentage must then resolve against the parent's placed content box");

    f.styles[0].align = Align::start;
    result = f.layout({400, 400});
    check(result.boxes[1].border_box.size.width == 32 && result.boxes[3].border_box == rect(0, 20, 16, 10),
          "An automatic parent width must measure percentage children as automatic, then resolve them");

    f.styles[1].height = points(60);
    result = f.layout({400, 400});
    check(result.boxes[3].border_box == rect(0, 20, 16, 30), "A fixed parent height must make heights definite");

    // A wrapping Text sized by a percentage measures its height at the resolved width.
    Fixture wrap(box({box({text("abcd efgh")}), box()}));
    wrap.styles[1].width = points(100);
    wrap.styles[2].width = percent(50);
    wrap.styles[3].height = points(5);
    result = wrap.layout({400, 400});
    check(result.boxes[2].border_box.size == Size{50, 40} && result.boxes[3].border_box.origin.y == 40,
          "Measurement must use the resolved width");
}

void grid_stack_and_absolute() {
    // A Grid (1) with 100- and 60-unit columns and a 30-unit row; its children resolve against their own cells.
    Fixture grid(box({box({box(), box(), box()})}));
    auto& g = grid.styles[1];
    g.display = Display::grid;
    g.grid_columns = {GridTrack::points(100), GridTrack::points(60)};
    g.grid_rows = {GridTrack::points(30), GridTrack{}};
    g.column_gap = 4;
    grid.styles[2].width = percent(50);
    grid.styles[3].width = percent(100);
    grid.styles[3].height = percent(50);
    grid.styles[4].grid_column_span = 2;
    grid.styles[4].width = percent(50);
    grid.styles[4].height = percent(100);
    auto result = grid.layout({400, 400});
    check(result.boxes[2].border_box == rect(0, 0, 50, 30) && result.boxes[3].border_box == rect(104, 0, 60, 15),
          "Grid children must resolve percentages against their cell areas");
    check(result.boxes[4].border_box == rect(0, 30, 82, 0),
          "A spanning child must resolve against its area, and an automatic row must stay indefinite");

    // A 200x100 Stack (1) with 10-unit padding holds a half-size layer (2) and an absolute child (3).
    Fixture stack(box({box({box(), box()})}));
    auto& s = stack.styles[1];
    s.display = Display::stack;
    s.width = points(200);
    s.height = points(100);
    s.padding = Edges{10, 10, 10, 10};
    stack.styles[2].width = percent(50);
    stack.styles[2].height = percent(50);
    stack.styles[2].stack_horizontal = Align::end;
    stack.styles[3].position = Position::absolute;
    stack.styles[3].width = percent(50);
    stack.styles[3].height = percent(10);
    stack.styles[3].left = 0.f;
    stack.styles[3].top = 0.f;
    result = stack.layout({400, 400});
    check(result.boxes[2].border_box == rect(100, 10, 90, 40), "Stack layers must resolve against the content box");
    check(result.boxes[3].border_box == rect(0, 0, 100, 10), "Absolute children must resolve against the padding box");
}

void rejection() {
    auto f = row();
    f.styles[2].width = percent(-5);
    f.styles[3].height = Dimension{static_cast<Dimension::Kind>(3), 1};
    const auto rejected = f.compute({400, 400});
    check(!rejected && has(rejected.diagnostics, "out_of_range", "/styles/2/width/value") &&
              has(rejected.diagnostics, "unknown_value", "/styles/3/height/kind"),
          "Negative percentages and unknown kinds must be rejected");
}
} // namespace

int main() {
    try {
        definite_parents();
        indefinite_parents();
        grid_stack_and_absolute();
        rejection();
        std::cout << "Percentage sizing against definite, indefinite, Grid, Stack, absolute and root references, "
                     "limits, flexing, measurement and rejection passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
