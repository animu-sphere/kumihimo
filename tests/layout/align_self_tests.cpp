#include <kumihimo/input/pointer.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/paint.hpp>
#include "../check.hpp"
#include <array>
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
    Result<LayoutResult> compute(Size viewport) { return compute_layout({tree.get(), styles, viewport, &text}); }
    LayoutResult layout(Size viewport) {
        auto result = take(compute(viewport));
        check(result == take(compute(viewport)), "Layout with align_self must be deterministic");
        return result;
    }
};
Rect rect(float x, float y, float width, float height) { return {{x, y}, {width, height}}; }

// Root column (0) holding a 200x40 row (1) of four 20-wide boxes (2-5), 10 high unless stretched.
// The row starts its children; each child below overrides it.
Fixture strip() {
    Fixture f(box({box({box(), box(), box(), box()})}));
    auto& row = f.styles[1];
    row.direction = FlexDirection::row;
    row.width = Dimension::points(200);
    row.height = Dimension::points(40);
    row.align = Align::start;
    for (std::uint32_t i = 2; i <= 5; ++i) {
        f.styles[i].width = Dimension::points(20);
        f.styles[i].height = Dimension::points(10);
    }
    return f;
}

void row_overrides() {
    auto f = strip();
    f.styles[3].align_self = AlignSelf::center;
    f.styles[4].align_self = AlignSelf::end;
    f.styles[5].align_self = AlignSelf::stretch;
    f.styles[5].height = {};
    auto result = f.layout({300, 300});
    check(result.boxes[2].border_box == rect(0, 0, 20, 10), "An automatic align_self must follow the parent's align");
    check(result.boxes[3].border_box == rect(20, 15, 20, 10) && result.boxes[4].border_box == rect(40, 30, 20, 10),
          "center and end must place the child's own cross position");
    check(result.boxes[5].border_box == rect(60, 0, 20, 40), "stretch must fill the row's cross size");

    f.styles[5].height = Dimension::points(10);
    result = f.layout({300, 300});
    check(result.boxes[5].border_box == rect(60, 0, 20, 10), "A fixed cross size must not stretch");

    f = strip();
    f.styles[1].align = Align::stretch;
    for (std::uint32_t i = 2; i <= 5; ++i) f.styles[i].height = {};
    f.styles[2].align_self = AlignSelf::start;
    f.styles[3].align_self = AlignSelf::end;
    result = f.layout({300, 300});
    check(result.boxes[2].border_box == rect(0, 0, 20, 0) && result.boxes[3].border_box == rect(20, 40, 20, 0) &&
              result.boxes[4].border_box == rect(40, 0, 20, 40),
          "Overrides must keep their natural cross size inside a stretching parent");
}

void margins_limits_and_overflow() {
    auto f = strip();
    f.styles[2].align_self = AlignSelf::stretch;
    f.styles[2].height = {};
    f.styles[2].margin = Edges{4, 0, 6, 0};
    f.styles[3].align_self = AlignSelf::center;
    f.styles[3].margin = Edges{10, 0, 0, 0};
    f.styles[4].align_self = AlignSelf::stretch;
    f.styles[4].height = {};
    f.styles[4].max_height = 25;
    f.styles[5].align_self = AlignSelf::end;
    f.styles[5].height = Dimension::points(60);
    auto result = f.layout({300, 300});
    check(result.boxes[2].border_box == rect(0, 4, 20, 30), "stretch must fill the cross size less margins");
    check(result.boxes[3].border_box == rect(20, 20, 20, 10), "center must share the room left after margins");
    check(result.boxes[4].border_box == rect(40, 0, 20, 25), "stretch must respect the child's maximum");
    check(result.boxes[5].border_box == rect(60, 0, 20, 60) && result.boxes[1].border_box.size.height == 40,
          "An overflowing end child must start at the leading edge without resizing the row");
}

// Root column (0) holding a 50-wide column (1) that starts its children: a wrapping row (2) of two 30x10 chips
// (3, 4), then a 20x10 box (5). A sibling (6) follows the column.
void column_widths_measure_heights() {
    Fixture f(box({box({box({box(), box()}), box()}), box()}));
    auto& column = f.styles[1];
    column.width = Dimension::points(50);
    column.align = Align::start;
    auto& row = f.styles[2];
    row.direction = FlexDirection::row;
    row.flex_wrap = FlexWrap::wrap;
    for (std::uint32_t i : {3u, 4u}) {
        f.styles[i].width = Dimension::points(30);
        f.styles[i].height = Dimension::points(10);
    }
    f.styles[5].width = Dimension::points(20);
    f.styles[5].height = Dimension::points(10);
    f.styles[6].height = Dimension::points(5);
    auto result = f.layout({300, 300});
    check(result.boxes[2].border_box == rect(0, 0, 50, 20) && result.boxes[4].border_box == rect(0, 10, 30, 10) &&
              result.boxes[6].border_box.origin.y == 30,
          "A started wrapping row must narrow to the column's width and wrap there");

    row.align_self = AlignSelf::stretch;
    f.styles[5].align_self = AlignSelf::end;
    result = f.layout({300, 300});
    check(result.boxes[2].border_box == rect(0, 0, 50, 20) && result.boxes[4].border_box == rect(0, 10, 30, 10),
          "A stretched column child must wrap at the column's width");
    check(result.boxes[1].border_box.size.height == 30 && result.boxes[6].border_box.origin.y == 30,
          "The column's automatic height must measure each child at its own aligned width");
    check(result.boxes[5].border_box == rect(30, 20, 20, 10), "end must place a column child at the trailing edge");

    row.align_self = AlignSelf::center;
    result = f.layout({300, 300});
    check(result.boxes[2].border_box == rect(0, 0, 50, 20), "A centered wrapping row must narrow and wrap too");
    f.styles[3].width = Dimension::points(60);
    result = f.layout({300, 300});
    check(result.boxes[2].border_box == rect(0, 0, 60, 20),
          "A child narrowed only to its min-content width must overflow at the leading edge, like the parent's align");
}

// Root column (0) holding a 100-wide wrapping row (1) that starts its children: 40x10, 40x30 and 40x10 boxes
// (2-4), so the first line is 30 high and the third box takes the second line.
void wrapped_lines() {
    Fixture f(box({box({box(), box(), box()})}));
    auto& row = f.styles[1];
    row.direction = FlexDirection::row;
    row.flex_wrap = FlexWrap::wrap;
    row.width = Dimension::points(100);
    row.align = Align::start;
    const std::array<float, 3> heights{10, 30, 10};
    for (std::uint32_t i = 0; i < heights.size(); ++i) {
        f.styles[2 + i].width = Dimension::points(40);
        f.styles[2 + i].height = Dimension::points(heights[i]);
    }
    f.styles[2].align_self = AlignSelf::end;
    f.styles[4].align_self = AlignSelf::stretch;
    f.styles[4].height = {};
    auto result = f.layout({300, 300});
    check(result.boxes[2].border_box == rect(0, 20, 40, 10), "end must place a child within its own line");
    check(result.boxes[4].border_box == rect(0, 30, 40, 0) && result.boxes[1].border_box.size.height == 30,
          "stretch must fill only its line's cross size");

    row.height = Dimension::points(50);
    result = f.layout({300, 300});
    check(result.boxes[2].border_box == rect(0, 30, 40, 10) && result.boxes[4].border_box == rect(0, 40, 40, 10),
          "Overrides must use each line's share of the extra cross space");
}

void other_parents_ignore() {
    for (const auto display : {Display::stack, Display::grid}) {
        auto f = strip();
        f.styles[1].display = display;
        f.styles[1].grid_columns = {GridTrack::points(50), GridTrack::points(50)};
        f.styles[1].grid_rows = {GridTrack::points(20), GridTrack::points(20)};
        const auto plain = f.layout({300, 300});
        for (std::uint32_t i = 2; i <= 5; ++i) f.styles[i].align_self = AlignSelf::end;
        check(plain == f.layout({300, 300}), "Stack and Grid parents must ignore align_self");
    }
    auto f = strip();
    f.styles[2].position = Position::absolute;
    f.styles[2].left = 5.f;
    const auto plain = f.layout({300, 300});
    f.styles[2].align_self = AlignSelf::end;
    check(plain == f.layout({300, 300}), "Absolute children must ignore align_self");
    f.styles[0].align_self = AlignSelf::center;
    check(plain == f.layout({300, 300}), "The root must ignore align_self");
}

std::array<std::uint8_t, 4> pixel(const CapturedImage& image, unsigned x, unsigned y) {
    const auto at = (std::size_t(y) * image.extent.width + x) * 4;
    return {image.pixels[at], image.pixels[at + 1], image.pixels[at + 2], image.pixels[at + 3]};
}

void paint_hits_and_rejection() {
    auto f = strip();
    f.styles[1].background = {1, 0, 0, 1};
    f.styles[4].align_self = AlignSelf::end;
    f.styles[4].background = {0, 1, 0, 1};
    const auto result = f.layout({200, 40});
    const auto paint = take(build_paint_list({f.tree.get(), f.styles, &result, &f.text}));
    CpuFrameCapture frames;
    const auto image = take(frames.capture({0, {200, 40}, 1, {200, 40}, &paint}));
    const auto low = take(hit_test({f.tree.get(), f.styles, &result}, {50, 35}));
    const auto high = take(hit_test({f.tree.get(), f.styles, &result}, {50, 5}));
    check(pixel(image, 50, 35) == std::array<std::uint8_t, 4>{0, 255, 0, 255} && low.target && low.target->index == 4 &&
              pixel(image, 50, 5) == std::array<std::uint8_t, 4>{255, 0, 0, 255} && high.target &&
              high.target->index == 1,
          "An aligned child must paint and hit at its own cross position");

    f.styles[4].align_self = static_cast<AlignSelf>(9);
    const auto rejected = f.compute({200, 40});
    check(!rejected && has(rejected.diagnostics, "unknown_value", "/styles/4/align_self"),
          "Unknown align_self values need a located diagnostic");
}
} // namespace

int main() {
    try {
        row_overrides();
        margins_limits_and_overflow();
        column_widths_measure_heights();
        wrapped_lines();
        other_parents_ignore();
        paint_hits_and_rejection();
        std::cout << "align_self row/column/wrapped placement, margins, limits, safe overflow, column measurement, "
                     "ignored parents, CPU pixels/hits and rejection passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
