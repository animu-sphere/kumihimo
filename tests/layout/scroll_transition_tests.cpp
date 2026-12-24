#include <kumihimo/layout/scroll_transitions.hpp>
#include "../check.hpp"
#include <iostream>
#include <limits>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;

namespace {
template<class T> T take(Result<T> result) {
    if (!result) throw std::runtime_error(result.diagnostics.front().code + ": " + result.diagnostics.front().message);
    return std::move(*result.value);
}

// A 100x40 scroll box "list" (node 1) around 100x140 content, so offsets reach 100.
struct Fixture {
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    ScrollTransitions transitions;
    explicit Fixture(std::optional<std::string> id = "list") {
        UiDocument document;
        UiNode list, content;
        list.id = std::move(id);
        list.children.push_back(content);
        document.root.children.push_back(list);
        tree = take(UiTree::create(document));
        styles.resize(tree->size());
        styles[1].width = Dimension::points(100);
        styles[1].height = Dimension::points(40);
        styles[1].overflow = Overflow::scroll;
        styles[1].transition = Transition{{.scroll = true}, 1, Easing::linear};
        styles[2].height = Dimension::points(140);
    }
    LayoutResult target(float y) {
        const std::vector<Point> offsets{{}, {0, y}, {}};
        return take(compute_layout({tree.get(), styles, {200, 100}, &text, offsets}));
    }
    std::vector<Diagnostic> accept(float y, double now, std::span<const NodeHandle> direct = {}) {
        return transitions.update(*tree, styles, target(y), now, direct);
    }
    float at(float y, double now) {
        const std::vector<Point> offsets{{}, {0, y}, {}};
        return transitions.present(offsets, now)[1].y;
    }
};

void scrolls() {
    Fixture f;
    check(f.accept(20, 0).empty() && f.at(20, 0) == 20 && !f.transitions.running(0) && !f.transitions.settles_at(),
          "A first layout presents its offset");
    check(f.accept(60, 1).empty(), "A scroll must be accepted");
    check(f.at(60, 1) == 20 && f.at(60, 1.5) == 40 && f.at(60, 2) == 60 && f.at(60, .5) == 20,
          "A scroll eases from the offset it was shown at");
    check(f.transitions.running(1.5) && !f.transitions.running(2) && f.transitions.settles_at() == 2.0,
          "A running scroll reports its end");
    check(f.accept(60, 1.25).empty() && f.at(60, 1.5) == 40, "An unchanged offset continues the running scroll");
    check(f.accept(0, 1.5).empty() && f.at(0, 1.5) == 40 && f.at(0, 2) == 20 && f.at(0, 2.5) == 0,
          "A retargeted scroll starts where it was shown and takes its duration again");
    check(f.accept(500, 3).empty() && f.at(100, 3.5) == 50, "A scroll eases to the offset layout clamped");
    f.transitions.settle();
    check(f.at(100, 3.5) == 100, "Settling presents the offset");
    const auto infinite = std::numeric_limits<double>::infinity();
    check(f.accept(0, 4).empty() && f.at(0, infinite) == 0 && !f.transitions.running(infinite),
          "A non-finite time presents the accepted offset");
    check(f.transitions.present(std::vector<Point>(1), 4.5) == std::vector<Point>(1),
          "Offsets of another count are returned unchanged");
}

void snaps() {
    Fixture f;
    const NodeHandle list = *f.tree->find("list");
    check(f.accept(0, 0).empty() && f.accept(80, 1).empty() && f.accept(30, 1.5, std::span(&list, 1)).empty() &&
              f.at(30, 1.5) == 30 && !f.transitions.running(1.5),
          "A box moved by hand must end its scroll and take its offset at once");
    f.styles[1].transition->duration = 0;
    check(f.accept(0, 2).empty() && f.at(0, 2) == 0, "A zero duration presents the offset");
    f.styles[1].transition->delay = .5f;
    check(f.accept(50, 3).empty() && f.at(50, 3.25) == 0 && f.at(50, 3.5) == 50, "A delay holds the start");
    f.styles[1].transition.reset();
    check(f.accept(0, 4).empty() && f.at(0, 4) == 0, "A box that does not name `scroll` presents its offset");
    Fixture unnamed{std::nullopt};
    check(unnamed.accept(0, 0).empty() && unnamed.accept(50, 1).empty() && unnamed.at(50, 1) == 50,
          "A box without an ID presents its offset");
}

void rejects() {
    Fixture f;
    check(f.accept(0, 1).empty() && f.accept(50, 2).empty(), "Accepted");
    check(has(f.accept(0, 1), "transition_time", "/now"), "Time must not go back");
    check(has(f.transitions.update(*f.tree, std::span(f.styles).first(1), f.target(0), 3), "transition_style_count",
              "/styles"),
          "Styles of another tree must be rejected");
    auto stale = f.target(0);
    stale.boxes[1].node.index = 9;
    check(has(f.transitions.update(*f.tree, f.styles, stale, 3), "transition_layout", "/layout/boxes/1"),
          "A box outside the tree must be rejected");
    check(f.at(50, 2.5) == 25, "A rejected update must change nothing");
    f.transitions.clear();
    check(f.accept(0, 0).empty() && f.at(0, 0) == 0, "A cleared history must accept any time and ease nothing");
}
} // namespace

int main() {
    try {
        scrolls();
        snaps();
        rejects();
        std::cout << "Scroll transition easing, retargeting, direct, snapping and rejection checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
