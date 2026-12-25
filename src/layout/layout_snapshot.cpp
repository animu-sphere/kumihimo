#include "../detail/layout_snapshot.hpp"
#include "../detail/box_transform.hpp"
#include "../detail/modal.hpp"
#include "../detail/popup.hpp"
#include "../detail/style_checks.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace kumihimo::detail {
namespace {

using SnapshotKey = ValidatedLayout::Key;

SnapshotKey key_of(const UiTree* tree, std::span<const ResolvedStyle> styles, const LayoutResult* layout) {
    return {tree,
            styles.data(),
            styles.size(),
            layout,
            layout ? layout->boxes.data() : nullptr,
            layout ? layout->boxes.size() : 0};
}

// A snapshot one ValidatedLayout holds, and the values derived from it so far.
struct HeldEntry {
    const ValidatedLayout* holder;
    SnapshotKey key;
    std::array<std::shared_ptr<const void>, snapshot_memo_count> memos{};
};
// The snapshots every ValidatedLayout holds, by holder.
struct Held {
    std::mutex mutex;
    std::vector<HeldEntry> entries;
};
Held& held() {
    static Held instance;
    return instance;
}

bool is_held(const SnapshotKey& key) {
    auto& registry = held();
    std::lock_guard lock(registry.mutex);
    return std::any_of(registry.entries.begin(), registry.entries.end(),
                       [&](const auto& entry) { return entry.key == key; });
}

// What a new snapshot starts from, whose tree may have facts already.
ValidatedLayout::Memos knowing(std::shared_ptr<const void> facts) {
    ValidatedLayout::Memos memos{};
    memos[static_cast<std::size_t>(SnapshotMemo::facts)] = std::move(facts);
    return memos;
}

} // namespace

bool ValidatedLayout::hold(const UiTree* tree, std::span<const ResolvedStyle> styles, const LayoutResult* layout,
                           std::shared_ptr<const void> facts) {
    release();
    if (!tree || !layout || !validate_layout_snapshot(tree, styles, layout).empty()) return false;
    enter(key_of(tree, styles, layout), knowing(std::move(facts)));
    return true;
}

void ValidatedLayout::hold_computed(const UiTree* tree, std::span<const ResolvedStyle> styles,
                                    const LayoutResult* layout, std::shared_ptr<const void> facts) {
    release();
    enter(key_of(tree, styles, layout), knowing(std::move(facts)));
}

bool ValidatedLayout::take(const ValidatedLayout& from, const UiTree* tree, std::span<const ResolvedStyle> styles,
                           const LayoutResult* layout) {
    const auto key = key_of(tree, styles, layout);
    if (&from == this || !from.held_ || key.tree != from.key_.tree || key.styles != from.key_.styles ||
        key.style_count != from.key_.style_count || key.boxes != from.key_.boxes ||
        key.box_count != from.key_.box_count)
        return hold(tree, styles, layout);
    auto derived = from.memos();
    release();
    enter(key, std::move(derived));
    return true;
}

bool ValidatedLayout::hold_repainted(const ValidatedLayout& from, const UiTree* tree,
                                     std::span<const ResolvedStyle> styles, const LayoutResult* layout,
                                     bool same_order) {
    const auto key = key_of(tree, styles, layout);
    if (!from.held_ || key.tree != from.key_.tree || key.style_count != from.key_.style_count ||
        key.layout != from.key_.layout || key.boxes != from.key_.boxes || key.box_count != from.key_.box_count)
        return hold(tree, styles, layout);
    auto derived = from.memos();
    if (!same_order) derived[static_cast<std::size_t>(SnapshotMemo::targeting)].reset();
    release();
    enter(key, std::move(derived));
    return true;
}

ValidatedLayout::Memos ValidatedLayout::memos() const {
    auto& registry = held();
    std::lock_guard lock(registry.mutex);
    const auto entry = std::find_if(registry.entries.begin(), registry.entries.end(),
                                    [&](const HeldEntry& entry) { return entry.holder == this; });
    return entry == registry.entries.end() ? Memos{} : entry->memos;
}

void ValidatedLayout::enter(const SnapshotKey& key, Memos memos) {
    auto& registry = held();
    std::lock_guard lock(registry.mutex);
    registry.entries.push_back({this, key, std::move(memos)});
    held_ = true;
    key_ = key;
}

void ValidatedLayout::release() noexcept {
    if (!held_) return;
    auto& registry = held();
    std::lock_guard lock(registry.mutex);
    // Derived values free only their own memory, so they may be destroyed under the lock.
    std::erase_if(registry.entries, [&](const HeldEntry& entry) { return entry.holder == this; });
    held_ = false;
}

std::shared_ptr<const void> snapshot_memo(const UiTree* tree, std::span<const ResolvedStyle> styles,
                                          const LayoutResult* layout, SnapshotMemo slot,
                                          const std::function<std::shared_ptr<const void>()>& build) {
    const auto key = key_of(tree, styles, layout);
    const auto index = static_cast<std::size_t>(slot);
    auto& registry = held();
    const auto find = [&] {
        return std::find_if(registry.entries.begin(), registry.entries.end(),
                            [&](const HeldEntry& entry) { return entry.key == key; });
    };
    {
        std::lock_guard lock(registry.mutex);
        const auto entry = find();
        if (entry != registry.entries.end() && entry->memos[index]) return entry->memos[index];
    }
    // Built unlocked: building may derive other values, such as the eligibility a projection reads.
    auto value = build();
    std::lock_guard lock(registry.mutex);
    const auto entry = find();
    if (entry == registry.entries.end()) return value;
    if (!entry->memos[index]) entry->memos[index] = value;
    return entry->memos[index];
}

std::vector<Diagnostic> validate_layout_snapshot(const UiTree* tree, std::span<const ResolvedStyle> styles,
                                                 const LayoutResult* layout) {
    std::vector<Diagnostic> errors;
    if (tree && layout && is_held(key_of(tree, styles, layout))) return errors;
    Checker check(errors);
    if (!tree) check.error("missing_input", "/tree", "Provide the UiTree used for layout.");
    if (!layout) check.error("missing_input", "/layout", "Provide the LayoutResult for this tree and styles.");
    if (tree && styles.size() != tree->size())
        check.error("style_count", "/styles",
                    "Provide one resolved style per tree node, indexed by NodeHandle::index.");
    const Path styles_path("/styles");
    for (std::size_t i = 0; i < styles.size(); ++i) check_resolved_style(styles[i], styles_path.at("/", i), errors);
    if (!errors.empty()) return errors;

    struct Expected {
        NodeHandle node;
        std::uint32_t parent;
    };
    std::vector<Expected> expected;
    // Presentation preorder: the ordinary content, then each presented layer's subtree under the root box, with
    // the layers inside it left to their own turn.
    const auto visit = [&](const auto& self, NodeHandle node, std::uint32_t parent) -> void {
        if (styles[node.index].display == Display::none) return;
        const auto index = static_cast<std::uint32_t>(expected.size());
        expected.push_back({node, parent});
        for (const auto child : tree->children(node))
            if (!root_layer(*tree->get(child))) self(self, child, index);
    };
    visit(visit, tree->root(), no_layout_parent);
    if (!expected.empty()) {
        const auto layers = displayed_layers(*tree, styles);
        std::vector<bool> presented(layers.size(), false);
        for (std::size_t at = 0; at < layers.size(); ++at) {
            const auto enclosing = layers[at].enclosing;
            const auto& node = *tree->get({tree->root().tree, layers[at].node});
            if ((enclosing != no_enclosing_layer && !presented[enclosing]) ||
                (popup_anchor(node) && !popup_anchor_box(*tree, *layout, node)))
                continue;
            presented[at] = true;
            visit(visit, {tree->root().tree, layers[at].node}, 0);
        }
    }
    const auto& boxes = layout->boxes;
    const Path boxes_path("/layout/boxes");
    if (boxes.size() != expected.size())
        check.error("layout_count", "/layout/boxes",
                    "Recompute layout: exactly one box per displayed node is required.");
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        const auto& box = boxes[i];
        const Path path = boxes_path.at("/", i);
        check.rect(box.border_box, path + "/border_box");
        check.edges(box.border, path + "/border");
        check.edges(box.padding, path + "/padding");
        check.rect(box.content_box(), path + "/content_box");
        if (box.clip) check.rect(*box.clip, path + "/clip");
        if (i >= expected.size()) continue;
        if (box.node != expected[i].node)
            check.error("layout_node", path + "/node", "Recompute layout for this tree in displayed tree preorder.");
        if (box.parent != expected[i].parent)
            check.error("layout_parent", path + "/parent", "Use the parent's index in LayoutResult::boxes.");
        const auto& style = styles[expected[i].node.index];
        if (box.border != style.border || box.padding != style.padding ||
            box.visible != (style.visibility == Visibility::visible))
            check.error("layout_style", path, "Recompute layout after changing border, padding, or visibility.");
        const auto parent = expected[i].parent;
        const auto inherited =
            parent == no_layout_parent || parent >= boxes.size() || root_layer(*tree->get(expected[i].node))
                ? Affine2D{}
                : boxes[parent].transform;
        if (box.transform != compose_box_transform(inherited, style.transform, box.border_box) ||
            (style.overflow != Overflow::visible && !box.transform.upright()) ||
            (box.transform != Affine2D{} && (!safe_box_transform(box.transform, box.border_box) ||
                                             !safe_box_transform(box.transform, box.padding_box()) ||
                                             !safe_box_transform(box.transform, box.content_box()))))
            check.error("layout_transform", path + "/transform",
                        "Recompute layout after changing the transform or its ancestor geometry.");
        const auto clip = parent == no_layout_parent
                              ? std::nullopt
                              : descendant_clip(boxes[parent], styles[expected[parent].node.index].overflow);
        if (box.clip != clip)
            check.error("layout_clip", path + "/clip",
                        "Recompute layout after changing overflow or ancestor geometry.");
        if (box.scroll.has_value() != (style.overflow == Overflow::scroll)) {
            check.error("layout_scroll", path + "/scroll", "Recompute layout after changing overflow.");
        } else if (box.scroll) {
            const auto& scroll = *box.scroll;
            const auto limit = box.scroll_limit();
            const auto within = [](float offset, float maximum) { return offset >= 0 && offset <= maximum; };
            if (!std::isfinite(scroll.extent.width) || !std::isfinite(scroll.extent.height) ||
                !within(scroll.offset.x, limit.x) || !within(scroll.offset.y, limit.y))
                check.error("layout_scroll", path + "/scroll",
                            "Recompute layout: the extent must cover the padding box and the offset must lie in "
                            "[0, extent - viewport].");
        }
    }
    return errors;
}

} // namespace kumihimo::detail
