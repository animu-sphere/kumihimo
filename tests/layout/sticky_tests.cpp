#include <kumihimo/input/pointer.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/paint.hpp>
#include "../check.hpp"
#include <array>
#include <cmath>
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
    std::vector<Point> offsets;
    explicit Fixture(UiNode root) {
        UiDocument document;
        document.root = std::move(root);
        tree = take(UiTree::create(document));
        styles.resize(tree->size());
        offsets.resize(tree->size());
    }
    Result<LayoutResult> compute(Size viewport = {100, 50}) {
        return compute_layout({tree.get(), styles, viewport, &text, offsets});
    }
    LayoutResult layout(Size viewport = {100, 50}) {
        auto result = take(compute(viewport));
        check(result == take(compute(viewport)), "Sticky layout must be deterministic");
        return result;
    }
    // Scrolls the root, a 100 by 50 scroll box, to `y`.
    LayoutResult at(float y) {
        offsets[0] = {0, y};
        return layout();
    }
};
void scroller(ResolvedStyle& style) {
    style.width = Dimension::points(100);
    style.height = Dimension::points(50);
    style.overflow = Overflow::scroll;
}
void sticky(ResolvedStyle& style, std::optional<float> top, std::optional<float> bottom = {}) {
    style.position = Position::sticky;
    style.top = top;
    style.bottom = bottom;
}
float top(const LayoutResult& result, std::size_t index) { return result.boxes[index].border_box.origin.y; }
std::array<std::uint8_t, 4> pixel(const CapturedImage& image, unsigned x, unsigned y) {
    const auto at = (std::size_t(y) * image.extent.width + x) * 4;
    return {image.pixels[at], image.pixels[at + 1], image.pixels[at + 2], image.pixels[at + 3]};
}

// Two sections, each a 10-unit sticky header (with a child) above a 100-unit body.
void section_headers() {
    Fixture f(box({box({box({box()}), box()}), box({box(), box()})}));
    scroller(f.styles[0]);
    for (const std::size_t header : {2, 6}) {
        f.styles[header].height = Dimension::points(10);
        sticky(f.styles[header], 0.f);
    }
    f.styles[3].height = Dimension::points(4);
    f.styles[4].height = f.styles[7].height = Dimension::points(100);
    auto result = f.at(0);
    check(top(result, 2) == 0 && top(result, 6) == 110, "Unscrolled headers must keep their flow positions");
    check(result.boxes[0].scroll->extent == Size{100, 220}, "Sticky moves must not change the scroll extent");
    result = f.at(30);
    check(top(result, 2) == 0 && top(result, 3) == 0 && top(result, 4) == -20,
          "A header must hold at the scroll box's top, moving its subtree, while its body scrolls");
    result = f.at(105);
    check(top(result, 2) == -5 && top(result, 6) == 5,
          "A header must leave with its section, never passing the section's content box");
    result = f.at(150);
    check(top(result, 2) == -50 && top(result, 6) == 0, "The next header must take over the top edge");

    // Offsets and margins: the header holds 6 units down and keeps its bottom margin inside the section.
    f.styles[2].top = 6.f;
    f.styles[2].margin.bottom = 3;
    result = f.at(30);
    check(top(result, 2) == 6, "A top offset must hold the header that far below the edge");
    result = f.at(104);
    check(top(result, 2) == -4, "The header's margin box must stay inside its section");
}

void direct_children_and_bottom_edges() {
    // A direct child of the scroll box sticks across the whole scrolled content.
    Fixture f(box({box(), box()}));
    scroller(f.styles[0]);
    f.styles[1].height = Dimension::points(10);
    sticky(f.styles[1], 0.f);
    f.styles[2].height = Dimension::points(200);
    auto result = f.at(150);
    check(top(result, 1) == 0 && top(result, 2) == -140,
          "A direct child must stick for the scroll box's whole content");

    // A bottom offset holds a footer at the trailing edge until its flow position comes into view.
    Fixture g(box({box(), box()}));
    scroller(g.styles[0]);
    g.styles[1].height = Dimension::points(100);
    g.styles[2].height = Dimension::points(10);
    sticky(g.styles[2], {}, 0.f);
    result = g.at(0);
    check(top(result, 2) == 40, "A bottom offset must hold the footer at the scroll box's bottom");
    result = g.at(60);
    check(top(result, 2) == 40 && top(result, 1) == -60, "The footer must reach its flow position at the end");

    // With both offsets on a box taller than the room between them, the top offset wins.
    Fixture h(box({box(), box(), box()}));
    scroller(h.styles[0]);
    h.styles[1].height = Dimension::points(20);
    h.styles[2].height = Dimension::points(60);
    sticky(h.styles[2], 0.f, 0.f);
    h.styles[3].height = Dimension::points(100);
    result = h.at(0);
    check(top(result, 2) == 0, "A top offset must win over a bottom offset");

    // Horizontal offsets hold a column in a row that scrolls sideways.
    Fixture side(box({box(), box()}));
    scroller(side.styles[0]);
    side.styles[0].direction = FlexDirection::row;
    side.styles[1].width = Dimension::points(20);
    side.styles[1].position = Position::sticky;
    side.styles[1].left = 0.f;
    side.styles[2].width = Dimension::points(300);
    side.offsets[0] = {120, 0};
    result = side.layout();
    check(result.boxes[1].border_box.origin.x == 0 && result.boxes[2].border_box.origin.x == -100,
          "A left offset must hold a column while the row scrolls");

    // Without a scroll ancestor the viewport is the edge, and a flow child already inside it does not move.
    Fixture plain(box({box(), box()}));
    plain.styles[1].height = Dimension::points(10);
    plain.styles[2].height = Dimension::points(10);
    sticky(plain.styles[2], 0.f);
    result = plain.layout();
    check(top(result, 2) == 10, "A sticky box inside an unscrolled viewport must keep its flow position");
}

void nested_paint_and_hits() {
    // The nearest scroll ancestor is the edge: the inner list scrolls, the outer one does not.
    Fixture f(box({box({box(), box()})}));
    scroller(f.styles[0]);
    auto& inner = f.styles[1];
    inner.height = Dimension::points(30);
    inner.margin.top = 10;
    inner.overflow = Overflow::scroll;
    f.styles[2].height = Dimension::points(10);
    f.styles[2].background = {1, 0, 0, 1};
    f.styles[2].z_index = 1;
    sticky(f.styles[2], 0.f);
    f.styles[3].height = Dimension::points(100);
    f.styles[3].background = {0, 1, 0, 1};
    f.offsets[1] = {0, 40};
    auto result = f.layout();
    check(top(result, 2) == 10 && top(result, 3) == -20, "A header must hold at its nearest scroll ancestor's edge");
    const auto paint = take(build_paint_list({f.tree.get(), f.styles, &result, &f.text}));
    CpuFrameCapture frames;
    const auto image = take(frames.capture({0, {100, 50}, 1, {100, 50}, &paint}));
    const auto hit = take(hit_test({f.tree.get(), f.styles, &result}, {50, 15}));
    check(pixel(image, 50, 15) == std::array<std::uint8_t, 4>{255, 0, 0, 255} && hit.target && hit.target->index == 2,
          "A raised sticky header must paint and hit where it holds");
    const auto below = take(hit_test({f.tree.get(), f.styles, &result}, {50, 25}));
    check(pixel(image, 50, 25) == std::array<std::uint8_t, 4>{0, 255, 0, 255} && below.target &&
              below.target->index == 3,
          "The body must paint and hit below the header");
}

void rejection() {
    Fixture f(box({box()}));
    f.styles[1].position = static_cast<Position>(3);
    f.styles[1].top = std::nanf("");
    auto result = f.compute();
    check(!result && has(result.diagnostics, "unknown_value", "/styles/1/position") &&
              has(result.diagnostics, "invalid_number", "/styles/1/top"),
          "Unknown positions and non-finite sticky offsets must reject");
}
} // namespace

int main() {
    try {
        section_headers();
        direct_children_and_bottom_edges();
        nested_paint_and_hits();
        rejection();
        std::cout << "Sticky section headers, offsets, margins, direct children, bottom and horizontal edges, top "
                     "precedence, unscrolled viewports, nested scroll ancestors, paint, hits and rejection passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
