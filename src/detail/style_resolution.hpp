#pragma once

#include <kumihimo/style/style_sheet.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace kumihimo::detail {

// One node's style where it differs from the style the node had.
struct RestyledNode {
    std::uint32_t node; // NodeHandle::index.
    ResolvedStyle style;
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
    Result<std::vector<ResolvedStyle>> resolve(const StyleInput&);
    // Whether the kept resolution is of this input's tree, sheet, theme and motion, so restyle() can take the input.
    // The overrides and defaults must be the ones it resolved.
    bool keeps(const StyleInput&) const noexcept;
    // The nodes, in tree order, whose styles under `input.state` differ from `current`, the styles of the same input
    // under `from`: what comparing two full resolutions finds. A node is resolved again when a state its rules or
    // look can match changed, or when it inherits a value that did. Requires keeps(input).
    Result<std::vector<RestyledNode>> restyle(const StyleInput& input, const InteractionState& from,
                                              std::span<const ResolvedStyle> current) const;

private:
    struct Kept;
    std::unique_ptr<const Kept> kept_;
};

} // namespace kumihimo::detail
