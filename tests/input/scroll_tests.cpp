#include <kumihimo/input/scroll.hpp>
#include <kumihimo/render/paint.hpp>
#include "../check.hpp"
#include <iostream>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>

using kumihimo::test::check;
using kumihimo::test::has;
using kumihimo::Dimension;
using kumihimo::Point;
using kumihimo::Rect;

namespace {

kumihimo::UiNode box(std::vector<kumihimo::UiNode> children = {}) {
    kumihimo::UiNode result;
    result.children = std::move(children);
    return result;
}
kumihimo::UiNode button(std::string action) {
    auto label = box();
    label.kind = kumihimo::NodeKind::text;
    label.properties["text"] = std::string("item");
    auto result = box({std::move(label)});
    result.events["activate"] = std::move(action);
    return result;
}

// Preorder: 0 scrolling root, 1 list, buttons 2/4/6/8 with labels 3/5/7/9, 10 spacer.
// The root's viewport is 60x40 with extent 60; the list's is 60x30 with extent 80.
struct Fixture {
    std::unique_ptr<kumihimo::UiTree> tree;
    std::vector<kumihimo::ResolvedStyle> styles;
    std::vector<Point> offsets;
    mutable kumihimo::PlaceholderTextShaper shaper;
    kumihimo::LayoutResult layout;

    Fixture() {
        kumihimo::UiDocument document;
        document.root = box({box({button("a"), button("b"), button("c"), button("d")}), box()});
        auto created = kumihimo::UiTree::create(document, {{"a", "b", "c", "d"}});
        check(static_cast<bool>(created), "Fixture tree rejected");
        tree = std::move(*created.value);
        styles.resize(tree->size());
        offsets.resize(tree->size());
        for (std::size_t i = 0; i < styles.size(); ++i)
            styles[i].background = {0.1f * static_cast<float>(i % 10), 0.5f, 0.5f, 1};
        styles[0].overflow = kumihimo::Overflow::scroll;
        styles[1].overflow = kumihimo::Overflow::scroll;
        styles[1].height = Dimension::points(30);
        for (std::size_t i : {2, 4, 6, 8}) styles[i].height = Dimension::points(20);
        styles[10].height = Dimension::points(30);
        compute();
    }
    void compute() {
        auto result = kumihimo::compute_layout({tree.get(), styles, {60, 40}, &shaper, offsets});
        check(static_cast<bool>(result), "Fixture layout rejected");
        layout = std::move(*result.value);
    }
    void apply(const std::vector<kumihimo::ScrollUpdate>& updates) {
        for (const auto& update : updates) offsets[update.container.index] = update.offset;
        compute();
    }
    kumihimo::NodeHandle node(std::uint32_t index) const { return {tree->root().tree, index}; }
    kumihimo::HitTestInput input() const { return {tree.get(), styles, &layout}; }
    kumihimo::ScrollRouteResult route(Point position, Point delta) const {
        auto result = kumihimo::route_scroll(input(), {position, delta});
        check(result && result.diagnostics.empty(), "Valid scroll rejected");
        return std::move(*result.value);
    }
    std::vector<kumihimo::ScrollUpdate> reveal(std::uint32_t index) const {
        auto result = kumihimo::scroll_into_view(input(), node(index));
        check(result && result.diagnostics.empty(), "Valid scroll-into-view rejected");
        return std::move(*result.value);
    }
    float top(std::uint32_t index) const { return layout.boxes.at(index).border_box.origin.y; }
};

bool inside(const Rect& rect, Point point) {
    return point.x >= rect.origin.x && point.x < rect.origin.x + rect.size.width && point.y >= rect.origin.y &&
           point.y < rect.origin.y + rect.size.height;
}

// The topmost background painted at each sample must be the hit target's border box. Every box paints an
// opaque background and none is disabled, so paint and input must agree everywhere, including clip edges.
void check_agreement(const Fixture& f, std::string_view what) {
    auto paint = kumihimo::build_paint_list({f.tree.get(), f.styles, &f.layout, &f.shaper});
    check(static_cast<bool>(paint), "Scrolled paint rejected");
    for (float y = -4; y < 44; y += 0.5f) {
        for (float x : {1.0f, 30.0f, 59.5f}) {
            const Point point{x, y};
            std::optional<Rect> clip;
            std::optional<Rect> painted;
            for (const auto& command : paint.value->commands) {
                if (const auto* push = std::get_if<kumihimo::PushClip>(&command))
                    clip = push->rect;
                else if (std::holds_alternative<kumihimo::PopClip>(command))
                    clip.reset();
                else if (const auto* rect = std::get_if<kumihimo::DrawRect>(&command);
                         rect && inside(rect->rect, point) && (!clip || inside(*clip, point)))
                    painted = rect->rect;
            }
            const auto hit = kumihimo::hit_test(f.input(), point);
            check(static_cast<bool>(hit), "Hit query rejected");
            std::optional<Rect> target;
            if (hit.value->target) {
                for (const auto& box : f.layout.boxes)
                    if (box.node == *hit.value->target) target = box.border_box;
            }
            check(painted == target, std::string(what) + ": paint and hit testing disagree");
        }
    }
}

void routing_chains_per_axis() {
    Fixture f;
    check(f.layout.boxes[1].scroll_limit() == Point{0, 50} && f.layout.boxes[0].scroll_limit() == Point{0, 20},
          "Fixture limits differ");
    check_agreement(f, "unscrolled");

    auto routed = f.route({30, 25}, {0, 25});
    check(routed.target == f.node(4) || routed.target == f.node(5), "Scroll must hit the second item");
    check(routed.updates == std::vector<kumihimo::ScrollUpdate>{{f.node(1), {0, 25}}} && routed.remaining == Point{},
          "The innermost scroll box must consume the delta it can");
    f.apply(routed.updates);
    check(f.top(2) == -25 && f.top(6) == 15, "Items must move by the applied offset");
    check_agreement(f, "list scrolled");

    routed = f.route({30, 10}, {3, 40});
    check(routed.updates == std::vector<kumihimo::ScrollUpdate>{{f.node(1), {0, 50}}, {f.node(0), {0, 15}}} &&
              routed.remaining == Point{3, 0},
          "Leftover delta must chain outward per axis and report what nothing consumed");
    f.apply(routed.updates);
    check(f.top(1) == -15 && f.top(8) == -5 && f.top(10) == 15, "Nested offsets must compose");
    check_agreement(f, "both scrolled");

    routed = f.route({30, 20}, {0, 10});
    check(routed.target == f.node(10) && routed.updates == std::vector<kumihimo::ScrollUpdate>{{f.node(0), {0, 20}}},
          "Outside the list, only the root may scroll");
    routed = f.route({30, 10}, {0, -60});
    check(routed.updates == std::vector<kumihimo::ScrollUpdate>{{f.node(1), {0, 0}}, {f.node(0), {0, 5}}} &&
              routed.remaining == Point{},
          "Negative deltas must chain toward the start");
    routed = f.route({30, 10}, {0, -70});
    check(routed.updates.size() == 2 && routed.updates[1].offset == Point{} && routed.remaining == Point{0, -5},
          "Both limits reached must leave the remainder");

    auto miss = f.route({70, 10}, {0, 5});
    check(!miss.target && miss.updates.empty() && miss.remaining == Point{0, 5}, "A miss must not scroll");

    f.styles[1].visibility = kumihimo::Visibility::hidden;
    f.compute();
    routed = f.route({30, 10}, {0, 100});
    check((routed.target == f.node(8) || routed.target == f.node(9)) &&
              routed.updates == std::vector<kumihimo::ScrollUpdate>{{f.node(0), {0, 20}}},
          "A hidden scroll box must not receive scrolling over its visible items");
}

void reveal_minimal_nested_and_oversized() {
    Fixture f;
    check(f.reveal(2).empty() && f.reveal(1).empty(), "Visible targets must not scroll");
    check(f.reveal(8) == std::vector<kumihimo::ScrollUpdate>{{f.node(1), {0, 50}}},
          "Reveal must align the trailing edge");
    check(f.reveal(10) == std::vector<kumihimo::ScrollUpdate>{{f.node(0), {0, 20}}}, "Reveal must scroll the root");

    f.offsets[0] = {0, 20};
    f.compute();
    check(f.reveal(4) == std::vector<kumihimo::ScrollUpdate>{{f.node(1), {0, 10}}, {f.node(0), {0, 10}}},
          "Outer boxes must reveal the position adjusted by inner offsets");
    f.apply(f.reveal(4));
    check(f.top(1) == -10 && f.top(4) == 0, "Revealed item must start at the visible top");
    check(f.reveal(4).empty(), "A revealed target must be stable");
    check(f.reveal(2) == std::vector<kumihimo::ScrollUpdate>{{f.node(1), {0, 0}}, {f.node(0), {0, 0}}},
          "Reveal must align the leading edge");

    f.styles[6].height = Dimension::points(45);
    f.offsets = std::vector<Point>(f.tree->size());
    f.compute();
    check(f.reveal(6) == std::vector<kumihimo::ScrollUpdate>{{f.node(1), {0, 40}}},
          "A target larger than a viewport must align its leading edge");
    f.offsets[1] = {0, 50};
    f.compute();
    check(f.reveal(6).empty(), "A target that fills the viewport must stay where it was scrolled to");
    f.offsets[1] = {0, 60};
    f.compute();
    check(f.reveal(6) == std::vector<kumihimo::ScrollUpdate>{{f.node(1), {0, 40}}},
          "A larger target that leaves some of the viewport empty must align its leading edge");
}

// With fractional geometry the revealed edge lands within float rounding of the viewport edge; revealing
// again must still request no change, so hosts can treat an empty reveal as "in view".
void reveal_is_stable_under_rounding() {
    for (int step = 1; step < 10; ++step) {
        Fixture f;
        for (std::size_t i : {2, 4, 6, 8}) f.styles[i].height = Dimension::points(20 + 0.1f * static_cast<float>(step));
        f.styles[1].margin = {0.3f * static_cast<float>(step), 0, 0, 0};
        f.compute();
        for (std::uint32_t target : {8u, 6u, 2u, 10u, 4u}) {
            f.apply(f.reveal(target));
            check(f.reveal(target).empty(), "A revealed target must be stable under rounding");
        }
    }
}

// A scroll box of 100 by 50 at the root whose rows are 10 units high, revealing past what sticky boxes hold.
struct Held {
    std::unique_ptr<kumihimo::UiTree> tree;
    std::vector<kumihimo::ResolvedStyle> styles;
    std::vector<Point> offsets;
    kumihimo::PlaceholderTextShaper shaper;
    kumihimo::LayoutResult layout;

    explicit Held(std::vector<kumihimo::UiNode> children) {
        kumihimo::UiDocument document;
        document.root = box(std::move(children));
        tree = std::move(*kumihimo::UiTree::create(document).value);
        styles.resize(tree->size());
        offsets.resize(tree->size());
        for (std::size_t i = 1; i < styles.size(); ++i)
            if (tree->children(node(i)).empty()) styles[i].height = Dimension::points(10);
        styles[0].width = Dimension::points(100);
        styles[0].height = Dimension::points(50);
        styles[0].overflow = kumihimo::Overflow::scroll;
    }
    kumihimo::NodeHandle node(std::size_t index) const {
        return {tree->root().tree, static_cast<std::uint32_t>(index)};
    }
    kumihimo::ResolvedStyle& hold(std::size_t index) {
        styles[index].position = kumihimo::Position::sticky;
        return styles[index];
    }
    void at(Point offset) {
        offsets[0] = offset;
        auto result = kumihimo::compute_layout({tree.get(), styles, {100, 50}, &shaper, offsets});
        check(static_cast<bool>(result), "Sticky fixture layout rejected");
        layout = std::move(*result.value);
    }
    // The root's offset once the target is revealed from `from`. Revealing it again must request nothing.
    Point reveal(std::size_t target, Point from) {
        at(from);
        for (const bool again : {false, true}) {
            const auto updates = kumihimo::scroll_into_view({tree.get(), styles, &layout}, node(target));
            check(updates && (!again || updates.value->empty()), "A target revealed past a sticky box must be stable");
            for (const auto& update : *updates.value) offsets[update.container.index] = update.offset;
            at(offsets[0]);
        }
        return layout.boxes[0].scroll->offset;
    }
};

void reveal_clears_sticky_boxes() {
    Held table(std::vector<kumihimo::UiNode>(21));
    table.hold(1).top = 0.f;
    check(table.reveal(5, {0, 100}) == Point{0, 30} && table.layout.boxes[5].border_box.origin.y == 10,
          "A row above must stop under the sticky header");
    check(table.reveal(5, {0, 35}) == Point{0, 30}, "A row partly under the header must come out of it");
    check(table.reveal(5, {0, 20}) == Point{0, 20}, "A row in view beside the header must not move");
    check(table.reveal(15, {0, 0}) == Point{0, 100}, "A row below must still stop at the bottom edge");
    check(table.reveal(2, {0, 100}) == Point{0, 0}, "The first row must stop below the header in its own place");
    check(table.reveal(1, {0, 100}) == Point{0, 100}, "A held header is in view");
    table.styles[5].height = Dimension::points(45);
    check(table.reveal(5, {0, 0}) == Point{0, 30}, "A row larger than the room must align its top below the header");
    check(table.reveal(5, {0, 33}) == Point{0, 33}, "A row that fills the room below the header must stay");
    table.styles[1].height = Dimension::points(60);
    check(table.reveal(8, {0, 200}) == Point{0, 155}, "A header larger than the viewport must cover nothing");
    table.styles[1].height = Dimension::points(10);
    table.styles[1].visibility = kumihimo::Visibility::hidden;
    check(table.reveal(8, {0, 200}) == Point{0, 105}, "A hidden header must cover nothing");

    // A footer covers the bottom edge, and a trailing row stops above it.
    Held footer(std::vector<kumihimo::UiNode>(21));
    footer.hold(21).bottom = 0.f;
    check(footer.reveal(15, {0, 0}) == Point{0, 110}, "A row below must stop above a sticky footer");
    check(footer.reveal(5, {0, 100}) == Point{0, 40}, "A footer must not cover the top edge");

    // Headers of different heights that hand over: only the one that holds the edge at the target's place counts.
    Held flat(std::vector<kumihimo::UiNode>(22));
    flat.hold(1).top = 0.f;
    flat.hold(11).top = 0.f;
    flat.styles[11].height = Dimension::points(30);
    check(flat.reveal(5, {0, 180}) == Point{0, 30}, "A later header must not cover a row before it");
    check(flat.reveal(14, {0, 190}) == Point{0, 120}, "The tallest header held there must cover the edge");

    // Two sections of a header and nine rows: 1 with 2 to 11, and 12 with 13 to 22.
    const auto section = [] { return box(std::vector<kumihimo::UiNode>(10)); };
    Held sections({section(), section()});
    sections.hold(2).top = 0.f;
    sections.styles[2].height = Dimension::points(30);
    sections.hold(13).top = 0.f;
    check(sections.reveal(17, {0, 170}) == Point{0, 150}, "Only the header of the row's own section must cover it");
    check(sections.reveal(5, {0, 170}) == Point{0, 20}, "The header that comes back with its section must cover");

    // A nested scroll box: its header covers its own edge only.
    Held outer({box(std::vector<kumihimo::UiNode>(11)), box(), box(), box(), box(), box()});
    outer.styles[1].height = Dimension::points(40);
    outer.styles[1].overflow = kumihimo::Overflow::scroll;
    outer.hold(2).top = 0.f;
    outer.offsets[1] = {0, 70};
    check(outer.reveal(5, {0, 40}) == Point{0, 10} && outer.layout.boxes[1].scroll->offset.y == 20,
          "An inner header must cover the inner edge alone");

    // One wide row whose first cell holds the left edge, beside a second row without one.
    Held wide({box(std::vector<kumihimo::UiNode>(8)), box(std::vector<kumihimo::UiNode>(8))});
    for (const std::size_t row : {1, 10}) {
        wide.styles[row].width = Dimension::points(320);
        wide.styles[row].direction = kumihimo::FlexDirection::row;
        for (std::size_t cell = row + 1; cell < row + 9; ++cell) wide.styles[cell].width = Dimension::points(40);
    }
    wide.hold(2).left = 0.f;
    check(wide.reveal(5, {200, 0}) == Point{80, 0}, "A sticky first cell must cover the left edge of its row");
    check(wide.reveal(14, {200, 0}) == Point{120, 0}, "A sticky cell must not cover another row");
}

void invalid_input() {
    Fixture f;
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    const auto bad = kumihimo::route_scroll(f.input(), {{nan, 0}, {0, nan}});
    check(!bad && has(bad.diagnostics, "invalid_number", "/position/x") &&
              has(bad.diagnostics, "invalid_number", "/delta/y"),
          "Non-finite scroll values must be rejected");

    Fixture other;
    const auto stale = kumihimo::scroll_into_view(f.input(), other.node(4));
    check(!stale && has(stale.diagnostics, "stale_target", "/target"), "Foreign handles must be rejected");
    f.styles[8].display = kumihimo::Display::none;
    f.compute();
    // A part of a target, relative to its content box: the list's last row is revealed through the list.
    const Fixture fresh;
    const auto part = kumihimo::scroll_into_view(fresh.input(), fresh.node(8), {{0, 15}, {1, 5}});
    const auto whole = kumihimo::scroll_into_view(fresh.input(), fresh.node(8));
    const auto top = kumihimo::scroll_into_view(fresh.input(), fresh.node(8), {{0, 0}, {1, 5}});
    check(part && whole && top && *part.value == *whole.value && !top.value->empty() &&
              top.value->front().offset.y == whole.value->front().offset.y - 15,
          "A part must be revealed by itself");
    check(has(kumihimo::scroll_into_view(fresh.input(), fresh.node(8), {{0, NAN}, {1, 5}}).diagnostics,
              "invalid_number", "/area/origin/y"),
          "A malformed area must be rejected");
    const auto hidden = kumihimo::scroll_into_view(f.input(), f.node(9));
    check(!hidden && has(hidden.diagnostics, "hidden_target", "/target"), "Display-none targets must be rejected");

    f.layout.boxes[1].scroll->offset.y = 51;
    const auto out = kumihimo::route_scroll(f.input(), {{30, 10}, {0, 1}});
    check(!out && has(out.diagnostics, "layout_scroll", "/layout/boxes/1/scroll"),
          "Out-of-range offsets must be rejected");
    f.layout.boxes[1].scroll.reset();
    check(has(kumihimo::validate(f.input()), "layout_scroll", "/layout/boxes/1/scroll"),
          "Missing scroll geometry must be rejected");
}

} // namespace

int main() {
    try {
        routing_chains_per_axis();
        reveal_minimal_nested_and_oversized();
        reveal_is_stable_under_rounding();
        reveal_clears_sticky_boxes();
        invalid_input();
        std::cout << "Scroll routing, chaining, reveal, paint/hit agreement, and rejection checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
