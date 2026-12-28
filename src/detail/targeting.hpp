#pragma once

#include <kumihimo/input/pointer.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include "modal.hpp"
#include "collection.hpp"
#include "layout_snapshot.hpp"
#include "node_facts.hpp"
#include "paint_order.hpp"
#include "tree_match.hpp"
#include <algorithm>
#include <memory>
#include <string_view>

namespace kumihimo::detail {

// Half-open containment; double subtraction avoids float overflow at a finite rectangle's far edge.
inline bool inside(const Rect& rect, Point point) {
    const double x = static_cast<double>(point.x) - rect.origin.x;
    const double y = static_cast<double>(point.y) - rect.origin.y;
    return x >= 0 && x < rect.size.width && y >= 0 && y < rect.size.height;
}

// What Targeting derives from a snapshot: box indices by node, logical ancestry, inherited eligibility and paint order.
struct TargetingTable {
    explicit TargetingTable(const HitTestInput& input)
        : facts_(std::static_pointer_cast<const TreeFacts>(
              snapshot_memo(input.tree, input.styles, input.layout, SnapshotMemo::facts,
                            [&] { return std::shared_ptr<const void>(tree_facts(*input.tree)); }))),
          by_node_(input.tree->size(), no_layout_parent),
          paint_order_(paint_order(*input.tree, input.styles, *input.layout)) {
        const auto& boxes = input.layout->boxes;
        const auto& facts = *facts_;
        const auto count = static_cast<std::uint32_t>(boxes.size());
        logical_.resize(count);
        order_.resize(count);
        bool layered = false;
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto node = boxes[i].node.index;
            by_node_[node] = i;
            logical_[i] = boxes[i].parent;
            order_[i] = i;
            layered = layered || facts[node].layer;
        }
        if (layered) {
            // Only a layer is presented away from the box of its tree parent, which every displayed node's parent has.
            const auto parents = TreeShape(*input.tree).parents;
            for (std::uint32_t i = 0; i < count; ++i)
                if (const auto node = boxes[i].node.index; node != 0 && facts[node].layer)
                    logical_[i] = by_node_[parents[node]];
            std::ranges::sort(order_, {}, [&](std::uint32_t i) { return boxes[i].node.index; });
        }
        disabled_.assign(count, 0);
        pointer_events_.assign(count, 0);
        scope_.assign(count, 1);
        // Disabled state and modal scope follow the logical parent, so a layer keeps those of its declaration;
        // pointer transparency follows the presentation parent, which for a layer is the root.
        for (const auto i : order_) {
            const auto& box = boxes[i];
            const auto& own = facts[box.node.index];
            disabled_[i] = own.disabled || (logical_[i] != no_layout_parent && disabled_[logical_[i]]) ||
                           (own.tree_parent && tree_parent_disabled(input, box.node));
            // The last one in tree preorder is on top of the stack, and only its subtree takes input.
            if (own.modal && box.visible && !disabled_[i]) modal_ = i;
        }
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto& own = facts[boxes[i].node.index];
            // A drag preview never takes pointer input, so the targets under it stay reachable.
            pointer_events_[i] = own.pointer_events && !own.drag_preview &&
                                 (boxes[i].parent == no_layout_parent || pointer_events_[boxes[i].parent]);
        }
        if (modal_ == no_layout_parent) return;
        for (const auto i : order_) scope_[i] = i == modal_ || (logical_[i] != no_layout_parent && scope_[logical_[i]]);
    }

    // A tree item's parent precedes it, so its box already knows of every item above it.
    bool tree_parent_disabled(const HitTestInput& input, NodeHandle item) const {
        const auto& node = *input.tree->get(item);
        const auto parent = tree_parent_of(*input.tree, node);
        const auto box = parent ? by_node_[parent->index] : no_layout_parent;
        return box == no_layout_parent ? tree_ancestor_disabled(*input.tree, node) : disabled_[box] != 0;
    }

    std::shared_ptr<const TreeFacts> facts_;
    std::vector<std::uint32_t> by_node_;
    // The box of each box's logical parent: its tree parent's box. Logical parents precede their children in order_.
    std::vector<std::uint32_t> logical_;
    // Box indices in tree preorder: box order, except that layers declared below the root follow it among the boxes.
    std::vector<std::uint32_t> order_;
    // One byte per box rather than std::vector<bool>, whose bit proxies are slow in unoptimized builds.
    std::vector<unsigned char> disabled_;
    std::vector<unsigned char> pointer_events_;
    std::vector<unsigned char> scope_;
    std::vector<std::uint32_t> paint_order_;
    std::uint32_t modal_ = no_layout_parent;
};

// Input eligibility over one validated snapshot, shared by pointer and focus dispatch. Independent of
// paint generation or renderer state. Every Targeting of a snapshot a ValidatedLayout holds shares one table, built
// the first time it is asked for; any other snapshot builds its own.
class Targeting {
public:
    explicit Targeting(const HitTestInput& input)
        : input_(input), table_(std::static_pointer_cast<const TargetingTable>(
                             snapshot_memo(input.tree, input.styles, input.layout, SnapshotMemo::targeting,
                                           [&] { return std::make_shared<const TargetingTable>(input); }))),
          by_node_(table_->by_node_), disabled_(table_->disabled_), pointer_events_(table_->pointer_events_),
          scope_(table_->scope_), paint_order_(table_->paint_order_), modal_(table_->modal_) {}

    std::optional<NodeHandle> hit(Point point) const {
        // Topmost first: the reverse of the z_index paint order.
        for (auto at = paint_order_.rbegin(); at != paint_order_.rend(); ++at) {
            if (eligible(*at) && takes(*at, point)) return input_.layout->boxes[*at].node;
        }
        return {};
    }
    // Whether anything stands at the point for a pointer, a disabled control included, which hit() looks past.
    bool covers(Point point) const {
        for (std::uint32_t box = 0; box < scope_.size(); ++box)
            if (input_.layout->boxes[box].visible && scope_[box] && takes(box, point)) return true;
        return false;
    }
    // Whether an active Modal keeps input from everything outside its subtree.
    bool modal() const { return modal_ != no_layout_parent; }

    // Displayed, locally visible, and not disabled by the node or an ancestor.
    bool eligible(NodeHandle node) const {
        return input_.tree->get(node) && by_node_[node.index] != no_layout_parent && eligible(by_node_[node.index]);
    }
    bool eligible(std::size_t box) const { return input_.layout->boxes[box].visible && !disabled_[box] && scope_[box]; }
    bool pointer_eligible(NodeHandle node) const {
        if (!eligible(node)) return false;
        const auto index = by_node_[node.index];
        if (!pointer_events_[index]) return false;
        const auto& box = input_.layout->boxes[index];
        const auto visible = box.visible_bounds();
        return visible.size.width > 0 && visible.size.height > 0;
    }
    bool in_scope(std::size_t box) const { return scope_[box]; }
    // Disabled by the node or an ancestor, regardless of visibility.
    bool disabled(std::size_t box) const { return disabled_[box]; }
    bool focusable(std::size_t box) const { return eligible(box) && facts(box).focusable; }
    // What the node of a box declares.
    const NodeFacts& facts(std::size_t box) const { return (*table_->facts_)[input_.layout->boxes[box].node.index]; }
    // Whether the box is the handle that resizes a table's column: a separator with an action in a column header. The
    // handles of one header row share a Tab stop, and are not where focus starts.
    bool column_handle(std::size_t box) const {
        if (facts(box).role != SemanticRole::separator || table_->logical_[box] == no_layout_parent) return false;
        const auto& tree = *input_.tree;
        return tree.get(input_.layout->boxes[box].node)->events.contains("activate") &&
               collection_role(*tree.get(input_.layout->boxes[table_->logical_[box]].node)) == "column_header";
    }
    // Box indices in tree preorder, so a layer's controls follow its declaration wherever it is presented.
    const std::vector<std::uint32_t>& logical_order() const { return table_->order_; }
    // The box of this box's tree parent, or no_layout_parent for the root's.
    std::uint32_t logical_parent(std::size_t box) const { return table_->logical_[box]; }
    // Index into LayoutResult::boxes, or no_layout_parent for a display-none node.
    std::uint32_t box(NodeHandle node) const { return by_node_[node.index]; }

    // First eligible node with the binding on the target's ancestry; hidden ancestors are skipped.
    std::optional<NodeHandle> binding_owner(std::optional<NodeHandle> target,
                                            std::string_view binding = "activate") const {
        if (!target) return {};
        auto index = by_node_[target->index];
        while (index != no_layout_parent) {
            const auto& box = input_.layout->boxes[index];
            if (eligible(index) && input_.tree->get(box.node)->events.contains(binding)) return box.node;
            index = box.parent;
        }
        return {};
    }

    void refresh(PointerState& pointer) const {
        pointer.hovered = hit(pointer.position);
        if (pointer.pressed && !eligible(*pointer.pressed)) pointer.pressed.reset();
        pointer.active =
            pointer.pressed && pointer.pressed == binding_owner(pointer.hovered) ? pointer.pressed : std::nullopt;
    }

private:
    bool takes(std::uint32_t index, Point point) const {
        const auto& box = input_.layout->boxes[index];
        return pointer_events_[index] && !facts(index).pointer_through && box.contains(point) &&
               (!box.clip || inside(*box.clip, point));
    }

    HitTestInput input_;
    std::shared_ptr<const TargetingTable> table_;
    const std::vector<std::uint32_t>& by_node_;
    const std::vector<unsigned char>& disabled_;
    const std::vector<unsigned char>& pointer_events_;
    const std::vector<unsigned char>& scope_;
    const std::vector<std::uint32_t>& paint_order_;
    std::uint32_t modal_;
};

} // namespace kumihimo::detail
