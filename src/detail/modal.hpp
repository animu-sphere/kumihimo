#pragma once

#include "popup.hpp"
#include <kumihimo/style/resolved_style.hpp>
#include <algorithm>
#include <limits>
#include <span>
#include <vector>

namespace kumihimo::detail {

inline bool modal(const UiNode& node) {
    const auto* value = effective_property(node, property_names::modal);
    return value && std::get_if<bool>(value) && std::get<bool>(*value);
}

inline bool portal(const UiNode& node) {
    const auto* value = effective_property(node, property_names::portal);
    return value && std::get_if<bool>(value) && std::get<bool>(*value);
}

// A layer: a Portal, Popup, Modal or drag preview, presented in the root's overlay layer wherever it is declared.
// Its box's presentation parent is the root box; its logical parent stays its tree parent.
inline bool root_layer(const UiNode& node) {
    // One pass over the few properties a node declares, since every stage asks this of every node.
    for (const auto& [name, value] : node.properties) {
        if (name == property_names::drag_preview_x) return true;
        if (name == property_names::popup_anchor && std::holds_alternative<std::string>(value)) return true;
        if (name != property_names::modal && name != property_names::portal) continue;
        if (const auto* on = std::get_if<bool>(&value); on && *on) return true;
    }
    return false;
}

inline constexpr std::uint32_t no_enclosing_layer = std::numeric_limits<std::uint32_t>::max();

// One displayed layer: its node index, and the position in the same list of the nearest layer around it, or
// no_enclosing_layer.
struct DisplayedLayer {
    std::uint32_t node = 0;
    std::uint32_t enclosing = no_enclosing_layer;
};

// The layers below displayed ancestors in presentation order: tree preorder, except that the Modal and the layers
// declared inside it follow every other layer, so it stays above them wherever it is declared. A layer is presented
// only while the layer around it is.
inline std::vector<DisplayedLayer> displayed_layers(const UiTree& tree, std::span<const ResolvedStyle> styles) {
    std::vector<DisplayedLayer> layers;
    std::vector<bool> topmost; // The Modal or a layer inside it.
    if (styles.empty() || styles[0].display == Display::none) return layers;
    const auto visit = [&](const auto& self, NodeHandle node, std::uint32_t enclosing) -> void {
        for (const auto child : tree.children(node)) {
            if (styles[child.index].display == Display::none) continue;
            auto inner = enclosing;
            if (const auto& item = *tree.get(child); root_layer(item)) {
                inner = static_cast<std::uint32_t>(layers.size());
                topmost.push_back(modal(item) || (enclosing != no_enclosing_layer && topmost[enclosing]));
                layers.push_back({child.index, enclosing});
            }
            self(self, child, inner);
        }
    };
    visit(visit, tree.root(), no_enclosing_layer);
    if (std::none_of(topmost.begin(), topmost.end(), [](bool top) { return top; })) return layers;
    std::vector<std::uint32_t> moved(layers.size());
    std::vector<DisplayedLayer> ordered;
    ordered.reserve(layers.size());
    for (const bool top : {false, true})
        for (std::uint32_t i = 0; i < layers.size(); ++i)
            if (topmost[i] == top) {
                moved[i] = static_cast<std::uint32_t>(ordered.size());
                ordered.push_back(layers[i]);
            }
    // A layer inside a topmost layer is topmost too, so its enclosing layer stays earlier.
    for (auto& layer : ordered)
        if (layer.enclosing != no_enclosing_layer) layer.enclosing = moved[layer.enclosing];
    return ordered;
}

// Nodes in a subtree, counting its root. Tree indices are preorder, so a subtree's nodes are the indices
// [node, node + subtree_size).
inline std::uint32_t subtree_size(const UiNode& node) {
    std::uint32_t size = 1;
    for (const auto& child : node.children) size += subtree_size(child);
    return size;
}

// Whether `node` is `ancestor` or lies below it in the tree: its logical relationship, whatever layers present.
inline bool tree_descendant(const UiTree& tree, NodeHandle node, NodeHandle ancestor) {
    return node.index >= ancestor.index && node.index - ancestor.index < subtree_size(*tree.get(ancestor));
}

// The tree parent of every node by index; the root's is no_layout_parent.
inline std::vector<std::uint32_t> tree_parents(const UiTree& tree) {
    std::vector<std::uint32_t> parents(tree.size(), no_layout_parent);
    for (std::uint32_t i = 0; i < tree.size(); ++i)
        for (const auto child : tree.children({tree.root().tree, i})) parents[child.index] = i;
    return parents;
}

// The box of each box's logical parent: its tree parent's box, which every displayed node's parent has. It differs
// from the presentation parent only for a layer declared below the root. Logical parents precede their children.
inline std::vector<std::uint32_t> logical_parents(const UiTree& tree, const LayoutResult& layout) {
    const auto& boxes = layout.boxes;
    std::vector<std::uint32_t> by_node(tree.size(), no_layout_parent);
    for (std::uint32_t i = 0; i < boxes.size(); ++i) by_node[boxes[i].node.index] = i;
    const auto parents = tree_parents(tree);
    std::vector<std::uint32_t> result(boxes.size(), no_layout_parent);
    for (std::uint32_t i = 0; i < boxes.size(); ++i) {
        const auto parent = parents[boxes[i].node.index];
        result[i] = parent == no_layout_parent ? no_layout_parent : by_node[parent];
    }
    return result;
}

// Box indices in tree preorder: box order, except that layers declared below the root follow it among the boxes.
inline std::vector<std::uint32_t> logical_order(const LayoutResult& layout) {
    std::vector<std::uint32_t> order(layout.boxes.size());
    for (std::uint32_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
        return layout.boxes[a].node.index < layout.boxes[b].node.index;
    });
    return order;
}

} // namespace kumihimo::detail
