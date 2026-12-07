#include <kumihimo/input/pointer.hpp>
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
        check(result == take(compute(viewport)), "Baseline layout must be deterministic");
        return result;
    }
    // Placeholder text puts the first baseline at half the leading plus 0.8 em: 18 for 20/24 and 9 for 10/12.
    void large(std::uint32_t index) { styles[index].text = {{}, 20, 24.f}; }
    void small(std::uint32_t index) { styles[index].text = {{}, 10, 12.f}; }
};
Rect rect(float x, float y, float width, float height) { return {{x, y}, {width, height}}; }

// Root column (0) holding a row (1): a large Text (2), a small Text (3), a 10x10 box without text (4) and a box
// (5) whose 10-unit top padding holds a small Text (6). A 5-unit sibling (7) follows the row.
Fixture line() {
    Fixture f(box({box({text("Name"), text("ab"), box(), box({text("cd")})}), box()}));
    f.styles[1].direction = FlexDirection::row;
    f.styles[1].align = Align::baseline;
    f.large(2);
    f.small(3);
    f.styles[4].width = Dimension::points(10);
    f.styles[4].height = Dimension::points(10);
    f.styles[5].padding = Edges{10, 0, 0, 0};
    f.small(6);
    f.styles[7].height = Dimension::points(5);
    return f;
}

void row_baselines() {
    auto f = line();
    auto result = f.layout({300, 300});
    // The padded box's baseline is 10 + 9 = 19, the largest ascent, so every baseline sits 19 below the row top.
    check(result.boxes[2].border_box == rect(0, 1, 40, 24) && result.boxes[3].border_box == rect(40, 10, 10, 12),
          "Texts of different sizes must share one baseline");
    check(result.boxes[4].border_box == rect(50, 9, 10, 10),
          "A box without text must align its bottom edge with the baseline");
    check(result.boxes[5].border_box == rect(60, 0, 10, 22) && result.boxes[6].border_box.origin.y == 10,
          "A box must take its baseline from its first child");
    check(result.boxes[1].border_box.size.height == 25 && result.boxes[7].border_box.origin.y == 25,
          "The row's automatic height must hold the largest ascent and descent");

    f.styles[3].margin = Edges{8, 0, 2, 0};
    result = f.layout({300, 300});
    check(result.boxes[3].border_box.origin.y == 10 && result.boxes[1].border_box.size.height == 25,
          "Margins must count toward ascent and descent without moving the baseline below them");
    f.styles[3].margin = Edges{20, 0, 0, 0};
    result = f.layout({300, 300});
    check(result.boxes[3].border_box.origin.y == 20 && result.boxes[2].border_box.origin.y == 11 &&
              result.boxes[1].border_box.size.height == 35,
          "A larger margin ascent must lower the shared baseline");

    f = line();
    f.styles[1].align = Align::center;
    f.styles[1].height = Dimension::points(40);
    f.styles[2].align_self = AlignSelf::baseline;
    f.styles[3].align_self = AlignSelf::baseline;
    result = f.layout({300, 300});
    check(result.boxes[2].border_box.origin.y == 0 && result.boxes[3].border_box.origin.y == 9 &&
              result.boxes[4].border_box.origin.y == 15,
          "align_self: baseline must group only its children, from the line's top");
}

void nested_and_column() {
    // Root column (0) holding a baseline row (1): a large Text (2) and an inner row (3) of a 10x30 box (4) and a
    // small Text (5).
    Fixture f(box({box({text("Name"), box({box(), text("ab")})})}));
    f.styles[1].direction = FlexDirection::row;
    f.styles[1].align = Align::baseline;
    f.large(2);
    f.styles[3].direction = FlexDirection::row;
    f.styles[3].align = Align::start;
    f.styles[4].width = Dimension::points(10);
    f.styles[4].height = Dimension::points(30);
    f.small(5);
    auto result = f.layout({300, 300});
    check(result.boxes[3].border_box.origin.y == 0 && result.boxes[2].border_box.origin.y == 12,
          "A row without baseline children must take the first child's bottom edge");
    f.styles[5].align_self = AlignSelf::baseline;
    result = f.layout({300, 300});
    check(result.boxes[3].border_box.origin.y == 9 && result.boxes[2].border_box.origin.y == 0,
          "A row must prefer its first baseline-aligned child");
    f.styles[3].align = Align::baseline;
    result = f.layout({300, 300});
    check(result.boxes[5].border_box.origin.y == 21 && result.boxes[3].border_box.origin.y == 0 &&
              result.boxes[2].border_box.origin.y == 12,
          "A nested baseline row must report its first baseline-aligned child's baseline");

    f.styles[1].direction = FlexDirection::column;
    f.styles[1].width = Dimension::points(100);
    result = f.layout({300, 300});
    check(result.boxes[2].border_box == rect(0, 0, 40, 24) && result.boxes[3].border_box.origin == Point{0, 24},
          "A column must start its baseline children");
}

// Root column (0) holding a 60-wide wrapping baseline row (1) of a large Text (2), a small Text (3) and, on the
// second line, a large Text (4) beside a 10x30 box (5).
void wrapped_lines() {
    Fixture f(box({box({text("ab"), text("ab"), text("abcd"), box()})}));
    f.styles[1].direction = FlexDirection::row;
    f.styles[1].flex_wrap = FlexWrap::wrap;
    f.styles[1].width = Dimension::points(60);
    f.styles[1].align = Align::baseline;
    f.large(2);
    f.small(3);
    f.large(4);
    f.styles[5].width = Dimension::points(10);
    f.styles[5].height = Dimension::points(30);
    auto result = f.layout({300, 300});
    check(result.boxes[2].border_box == rect(0, 0, 20, 24) && result.boxes[3].border_box == rect(20, 9, 10, 12),
          "The first line must share its own baseline");
    check(result.boxes[4].border_box == rect(0, 36, 40, 24) && result.boxes[5].border_box == rect(40, 24, 10, 30) &&
              result.boxes[1].border_box.size.height == 60,
          "Each line's height must hold its own baseline group");
}

void rejection_and_hits() {
    auto f = line();
    const auto result = f.layout({300, 300});
    const auto hit = take(hit_test({f.tree.get(), f.styles, &result}, {55, 12}));
    const auto above = take(hit_test({f.tree.get(), f.styles, &result}, {55, 5}));
    check(hit.target && hit.target->index == 4 && above.target && above.target->index == 1,
          "A baseline-aligned child must hit at its placed geometry");
    auto g = line();
    g.styles[4].stack_horizontal = Align::baseline;
    g.styles[4].stack_vertical = Align::baseline;
    g.styles[4].grid_horizontal = Align::baseline;
    g.styles[4].grid_vertical = Align::baseline;
    const auto cells = g.compute({300, 300});
    check(!cells && has(cells.diagnostics, "unknown_value", "/styles/4/stack_horizontal") &&
              has(cells.diagnostics, "unknown_value", "/styles/4/stack_vertical") &&
              has(cells.diagnostics, "unknown_value", "/styles/4/grid_horizontal") &&
              has(cells.diagnostics, "unknown_value", "/styles/4/grid_vertical"),
          "Stack and Grid child placement must reject baseline");
    f.styles[1].align = static_cast<Align>(5);
    f.styles[2].align_self = static_cast<AlignSelf>(6);
    const auto rejected = f.compute({300, 300});
    check(!rejected && has(rejected.diagnostics, "unknown_value", "/styles/1/align") &&
              has(rejected.diagnostics, "unknown_value", "/styles/2/align_self"),
          "Values past baseline must be rejected");
}
} // namespace

int main() {
    try {
        row_baselines();
        nested_and_column();
        wrapped_lines();
        rejection_and_hits();
        std::cout << "Baseline row groups, margins, synthesized and nested baselines, column fallback, wrapped lines, "
                     "hits and rejection passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
