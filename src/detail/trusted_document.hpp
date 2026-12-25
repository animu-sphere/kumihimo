#pragma once

#include <kumihimo/ui/document.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace kumihimo {
class CommandSnapshot;
class UiTree;
} // namespace kumihimo

namespace kumihimo::detail {

// A node eligibility disabled, by its preorder index, with the `disabled` property it had.
using IneligibleNode = std::pair<std::uint32_t, std::optional<Property>>;

// The stages after lowering, for a document that already passed validation against the same context, such as the
// runtime's lowered composition. The public entry points validate and copy their input first; these take a valid
// document and repeat neither.
struct TrustedDocument {
    // CommandSnapshot::apply_eligibility, in place. Returns what it changed, in preorder.
    static std::vector<IneligibleNode> apply_eligibility(const CommandSnapshot&, UiDocument&);
    // Gives the subtree at `node`, whose preorder index is `index`, back what eligibility changed in it. `ends` has the
    // index after each node's subtree.
    static void restore_eligibility(UiNode& node, std::uint32_t index, std::span<const std::uint32_t> ends,
                                    std::span<const IneligibleNode>);
    // Marks every list of children below the node as never changing again, so that copies share them.
    static void share(UiNode& node);
    // Calls edit(node, change) for each of `changes`, pairs of a node's index and a value in order of the index, in the
    // subtree at `node`, whose own index is `index`. Only the lists on the way to those nodes are made its own.
    template<class Change, class Edit>
    static void edit(UiNode& node, std::uint32_t index, std::span<const std::uint32_t> ends,
                     std::span<const Change>& changes, const Edit& edit_node) {
        for (; !changes.empty() && changes.front().first == index; changes = changes.subspan(1))
            edit_node(node, changes.front());
        auto child = index + 1;
        for (std::size_t i = 0; !changes.empty() && changes.front().first < ends[index]; child = ends[child], ++i)
            if (changes.front().first < ends[child]) edit(node.children[i], child, ends, changes, edit_node);
    }
    // UiTree::create, taking the document.
    static std::unique_ptr<UiTree> tree(UiDocument);
};

} // namespace kumihimo::detail
