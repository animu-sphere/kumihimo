#pragma once

#include <kumihimo/ui/tree.hpp>
#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>

namespace kumihimo::detail {

// Each node's parent and the index after its subtree, by NodeHandle::index. Tree indices are preorder, so every parent
// precedes its children; the root is its own parent.
struct TreeShape {
    std::vector<std::uint32_t> parents, ends;
    explicit TreeShape(const UiTree& tree) : parents(tree.size(), 0), ends(tree.size(), 0) {
        visit(tree.document().root, 0, 0);
    }

private:
    std::uint32_t visit(const UiNode& node, std::uint32_t index, std::uint32_t parent) {
        parents[index] = parent;
        auto next = index + 1;
        for (const auto& child : node.children) next = visit(child, next, index);
        return ends[index] = next;
    }
};

inline constexpr std::uint32_t no_counterpart = std::numeric_limits<std::uint32_t>::max();

// The node of an earlier tree that stands where each node of a later one does, or no_counterpart. Counterparts have
// counterpart parents and the same kind; everything else about them may differ. Children pair in order when there are
// as many as before, and otherwise from both ends while their kind and author ID agree, so a row added to or removed
// from a list leaves the others paired.
struct TreeMatch {
    std::vector<std::uint32_t> from;
    bool same_shape = false; // Every node of both trees has its counterpart at its own index.

    TreeMatch(const UiTree& earlier, const UiTree& later) : from(later.size(), no_counterpart) {
        const auto &before = earlier.document().root, &after = later.document().root;
        if (before.kind == after.kind) pair(before, 0, TreeShape(earlier).ends, after, 0, TreeShape(later).ends);
        same_shape = earlier.size() == later.size();
        for (std::uint32_t i = 0; same_shape && i < from.size(); ++i) same_shape = from[i] == i;
    }

private:
    void pair(const UiNode& earlier, std::uint32_t earlier_index, const std::vector<std::uint32_t>& earlier_ends,
              const UiNode& later, std::uint32_t later_index, const std::vector<std::uint32_t>& later_ends) {
        from[later_index] = earlier_index;
        // A list the trees share is the same nodes in the same order.
        if (earlier.children.begin() == later.children.begin()) {
            for (auto i = later_index + 1; i < later_ends[later_index]; ++i) from[i] = i - later_index + earlier_index;
            return;
        }
        const auto old_count = earlier.children.size(), new_count = later.children.size();
        const bool in_order = old_count == new_count;
        const auto agrees = [&](const UiNode& a, const UiNode& b) {
            return a.kind == b.kind && (in_order || a.id == b.id);
        };
        const auto shared = std::min(old_count, new_count);
        std::size_t front = 0, back = 0;
        if (!in_order) {
            while (front < shared && agrees(earlier.children[front], later.children[front])) ++front;
            while (back < shared - front &&
                   agrees(earlier.children[old_count - 1 - back], later.children[new_count - 1 - back]))
                ++back;
        }
        auto old_child = earlier_index + 1, new_child = later_index + 1;
        std::size_t old_at = 0;
        for (std::size_t at = 0; at < new_count; ++at) {
            const bool trailing = at >= new_count - back;
            if (in_order || at < front || trailing) {
                const auto want = trailing && !in_order ? at + old_count - new_count : at;
                for (; old_at < want; ++old_at) old_child = earlier_ends[old_child];
                if (agrees(earlier.children[want], later.children[at]))
                    pair(earlier.children[want], old_child, earlier_ends, later.children[at], new_child, later_ends);
            }
            new_child = later_ends[new_child];
        }
    }
};

} // namespace kumihimo::detail
