// Composed containers on one screen: a Stack whose children overlap, one raised by z_index and an absolute badge
// above them, a scrolled ScrollView whose rows reach past its viewport, one of them raised, and a clipping Box whose
// child is wider than it. At every probe point, at two window widths and before and after a scroll, the CPU pixels,
// hit testing, inspection's point target and each semantic entry's visible bounds agree on the topmost element.
#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/input/pointer.hpp>
#include <kumihimo/inspection/inspection.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/text/glyph_cache.hpp>
#include "../check.hpp"
#include <algorithm>
#include <array>
#include <iostream>

using namespace kumihimo;
namespace ui = kumihimo::authoring;
using kumihimo::test::check;

namespace {
template<class T> T take(Result<T> result) {
    if (!result)
        throw std::runtime_error(result.diagnostics.front().code + " at " + result.diagnostics.front().path + ": " +
                                 result.diagnostics.front().message);
    return std::move(*result.value);
}

// Glyphs as transparent pixels: each Button's label paints nothing over its fill.
struct BlankGlyphs : GlyphRasterizer {
    std::uint64_t face_revision(FontId) const override { return 1; }
    Result<GlyphBitmap> rasterize(const GlyphRasterRequest&) override { return {GlyphBitmap{1, 1, 0, 1, {0}}, {}}; }
};

using Pixel = std::array<std::uint8_t, 4>;
struct Swatch {
    const char* id;
    Color fill;
    Pixel pixel;
};
constexpr Swatch white{"root", {1, 1, 1, 1}, {255, 255, 255, 255}};
constexpr Swatch under{"under", {1, 0, 0, 1}, {255, 0, 0, 255}};
constexpr Swatch raised{"raised", {0, 1, 0, 1}, {0, 255, 0, 255}};
constexpr Swatch over{"over", {0, 0, 1, 1}, {0, 0, 255, 255}};
constexpr Swatch badge{"badge", {1, 1, 0, 1}, {255, 255, 0, 255}};
constexpr Swatch rows[] = {{"row-0", {0, 1, 1, 1}, {0, 255, 255, 255}},
                           {"row-1", {1, 0, 1, 1}, {255, 0, 255, 255}},
                           {"row-2", {0, 0, 0, 1}, {0, 0, 0, 255}},
                           {"row-3", {.6f, 0, 0, 1}, {153, 0, 0, 255}}};
constexpr Swatch wide{"wide", {0, .6f, 0, 1}, {0, 153, 0, 255}};

// A Button filled with one color, its label in the same color, so every pixel inside its border is that color.
ui::Element swatch(const Swatch& swatch, StyleDeclarations style = {}) {
    return ui::Button(swatch.id, "app.act", {.node = {.id = swatch.id, .style = style}})
        .background(swatch.fill)
        .color(swatch.fill);
}

ui::Element screen() {
    std::vector<ui::Element> scrolled;
    for (const auto& row : rows)
        scrolled.push_back(swatch(row, {.height = Dimension::points(30), .z_index = row.id == rows[1].id ? 3 : 0}));
    return ui::Column(
               {ui::Stack({swatch(under),
                           swatch(raised, {.width = Dimension::points(120),
                                           .height = Dimension::points(40),
                                           .stack_horizontal = Align::start,
                                           .stack_vertical = Align::start,
                                           .z_index = 1}),
                           swatch(over, {.width = Dimension::points(80),
                                         .height = Dimension::points(50),
                                         .stack_horizontal = Align::start,
                                         .stack_vertical = Align::start}),
                           swatch(badge, {.width = Dimension::points(30),
                                          .height = Dimension::points(30),
                                          .position = Position::absolute,
                                          .top = std::optional<float>{4.f},
                                          .right = std::optional<float>{4.f},
                                          .z_index = 2})})
                    .id("layers")
                    .height(60),
                ui::ScrollView(std::move(scrolled), {.id = "scroll", .style = {.height = Dimension::points(60)}}),
                ui::Box({swatch(wide, {.width = Dimension::points(200), .height = Dimension::points(30)})})
                    .id("clip")
                    .width(100)
                    .height(30)
                    .style({.overflow = Overflow::clip})})
        .id("root")
        .padding(8)
        .gap(8)
        .background(white.fill);
}

struct Screen {
    PlaceholderTextShaper text;
    ui::Runtime app{{.viewport = {320, 240}, .text = &text}};
    CapturedImage image;
    Screen() {
        take(app.command(ui::Command("app.act", "Act").run([](ui::Change&) {})));
        take(app.mount(screen()));
    }
    void capture() {
        const auto size = app.viewport();
        BlankGlyphs glyphs;
        GlyphCache cache(glyphs);
        CpuFrameCapture frames(&cache);
        image = take(frames.capture({0, size, 1, take(capture_extent(size, 1)), &app.frame()}));
    }
    Rect box(std::string_view id) const {
        const auto presented = app.presentation();
        const auto node = presented.tree.find(id);
        for (const auto& box : presented.layout.boxes)
            if (box.node == *node) return box.border_box;
        throw std::runtime_error("No box for " + std::string(id));
    }
    // The author ID of the node or its nearest presented ancestor that has one.
    std::string owner(NodeHandle node) const {
        const auto presented = app.presentation();
        const auto& boxes = presented.layout.boxes;
        auto at = std::find_if(boxes.begin(), boxes.end(), [&](const LayoutBox& box) { return box.node == node; });
        for (auto index = std::uint32_t(at - boxes.begin()); at != boxes.end() && index != no_layout_parent;
             index = boxes[index].parent)
            if (const auto& id = presented.tree.get(boxes[index].node)->id) return *id;
        return {};
    }
    const SemanticNode& semantic(std::string_view id) const {
        for (const auto& entry : app.inspection().semantics.nodes)
            if (entry.id == id) return entry;
        throw std::runtime_error("No semantic entry for " + std::string(id));
    }
    Pixel pixel(Point point) const {
        const auto at = (std::size_t(point.y) * image.extent.width + std::size_t(point.x)) * 4;
        return {image.pixels[at], image.pixels[at + 1], image.pixels[at + 2], image.pixels[at + 3]};
    }
    // Paint, hit testing, inspection's point target and the semantic entries' visible bounds agree that `top` is the
    // topmost element at the point: its color shows there, both targets are it or inside it, and the point lies in
    // its entry's visible bounds.
    void agree(Point point, const Swatch& top, const std::string& where) const {
        const auto presented = app.presentation();
        const auto hit = take(hit_test(presented.hit(), point));
        const auto& inspection = app.inspection();
        const auto pointed = take(resolve_target(inspection, PointTarget{point}));
        check(pixel(point) == top.pixel, where + ": " + top.id + " paints at the point");
        check(hit.target && owner(*hit.target) == top.id, where + ": hit testing finds " + top.id);
        check(owner(pointed) == top.id, where + ": the inspection point target is " + top.id);
        if (std::string_view(top.id) != white.id)
            check(inside(semantic(top.id).visible_bounds(presented.layout), point),
                  where + ": " + top.id + "'s semantic visible bounds hold the point");
    }
    // A clipped entry: its bounds reach the point, and its visible bounds, where it paints and takes the pointer,
    // do not.
    void clipped(Point point, const Swatch& hidden, const std::string& where) const {
        const auto& entry = semantic(hidden.id);
        const auto& layout = app.presentation().layout;
        check(inside(entry.bounds(layout), point) && !inside(entry.visible_bounds(layout), point),
              where + ": " + hidden.id + "'s visible bounds leave out the clipped point");
    }
    static bool inside(const Rect& rect, Point point) {
        return point.x >= rect.origin.x && point.x < rect.origin.x + rect.size.width && point.y >= rect.origin.y &&
               point.y < rect.origin.y + rect.size.height;
    }
    // The probes, placed from the current layout so they hold at any width.
    void probe(const std::string& when) {
        capture();
        const auto at = [](const Rect& rect, float x, float y) { return Point{rect.origin.x + x, rect.origin.y + y}; };
        const auto layers = box("layers"), raised_box = box("raised"), over_box = box("over"), badge_box = box("badge"),
                   scroll = box("scroll"), clip = box("clip");
        // Raised paints above the later Over, which paints above Under; the badge sits above all three.
        agree(at(raised_box, 6, 10), raised, when + ", raised over over");
        agree(at(over_box, 6, over_box.size.height - 5), over, when + ", over below raised");
        agree(at(layers, layers.size.width / 2, layers.size.height - 5), under, when + ", under");
        agree(at(badge_box, 6, badge_box.size.height / 2), badge, when + ", the absolute badge");
        check(badge_box.origin.x + badge_box.size.width == layers.origin.x + layers.size.width - 4,
              when + ": the badge keeps to the Stack's right edge");
        // The scroll box's rows show only inside its viewport, the raised row included.
        const auto offset = app.scroll("scroll") ? app.scroll("scroll")->geometry.offset : Point{};
        for (std::size_t i = 0; i < std::size(rows); ++i) {
            const auto row = box(rows[i].id);
            const auto top = std::max(row.origin.y, scroll.origin.y);
            const auto bottom = std::min(row.origin.y + row.size.height, scroll.origin.y + scroll.size.height);
            if (bottom - top > 8) agree({scroll.origin.x + 6, (top + bottom) / 2}, rows[i], when + ", " + rows[i].id);
        }
        if (offset.y > 0) {
            // The rows scrolled above the viewport neither paint nor take the pointer over what is there.
            const auto first = box(rows[0].id);
            check(first.origin.y < scroll.origin.y, when + ": the first row is scrolled above the viewport");
            const Point gap{layers.origin.x + layers.size.width / 2, scroll.origin.y - 4};
            agree(gap, white, when + ", the gap above the scroll box");
            // The raised row reaches above the viewport too, and stays clipped there.
            clipped(gap, rows[1], when + ", the raised row above the viewport");
        }
        agree({clip.origin.x + 6, clip.origin.y + 15}, wide, when + ", the clipped child inside its clip");
        const Point past{clip.origin.x + clip.size.width + 20, clip.origin.y + 15};
        agree(past, white, when + ", the clipped child past its clip");
        clipped(past, wide, when + ", the clipped child past its clip");
    }
};

void composed_containers() {
    Screen s;
    s.probe("At 320");
    take(s.app.update([](ui::Change& change) { change.scroll("scroll", {0, 40}); }));
    check(s.app.scroll("scroll") && s.app.scroll("scroll")->geometry.offset.y == 40, "The rows scroll by 40");
    s.probe("Scrolled at 320");
    take(s.app.resize({200, 240}));
    check(s.app.scroll("scroll") && s.app.scroll("scroll")->geometry.offset.y == 40,
          "Resizing keeps the scroll offset");
    s.probe("Scrolled at 200");
}
} // namespace

int main() {
    try {
        composed_containers();
        std::cout << "Composed container checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
