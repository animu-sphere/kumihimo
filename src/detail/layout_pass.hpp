#pragma once

#include <kumihimo/layout/layout_box.hpp>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace kumihimo::detail {

// What one successful layout worked out about each node, by NodeHandle::index, for a later one to keep where the node
// and its flow subtree are the same. Every value follows from that subtree and the size it is recorded with alone, not
// from where the node is, and values that a percentage of the parent's size takes part in are not recorded.
struct LayoutMemo {
    struct Basis {
        std::optional<float> width; // The assigned border-box width; none for the node's own.
        Size size;
    };
    struct Baseline {
        Size border;
        std::optional<float> baseline;
    };
    struct Node {
        std::optional<std::pair<float, float>> intrinsic; // Min-content and max-content widths its width asks for.
        std::optional<float> least;                       // Its min-content width, where fitting it asked.
        // The size its flow children were placed in; NaN when they were not.
        Size placed{std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN()};
        Rect box; // As a flow child: its border box from its parent's corner, before scrolling and sticking.
        std::uint32_t flow_children = 0;
    };
    std::vector<Node> nodes;
    std::vector<Basis> bases;
    std::vector<Baseline> baselines;
    // Where each node's values start; the end follows.
    std::vector<std::uint32_t> basis_starts, baseline_starts;
};
// The sizes kept of one node before they are worked out afresh, so that a changing width does not collect them.
inline constexpr std::uint32_t max_kept_sizes = 16;

// What one successful layout read beside its tree and styles: enough to tell whether another input gives its result.
struct LayoutPass {
    struct Measured {
        std::uint32_t node; // NodeHandle::index of a Text node.
        std::optional<float> width;
        TextMetrics metrics;
    };
    Size viewport;
    std::vector<Point> offsets;
    // Every distinct measurement the result follows from, in node order, and some that earlier layouts needed.
    std::vector<Measured> texts;
    std::vector<std::uint32_t> starts; // By NodeHandle::index, where the node's measurements start; the end follows.
    std::shared_ptr<const LayoutMemo> memo;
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

// compute_layout for styles that passed validation, recording what the pass read and worked out when it succeeds. While
// the shaper's revision stands, it follows the prior layout: only nodes whose layout inputs or texts differ and the
// ancestors they are in the flow of are measured again, and only boxes with another size or a changed flow subtree
// place their children again. The result is the one a layout without a prior gives, bit for bit. With `repeated`, a
// prior layout of a tree with the same shape is returned as it is when nothing differs, which `repeated` reports.
Result<LayoutResult> compute_layout(const LayoutInput&, LayoutPass&, const PriorLayout* = nullptr,
                                    bool* repeated = nullptr);
// The result compute_layout would give for this input, taken from the prior one, when nothing layout reads differs:
// the viewport, offsets, layout fields of the styles, layout properties of the nodes, and the size of every text the
// prior pass measured. A text whose string or shaping revision differs is measured again, so another string of the
// same size keeps the layout and a replaced font does not. Nothing otherwise. The trees must have the same shape and kinds (TreeMatch::same_shape).
std::optional<LayoutResult> repeat_layout(const PriorLayout&, const LayoutInput&);

} // namespace kumihimo::detail
