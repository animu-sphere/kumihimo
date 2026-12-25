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
    // Gives the subtree at `node`, whose preorder index is `index`, back what eligibility changed in it.
    static void restore_eligibility(UiNode& node, std::uint32_t index, std::span<const IneligibleNode>);
    // UiTree::create, taking the document.
    static std::unique_ptr<UiTree> tree(UiDocument);
};

} // namespace kumihimo::detail
