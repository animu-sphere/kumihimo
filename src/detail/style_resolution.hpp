#pragma once

#include <kumihimo/style/style_sheet.hpp>
#include "tree_match.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace kumihimo::detail {

// One node's style where it differs from the style the node had.
struct RestyledNode {
    std::uint32_t node; // NodeHandle::index.
    std::shared_ptr<const ResolvedStyle> style;
};

// A StyleInput that borrows what each node declares by itself, so that the nodes a replacement keeps need no copy.
class StyleRequest {
public:
    const UiTree* tree;
    const StyleSheet* sheet;
    InteractionState state;
    const Theme* theme;
    Motion motion;
    std::size_t override_count, default_count; // As many as nodes, or none.
    std::span<const NodeStyles> nodes;

    StyleRequest(const UiTree* tree, const StyleSheet* sheet, InteractionState state, std::span<const NodeStyles> nodes,
                 const Theme* theme, Motion motion)
        : tree(tree), sheet(sheet), state(std::move(state)), theme(theme), motion(motion), override_count(nodes.size()),
          default_count(nodes.size()), nodes(nodes) {}
    // Borrows the input's declarations.
    StyleRequest(const StyleInput& input)
        : tree(input.tree), sheet(input.sheet), state(input.state), theme(input.theme), motion(input.motion),
          override_count(input.overrides.size()), default_count(input.defaults.size()),
          made_(std::max(override_count, default_count)) {
        for (std::size_t i = 0; i < override_count; ++i) made_[i].overrides = &input.overrides[i];
        for (std::size_t i = 0; i < default_count; ++i) {
            const auto& widget = input.defaults[i];
            made_[i].defaults = &widget.declarations;
            made_[i].look = &widget.look;
            made_[i].owner = widget.owner;
        }
        nodes = made_;
    }
    StyleRequest(const StyleRequest&) = delete;
    StyleRequest& operator=(const StyleRequest&) = delete;

private:
    std::vector<NodeStyles> made_;
};

class StyleResolution;
// What a later input can take styles from: a resolution with what the nodes it resolved declared, the state its
// styles were last resolved for and those styles.
struct PriorStyles {
    const StyleResolution* resolution;
    std::span<const NodeStyles> nodes;
    const InteractionState* state;
    StyleView styles;
};

// resolve_styles, keeping what does not depend on the interaction state so that another state of the same input
// resolves only the nodes it can reach. The tree, sheet and theme are borrowed and must stay unchanged while it is used.
class StyleResolution {
public:
    StyleResolution();
    ~StyleResolution();
    StyleResolution(StyleResolution&&) noexcept;
    StyleResolution& operator=(StyleResolution&&) noexcept;

    // Resolves every node as resolve_styles does, and keeps the resolution when it succeeds.
    Result<SharedStyles> resolve(const StyleRequest&);
    // The same, of styles nothing shares yet.
    Result<std::vector<std::shared_ptr<ResolvedStyle>>> resolve_anew(const StyleRequest&);
    // The same result as resolve(), sharing the style of each node that `match` pairs with a node of the prior tree when
    // nothing its style depends on differs. Resolves every node when the sheet, theme or motion preference does, when
    // a widget look is new, or when a declaration is invalid.
    Result<SharedStyles> follow(const PriorStyles&, const TreeMatch& match, const StyleRequest&);
    // Whether the kept resolution is of this input's tree, sheet, theme and motion, so restyle() can take the input.
    // The overrides and defaults must be the ones it resolved.
    bool keeps(const StyleRequest&) const noexcept;
    // The nodes, in tree order, whose styles under `input.state` differ from `current`, the styles of the same input
    // under `from`: what comparing two full resolutions finds. A node is resolved again when a state its rules or
    // look can match changed, or when it inherits a value that did. Requires keeps(input).
    Result<std::vector<RestyledNode>> restyle(const StyleRequest& input, const InteractionState& from,
                                              StyleView current) const;

private:
    struct Rules;
    struct Kept;
    std::optional<SharedStyles> followed(const PriorStyles&, const TreeMatch&, const StyleRequest&);
    std::unique_ptr<const Kept> kept_;
};

} // namespace kumihimo::detail
