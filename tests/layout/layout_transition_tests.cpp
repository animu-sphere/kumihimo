#include <kumihimo/layout/layout_transitions.hpp>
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
UiNode box(std::optional<std::string> id, std::vector<UiNode> children = {}) {
    UiNode result;
    result.id = std::move(id);
    result.children = std::move(children);
    return result;
}
constexpr Transition moving{{.layout = true}, 1, Easing::linear};

// A column (node 1, "list") of two 40x20 boxes: "first" (node 2) and "second" (node 3).
struct Fixture {
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutTransitions transitions;
    explicit Fixture(UiNode root) {
        UiDocument document;
        document.root = std::move(root);
        tree = take(UiTree::create(document));
        styles.resize(tree->size());
    }
    Fixture() : Fixture(box(std::nullopt, {box("list", {box("first"), box("second")})})) {
        styles[1].align = Align::start;
        for (const std::size_t child : {2, 3}) {
            styles[child].width = Dimension::points(40);
            styles[child].height = Dimension::points(20);
            styles[child].transition = moving;
        }
    }
    LayoutResult target(std::span<const Point> offsets = {}) {
        return take(compute_layout({tree.get(), styles, {200, 100}, &text, offsets}));
    }
    // Accepts the current styles' layout at `now`.
    void accept(double now, std::span<const Point> offsets = {}) {
        const auto errors = transitions.update(*tree, styles, target(offsets), now);
        check(errors.empty(), "An accepted layout must be accepted");
    }
    // The presented layout at `now`.
    LayoutResult shown(double now, std::span<const Point> offsets = {}) {
        const auto presented = transitions.present(styles, now);
        return take(compute_layout({tree.get(), presented, {200, 100}, &text, offsets}));
    }
    Rect at(std::size_t node, double now) { return shown(now).boxes[node].visual_bounds(); }
};

void moves() {
    Fixture f;
    f.accept(0);
    check(!f.transitions.running(0) && !f.transitions.settles_at(), "A first layout presents its allocation");
    f.styles[2].height = Dimension::points(40);
    f.accept(1);
    check(f.at(3, 1) == Rect{{0, 20}, {40, 20}}, "A moved box starts at its last presented rectangle");
    check(f.at(3, 1.5) == Rect{{0, 30}, {40, 20}}, "A moved box eases toward its allocation");
    check(f.shown(1.5).boxes[3].border_box == Rect{{0, 40}, {40, 20}}, "The allocation is the accepted one");
    check(f.at(3, 2) == Rect{{0, 40}, {40, 20}} && !f.transitions.running(2), "A move ends at its allocation");
    check(f.transitions.running(1.5) && f.transitions.settles_at() == 2.0, "A running move reports its end");
    check(f.at(3, .5) == Rect{{0, 20}, {40, 20}}, "Times before the start present the start rectangle");
    check(f.transitions.present(f.styles, 2) == f.styles, "A settled presentation returns the styles unchanged");
    SharedStyles targets;
    for (const auto& style : f.styles) targets.push_back(std::make_shared<const ResolvedStyle>(style));
    const auto shared = f.transitions.present_shared(targets, 1.5);
    check(StyleView(shared) == f.transitions.present(f.styles, 1.5) && shared[2] != targets[2] &&
              shared[3] != targets[3] && shared[0] == targets[0] && shared[1] == targets[1],
          "A shared presentation copies only the styles of moving boxes");
    check(f.transitions.present(std::span(f.styles).first(2), 1.5).size() == 2,
          "Styles of another count are returned unchanged");

    // A resized box scales about its origin.
    check(f.at(2, 1.5) == Rect{{0, 0}, {40, 30}}, "A resized box eases its extent");

    // Presented boxes hit, clip and observe where they are shown.
    const auto presented = f.transitions.present(f.styles, 1.5);
    const auto shown = f.shown(1.5);
    const auto hit = take(hit_test({f.tree.get(), presented, &shown}, {10, 35}));
    check(hit.target == f.tree->find("second"), "Input finds a box where it is presented, not at its allocation");
}

void retargets() {
    Fixture f;
    f.accept(0);
    f.styles[2].height = Dimension::points(40);
    f.accept(1);
    f.accept(1.25);
    check(f.at(3, 1.5) == Rect{{0, 30}, {40, 20}}, "An unchanged allocation continues the running move");
    f.styles[2].height = Dimension::points(20);
    f.accept(1.5);
    check(f.at(3, 1.5) == Rect{{0, 30}, {40, 20}}, "A retargeted move starts where it was presented");
    check(f.at(3, 2) == Rect{{0, 25}, {40, 20}} && f.transitions.settles_at() == 2.5,
          "A retargeted move restarts its duration toward the new allocation");
    f.transitions.settle();
    check(f.at(3, 2) == Rect{{0, 20}, {40, 20}} && !f.transitions.running(2), "Settling presents the allocations");
}

void delays() {
    Fixture f;
    f.styles[3].transition->delay = .5f;
    f.accept(0);
    f.styles[2].height = Dimension::points(40);
    f.accept(1);
    check(f.at(3, 1.5) == Rect{{0, 20}, {40, 20}} && f.at(3, 2) == Rect{{0, 30}, {40, 20}} &&
              f.at(3, 2.5) == Rect{{0, 40}, {40, 20}} && f.transitions.settles_at() == 2.5,
          "A delayed move must stay at its start through the delay, then take its duration");
    // A curve that draws back past an empty box keeps some of its extent.
    f.styles[2].transition->curve = CubicBezier{.5f, -4, .5f, 1};
    f.accept(3);
    f.styles[2].height = Dimension::points(80);
    f.accept(4);
    const auto drawn = f.at(2, 4.3).size.height;
    check(drawn > 0 && drawn < 40 && f.at(2, 5).size.height == 80,
          "A curve may draw a box back but never turn it over");
}

void snaps() {
    // Without an ID, a declaration or a duration, or on entering, a box presents its allocation.
    for (int variant = 0; variant < 3; ++variant) {
        Fixture f(box(
            std::nullopt,
            {box("list", {box("first"), box(variant == 0 ? std::nullopt : std::optional<std::string>("second"))})}));
        f.styles[1].align = Align::start;
        for (const std::size_t child : {2, 3}) {
            f.styles[child].width = Dimension::points(40);
            f.styles[child].height = Dimension::points(20);
            f.styles[child].transition = moving;
        }
        if (variant == 1) f.styles[3].transition = Transition{{.opacity = true}, 1, Easing::linear};
        if (variant == 2) f.styles[3].transition = Transition{{.layout = true}, 0, Easing::linear};
        f.accept(0);
        f.styles[2].height = Dimension::points(40);
        f.accept(1);
        check(f.at(3, 1.5) == Rect{{0, 40}, {40, 20}}, "An unnamed, undeclared or instant box snaps");
    }
    Fixture f;
    f.accept(0);
    f.transitions.clear();
    f.styles[2].height = Dimension::points(40);
    f.accept(1);
    check(f.at(3, 1) == Rect{{0, 40}, {40, 20}}, "A forgotten box snaps like an entering one");
}

void frames() {
    // A moving list carries its children: they stay still within it.
    Fixture f(box(std::nullopt, {box("spacer"), box("list", {box("first"), box("second")})}));
    f.styles[1].height = Dimension::points(10);
    f.styles[2].align = Align::start;
    f.styles[2].transition = moving;
    for (const std::size_t child : {3, 4}) {
        f.styles[child].width = Dimension::points(40);
        f.styles[child].height = Dimension::points(20);
        f.styles[child].transition = moving;
    }
    f.accept(0);
    f.styles[1].height = Dimension::points(30);
    f.accept(1);
    const auto shown = f.shown(1.5);
    check(shown.boxes[2].visual_bounds().origin.y == 20 && shown.boxes[4].visual_bounds().origin.y == 40,
          "Children move with the frame they are measured in");
    check(f.transitions.present(f.styles, 1.5)[4].transform == BoxTransform{},
          "A box that keeps its place in a moving frame has no motion of its own");

    // The box's own transform is kept inside the motion.
    f.styles[4].transform = {{5, 0}, {2, 1}};
    f.accept(1.5);
    f.styles[3].height = Dimension::points(40);
    f.accept(2);
    check(f.transitions.present(f.styles, 2.5)[4].transform == BoxTransform{{5, -10}, {2, 1}},
          "The motion applies after the style's own transform");
}

void scrolling() {
    // Scrolling a list moves nothing.
    Fixture f;
    f.styles[1].height = Dimension::points(30);
    f.styles[1].overflow = Overflow::scroll;
    f.accept(0);
    const std::vector<Point> scrolled{{}, {0, 10}, {}, {}};
    f.accept(1, scrolled);
    check(!f.transitions.running(1), "Scrolling starts no move");

    // A sticky box follows scrolling, so it presents its allocation.
    Fixture sticky;
    sticky.styles[1].height = Dimension::points(30);
    sticky.styles[1].overflow = Overflow::scroll;
    sticky.styles[2].position = Position::sticky;
    sticky.styles[2].top = 0.f;
    sticky.accept(0);
    sticky.styles[3].height = Dimension::points(30);
    sticky.styles[2].height = Dimension::points(10);
    sticky.accept(1);
    check(sticky.transitions.present(sticky.styles, 1.5)[2].transform == BoxTransform{},
          "A sticky box presents its allocation");
    check(sticky.transitions.present(sticky.styles, 1.5)[3].transform != BoxTransform{},
          "Its moved sibling still eases");
}

void rejects() {
    Fixture f;
    f.accept(0);
    f.styles[2].height = Dimension::points(40);
    f.accept(1);
    const auto layout = f.target();
    check(has(f.transitions.update(*f.tree, std::span(f.styles).first(3), layout, 2), "transition_style_count",
              "/styles"),
          "A style count other than the node count is rejected");
    check(has(f.transitions.update(*f.tree, f.styles, layout, .5), "transition_time", "/now"),
          "A time earlier than the previous update is rejected");
    auto broken = layout;
    broken.boxes[1].parent = 3;
    check(has(f.transitions.update(*f.tree, f.styles, broken, 2), "transition_layout", "/layout/boxes/1"),
          "A layout whose parents follow their children is rejected");
    check(f.at(3, 1.5) == Rect{{0, 30}, {40, 20}}, "A rejected update keeps the running move");
}

} // namespace

int main() {
    try {
        moves();
        retargets();
        delays();
        snaps();
        frames();
        scrolling();
        rejects();
        std::cout << "Layout transitions: moves, resizes, hits, retargeting, continuation, settling, snapping, "
                     "frames, own transforms, scrolling, sticky boxes and rejection passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
