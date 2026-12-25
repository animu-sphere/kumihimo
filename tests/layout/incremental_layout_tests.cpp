#include <kumihimo/layout/layout_box.hpp>
#include "../../src/detail/layout_pass.hpp"
#include "../../src/detail/tree_match.hpp"
#include "../check.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <random>
#include <string>
#include <utility>

// A layout that follows another gives, bit for bit, the layout computed from scratch, whatever changed between them.

namespace {
using namespace kumihimo;
using kumihimo::test::check;

class CountingShaper final : public TextShaper {
public:
    int measured = 0;
    std::uint64_t revision = 1;
    float scale = 1;
    std::optional<std::uint64_t> shaping_revision() const override { return revision; }
    Result<TextMetrics> measure(std::string_view text, const TextStyle& style,
                                const TextConstraints& constraints) override {
        ++measured;
        auto scaled = style;
        scaled.size *= scale;
        return placeholder_.measure(text, scaled, constraints);
    }
    Result<GlyphRun> shape(std::string_view text, const TextStyle& style, const TextConstraints& constraints) override {
        return placeholder_.shape(text, style, constraints);
    }

private:
    PlaceholderTextShaper placeholder_;
};

struct Scene {
    UiDocument document;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles; // In tree preorder.
    std::vector<Point> offsets;
    Size viewport{301.3f, 207.7f};
};

// Lays each scene out after the one before it and compares it with a layout from scratch.
class Follower {
public:
    // How often the text was measured.
    int follow(Scene next, const std::string& at) {
        next.tree = std::move(*UiTree::create(next.document).value);
        const LayoutInput input{next.tree.get(), next.styles, next.viewport, &text, next.offsets};
        std::optional<detail::TreeMatch> match;
        std::optional<detail::PriorLayout> earlier;
        if (prior_.tree) {
            match.emplace(*prior_.tree, *next.tree);
            earlier = {prior_.tree.get(), prior_.styles, &layout_, &pass_, match->from};
        }
        detail::LayoutPass pass;
        text.measured = 0;
        auto followed = detail::compute_layout(input, pass, earlier ? &*earlier : nullptr,
                                               match && match->same_shape ? &repeated : nullptr);
        const int measured = text.measured;
        const auto whole = compute_layout(input);
        const auto& failed = followed ? whole : followed;
        check(static_cast<bool>(followed) == static_cast<bool>(whole),
              "Only one of the layouts failed: " + at + (failed ? "" : ": " + failed.diagnostics.front().message));
        if (!whole) return measured; // The next scene follows the last layout that succeeded, as a host's does.
        ++laid_out;
        // A layout that stands carries no warnings again.
        check(repeated || followed.diagnostics.size() == whole.diagnostics.size(), "Warnings differ: " + at);
        check(followed.value->boxes.size() == whole.value->boxes.size(), "Another number of boxes: " + at);
        for (std::size_t i = 0; i < whole.value->boxes.size(); ++i)
            check(followed.value->boxes[i] == whole.value->boxes[i],
                  "Box " + std::to_string(i) + " of node " + std::to_string(whole.value->boxes[i].node.index) +
                      " differs: " + at);
        layout_ = std::move(*followed.value);
        pass_ = std::move(pass);
        prior_ = std::move(next);
        return measured;
    }
    const LayoutResult& layout() const { return layout_; }
    const detail::LayoutPass& pass() const { return pass_; }

    CountingShaper text;
    bool repeated = false;
    int laid_out = 0;

private:
    Scene prior_;
    LayoutResult layout_;
    detail::LayoutPass pass_;
};

// Random trees that change a little at a time. std::mt19937 gives the same sequence everywhere; the standard
// distributions do not, so draws are taken by hand.
class Random {
public:
    explicit Random(std::uint32_t seed) : engine_(seed) {}
    std::uint32_t below(std::uint32_t limit) { return static_cast<std::uint32_t>(engine_() % limit); }
    bool one_in(std::uint32_t n) { return below(n) == 0; }
    // Fractions no float sum represents exactly.
    float length(std::uint32_t limit) { return static_cast<float>(below(limit * 10)) / 10.f; }

private:
    std::mt19937 engine_;
};

struct Item {
    UiNode node; // Without children.
    ResolvedStyle style;
    Point offset;
    std::vector<Item> children;
};

class Mutator {
public:
    explicit Mutator(std::uint32_t seed) : random_(seed) {}
    Item root() {
        auto item = box(0);
        while (item.children.size() < 4) item.children.push_back(make(1));
        return item;
    }
    void change(Item& root) {
        const auto count = 1 + random_.below(3);
        for (std::uint32_t i = 0; i < count; ++i) {
            std::vector<Item*> all;
            collect(root, all);
            auto& item = *all[random_.below(static_cast<std::uint32_t>(all.size()))];
            const bool text = item.node.kind == NodeKind::text;
            switch (random_.below(8)) {
                case 0:
                case 1:
                    if (text) item.node.properties["text"] = words();
                    break;
                case 2:
                    item.offset = {random_.length(40), random_.length(90)};
                    break;
                case 3:
                    if (!text && item.children.size() < 7)
                        item.children.insert(item.children.begin() +
                                                 random_.below(static_cast<std::uint32_t>(item.children.size() + 1)),
                                             make(2));
                    break;
                case 4:
                    if (!item.children.empty())
                        item.children.erase(item.children.begin() +
                                            random_.below(static_cast<std::uint32_t>(item.children.size())));
                    break;
                case 5:
                    item.style.background = {random_.length(1), 0, 0, 1};
                    if (!text && &item != &root) item.node.properties["portal"] = random_.one_in(3);
                    break;
                default:
                    style(item, &item == &root);
                    break;
            }
        }
    }
    float width() { return 60 + random_.length(300); }

private:
    static void collect(Item& item, std::vector<Item*>& all) {
        all.push_back(&item);
        for (auto& child : item.children) collect(child, all);
    }
    std::string words() {
        std::string value;
        const auto count = 1 + random_.below(5);
        for (std::uint32_t i = 0; i < count; ++i) value += std::string(1 + random_.below(9), 'a') + ' ';
        return value;
    }
    Item make(int depth) {
        if (depth >= 5 || random_.below(5) < 2) {
            Item item;
            item.node.kind = NodeKind::text;
            item.node.properties["text"] = words();
            style(item, false);
            return item;
        }
        return box(depth);
    }
    Item box(int depth) {
        Item item;
        item.node.id = "n" + std::to_string(next_++);
        if (depth > 0 && random_.one_in(12)) item.node.properties["portal"] = true;
        const auto count = random_.below(5);
        for (std::uint32_t i = 0; i < count; ++i) item.children.push_back(make(depth + 1));
        style(item, depth == 0);
        return item;
    }
    Dimension dimension(bool horizontal) {
        switch (random_.below(horizontal ? 9 : 6)) {
            case 0:
                return Dimension::points(random_.length(120));
            case 1:
                return Dimension::percent(random_.length(110));
            case 6:
                return Dimension::min_content();
            case 7:
                return Dimension::max_content();
            case 8:
                return Dimension::fit_content();
            default:
                return {};
        }
    }
    Edges edges() { return {random_.length(6), random_.length(6), random_.length(6), random_.length(6)}; }
    Align align(std::uint32_t kinds = 4) { return static_cast<Align>(random_.below(kinds)); }
    void style(Item& item, bool root) {
        ResolvedStyle style;
        style.width = dimension(true);
        style.height = dimension(false);
        if (random_.one_in(3)) style.margin = edges();
        if (random_.one_in(3)) style.padding = edges();
        if (random_.one_in(4)) style.border = edges();
        if (random_.one_in(5)) style.min_width = random_.length(60);
        if (random_.one_in(5)) style.max_width = style.min_width + 20 + random_.length(100);
        if (random_.one_in(6)) style.max_height = 20 + random_.length(60);
        if (random_.one_in(8)) style.aspect_ratio = .5f + random_.length(2);
        if (random_.one_in(3)) style.grow = random_.length(3);
        if (random_.one_in(3)) style.shrink = random_.length(3);
        if (random_.one_in(4)) style.align_self = static_cast<AlignSelf>(random_.below(6));
        style.stack_horizontal = align();
        style.stack_vertical = align();
        style.grid_horizontal = align();
        style.grid_vertical = align();
        if (!root && random_.one_in(14)) style.display = Display::none;
        if (!root && random_.one_in(9)) {
            style.position = random_.one_in(2) ? Position::absolute : Position::sticky;
            if (random_.one_in(2)) style.left = random_.length(20);
            if (random_.one_in(2)) style.top = random_.length(20);
            if (random_.one_in(3)) style.right = random_.length(20);
            if (random_.one_in(3)) style.containing = Containing::positioned;
        }
        style.positioned = random_.one_in(6);
        if (random_.one_in(9)) style.transform.translation = {random_.length(9), random_.length(9)};
        if (item.node.kind == NodeKind::text) {
            if (random_.one_in(4)) style.text.size = 8 + random_.length(12);
            item.style = std::move(style);
            return;
        }
        if (random_.one_in(4)) style.overflow = random_.one_in(3) ? Overflow::clip : Overflow::scroll;
        style.direction = static_cast<FlexDirection>(random_.below(2));
        style.flex_wrap = static_cast<FlexWrap>(random_.one_in(2) ? random_.below(3) : 0);
        style.align_content = static_cast<AlignContent>(random_.below(5));
        style.justify = static_cast<Justify>(random_.below(4));
        style.align = align(5);
        style.gap = random_.length(7);
        if (style.display != Display::none && random_.one_in(4)) {
            style.display = Display::stack;
        } else if (style.display != Display::none && random_.one_in(4)) {
            style.display = Display::grid;
            style.grid_columns = {GridTrack{}, GridTrack::fraction(1, random_.length(20))};
            if (random_.one_in(2)) style.grid_columns.push_back(GridTrack::points(random_.length(50)));
            style.grid_auto_rows = random_.one_in(2) ? GridTrack{} : GridTrack::fraction();
            style.column_gap = random_.length(7);
            style.row_gap = random_.length(7);
        }
        if (random_.one_in(5)) {
            WidthLayout layout;
            layout.below = 40 + random_.length(150);
            layout.direction = static_cast<FlexDirection>(random_.below(2));
            layout.gap = random_.length(9);
            style.width_layouts.push_back(layout);
        }
        item.style = std::move(style);
    }

    Random random_;
    int next_ = 0;
};

UiNode flatten(const Item& item, Scene& scene) {
    auto node = item.node;
    scene.styles.push_back(item.style);
    scene.offsets.push_back(item.offset);
    for (const auto& child : item.children) node.children.push_back(flatten(child, scene));
    return node;
}
Scene scene(const Item& root) {
    Scene result;
    result.document.root = flatten(root, result);
    return result;
}

void random_changes() {
    int laid_out = 0;
    for (std::uint32_t seed = 1; seed <= 60; ++seed) {
        Mutator mutate(seed);
        Follower follower;
        auto root = mutate.root();
        Size viewport{301.3f, 207.7f};
        for (int step = 0; step < 40; ++step) {
            auto next = scene(root);
            // A narrowing window reaches every box and fills what is kept of each.
            if (step % 4 == 3) viewport.width = mutate.width();
            next.viewport = viewport;
            follower.follow(std::move(next), "seed " + std::to_string(seed) + ", step " + std::to_string(step));
            mutate.change(root);
        }
        laid_out += follower.laid_out;
    }
    // Few random scenes are invalid, such as a turned box that clips.
    check(laid_out > 60 * 40 * 9 / 10, "Too few scenes were laid out: " + std::to_string(laid_out));
}

Item text(std::string value) {
    Item item;
    item.node.kind = NodeKind::text;
    item.node.properties["text"] = std::move(value);
    return item;
}
Item list(int rows) {
    Item root;
    root.node.id = "root";
    root.style.overflow = Overflow::scroll;
    root.style.gap = .3f;
    for (int i = 0; i < rows; ++i) {
        Item row;
        row.node.id = "row" + std::to_string(i);
        row.style.direction = FlexDirection::row;
        row.style.align = Align::baseline;
        row.style.gap = .7f;
        row.style.padding = {.1f, .1f, .1f, .1f};
        row.children = {text("Row " + std::to_string(i)), text("a value")};
        root.children.push_back(std::move(row));
    }
    return root;
}

// Only what a change reaches is measured.
void measured_work() {
    Follower follower;
    auto root = list(50);
    const int all = follower.follow(scene(root), "first");
    check(all > 100, "Every text must be measured first");
    check(follower.follow(scene(root), "same") == 0 && follower.repeated, "An unchanged layout must stand");
    root.children[20].children[1] = text("A VALUE");
    check(follower.follow(scene(root), "same size") <= all / 100 + 1 && follower.repeated,
          "A string of the same sizes must keep the layout");
    root.children[20].children[1] = text("another value");
    const int one = follower.follow(scene(root), "another size");
    check(one > 0 && one <= 5 && !follower.repeated, "Only the changed text needs measuring");
    root.offset.y = 33.3f;
    check(follower.follow(scene(root), "scrolled") == 0 && !follower.repeated, "Scrolling measured texts");
    check(follower.layout().boxes[1].border_box.origin.y < 0, "The list must have scrolled");
    root.children.insert(root.children.begin(), text("On top"));
    check(follower.follow(scene(root), "added") <= 4, "Only the added text needs measuring");
    root.children[5].node.id = "renamed";
    check(follower.follow(scene(root), "renamed") == 0, "Another ID measured texts");
    follower.text.scale = 1.5f;
    ++follower.text.revision;
    check(follower.follow(scene(root), "another font") >= all, "Another font must measure every text");
}

// A percentage height is indefinite while its row is measured and definite once it is placed, where the column then
// wraps: one line of a centered child has another baseline at the same size.
void percentage_baseline() {
    Item root, row = text(""), column;
    root.node.id = "root";
    root.style.align = Align::start;
    row.node = {};
    row.style.direction = FlexDirection::row;
    row.style.align = Align::baseline;
    column.style.flex_wrap = FlexWrap::wrap;
    column.style.width = Dimension::points(88);
    column.style.height = Dimension::percent(100);
    column.style.max_height = 30;
    column.style.justify = Justify::center;
    column.children = {text("first"), text("second")};
    row.children = {text("beside"), column};
    root.children = {row};
    Follower follower;
    follower.follow(scene(root), "percentage baseline");
    const auto& boxes = follower.layout().boxes;
    const auto near = [](float value, float expected) { return std::abs(value - expected) < 1e-3f; };
    check(near(boxes[3].border_box.size.height, 30) && near(boxes[4].border_box.origin.y, 5) &&
              near(boxes[2].border_box.origin.y, 5),
          "A baseline measured under an indefinite height must not be kept");
}

// Sizes kept for widths that no longer occur are dropped, and what remains still says when the layout stands.
void bounded_memory() {
    Follower follower;
    const auto root = list(10);
    std::size_t most = 0;
    for (int i = 0; i < 200; ++i) {
        auto next = scene(root);
        next.viewport.width = 40 + static_cast<float>(i) * .37f;
        follower.follow(std::move(next), "width " + std::to_string(i));
        const auto& pass = follower.pass();
        most = std::max({most, pass.texts.size(), pass.memo->bases.size(), pass.memo->baselines.size()});
    }
    check(most <= 31 * 3 * detail::max_kept_sizes, "Kept sizes must stay bounded: " + std::to_string(most));
}

} // namespace

int main() {
    try {
        random_changes();
        measured_work();
        percentage_baseline();
        bounded_memory();
        std::cout << "Incremental layout checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
