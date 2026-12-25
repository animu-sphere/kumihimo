#include <kumihimo/layout/layout_box.hpp>
#include <kumihimo/input/pointer.hpp>
#include "../../src/detail/layout_pass.hpp"
#include "../../src/detail/tree_match.hpp"
#include "../../src/detail/layout_snapshot.hpp"
#include "../check.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using kumihimo::test::check;
using kumihimo::test::has;

namespace {

void resolved_style() {
    check(kumihimo::validate(kumihimo::ResolvedStyle{}).empty(), "Primitive defaults rejected");
    kumihimo::ResolvedStyle style;
    style.width = kumihimo::Dimension::points(std::nanf(""));
    style.min_width = 10;
    style.max_width = 5;
    style.max_height = std::nanf("");
    style.padding.left = -1;
    style.opacity = 2;
    style.direction = static_cast<kumihimo::FlexDirection>(7);
    style.background.a = std::numeric_limits<float>::infinity();
    style.text.size = 0;
    const auto errors = kumihimo::validate(style, "/styles/4");
    check(has(errors, "invalid_number", "/styles/4/width/value"), "Non-finite width accepted");
    check(has(errors, "conflicting_constraints", "/styles/4/min_width"), "min > max accepted");
    check(has(errors, "invalid_number", "/styles/4/max_height"), "NaN maximum accepted");
    check(has(errors, "out_of_range", "/styles/4/padding/left"), "Negative padding accepted");
    check(has(errors, "out_of_range", "/styles/4/opacity"), "Opacity range unchecked");
    check(has(errors, "unknown_value", "/styles/4/direction"), "Unknown enum accepted");
    check(has(errors, "invalid_number", "/styles/4/background/a"), "Non-finite color accepted");
    check(has(errors, "out_of_range", "/styles/4/text/size"), "Zero font size accepted");
    check(errors.size() == 8, "Each invalid value should report exactly once");
    const auto conflict = std::find_if(errors.begin(), errors.end(),
                                       [](const auto& error) { return error.code == "conflicting_constraints"; });
    check(conflict != errors.end() &&
              conflict->message == "min_width exceeds max_width; lower the minimum or raise the maximum.",
          "Constraint message should name both fields");

    // Indexed and nested paths are spelled out only for a diagnostic; their text must not change.
    kumihimo::ResolvedStyle nested;
    nested.grid_rows = {kumihimo::GridTrack::points(1), kumihimo::GridTrack::points(-1)};
    kumihimo::LinearGradient gradient;
    gradient.end = {2, 1};
    gradient.stops = {{0, {}}, {0.5f, {}}, {0.25f, {0, 0, 0, 2}}};
    nested.background_gradient = gradient;
    nested.background_procedural = kumihimo::ProceduralFill{"test:fill", {1.0f, kumihimo::Point{0, std::nanf("")}}};
    nested.text.line_height = -1;
    const auto paths = kumihimo::validate(nested, std::string("/nodes/12"));
    check(has(paths, "out_of_range", "/nodes/12/grid_rows/1/value"), "Grid track index path changed");
    check(has(paths, "out_of_range", "/nodes/12/background_gradient/end/x"), "Gradient endpoint path changed");
    check(has(paths, "invalid_gradient_stops", "/nodes/12/background_gradient/stops/2/offset"),
          "Gradient stop order path changed");
    check(has(paths, "out_of_range", "/nodes/12/background_gradient/stops/2/color/a"),
          "Gradient stop color path changed");
    check(has(paths, "invalid_number", "/nodes/12/background_procedural/parameters/1/y"),
          "Procedural parameter path changed");
    check(has(paths, "out_of_range", "/nodes/12/text/line_height"), "Text style path changed");
    check(paths.size() == 6, "Each nested invalid value should report exactly once");
    check(has(kumihimo::validate(nested), "out_of_range", "/grid_rows/1/value"), "Default empty base path changed");
}

void layout_input() {
    kumihimo::UiDocument document;
    document.root.children.resize(2);
    auto tree = kumihimo::UiTree::create(document);
    check(static_cast<bool>(tree), "Tree creation failed");
    kumihimo::PlaceholderTextShaper text;
    std::vector<kumihimo::ResolvedStyle> styles(3);
    kumihimo::LayoutInput input{tree.value->get(), styles, {640, 480}, &text};
    check(kumihimo::validate(input).empty(), "Valid layout input rejected");

    styles[1].gap = -4;
    input.styles = std::span(styles).first(2);
    input.viewport.width = std::numeric_limits<float>::infinity();
    input.text = nullptr;
    const auto errors = kumihimo::validate(input);
    check(has(errors, "style_count", "/styles"), "Style count mismatch accepted");
    check(has(errors, "out_of_range", "/styles/1/gap"), "Style errors not located by node index");
    check(has(errors, "invalid_number", "/viewport/width"), "Unbounded viewport accepted");
    check(has(errors, "missing_input", "/text"), "Missing text shaper accepted");
    check(has(kumihimo::validate(kumihimo::LayoutInput{}), "missing_input", "/tree"), "Missing tree accepted");

    styles[1].gap = 0;
    styles[2].overflow = kumihimo::Overflow::scroll;
    std::vector<kumihimo::Point> offsets(3);
    input = {tree.value->get(), styles, {640, 480}, &text, offsets};
    check(kumihimo::validate(input).empty(), "Valid scroll offsets rejected");
    offsets[1].y = std::nanf("");
    input.scroll_offsets = std::span(offsets).first(2);
    const auto scroll = kumihimo::validate(input);
    check(has(scroll, "scroll_count", "/scroll_offsets"), "Scroll offset count mismatch accepted");
    check(has(scroll, "invalid_number", "/scroll_offsets/1/y"), "Non-finite scroll offset accepted");
    styles[2].overflow = static_cast<kumihimo::Overflow>(3);
    check(has(kumihimo::validate(styles[2], "/styles/2"), "unknown_value", "/styles/2/overflow"),
          "Unknown overflow accepted");
}

void box_geometry() {
    kumihimo::LayoutBox box;
    box.border_box = {{10, 20}, {100, 50}};
    box.border = {1, 1, 1, 1};
    box.padding = {2, 3, 4, 5};
    check(box.padding_box() == kumihimo::Rect{{11, 21}, {98, 48}}, "Padding box differs");
    check(box.content_box() == kumihimo::Rect{{16, 23}, {90, 42}}, "Content box differs");
    box.padding.left = 200;
    check(box.content_box() == kumihimo::Rect{{211, 23}, {0, 42}}, "Overconstrained content box must clamp to zero");
}

// A held snapshot skips the layout snapshot checks only while that exact snapshot is held.
void validated_snapshots() {
    kumihimo::UiDocument document;
    kumihimo::UiNode child;
    document.root.children = {child, child};
    const auto tree = std::move(*kumihimo::UiTree::create(document).value);
    std::vector<kumihimo::ResolvedStyle> styles(tree->size());
    for (auto& style : styles) style.padding = {1, 1, 1, 1};
    kumihimo::PlaceholderTextShaper text;
    const auto layout = std::move(*kumihimo::compute_layout({tree.get(), styles, {100, 100}, &text}).value);
    const auto stale = [&](std::span<const kumihimo::ResolvedStyle> candidate, const kumihimo::LayoutResult& boxes) {
        return has(kumihimo::validate(kumihimo::HitTestInput{tree.get(), candidate, &boxes}), "layout_style",
                   "/layout/boxes/1");
    };
    auto changed = styles;
    changed[1].padding.left = 3; // Valid on its own, but not the padding the layout recorded.
    check(!stale(styles, layout) && stale(changed, layout), "The fixture must have a valid and a stale snapshot");

    kumihimo::detail::ValidatedLayout refused;
    check(!refused.hold(tree.get(), changed, &layout) && stale(changed, layout),
          "A stale snapshot must not be held and must still be reported");
    {
        kumihimo::detail::ValidatedLayout held;
        check(held.hold(tree.get(), styles, &layout), "A valid snapshot must be held");
        check(stale(changed, layout), "Other styles beside a held layout must still be checked");
        // The holder's promise is broken here only to observe that a held snapshot is not checked again.
        styles[1].padding.left = 3;
        check(!stale(styles, layout), "A held snapshot must pass without its checks");
        styles[1].padding.left = 1;

        // Taking moved parts keeps them held; parts with other elements are validated again.
        auto moved_styles = std::move(styles);
        const auto copied_layout = std::make_unique<kumihimo::LayoutResult>(layout);
        kumihimo::detail::ValidatedLayout taken;
        check(taken.take(held, tree.get(), moved_styles, copied_layout.get()),
              "Moved styles beside a copied layout must be validated and held");
        styles = std::move(moved_styles);
        check(taken.take(held, tree.get(), styles, &layout), "Taking unchanged moved parts must hold them");
        check(!taken.take(held, tree.get(), changed, &layout), "Taking other parts must validate them");

        // A copy holds nothing, so releasing the original lets the same addresses be checked again.
        const auto copy = held;
        held.release();
        styles[1].padding.left = 3;
        check(stale(styles, layout), "A released snapshot must be checked again");
        styles[1].padding.left = 1;
        check(held.hold(tree.get(), styles, &layout), "A released holder can hold again");
    }
    styles[1].padding.left = 3;
    check(stale(styles, layout), "A destroyed holder must release its snapshot");
}

// A value derived from a held snapshot is built once and shared until the holder releases the snapshot.
void snapshot_memos() {
    kumihimo::UiDocument document;
    document.root.children = {kumihimo::UiNode{}};
    const auto tree = std::move(*kumihimo::UiTree::create(document).value);
    std::vector<kumihimo::ResolvedStyle> styles(tree->size());
    kumihimo::PlaceholderTextShaper text;
    const auto layout = std::move(*kumihimo::compute_layout({tree.get(), styles, {100, 100}, &text}).value);
    int builds = 0;
    const auto memo = [&] {
        return kumihimo::detail::snapshot_memo(tree.get(), styles, &layout, kumihimo::detail::SnapshotMemo::targeting,
                                               [&] { return std::make_shared<const int>(++builds); });
    };
    const auto value = [](const std::shared_ptr<const void>& p) { return *static_cast<const int*>(p.get()); };
    check(value(memo()) == 1 && value(memo()) == 2, "A snapshot no holder holds must be derived on every call");
    kumihimo::detail::ValidatedLayout held;
    check(held.hold(tree.get(), styles, &layout), "A valid snapshot must be held");
    const auto first = memo();
    check(value(first) == 3 && memo() == first && builds == 3, "A held snapshot must share its first derived value");
    held.release();
    check(value(memo()) == 4, "A released snapshot must be derived again");
    check(held.hold(tree.get(), styles, &layout) && value(memo()) == 5 && value(first) == 3,
          "Holding again must derive anew while earlier values stay alive with their users");
    // A build may enter the registry again, as validating a snapshot or deriving another value does.
    const auto reentrant = [&] {
        return kumihimo::detail::snapshot_memo(
            tree.get(), styles, &layout, kumihimo::detail::SnapshotMemo::targeting, [&] {
                const bool valid = kumihimo::validate(kumihimo::HitTestInput{tree.get(), styles, &layout}).empty();
                return std::make_shared<const int>(valid ? 7 : 0);
            });
    };
    held.release();
    check(value(reentrant()) == 7, "An unheld snapshot's build may enter the registry");
    check(held.hold(tree.get(), styles, &layout) && value(reentrant()) == 7 && value(memo()) == 7,
          "A held snapshot's build may enter the registry, and its value is shared");

    // Styles that only paint differently keep the values derived from the same layout, as moved parts do.
    using kumihimo::detail::SnapshotMemo;
    const auto derived = [&](std::span<const kumihimo::ResolvedStyle> of, SnapshotMemo slot) {
        return kumihimo::detail::snapshot_memo(tree.get(), of, &layout, slot,
                                               [&] { return std::make_shared<const int>(++builds); });
    };
    const auto targeting = derived(styles, SnapshotMemo::targeting),
               semantics = derived(styles, SnapshotMemo::semantics);
    auto painted = styles;
    painted[1].background = {1, 0, 0, 1};
    kumihimo::detail::ValidatedLayout repainted, reordered, moved;
    check(repainted.hold_repainted(held, tree.get(), painted, &layout, true) &&
              derived(painted, SnapshotMemo::targeting) == targeting &&
              derived(painted, SnapshotMemo::semantics) == semantics,
          "A repainted snapshot must share what its layout derived");
    auto raised = painted;
    raised[1].z_index = 1;
    check(reordered.hold_repainted(repainted, tree.get(), raised, &layout, false) &&
              derived(raised, SnapshotMemo::targeting) != targeting &&
              derived(raised, SnapshotMemo::semantics) == semantics,
          "Another stacking order must derive targeting again and share semantics");
    const auto taken = std::move(painted);
    check(moved.take(repainted, tree.get(), taken, &layout) && derived(taken, SnapshotMemo::semantics) == semantics,
          "Moved parts must keep their derived values");
    // A layout the holder does not hold is validated as hold() does.
    auto padded = styles;
    padded[1].padding.left = 3;
    const auto other = layout;
    check(!repainted.hold_repainted(held, tree.get(), padded, &other, true),
          "Repainting another layout's snapshot must validate it");
}

// A shaper whose font can change size between passes, as a host that replaces a face does.
class ScaledShaper final : public kumihimo::TextShaper {
public:
    float scale = 1;
    int measured = 0;
    std::optional<std::uint64_t> revision;
    std::optional<std::uint64_t> shaping_revision() const override { return revision; }
    kumihimo::Result<kumihimo::TextMetrics> measure(std::string_view text, const kumihimo::TextStyle& style,
                                                    const kumihimo::TextConstraints& constraints) override {
        ++measured;
        auto scaled = style;
        scaled.size *= scale;
        return placeholder_.measure(text, scaled, constraints);
    }
    kumihimo::Result<kumihimo::GlyphRun> shape(std::string_view text, const kumihimo::TextStyle& style,
                                               const kumihimo::TextConstraints& constraints) override {
        return placeholder_.shape(text, style, constraints);
    }

private:
    kumihimo::PlaceholderTextShaper placeholder_;
};

// A prior layout stands for another input exactly when nothing layout reads differs.
void repeated_layouts() {
    const auto build = [](std::string first, bool modal = false, bool disabled = false) {
        kumihimo::UiDocument document;
        document.root.id = "root";
        kumihimo::UiNode a, b, layer;
        a.kind = b.kind = kumihimo::NodeKind::text;
        a.properties["text"] = std::move(first);
        a.properties["disabled"] = disabled;
        b.properties["text"] = std::string("a second text that wraps");
        layer.id = "layer";
        if (modal) layer.properties["modal"] = true;
        document.root.children = {a, b, layer};
        auto created = kumihimo::UiTree::create(document);
        check(static_cast<bool>(created), "Repeated layout tree rejected");
        return std::move(*created.value);
    };
    ScaledShaper text;
    const auto tree = build("Count 10");
    std::vector<kumihimo::ResolvedStyle> styles(tree->size());
    styles[0].overflow = kumihimo::Overflow::scroll;
    const std::vector<kumihimo::Point> offsets(tree->size());
    const kumihimo::LayoutInput input{tree.get(), styles, {90, 30}, &text, offsets};
    kumihimo::detail::LayoutPass pass;
    const auto layout = *kumihimo::detail::compute_layout(input, pass).value;
    check(layout == *kumihimo::compute_layout(input).value, "Recording a pass must not change its layout");
    const kumihimo::detail::PriorLayout prior{tree.get(), styles, &layout, &pass};
    // Whether the prior layout stands for this input; when it does, it is what a full pass gives.
    const auto stands = [&](const kumihimo::LayoutInput& next) {
        const auto repeated = kumihimo::detail::repeat_layout(prior, next);
        check(!repeated || *repeated == *kumihimo::compute_layout(next).value,
              "A repeated layout must be the one a full pass gives");
        return repeated.has_value();
    };
    const auto over = [&](const kumihimo::UiTree& next) {
        auto changed = input;
        changed.tree = &next;
        return stands(changed);
    };
    check(over(*build("Count 10")) && over(*build("Count 11")), "Text of the same size must keep the layout");
    check(over(*build("Count 11", false, true)), "A property layout does not read must keep the layout");
    check(!over(*build("Count 100")), "Text of another size must be laid out");
    check(!over(*build("Count 10", true)), "A property layout reads must be laid out");

    auto painted = styles, padded = styles;
    painted[1].background = {1, 0, 0, 1};
    padded[1].padding.left = 3;
    auto changed = input;
    changed.styles = painted;
    check(stands(changed), "A repainted style must keep the layout");
    changed.styles = padded;
    check(!stands(changed), "A layout input must be laid out");
    changed = input;
    changed.viewport.width = 91;
    check(!stands(changed), "Another viewport must be laid out");
    auto scrolled = offsets;
    scrolled[0].y = 5;
    changed = input;
    changed.scroll_offsets = scrolled;
    check(!stands(changed), "Another offset must be laid out");
    changed = input;
    changed.explain = true;
    check(!stands(changed), "An explained layout must be computed");

    text.measured = 0;
    check(!over(*build("Count 100")) && text.measured == 1, "The changed text must be measured first");
    text.scale = 2;
    check(!stands(input), "Another font of the same strings must be laid out");

    // Under a shaping revision only the strings that differ are measured.
    text.scale = 1;
    text.revision = 1;
    kumihimo::detail::LayoutPass promised;
    (void)kumihimo::detail::compute_layout(input, promised);
    const kumihimo::detail::PriorLayout follows{tree.get(), styles, &layout, &promised};
    text.measured = 0;
    check(kumihimo::detail::repeat_layout(follows, input) && text.measured == 0, "Standing texts were measured");
    const auto renamed = build("Count 11");
    auto next = input;
    next.tree = renamed.get();
    check(kumihimo::detail::repeat_layout(follows, next) && text.measured > 0, "Another string must be measured");
    text.scale = 2;
    text.revision = 2;
    check(!kumihimo::detail::repeat_layout(follows, input), "Another revision must be measured");
}

// A layout that follows another equals the one computed afresh and measures only the texts that can differ.
void kept_measurements() {
    using namespace kumihimo;
    struct Scene {
        std::unique_ptr<UiTree> tree;
        std::vector<ResolvedStyle> styles;
    };
    const auto build = [](std::string title, int rows, int first = 0) {
        UiDocument document;
        document.root.id = "root";
        const auto text = [](std::string value) {
            UiNode node;
            node.kind = NodeKind::text;
            node.properties["text"] = std::move(value);
            return node;
        };
        document.root.children.push_back(text(std::move(title)));
        UiNode list;
        list.id = "list";
        for (int i = first; i < rows; ++i) {
            UiNode row;
            row.id = "row" + std::to_string(i);
            row.children = {text("Row " + std::to_string(i) + " has text that wraps when it is narrow")};
            list.children.push_back(std::move(row));
        }
        document.root.children.push_back(std::move(list));
        Scene scene;
        scene.tree = std::move(*UiTree::create(document).value);
        scene.styles.resize(scene.tree->size());
        scene.styles[2].overflow = Overflow::scroll;
        scene.styles[2].height = Dimension::points(50);
        return scene;
    };
    ScaledShaper text;
    text.revision = 1;
    Scene prior;
    LayoutResult layout;
    detail::LayoutPass pass;
    const auto follow = [&](std::string_view name, Scene next, Size viewport, float scrolled) {
        std::vector<Point> offsets(next.tree->size());
        offsets[2].y = scrolled;
        const LayoutInput input{next.tree.get(), next.styles, viewport, &text, offsets};
        std::optional<detail::TreeMatch> match;
        std::optional<detail::PriorLayout> earlier;
        if (prior.tree) {
            match.emplace(*prior.tree, *next.tree);
            earlier = {prior.tree.get(), prior.styles, &layout, &pass, match->from};
        }
        detail::LayoutPass followed;
        text.measured = 0;
        const auto result = detail::compute_layout(input, followed, earlier ? &*earlier : nullptr);
        const int measured = text.measured;
        detail::LayoutPass whole;
        const auto fresh = detail::compute_layout(input, whole);
        const std::string at(name);
        check(result && *result.value == *fresh.value, "A following layout differs: " + at);
        // It may keep measurements an earlier layout used too.
        for (const auto& used : whole.texts) {
            const auto begin = followed.texts.begin() + followed.starts[used.node];
            const auto end = followed.texts.begin() + followed.starts[used.node + 1];
            const auto kept = std::find_if(begin, end, [&](const auto& at) { return at.width == used.width; });
            check(kept != end && kept->node == used.node && kept->metrics == used.metrics,
                  "A following layout must keep every measurement it used: " + at);
        }
        layout = *result.value;
        pass = std::move(followed);
        prior = std::move(next);
        return measured;
    };
    const Size wide{300, 200}, narrow{90, 200};
    const int all = follow("first", build("Title", 4), wide, 0);
    check(all > 0 && follow("same", build("Title", 4), wide, 0) == 0, "Standing texts were measured again");
    check(follow("scrolled", build("Title", 4), wide, 9) == 0, "Scrolling measured texts");
    const int titled = follow("title", build("Other title", 4), wide, 9);
    check(titled > 0 && titled < all, "Only the replaced string needs measuring");
    const int added = follow("added", build("Other title", 5), wide, 9);
    check(added > 0 && added < all, "Only the added row needs measuring");
    check(follow("removed", build("Other title", 3), wide, 0) == 0, "Removing rows measured texts");
    check(follow("removed first", build("Other title", 3, 1), wide, 0) == 0, "Moving rows up measured texts");
    const int narrowed = follow("narrow", build("Other title", 3), narrow, 0);
    check(narrowed > 0 && narrowed < all, "Another width must keep the natural widths");
    auto padded = build("Other title", 3);
    padded.styles[0].padding = {5, 5, 5, 5};
    (void)follow("padded", std::move(padded), narrow, 0);
    auto larger = build("Other title", 3);
    larger.styles[1].text.size = 20;
    check(follow("larger", std::move(larger), narrow, 0) > 0, "Another text size must be measured");
    text.scale = 2;
    text.revision = 2;
    check(follow("another font", build("Other title", 3), narrow, 0) >= narrowed, "Another font must be measured");
    text.revision = std::nullopt;
    const int unknown = follow("no promise", build("Other title", 3), narrow, 0);
    check(unknown > 0 && follow("still none", build("Other title", 3), narrow, 0) == unknown,
          "A shaper that promises nothing must measure every text");
}

} // namespace

int main() {
    try {
        resolved_style();
        layout_input();
        box_geometry();
        validated_snapshots();
        snapshot_memos();
        repeated_layouts();
        kept_measurements();
        std::cout << "Resolved-style, layout input, and LayoutBox geometry checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
