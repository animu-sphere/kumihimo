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
    // A successful layout, checked deterministic, with its warnings.
    Result<LayoutResult> layout(Size viewport) {
        auto result = compute(viewport);
        check(result.value.has_value(), "Aspect ratio layout must succeed");
        check(*result.value == *compute(viewport).value, "Aspect ratio layout must be deterministic");
        return result;
    }
};
Rect rect(float x, float y, float width, float height) { return {{x, y}, {width, height}}; }
bool unkept(const Result<LayoutResult>& result, std::uint32_t node) {
    for (const auto& warning : result.diagnostics)
        if (warning.code == "aspect_ratio_unkept" && warning.severity == Severity::warning &&
            warning.path == "/nodes/" + std::to_string(node) + "/aspect_ratio")
            return true;
    return false;
}
constexpr auto percent = Dimension::percent;
constexpr auto points = Dimension::points;

// Root column (0), 200 wide, holding a column (1) of children starting at its top left.
Fixture column(std::size_t children) {
    Fixture f(box({box(std::vector<UiNode>(children, box()))}));
    f.styles[1].width = points(200);
    f.styles[1].align = Align::start;
    return f;
}

void one_fixed_axis() {
    auto f = column(3);
    f.styles[2].width = points(100);
    f.styles[2].aspect_ratio = 2;
    f.styles[3].height = points(30);
    f.styles[3].aspect_ratio = 2;
    f.styles[4].width = percent(50);
    f.styles[4].aspect_ratio = .5f;
    auto result = f.layout({400, 400});
    const auto& boxes = result.value->boxes;
    check(boxes[2].border_box == rect(0, 0, 100, 50), "A fixed width must give the height through the ratio");
    check(boxes[3].border_box == rect(0, 50, 60, 30), "A fixed height must give the width through the ratio");
    check(boxes[4].border_box == rect(0, 80, 100, 200), "A resolved percentage must give the other axis");
    check(boxes[1].border_box.size.height == 280, "Derived heights must size an automatic parent");
    check(result.diagnostics.empty(), "Kept ratios must not warn");

    // The source axis is clamped before the ratio carries it; the derived axis then takes its own limits.
    f.styles[2].max_width = 80;
    f.styles[3].min_width = 90;
    result = f.layout({400, 400});
    check(result.value->boxes[2].border_box.size == Size{80, 40}, "The source axis's limits must apply first");
    check(result.value->boxes[3].border_box.size == Size{90, 30} && unkept(result, 3) && !unkept(result, 2),
          "A derived axis's own limit must win and report the unkept ratio");
}

void both_automatic() {
    // A stretched column child takes the content width, and its height follows.
    auto f = column(1);
    f.styles[1].align = Align::stretch;
    f.styles[1].padding = Edges{0, 20, 0, 20};
    f.styles[2].aspect_ratio = 4;
    f.styles[2].margin = Edges{0, 10, 0, 10};
    auto result = f.layout({400, 400});
    check(result.value->boxes[2].border_box == rect(30, 0, 140, 35) && result.diagnostics.empty(),
          "Both automatic, the height must follow the stretched width");

    // In a row, the flexed width leads and the parent's stretch leaves the following height alone.
    Fixture row(box({box({box(), box()})}));
    auto& parent = row.styles[1];
    parent.direction = FlexDirection::row;
    parent.width = points(300);
    parent.height = points(200);
    row.styles[2].width = points(100);
    row.styles[3].grow = 1;
    row.styles[3].aspect_ratio = 2;
    result = row.layout({400, 400});
    check(result.value->boxes[2].border_box == rect(0, 0, 100, 200), "A row child without a ratio must stretch");
    check(result.value->boxes[3].border_box == rect(100, 0, 200, 100) && result.diagnostics.empty(),
          "A row child's height must follow its flexed width instead of stretching");
    parent.align = Align::center;
    result = row.layout({400, 400});
    check(result.value->boxes[3].border_box == rect(100, 50, 200, 100), "Cross alignment must place the derived size");

    // An automatic row height measures the derived height at the flexed width.
    parent.height = Dimension{};
    result = row.layout({400, 400});
    check(result.value->boxes[1].border_box.size.height == 100, "A derived height must size an automatic row");

    // The root fills the viewport's width and its height follows.
    Fixture root(box());
    root.styles[0].aspect_ratio = 2;
    result = root.layout({400, 400});
    check(result.value->boxes[0].border_box == rect(0, 0, 400, 200), "The root's height must follow its width");
}

void stack_grid_and_absolute() {
    Fixture stack(box({box()}));
    stack.styles[0].display = Display::stack;
    stack.styles[1].aspect_ratio = 2;
    auto result = stack.layout({300, 400});
    check(result.value->boxes[1].border_box == rect(0, 0, 300, 150),
          "A Stack child must stretch its width and not its following height");

    Fixture grid(box({box(), box()}));
    grid.styles[0].display = Display::grid;
    grid.styles[0].grid_columns = {GridTrack::points(100), GridTrack::points(60)};
    grid.styles[0].grid_rows = {GridTrack{}};
    grid.styles[1].aspect_ratio = 1;
    grid.styles[2].aspect_ratio = .5f;
    result = grid.layout({400, 400});
    check(result.value->boxes[1].border_box == rect(0, 0, 100, 100) &&
              result.value->boxes[2].border_box == rect(100, 0, 60, 120),
          "Grid children must follow their cell widths and size the automatic row by their derived heights");

    Fixture absolute(box({box()}));
    absolute.styles[0].width = points(300);
    absolute.styles[0].height = points(300);
    auto& child = absolute.styles[1];
    child.position = Position::absolute;
    child.left = 10.f;
    child.right = 90.f;
    child.top = 20.f;
    child.bottom = 20.f;
    child.aspect_ratio = 4;
    result = absolute.layout({400, 400});
    check(result.value->boxes[1].border_box == rect(10, 20, 200, 50) && result.diagnostics.empty(),
          "Horizontal offsets must give the width; vertical offsets must not stretch the following height");
}

void overridden_ratios() {
    auto f = column(2);
    f.styles[2].width = points(100);
    f.styles[2].height = points(50);
    f.styles[2].aspect_ratio = 2;
    f.styles[3].width = points(100);
    f.styles[3].height = points(20);
    f.styles[3].aspect_ratio = 2;
    auto result = f.layout({400, 400});
    check(result.value->boxes[3].border_box.size == Size{100, 20}, "Two fixed sizes must win over the ratio");
    check(!unkept(result, 2) && unkept(result, 3) && result.diagnostics.size() == 1,
          "Only fixed sizes that disagree with the ratio must warn");

    // Flexing a column's main axis may change a derived height.
    Fixture grown(box({box()}));
    grown.styles[0].width = points(200);
    grown.styles[0].height = points(300);
    grown.styles[1].aspect_ratio = 2;
    grown.styles[1].grow = 1;
    result = grown.layout({400, 400});
    check(result.value->boxes[1].border_box.size == Size{200, 300} && unkept(result, 1),
          "Growing a derived height must report the unkept ratio");
}

void rejection() {
    auto f = column(2);
    f.styles[2].aspect_ratio = -1;
    f.styles[3].aspect_ratio = std::numeric_limits<float>::infinity();
    const auto rejected = f.compute({400, 400});
    check(!rejected && has(rejected.diagnostics, "out_of_range", "/styles/2/aspect_ratio") &&
              has(rejected.diagnostics, "invalid_number", "/styles/3/aspect_ratio"),
          "Negative and non-finite ratios must be rejected");
}
} // namespace

int main() {
    try {
        one_fixed_axis();
        both_automatic();
        stack_grid_and_absolute();
        overridden_ratios();
        rejection();
        std::cout << "Aspect ratios from fixed, percentage and assigned widths, limits, Flex, Stack, Grid, absolute "
                     "and root boxes, unkept warnings and rejection passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
