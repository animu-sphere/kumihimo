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
    std::vector<Measured> texts;       // Every distinct measurement, in node order.
    std::vector<std::uint32_t> starts; // By NodeHandle::index, where the node's measurements start; the end follows.
    // The shaper that measured them and its shaping revision then.
    const TextShaper* shaper = nullptr;
    std::optional<std::uint64_t> shaping_revision;

    void measured_by(const TextShaper& text) {
        shaper = &text;
        shaping_revision = text.shaping_revision();
    }
    // Whether this shaper still promises the metrics these texts had.
    bool stands_for(const TextShaper& text) const {
        return shaper == &text && shaping_revision && shaping_revision == text.shaping_revision();
    }
};

// validate(LayoutInput) without checking each style on its own, for styles that passed validation.
std::vector<Diagnostic> validate_arrangement(const LayoutInput&);

// An earlier layout that a later one follows, with the tree and styles it was computed from.
struct PriorLayout {
    const UiTree* tree;
    std::span<const ResolvedStyle> styles;
    const LayoutResult* layout;
    const LayoutPass* pass;
    // TreeMatch::from when the later layout has another tree; empty when nodes stand at the same indices.
    std::span<const std::uint32_t> from{};
};

// compute_layout for styles that passed validation, recording what the pass read when it succeeds. A text the prior
// pass measured with the same string, text style and width keeps those metrics while the shaper's revision stands.
Result<LayoutResult> compute_layout(const LayoutInput&, LayoutPass&, const PriorLayout* = nullptr);
// The result compute_layout would give for this input, taken from the prior one, when nothing layout reads differs:
// the viewport, offsets, layout fields of the styles, layout properties of the nodes, and the size of every text the
// prior pass measured. A text whose string or shaping revision differs is measured again, so another string of the
// same size keeps the layout and a replaced font does not. Nothing otherwise. The trees must have the same shape and kinds (TreeMatch::same_shape).
std::optional<LayoutResult> repeat_layout(const PriorLayout&, const LayoutInput&);

} // namespace kumihimo::detail
