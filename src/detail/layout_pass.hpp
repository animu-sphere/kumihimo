#pragma once

#include <kumihimo/layout/layout_box.hpp>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace kumihimo::detail {

// What one successful layout read beside its tree and styles: enough to tell whether another input gives its result.
struct LayoutPass {
    struct Measured {
        std::uint32_t node; // NodeHandle::index of a Text node.
        std::optional<float> width;
        TextMetrics metrics;
    };
    Size viewport;
    std::vector<Point> offsets;
    std::vector<Measured> texts; // Every distinct measurement, in node order.
};

// validate(LayoutInput) without checking each style on its own, for styles that passed validation.
std::vector<Diagnostic> validate_arrangement(const LayoutInput&);

// compute_layout for styles that passed validation, recording what the pass read when it succeeds.
Result<LayoutResult> compute_layout(const LayoutInput&, LayoutPass&);

// The accepted layout a replacement follows, with the tree and styles it was computed from.
struct PriorLayout {
    const UiTree* tree;
    std::span<const ResolvedStyle> styles;
    const LayoutResult* layout;
    const LayoutPass* pass;
};
// The result compute_layout would give for this input, taken from the prior one, when nothing layout reads differs:
// the viewport, offsets, layout fields of the styles, layout properties of the nodes, and the size of every text the
// prior pass measured, which is measured again, so another string of the same size or a replaced font is told apart
// by its metrics alone. Nothing otherwise. The trees must have the same shape and kinds (TreeMatch::same_shape).
std::optional<LayoutResult> repeat_layout(const PriorLayout&, const LayoutInput&);

} // namespace kumihimo::detail
