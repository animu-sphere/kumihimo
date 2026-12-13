#pragma once

#include <kumihimo/input/pointer.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include "modal.hpp"
#include "collection.hpp"
#include "layout_snapshot.hpp"
#include "paint_order.hpp"
#include <memory>
#include <string_view>

namespace kumihimo::detail {

// Half-open containment; double subtraction avoids float overflow at a finite rectangle's far edge.
inline bool inside(const Rect& rect, Point point) {
    const double x = static_cast<double>(point.x) - rect.origin.x;
    const double y = static_cast<double>(point.y) - rect.origin.y;
    return x >= 0 && x < rect.size.width && y >= 0 && y < rect.size.height;
}

// What Targeting derives from a snapshot: box indices by node, inherited eligibility and paint order.
struct TargetingTable {
    explicit TargetingTable(const HitTestInput& input)
        : by_node_(input.tree->size(), no_layout_parent),
          paint_order_(paint_order(*input.tree, input.styles, *input.layout)) {
        const auto& boxes = input.layout->boxes;
        disabled_.assign(boxes.size(), 0);
        pointer_events_.assign(boxes.size(), 0);
        scope_.assign(boxes.size(), 0);
        // Disabled state and modal scope follow the logical parent, so a layer keeps those of its declaration;
        // pointer transparency follows the presentation parent, which for a layer is the root.
        const auto logical = logical_parents(*input.tree, *input.layout);
        const auto order = logical_order(*input.layout);
        for (const auto i : order) {
            const auto& box = boxes[i];
            by_node_[box.node.index] = i;
            const auto& node = *input.tree->get(box.node);
            disabled_[i] = std::get<bool>(*effective_property(node, property_names::disabled)) ||
                           tree_ancestor_disabled(*input.tree, node) ||
                           (logical[i] != no_layout_parent && disabled_[logical[i]]);
            if (modal(node) && box.visible && !disabled_[i]) modal_ = i;
        }
        for (std::size_t i = 0; i < boxes.size(); ++i) {
            const auto& box = boxes[i];
            // A drag preview never takes pointer input, so the targets under it stay reachable.
            pointer_events_[i] =
                std::get<bool>(*effective_property(*input.tree->get(box.node), property_names::pointer_events)) &&
                !drag_preview(*input.tree->get(box.node)) &&
                (box.parent == no_layout_parent || pointer_events_[box.parent]);
        }
        for (const auto i : order)
            scope_[i] =
                modal_ == no_layout_parent || i == modal_ || (logical[i] != no_layout_parent && scope_[logical[i]]);
    }

    std::vector<std::uint32_t> by_node_;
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
            const auto& box = input_.layout->boxes[*at];
            if (eligible(*at) && pointer_events_[*at] && inside(box.visual_bounds(), point) &&
                (!box.clip || inside(*box.clip, point)))
                return box.node;
        }
        return {};
    }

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
    bool focusable(std::size_t box) const {
        return eligible(box) && std::get<bool>(*effective_property(*input_.tree->get(input_.layout->boxes[box].node),
                                                                   property_names::focusable));
    }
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
