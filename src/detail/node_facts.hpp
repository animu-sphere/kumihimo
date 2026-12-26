#pragma once

#include <kumihimo/semantics/semantics.hpp>
#include <kumihimo/ui/tree.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace kumihimo::detail {

// What targeting and semantics ask of every node, read from its properties and events alone: neither its descendants,
// its ancestors, its styles nor its box. A node that did not change therefore keeps its facts.
struct NodeFacts {
    // The role the node declares; a Text outside a control, and the document root, get theirs from where they stand.
    std::optional<SemanticRole> role;
    bool disabled = false;
    bool focusable = false;
    bool pointer_events = true;
    bool pointer_through = false;
    bool modal = false;
    bool layer = false; // root_layer.
    bool drag_preview = false;
    bool tree_parent = false;
    bool described = false; // Declares a property that fills a semantic entry, beyond its role and actions.
    bool operator==(const NodeFacts&) const = default;
};

NodeFacts node_facts(const UiNode&);

// The facts of every node of a tree, by NodeHandle::index.
using TreeFacts = std::vector<NodeFacts>;

// An earlier tree's facts for a later one to follow, with the index in it of the node standing where each later node
// does, or no_counterpart. The earlier tree outlives the call.
struct PriorFacts {
    const UiTree* tree = nullptr;
    std::shared_ptr<const TreeFacts> facts;
    std::span<const std::uint32_t> counterparts;
};

// The facts of `tree`, equal to reading every node. A node the trees share takes the facts `prior` has for it.
std::shared_ptr<const TreeFacts> tree_facts(const UiTree& tree, const PriorFacts* prior = nullptr);

} // namespace kumihimo::detail
