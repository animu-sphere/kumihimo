#pragma once

#include "popup.hpp"
#include <kumihimo/style/resolved_style.hpp>
#include <algorithm>
#include <limits>
#include <numeric>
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

// A Portal the person moves, which stays below the other layers of its Modal level, such as an open menu.
inline bool floating(const UiNode& node) {
    const auto* value = effective_property(node, property_names::floating);
    return value && std::get_if<bool>(value) && std::get<bool>(*value);
}

// The place in the presentation order of a layer within a layer of key `enclosing`, 0 for none, by which layers stack
// before tree preorder: twice the preorder number of its nearest Modal, itself included, and one more for a layer above
// that Modal's floating panels. `modals` counts the Modals so far.
inline std::uint32_t layer_key(bool modal, bool floating, std::uint32_t enclosing, std::uint32_t& modals) {
    if (modal) return 2 * ++modals;
    return floating ? enclosing : enclosing | 1u;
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

// The layers below displayed ancestors in presentation order. Modals stack in tree preorder, each with the layers whose
// nearest Modal it is: a later Modal, or one declared inside another, stays above every earlier Modal's layers, and
// all of them above the layers outside any Modal. Layers of one Modal keep tree preorder, its floating panels below the
// others, except for one declared inside such another layer. A layer is presented only
// while the layer around it is.
inline std::vector<DisplayedLayer> displayed_layers(const UiTree& tree, StyleView styles) {
    std::vector<DisplayedLayer> layers;
    std::vector<std::uint32_t> levels; // Each layer's layer_key.
    std::uint32_t modals = 0;
    if (styles.empty() || styles[0].display == Display::none) return layers;
    const auto visit = [&](const auto& self, NodeHandle node, std::uint32_t enclosing) -> void {
        for (const auto child : tree.children(node)) {
            if (styles[child.index].display == Display::none) continue;
            auto inner = enclosing;
            if (const auto& item = *tree.get(child); root_layer(item)) {
                inner = static_cast<std::uint32_t>(layers.size());
                levels.push_back(layer_key(modal(item), floating(item),
                                           enclosing != no_enclosing_layer ? levels[enclosing] : 0, modals));
                layers.push_back({child.index, enclosing});
            }
            self(self, child, inner);
        }
    };
    visit(visit, tree.root(), no_enclosing_layer);
    if (std::ranges::is_sorted(levels)) return layers;
    std::vector<std::uint32_t> order(layers.size());
    std::iota(order.begin(), order.end(), std::uint32_t{0});
    std::ranges::stable_sort(order, {}, [&](std::uint32_t i) { return levels[i]; });
    std::vector<std::uint32_t> moved(layers.size());
    std::vector<DisplayedLayer> ordered;
    ordered.reserve(layers.size());
    for (const auto i : order) {
        moved[i] = static_cast<std::uint32_t>(ordered.size());
        ordered.push_back(layers[i]);
    }
    // A layer's level is never below that of the layer around it, so its enclosing layer stays earlier.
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

} // namespace kumihimo::detail
