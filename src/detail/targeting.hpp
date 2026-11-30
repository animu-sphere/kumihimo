#pragma once

#include <kumihimo/input/pointer.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include "modal.hpp"
#include "collection.hpp"
#include "paint_order.hpp"
#include <string_view>

namespace kumihimo::detail {

// Half-open containment; double subtraction avoids float overflow at a finite rectangle's far edge.
inline bool inside(const Rect& rect, Point point) {
    const double x = static_cast<double>(point.x) - rect.origin.x;
    const double y = static_cast<double>(point.y) - rect.origin.y;
    return x >= 0 && x < rect.size.width && y >= 0 && y < rect.size.height;
}

// Input eligibility over one validated snapshot, shared by pointer and focus dispatch. Independent of
// paint generation or renderer state.
class Targeting {
public:
    explicit Targeting(const HitTestInput& input)
        : input_(input), by_node_(input.tree->size(), no_layout_parent),
          paint_order_(paint_order(*input.tree, input.styles, *input.layout)) {
        const auto& boxes = input.layout->boxes;
        disabled_.assign(boxes.size(), 0);
        pointer_events_.assign(boxes.size(), 0);
        scope_.assign(boxes.size(), 0);
        for (std::size_t i = 0; i < boxes.size(); ++i) {
            const auto& box = boxes[i];
            by_node_[box.node.index] = static_cast<std::uint32_t>(i);
            const auto& node = *input.tree->get(box.node);
            disabled_[i] = std::get<bool>(*effective_property(node, property_names::disabled)) ||
                           tree_ancestor_disabled(*input.tree, node) ||
                           (box.parent != no_layout_parent && disabled_[box.parent]);
            // A drag preview never takes pointer input, so the targets under it stay reachable.
            pointer_events_[i] = std::get<bool>(*effective_property(node, property_names::pointer_events)) &&
                                 !drag_preview(node) && (box.parent == no_layout_parent || pointer_events_[box.parent]);
            if (modal(node) && box.visible && !disabled_[i]) modal_ = static_cast<std::uint32_t>(i);
        }
        for (std::size_t i = 0; i < boxes.size(); ++i)
            scope_[i] = modal_ == no_layout_parent || i == modal_ ||
                        (boxes[i].parent != no_layout_parent && scope_[boxes[i].parent]);
    }

    std::optional<NodeHandle> hit(Point point) const {
        // Topmost first: the reverse of the z_index paint order.
        for (auto at = paint_order_.rbegin(); at != paint_order_.rend(); ++at) {
            const auto& box = input_.layout->boxes[*at];
            if (eligible(*at) && pointer_events_[*at] && inside(box.border_box, point) &&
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
        const auto visible = box.clip ? intersect(box.border_box, *box.clip) : box.border_box;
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
    const HitTestInput& input_;
    std::vector<std::uint32_t> by_node_;
    // One byte per box rather than std::vector<bool>, whose bit proxies are slow in unoptimized builds.
    std::vector<unsigned char> disabled_;
    std::vector<unsigned char> pointer_events_;
    std::vector<unsigned char> scope_;
    std::vector<std::uint32_t> paint_order_;
    std::uint32_t modal_ = no_layout_parent;
};

} // namespace kumihimo::detail
