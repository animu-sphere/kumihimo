#include <kumihimo/inspection/inspection.hpp>
#include <kumihimo/layout/layout_box.hpp>
#include "../check.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>

using namespace kumihimo;
using kumihimo::test::check;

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
    Result<LayoutResult> compute(Size viewport, bool explain) {
        LayoutInput input{tree.get(), styles, viewport, &text};
        input.explain = explain;
        return compute_layout(input);
    }
    LayoutResult layout(bool explain, Size viewport = {200, 200}) { return take(compute(viewport, explain)); }
    // Explaining must leave the boxes as an unexplained pass places them.
    LayoutResult explained(Size viewport = {200, 200}) {
        auto plain = layout(false, viewport);
        auto result = layout(true, viewport);
        check(plain.explanations.empty(), "An unexplained pass must record no explanations");
        check(result.boxes == plain.boxes, "Explaining must not change the boxes");
        check(result.explanations.size() == result.boxes.size(), "Explaining must record one entry per box");
        check(result == layout(true, viewport), "Explanations must be deterministic");
        return result;
    }
};

bool axis(const LayoutAxis& actual, SizeSource source, float requested, float size, bool limited = false) {
    return actual.source == source && actual.requested == requested && actual.size == size && actual.limited == limited;
}

void sources() {
    Fixture f(box({label("abcd")}));
    auto layout = f.explained();
    const auto& root = layout.explanations[0];
    check(axis(root.width, SizeSource::viewport, 32, 200) && root.width.available == 200,
          "The root must fill the viewport width against its 32-unit content");
    check(axis(root.height, SizeSource::viewport, 20, 200), "The root must fill the viewport height");
    const auto& text = layout.explanations[1];
    check(axis(text.width, SizeSource::stretched, 32, 200) && text.width.natural == 32 && text.width.available == 200,
          "A column child's automatic width must stretch across the column");
    check(axis(text.height, SizeSource::content, 20, 20) && text.height.min == 0 && std::isinf(text.height.max),
          "An automatic Text height must be its content height");

    f.styles[1].width = Dimension::points(50);
    f.styles[1].max_width = 40;
    layout = f.explained();
    check(axis(layout.explanations[1].width, SizeSource::fixed, 50, 40, true) && layout.explanations[1].width.max == 40,
          "A fixed width that max_width clamps must report the limit");

    f.styles[1].max_width = std::numeric_limits<float>::infinity();
    f.styles[1].width = Dimension::percent(25);
    layout = f.explained();
    check(axis(layout.explanations[1].width, SizeSource::percent, 50, 50), "A percentage must resolve against 200");

    f.styles[1].width = Dimension::fit_content();
    layout = f.explained({20, 200});
    check(axis(layout.explanations[1].width, SizeSource::fit_content, 32, 20) &&
              layout.explanations[1].width.min == 8 && layout.explanations[1].width.max == 32,
          "A fit-content width must report its intrinsic range and the space it took");
    check(axis(layout.explanations[1].height, SizeSource::content, 40, 40),
          "A wrapped height must be measured at the box's width");

    const auto align = f.styles[0].align;
    f.styles[0].align = Align::center;
    f.styles[1].width = {};
    layout = f.explained({20, 200});
    check(axis(layout.explanations[1].width, SizeSource::narrowed, 32, 20) &&
              axis(layout.explanations[1].height, SizeSource::content, 40, 40),
          "A centered automatic width wider than the room must report that it was narrowed, and wrap");
    f.styles[0].align = align;

    f.styles[1].width = Dimension::points(60);
    f.styles[1].aspect_ratio = 2;
    layout = f.explained();
    check(axis(layout.explanations[1].height, SizeSource::aspect_ratio, 30, 30),
          "A height that follows the width must report the ratio");
}

void flex_and_offsets() {
    Fixture f(box({box(), box(), box()}));
    f.styles[0].direction = FlexDirection::row;
    f.styles[0].width = Dimension::points(100);
    f.styles[1].width = Dimension::points(20);
    f.styles[1].grow = 1;
    f.styles[2].width = Dimension::points(50);
    f.styles[3].position = Position::absolute;
    f.styles[3].left = 10.f;
    f.styles[3].right = 30.f;
    auto layout = f.explained();
    check(axis(layout.explanations[0].width, SizeSource::fixed, 100, 100), "The root's fixed width must hold");
    check(axis(layout.explanations[1].width, SizeSource::grown, 20, 50), "A growing child must report growth");
    check(axis(layout.explanations[1].height, SizeSource::stretched, 0, 200),
          "A row child's automatic height must stretch");
    check(axis(layout.explanations[2].width, SizeSource::fixed, 50, 50), "A fixed child must keep its width");
    check(axis(layout.explanations[3].width, SizeSource::offsets, 0, 60) &&
              layout.explanations[3].width.available == 100,
          "An absolute box between offsets must report them");

    f.styles[1].grow = 0;
    f.styles[1].width = Dimension::points(80);
    f.styles[1].shrink = 1;
    layout = f.explained();
    check(axis(layout.explanations[1].width, SizeSource::shrunk, 80, 50), "A shrinking child must report it");
}

bool issue(const LayoutResult& layout, std::size_t box, std::string_view code, std::string_view path) {
    const auto& issues = layout.explanations[box].issues;
    return std::any_of(issues.begin(), issues.end(), [&](const Diagnostic& d) {
        return d.code == code && d.path == path && d.severity == Severity::warning && !d.message.empty();
    });
}
std::size_t issues(const LayoutResult& layout) {
    std::size_t count = 0;
    for (const auto& explanation : layout.explanations) count += explanation.issues.size();
    return count;
}

void diagnostics() {
    // A 30-unit row holding a 50-unit box overflows, and so does text wrapped past a fixed height.
    Fixture f(box({box({box(), label("abcdefgh")})}));
    f.styles[1].direction = FlexDirection::row;
    f.styles[1].width = Dimension::points(30);
    f.styles[2].width = Dimension::points(50);
    f.styles[3].width = Dimension::points(20);
    f.styles[3].height = Dimension::points(20);
    auto layout = f.explained();
    check(issue(layout, 1, "layout_overflow", "/nodes/1/width") &&
              !issue(layout, 1, "layout_overflow", "/nodes/1/height"),
          "A row too narrow for its children must report horizontal overflow");
    check(issue(layout, 3, "layout_overflow", "/nodes/3/height") &&
              !issue(layout, 3, "layout_overflow", "/nodes/3/width"),
          "Text wrapped taller than its fixed height must overflow it");
    check(issue(layout, 2, "layout_constraint_unmet", "/nodes/2/width"),
          "A fixed width beyond the space offered must name its declaration");
    const auto plain = f.compute({200, 200}, false);
    check(plain && plain.diagnostics.empty(), "An unexplained pass must report no layout diagnostics");
    const auto warned = f.compute({200, 200}, true);
    check(warned && warned.diagnostics.size() == issues(*warned.value),
          "The result's warnings must be the explanations' issues");

    f.styles[1].overflow = Overflow::scroll;
    layout = f.explained();
    check(!issue(layout, 1, "layout_overflow", "/nodes/1/width") &&
              !issue(layout, 2, "layout_constraint_unmet", "/nodes/2/width"),
          "Content past a scroll box's edge is scrolled, not reported");
    f.styles[1].overflow = Overflow::clip;
    layout = f.explained();
    check(!issue(layout, 1, "layout_overflow", "/nodes/1/width") &&
              issue(layout, 2, "layout_constraint_unmet", "/nodes/2/width"),
          "A clipping box hides its overflow, but a child's unmet size is still reported");

    // A minimum that raises a box past its parent names the minimum.
    f.styles[1].overflow = Overflow::visible;
    f.styles[2].width = Dimension::points(10);
    f.styles[2].min_width = 40;
    layout = f.explained();
    check(issue(layout, 2, "layout_constraint_unmet", "/nodes/2/min_width"), "A raising minimum must be named");

    // A percentage height against a content-sized parent is automatic.
    Fixture g(box({box({box()})}));
    g.styles[2].height = Dimension::percent(50);
    layout = g.explained();
    check(issue(layout, 2, "percentage_indefinite", "/nodes/2/height") &&
              !issue(layout, 2, "percentage_indefinite", "/nodes/2/width"),
          "A percentage of a content-sized height must be reported");
    g.styles[1].height = Dimension::points(40);
    check(issues(g.explained()) == 0, "A definite parent height must resolve the percentage");
}

void measures() {
    Fixture f(box({label("abcd abcd"), label("ab")}));
    f.styles[1].width = Dimension::points(40);
    const auto layout = f.explained();
    check(layout.explanations[0].measures == 0, "A box must report no text measurements");
    check(layout.explanations[1].measures > 0 && layout.explanations[2].measures > 0,
          "Each Text must report its own measurements");
    check(axis(layout.explanations[1].height, SizeSource::content, 40, 40),
          "A fixed-width Text must wrap and report its content height");
}

void inspection() {
    Fixture f(box({label("ab")}));
    const auto explained = f.explained();
    const auto snapshot = take(capture_inspection({f.tree.get(), f.styles, &explained}));
    check(snapshot.elements[1].geometry && snapshot.elements[1].geometry->explanation == explained.explanations[1],
          "Inspection must carry an explained layout's records");
    const auto plain = f.layout(false);
    const auto unexplained = take(capture_inspection({f.tree.get(), f.styles, &plain}));
    check(unexplained.elements[1].geometry && !unexplained.elements[1].geometry->explanation,
          "Inspection of an unexplained layout must record none");

    // Layout warnings join the snapshot's diagnostics with the node's source offset.
    const auto sourced = take(load_document_with_sources(
        R"({"version":1,"root":{"type":"Box","children":[{"type":"Box","id":"narrow","children":[{"type":"Box"}]}]}})",
        "narrow.json"));
    const auto tree = take(UiTree::create(sourced.document));
    std::vector<ResolvedStyle> styles(tree->size());
    styles[1].width = Dimension::points(10);
    styles[2].width = Dimension::points(50);
    PlaceholderTextShaper text;
    LayoutInput input{tree.get(), styles, {200, 200}, &text};
    input.explain = true;
    const auto layout = take(compute_layout(input));
    const auto located = take(capture_inspection({tree.get(), styles, &layout, &sourced.sources}));
    const auto overflow = std::find_if(located.diagnostics.begin(), located.diagnostics.end(),
                                       [](const Diagnostic& d) { return d.code == "layout_overflow"; });
    check(overflow != located.diagnostics.end() && overflow->path == "/nodes/1/width" &&
              overflow->byte_offset == sourced.sources.nodes[1].span.begin,
          "A layout warning must carry its node's source offset");
}

} // namespace

int main() {
    try {
        sources();
        flex_and_offsets();
        measures();
        diagnostics();
        inspection();
        std::cout << "Layout explanations of declared, intrinsic, ratio, stretched, flexed, offset and viewport sizes, "
                     "limits, text measurements, layout diagnostics and inspection passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
