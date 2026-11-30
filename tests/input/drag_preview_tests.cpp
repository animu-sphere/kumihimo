#include <kumihimo/input/pointer.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/semantics/semantics.hpp>
#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/ui/serialization.hpp>
#include "../check.hpp"
#include <array>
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
const ValidationContext actions{{"under"}};

// A full-window button under a 40x20 preview whose pointer the checks move.
struct Fixture {
    ui::Session session;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutResult layout;
    Size viewport{200, 100};

    void build(std::optional<Point> pointer, float offset = 14, float width = 40, Edges padding = {}) {
        std::vector<ui::Element> content{ui::Button(
            "Under", "under",
            {.node = {.id = "under", .style = {.height = Dimension::points(60), .background = Color{1, 0, 0, 1}}}})};
        if (pointer)
            content.push_back(ui::DragPreview(*pointer, {ui::Text("Label", {.id = "label"})},
                                              {.node = {.id = "preview",
                                                        .style = {.width = Dimension::points(width),
                                                                  .height = Dimension::points(20),
                                                                  .background = Color{0, 0, 1, 1}}},
                                               .offset = offset}));
        auto authored =
            take(session.lower(ui::Column(std::move(content), {.id = "root", .style = {.padding = padding}}), actions));
        tree = take(UiTree::create(authored.document, actions));
        const StyleSheet sheet;
        styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles}));
        recompute();
    }
    void recompute() { layout = take(compute_layout({tree.get(), styles, viewport, &text})); }
    HitTestInput hit() const { return {tree.get(), styles, &layout}; }
    NodeHandle node(const char* id) const { return *tree->find(id); }
    ResolvedStyle& style(const char* id) { return styles[node(id).index]; }
    const LayoutBox* box(const char* id) const {
        const auto found = tree->find(id);
        for (const auto& box : layout.boxes)
            if (found == box.node) return &box;
        return nullptr;
    }
    Point origin(Point pointer, float offset = 14, float width = 40, Edges padding = {}) {
        build(pointer, offset, width, padding);
        return box("preview")->border_box.origin;
    }
};

void placement() {
    Fixture f;
    check(f.origin({50, 30}) == Point{64, 44}, "The preview must sit the offset right of and below the pointer");
    check(f.box("preview")->border_box.size == Size{40, 20} && !f.box("preview")->clip,
          "The preview keeps its size and no ancestor clip");
    check(f.origin({50, 30}, 0) == Point{50, 30} && f.origin({50, 30}, 6) == Point{56, 36},
          "The offset must be configurable");
    check(f.origin({170, 30}) == Point{116, 44}, "Past the right edge the preview must flip left of the pointer");
    check(f.origin({50, 80}) == Point{64, 46}, "Past the bottom edge the preview must flip above the pointer");
    check(f.origin({190, 95}) == Point{136, 61}, "Each axis must flip independently");
    check(f.origin({146, 66}) == Point{160, 80}, "A preview that just fits must not flip");
    check(f.origin({190, 30}, 14, 190) == Point{0, 44} && f.origin({100, 30}, 14, 190) == Point{10, 44} &&
              f.origin({10, 30}, 14, 190) == Point{10, 44},
          "A preview that fits on neither side must take the roomier side and clamp inside the window");
    check(f.origin({-50, -50}) == Point{0, 0} && f.origin({400, 300}) == Point{160, 80},
          "A pointer outside the window must keep the preview inside it");
    check(f.origin({160, 30}, 14, 40, {10, 10, 10, 10}) == Point{106, 44},
          "The root's content box must bound the preview");
    f.viewport = {50, 10};
    f.build(Point{20, 5});
    check(f.box("preview")->border_box == Rect{{10, 0}, {40, 10}},
          "A preview taller than the window must shrink to it and stay inside");

    Fixture plain;
    plain.build(std::nullopt);
    f.viewport = plain.viewport;
    f.build(Point{50, 30});
    check(f.box("under")->border_box == plain.box("under")->border_box,
          "The preview must not take ordinary flow space");
    f.style("preview").display = Display::none;
    f.recompute();
    check(!f.box("preview") && validate(f.hit()).empty(), "A display-none preview must have no layout");
}

void input_semantics_and_paint() {
    Fixture f;
    f.build(Point{50, 30});
    check(take(hit_test(f.hit(), {70, 50})).target == f.node("under"),
          "The preview and its content must leave the pointer to the target under them");
    auto authored = f.tree->document();
    authored.root.children.back().properties["pointer_events"] = true;
    auto tree = take(UiTree::create(authored, actions));
    // The same nodes in the same order, so the resolved styles still apply.
    auto layout = take(compute_layout({tree.get(), f.styles, f.viewport, &f.text}));
    check(take(hit_test({tree.get(), f.styles, &layout}, {70, 50})).target == tree->find("under"),
          "A drag preview must stay pointer-transparent even when authored with pointer events");

    const auto semantic = take(build_semantic_tree({f.tree.get(), f.styles, &f.layout}));
    check(std::none_of(semantic.nodes.begin(), semantic.nodes.end(),
                       [&](const SemanticNode& entry) {
                           return entry.node == f.node("preview") || entry.node == f.node("label") ||
                                  entry.name.find("Label") != std::string::npos;
                       }) &&
              std::any_of(semantic.nodes.begin(), semantic.nodes.end(),
                          [&](const SemanticNode& entry) { return entry.node == f.node("under"); }),
          "The preview must have no semantic entries and lend no text to others");

    // The preview is a root layer: it paints above raised ordinary content.
    f.style("under").z_index = 5;
    for (auto& style : f.styles) style.color.a = 0;
    const auto paint = take(build_paint_list({f.tree.get(), f.styles, &f.layout, &f.text}));
    CpuFrameCapture frames;
    const auto image = take(frames.capture({0, {200, 100}, 1, {200, 100}, &paint}));
    const auto at = (50 * 200 + 70) * 4;
    check(std::array{image.pixels[at], image.pixels[at + 1], image.pixels[at + 2], image.pixels[at + 3]} ==
              std::array<std::uint8_t, 4>{0, 0, 255, 255},
          "The preview must paint above raised ordinary content");
}

void validation_and_serialization() {
    Fixture f;
    f.build(Point{50, 30}, 6);
    const auto document = f.tree->document();
    const auto saved = take(save_document(document, actions));
    check(saved.find("\"drag_preview_x\"") != std::string::npos && take(load_document(saved, actions)) == document,
          "Drag preview properties must round trip in version 1");
    const std::string preview = "/root/children/1";
    auto invalid = document;
    invalid.root.children[1].properties.erase("drag_preview_y");
    check(has(validate(invalid, actions), "drag_preview_position", preview + "/properties"),
          "A pointer coordinate alone must be diagnosed");
    invalid = document;
    invalid.root.children[1].properties["drag_preview_x"] = 1e39;
    check(has(validate(invalid, actions), "drag_preview_position", preview + "/properties/drag_preview_x"),
          "A coordinate beyond float range must be diagnosed");
    invalid.root.children[1].properties["drag_preview_x"] = std::numeric_limits<double>::infinity();
    check(has(validate(invalid, actions), "invalid_number", preview + "/properties/drag_preview_x"),
          "A non-finite coordinate must be diagnosed");
    invalid = document;
    invalid.root.children[1].properties["drag_preview_offset"] = -1.0;
    check(has(validate(invalid, actions), "drag_preview_offset", preview + "/properties/drag_preview_offset"),
          "A negative offset must be diagnosed");
    invalid = document;
    invalid.root.children[0].properties["drag_preview_offset"] = 4.0;
    check(has(validate(invalid, actions), "drag_preview_offset", "/root/children/0/properties/drag_preview_offset"),
          "An offset without a preview must be diagnosed");
    invalid = document;
    invalid.root.children[1].properties["popup_anchor"] = std::string("under");
    check(has(validate(invalid, actions), "drag_preview_layer", preview), "A preview cannot also be a Popup");
    invalid = document;
    invalid.root.children[1].children[0].events["activate"] = "under";
    check(has(validate(invalid, actions), "drag_preview_content", preview + "/children/0"),
          "A binding inside a preview must be diagnosed");
    invalid = document;
    invalid.root.children[1].properties["focusable"] = true;
    check(has(validate(invalid, actions), "drag_preview_content", preview), "A focusable preview must be diagnosed");
    invalid = document;
    invalid.root.children[1].children[0].properties["label_for"] = NodeReference{"under"};
    check(has(validate(invalid, actions), "drag_preview_content", preview + "/children/0"),
          "A Label inside a preview must be diagnosed");
    invalid = document;
    std::swap(invalid.root.children[0], invalid.root.children[1]);
    check(has(validate(invalid, actions), "popup_order", "/root/children/1"),
          "Ordinary content after a preview must be diagnosed");
    invalid = document;
    auto nested = std::move(invalid.root.children.back());
    invalid.root.children.pop_back();
    invalid.root.children[0].children.push_back(std::move(nested));
    check(has(validate(invalid, actions), "drag_preview_parent", "/root/children/0/children/1"),
          "A nested preview must be diagnosed");
    invalid = document;
    UiNode popup;
    popup.kind = NodeKind::box;
    popup.properties["popup_anchor"] = std::string("label");
    invalid.root.children.push_back(std::move(popup));
    check(has(validate(invalid, actions), "popup_anchor", "/root/children/2/properties/popup_anchor"),
          "A popup cannot anchor to a preview's content");

    ui::Session session;
    const auto lowered = session.lower(ui::Column({ui::DragPreview({1, 1}, {ui::Button("Under", "under")})}), actions);
    check(!lowered && has(lowered.diagnostics, "drag_preview_content", "/root/children/0/children/0"),
          "Lowering must reject a control inside a preview");
}
} // namespace

int main() {
    try {
        placement();
        input_semantics_and_paint();
        validation_and_serialization();
        std::cout << "DragPreview placement, flipping, pointer transparency, semantics, paint order and validation "
                     "checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
