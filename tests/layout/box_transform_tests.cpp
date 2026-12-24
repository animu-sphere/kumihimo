#include <kumihimo/input/focus.hpp>
#include <kumihimo/input/pointer.hpp>
#include <kumihimo/layout/layout_box.hpp>
#include <kumihimo/layout/layout_transitions.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/semantics/semantics.hpp>
#include <kumihimo/style/style_transitions.hpp>
#include "../check.hpp"
#include <cmath>
#include <iostream>
#include <limits>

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
bool near(float a, float b, float tolerance = 1e-3f) { return std::abs(a - b) < tolerance; }
bool near(Point a, Point b) { return near(a.x, b.x) && near(a.y, b.y); }
bool near(Rect a, Rect b) {
    return near(a.origin, b.origin) && near(a.size.width, b.size.width) && near(a.size.height, b.size.height);
}
constexpr Point center{.5f, .5f};

// A 200x100 root "root" whose only flow child is a 40x20 "arm" (node 1), at (80, 40), holding a 10x20 "tip"
// (node 2) at its left end.
struct Fixture {
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    Fixture() {
        UiDocument document;
        UiNode arm, tip;
        document.root.id = "root";
        arm.id = "arm";
        tip.id = "tip";
        arm.children.push_back(tip);
        document.root.children.push_back(arm);
        tree = take(UiTree::create(document));
        styles.resize(tree->size());
        styles[0].padding = {40, 0, 0, 80};
        styles[0].align = Align::start;
        styles[1].direction = FlexDirection::row;
        styles[1].width = Dimension::points(40);
        styles[1].height = Dimension::points(20);
        styles[1].background = {1, 0, 0, 1};
        styles[2].width = Dimension::points(10);
        styles[2].height = Dimension::points(20);
        styles[2].background = {0, 0, 1, 1};
    }
    Result<LayoutResult> try_layout() { return compute_layout({tree.get(), styles, {200, 100}, &text}); }
    LayoutResult layout() { return take(try_layout()); }
    std::optional<std::string> hit(const LayoutResult& layout, Point point) {
        const auto target = take(hit_test({tree.get(), styles, &layout}, point)).target;
        return target ? tree->get(*target)->id : std::nullopt;
    }
};

void mapping() {
    Fixture f;
    f.styles[1].transform = {.rotation = 90, .origin = center};
    auto layout = f.layout();
    check(layout.boxes[1].border_box == Rect{{80, 40}, {40, 20}} &&
              layout.boxes[1].visual_bounds() == Rect{{90, 30}, {20, 40}},
          "A quarter turn about the center must keep the allocation and present exact bounds");
    check(layout.boxes[2].visual_bounds() == Rect{{90, 30}, {20, 10}},
          "Descendants must turn with their ancestor, clockwise");
    f.styles[2].transform = {.rotation = -90, .origin = center};
    check(near(f.layout().boxes[2].visual_bounds(), {{95, 25}, {10, 20}}), "Turns must compose");
    f.styles[2].transform = {};

    f.styles[1].transform = {.rotation = 90};
    check(f.layout().boxes[1].visual_bounds() == Rect{{60, 40}, {20, 40}},
          "The origin defaults to the top left corner");
    f.styles[1].transform = {.scale = {2, 2}, .origin = center};
    check(f.layout().boxes[1].visual_bounds() == Rect{{60, 30}, {80, 40}}, "Scale must keep the origin in place too");
    f.styles[1].transform = {.translation = {3, 5}, .scale = {2, 1}, .skew = 45};
    layout = f.layout();
    check(near(layout.boxes[1].transform.map({80, 40}), {83, 45}) &&
              near(layout.boxes[1].transform.map({80, 60}), {103, 65}) &&
              near(layout.boxes[1].transform.map({120, 40}), {163, 45}),
          "Skew must lean vertical edges after scale and before translation");
    f.styles[1].transform = {.scale = {2, 1}, .rotation = 30, .skew = 20, .origin = {1, .25f}};
    layout = f.layout();
    const auto& mapped = layout.boxes[1].transform;
    check(near(mapped.map({120, 45}), {120, 45}) && near(mapped.unmap(mapped.map({91, 47})), {91, 47}),
          "Every transform must keep its origin, and unmap must undo map");

    f.styles[1].transform = {.rotation = 360, .origin = center};
    check(f.layout().boxes[1].transform == Affine2D{}, "A whole turn must be exact");
    f.styles[1].overflow = Overflow::clip;
    check(bool(f.try_layout()), "A box that a whole turn leaves upright can clip");
}

void consumers() {
    Fixture f;
    f.styles[1].transform = {.rotation = 45, .origin = center};
    const auto layout = f.layout();
    const auto bounds = layout.boxes[1].visual_bounds();
    check(near(bounds.size.width, 60 / std::sqrt(2.f)) && near(bounds.origin.x + bounds.size.width / 2, 100),
          "Bounds must surround the turned box");
    // The arm runs from the upper left to the lower right through (100, 50).
    check(f.hit(layout, {100, 50}) == "arm" && f.hit(layout, {112, 62}) == "arm" && f.hit(layout, {88, 38}) == "tip",
          "Input must find turned boxes where they are shown");
    check(f.hit(layout, {112, 38}) == "root" && f.hit(layout, {80, 65}) == "root",
          "Corners of the bounds that the turned box leaves empty must fall through");
    const auto semantic = take(build_semantic_tree({f.tree.get(), f.styles, &layout}));
    for (const auto& node : semantic.nodes)
        check(node.bounds(layout) == layout.boxes[node.layout_box].visual_bounds(), "Semantics must report the bounds");

    // Paint pushes the same mapping, and the rendered pixels agree with input, which tests points: hard edges do too.
    for (auto& style : f.styles) style.background_antialias = false;
    const auto paint = take(build_paint_list({f.tree.get(), f.styles, &layout, &f.text}));
    std::size_t pushed = 0;
    for (const auto& command : paint.commands)
        if (const auto* push = std::get_if<PushTransform>(&command))
            pushed += push->transform == layout.boxes[1].transform;
    check(pushed == 2, "Paint must map the box and its descendant alike");
    CpuFrameCapture capture;
    const auto image = take(capture.capture({.logical_size = {200, 100}, .extent = {200, 100}, .paint = &paint}));
    const auto red = [&](int x, int y) { return image.pixels[(std::size_t(y) * image.extent.width + x) * 4] > 0; };
    const auto blue = [&](int x, int y) { return image.pixels[(std::size_t(y) * image.extent.width + x) * 4 + 2] > 0; };
    for (int y = 0; y < 100; ++y)
        for (int x = 0; x < 200; ++x) {
            const auto id = f.hit(layout, {x + .5f, y + .5f});
            check(red(x, y) == (id == "arm") && blue(x, y) == (id == "tip"), "Every pixel must agree with hit testing");
        }

    // An ancestor's upright clip cuts a turned box.
    f.styles[0].overflow = Overflow::clip;
    f.styles[0].width = Dimension::points(100);
    const auto clipped = f.layout();
    check(clipped.boxes[1].clip == Rect{{0, 0}, {100, 100}} && f.hit(clipped, {99, 50}) && !f.hit(clipped, {101, 51}),
          "A turned box must be cut by the clip around it");
}

void rejections() {
    Fixture f;
    f.styles[1].transform.rotation = 45;
    for (const auto overflow : {Overflow::clip, Overflow::scroll}) {
        f.styles[2].overflow = overflow;
        const auto rejected = f.try_layout();
        check(!rejected && has(rejected.diagnostics, "transform_clip", "/nodes/2/overflow"),
              "A clip below a turned box must be rejected where it is declared");
    }
    f.styles[2].overflow = Overflow::visible;
    const auto layout = f.layout();
    f.styles[2].backdrop_blur = 4;
    const auto blurred = build_paint_list({f.tree.get(), f.styles, &layout, &f.text});
    check(!blurred && has(blurred.diagnostics, "transform_backdrop", "/nodes/2/backdrop_blur"),
          "A backdrop blur below a turned box must be rejected");

    ResolvedStyle style;
    style.transform.rotation = std::numeric_limits<float>::infinity();
    style.transform.skew = 90;
    style.transform.origin.y = std::numeric_limits<float>::quiet_NaN();
    const auto errors = validate(style, "/style");
    check(has(errors, "invalid_number", "/style/transform/rotation") &&
              has(errors, "out_of_range", "/style/transform/skew") &&
              has(errors, "invalid_number", "/style/transform/origin/y"),
          "Transforms out of range must be rejected");
    UiDrawList masked;
    masked.commands = {PushLayer{1, std::nullopt, LayerClip{{{0, 0}, {10, 10}}}}, PopLayer{}};
    std::get<PushLayer>(masked.commands[0]).clip->transform.rotation = 10;
    check(has(validate(masked), "unsupported_transform", "/commands/0/clip/transform"),
          "A turned layer mask must be rejected, not drawn upright");
}

void motion() {
    Fixture f;
    f.styles[1].transition = Transition{{.transform = true}, 1, Easing::linear};
    f.styles[1].transform.origin = center;
    StyleTransitions turning;
    check(turning.update(*f.tree, f.styles, 0).empty(), "Accepted");
    f.styles[1].transform.rotation = 180;
    f.styles[1].transform.skew = 20;
    check(turning.update(*f.tree, f.styles, 0).empty(), "Accepted");
    const auto half = turning.present(.5)[1].transform;
    check(half.rotation == 90 && half.skew == 10 && half.origin == center, "Rotation and skew must ease by angle");

    // A box that moves between layouts while it is turned keeps its turn.
    Fixture g;
    g.styles[1].transition = Transition{{.layout = true}, 1, Easing::linear};
    g.styles[1].transform = {.scale = {1.5f, 1}, .rotation = 30, .skew = 10, .origin = center};
    LayoutTransitions moving;
    const auto before = g.layout();
    check(moving.update(*g.tree, g.styles, before, 0).empty(), "Accepted");
    g.styles[0].padding.left = 20;
    g.styles[1].width = Dimension::points(60);
    const auto after = g.layout();
    check(moving.update(*g.tree, g.styles, after, 1).empty(), "Accepted");
    const auto at = [&](double now) {
        const auto styles = moving.present(g.styles, now);
        return take(compute_layout({g.tree.get(), styles, {200, 100}, &g.text})).boxes[1];
    };
    const auto start = at(1);
    check(near(start.transform.map({20, 60}).y - start.transform.map({20, 40}).y,
               before.boxes[1].transform.map({80, 60}).y - before.boxes[1].transform.map({80, 40}).y),
          "The start must stand as tall as the box did");
    check(near(at(2).visual_bounds(), after.boxes[1].visual_bounds()), "The move must end at the turned allocation");
}
} // namespace

int main() {
    try {
        mapping();
        consumers();
        rejections();
        motion();
        std::cout << "Box transform mapping, input, semantics, pixels, rejection and motion checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
