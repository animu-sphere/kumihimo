#include <kumihimo/layout/layout_box.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/text/glyph_cache.hpp>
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

// A child placed without stretching, across a column, a Stack or a Grid area, takes its natural width up to the room
// it is given: a wider automatic or fit_content width narrows to the room, though not below its min-content width, so
// a centered label wraps inside a narrow column, as CSS sizes it at fit-content.
void aligned_widths_fit() {
    // Root column (0) centering a 60-wide column (1) that centers a label (2).
    Fixture f(box({box({label("abcd efgh")})}));
    f.styles[0].align = Align::center;
    f.styles[1].width = Dimension::points(60);
    f.styles[1].align = Align::center;
    auto result = f.layout();
    check(result.boxes[2].border_box == Rect{{70, 0}, {60, 40}} && result.boxes[1].border_box.size.height == 40,
          "A centered 72-wide label must narrow to the column's 60 and wrap, and the column measure it there");
    f.styles[1].align = Align::end;
    check(f.layout().boxes[2].border_box == Rect{{70, 0}, {60, 40}}, "An end-aligned label must narrow too");
    f.styles[1].align = Align::start;
    f.styles[2].margin = Edges{0, 4, 0, 6};
    check(f.layout().boxes[2].border_box == Rect{{76, 0}, {50, 40}}, "Margins must narrow the room");
    f.styles[2].margin = {};
    f.styles[2].min_width = 66;
    check(f.layout().boxes[2].border_box.size.width == 66, "min_width must win over the room");
    f.styles[2].min_width = 0;
    f.styles[2].width = Dimension::fit_content();
    check(f.layout().boxes[2].border_box.size == Size{60, 40}, "A fit_content width must narrow as an automatic one");
    f.styles[2].width = {};

    // The CPU reference paints the narrowed label's two lines inside the column, and nothing past it.
    f.styles[1].align = Align::center;
    f.styles[2].background = {0, 1, 0, 1};
    result = f.layout();
    const auto paint = take(build_paint_list({f.tree.get(), f.styles, &result, &f.text}));
    // Glyphs rasterize to nothing, so only the backgrounds paint.
    struct Blank : GlyphRasterizer {
        std::uint64_t face_revision(FontId) const override { return 1; }
        Result<GlyphBitmap> rasterize(const GlyphRasterRequest&) override { return {GlyphBitmap{}, {}}; }
    } blank;
    GlyphCache glyphs(blank);
    CpuFrameCapture frames(&glyphs);
    const auto image = take(frames.capture({0, {200, 60}, 1, {200, 60}, &paint}));
    const auto pixel = [&](unsigned x, unsigned y) {
        const auto at = (std::size_t(y) * image.extent.width + x) * 4;
        return std::array<std::uint8_t, 4>{image.pixels[at], image.pixels[at + 1], image.pixels[at + 2],
                                           image.pixels[at + 3]};
    };
    constexpr std::array<std::uint8_t, 4> green{0, 255, 0, 255};
    check(pixel(120, 10) == green && pixel(120, 30) == green && pixel(134, 10) != green && pixel(120, 50) != green,
          "The CPU reference must paint the narrowed label as two lines within the column");

    // A label narrower than the room keeps its width; a box whose min-content is wider overflows at the leading edge.
    Fixture narrow(box({box({label("ab"), box({box()})})}));
    narrow.styles[1].width = Dimension::points(60);
    narrow.styles[1].align = Align::center;
    narrow.styles[4].width = Dimension::points(80);
    narrow.styles[4].height = Dimension::points(10);
    result = narrow.layout();
    check(result.boxes[2].border_box == Rect{{22, 0}, {16, 20}}, "A label narrower than the room must keep its width");
    check(result.boxes[3].border_box == Rect{{0, 20}, {80, 10}},
          "A box must not narrow below its min-content width, and overflows at the leading edge");

    // A Stack and a Grid area narrow their non-stretched children the same way.
    Fixture stack(box({box({label("abcd efgh")})}));
    stack.styles[1].display = Display::stack;
    stack.styles[1].width = Dimension::points(60);
    stack.styles[2].stack_horizontal = Align::center;
    check(stack.size(2) == Size{60, 40}, "A centered Stack child must narrow to the Stack and wrap");
    stack.styles[1].display = Display::grid;
    stack.styles[1].grid_columns = {GridTrack::points(60)};
    stack.styles[1].grid_rows = {GridTrack{}};
    stack.styles[2].grid_horizontal = Align::start;
    check(stack.size(2) == Size{60, 40} && stack.size(1).height == 40,
          "A started Grid child must narrow to its column and the row measure it there");
}

void rounding() {
    // Insets, margins and gaps added to a natural width and taken away again can lose float steps of it. Whatever
    // they lose, content that sized its box stays on one line: a label, and a wrapping row of labels.
    int lost = 0;
    for (int step = 0; step < 400; ++step) {
        Fixture f(box({box({label("Session wins 12"), box({label("Best"), label("03:05")})})}));
        const float size = 9 + static_cast<float>(step) * .0371f;
        auto &panel = f.styles[1], &row = f.styles[3];
        panel.width = Dimension::max_content();
        panel.padding = Edges{16, 16.3f, 16, 16.3f};
        panel.border = Edges{1, 1, 1, 1};
        row.direction = FlexDirection::row;
        row.flex_wrap = FlexWrap::wrap;
        row.gap = 7.7f;
        row.margin = Edges{0, 3.3f, 0, 3.3f};
        for (const auto text : {2, 4, 5}) f.styles[text].text.size = size;
        // Either child can be the wider one.
        if (step % 2) f.styles[4].text.size = f.styles[5].text.size = 2 * size;
        const auto result = f.layout({800, 400});
        const auto& boxes = result.boxes;
        const auto width = [&](std::size_t index) { return boxes[index].border_box.size.width; };
        const auto height = [&](std::size_t index) { return boxes[index].border_box.size.height; };
        const float label_width = f.text.measure("Session wins 12", f.styles[2].text).value->size.width;
        const float row_width = f.text.measure("Best", f.styles[4].text).value->size.width + 7.7f +
                                f.text.measure("03:05", f.styles[5].text).value->size.width;
        lost += width(2) < label_width || width(3) < row_width;
        check(height(2) == f.text.measure("x", f.styles[2].text).value->size.height,
              "A label must not wrap in the box it sized");
        check(boxes[4].border_box.origin.y == boxes[5].border_box.origin.y &&
                  height(3) == f.text.measure("x", f.styles[4].text).value->size.height,
              "A wrapping row must stay on one line in the box it sized");
    }
    check(lost > 0, "The sizes must include widths that lose a float step");

    Fixture narrow(box({box({label("abcd")})}));
    narrow.styles[1].width = Dimension::points(31.9f);
    check(narrow.size(2).height == 40, "A label must still wrap in a box that is narrower than it");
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
        aligned_widths_fit();
        rounding();
        rejection();
        std::cout << "Intrinsic min-content, max-content and fit-content widths of text, rows, columns and Grids, "
                     "limits, heights, flexing, stretch, fitted aligned widths and rejection passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
