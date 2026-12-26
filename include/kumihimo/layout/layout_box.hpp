#pragma once

#include <kumihimo/layout/geometry.hpp>
#include <kumihimo/style/resolved_style.hpp>
#include <kumihimo/text/text.hpp>
#include <kumihimo/ui/tree.hpp>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace kumihimo {

inline constexpr std::uint32_t no_layout_parent = std::numeric_limits<std::uint32_t>::max();

// Scroll state of an Overflow::scroll box. The viewport is the box's padding box.
struct ScrollGeometry {
    Size extent;  // Scrollable size measured from the padding box origin; never smaller than the viewport.
    Point offset; // Applied offset, clamped into [0, extent - viewport] on each axis.
    bool operator==(const ScrollGeometry&) const = default;
};

// Allocation and presentation geometry of one displayed node, in root logical units.
struct LayoutBox {
    NodeHandle node;
    // Index into LayoutResult::boxes of the presentation parent: the tree parent's box, or the root box for a layer
    // (a Portal, Popup, Modal or drag preview) declared below the root.
    std::uint32_t parent = no_layout_parent;
    Rect border_box;
    Edges border;
    Edges padding;
    bool visible = true; // Hidden boxes keep geometry but neither paint nor receive input.
    // Intersection of clipping ancestors' presented padding boxes; absent when no ancestor clips.
    // Paint and hit testing restrict this box to it; the box's own overflow affects only descendants.
    std::optional<Rect> clip;
    // Present exactly for Overflow::scroll boxes. Descendant geometry already includes the offset.
    std::optional<ScrollGeometry> scroll;
    // From allocation to presented coordinates: the box's own transform and its ancestors'. Clipping and scrolling
    // boxes are always upright().
    Affine2D transform;
    // How far a sticky position moved the box from where its parent placed it; border_box includes the move.
    Point sticky_shift;

    Rect padding_box() const noexcept { return inset(border_box, border); }
    Rect content_box() const noexcept { return inset(padding_box(), padding); }
    // Upright rectangles around the presented boxes, which rotation and skew make larger than the boxes.
    Rect visual_bounds() const noexcept { return transform.bounds(border_box); }
    Rect visual_padding_box() const noexcept { return transform.bounds(padding_box()); }
    Rect visual_content_box() const noexcept { return transform.bounds(content_box()); }
    // Whether the presented border box, rather than the rectangle around it, holds the point. Its left and top
    // edges belong to it and its right and bottom edges do not. The clip is not considered.
    bool contains(Point point) const noexcept {
        const auto area = transform.upright() ? visual_bounds() : border_box;
        const auto p = transform.upright() ? point : transform.unmap(point);
        return p.x >= area.origin.x && p.y >= area.origin.y && double(p.x) - area.origin.x < area.size.width &&
               double(p.y) - area.origin.y < area.size.height;
    }
    Rect visible_bounds() const noexcept {
        const auto bounds = visual_bounds();
        return clip ? intersect(bounds, *clip) : bounds;
    }
    // Largest offset on each axis; zero without scroll geometry.
    Point scroll_limit() const noexcept {
        if (!scroll) return {};
        const auto viewport = padding_box().size;
        return {scroll->extent.width - viewport.width, scroll->extent.height - viewport.height};
    }
    bool operator==(const LayoutBox&) const = default;
};

// What decided one axis of a box's border-box size; see docs/architecture/layout.md#implemented-layout-explanations.
enum class SizeSource : std::uint8_t {
    fixed,        // A points declaration.
    percent,      // A percentage of the available size.
    min_content,  // A min_content width.
    max_content,  // A max_content width.
    fit_content,  // A fit_content width: the available size kept between min-content and max-content.
    aspect_ratio, // The other axis carried through the aspect ratio.
    content,      // An automatic size: the content plus border and padding.
    viewport,     // The root filling the viewport.
    stretched,    // The cross axis, Stack area or Grid area the parent assigned.
    grown,        // Flex growth along the parent's main axis.
    shrunk,       // Flex shrinking along the parent's main axis.
    offsets,      // An absolute box between a pair of offsets.
    layer,        // A Portal, popup, modal or drag preview fitted to the viewport boundary or its anchor.
    narrowed,     // A width placed without stretching, narrowed to the parent's room but not below min-content.
};

// One axis of an explained box, in border-box logical units. Indefinite values are NaN and limits without a
// maximum are infinite.
struct LayoutAxis {
    SizeSource source = SizeSource::content;
    float available = 0; // Space the parent offered along the axis, which percentages resolve against.
    float requested = 0; // The size the declaration asks for; the natural size when automatic.
    float natural = 0;   // Content plus border and padding; a height is measured at the box's width.
    float min = 0;       // Effective limits, including a fit_content width's intrinsic range.
    float max = 0;
    bool limited = false; // A limit moved the requested size.
    float size = 0;       // Resolved border-box extent, before transforms.
    bool operator==(const LayoutAxis&) const = default;
};

struct LayoutExplanation {
    LayoutAxis width;
    LayoutAxis height;
    std::uint32_t measures = 0; // Text shaper measurements of this node during the pass, before explaining.
    // Layout warnings about this box, also among the result's diagnostics; see
    // docs/architecture/layout.md#implemented-layout-diagnostics.
    std::vector<Diagnostic> issues;
    bool operator==(const LayoutExplanation&) const = default;
};

// Boxes in presentation preorder: the ordinary content in tree preorder, then each presented layer's subtree in
// presentation order, without the layers inside it; see docs/architecture/layout.md#implemented-portals.
// Display::none subtrees, popups without an available anchor and the layers inside an absent layer are absent.
// Owned; handles refer to the input tree.
struct LayoutResult {
    std::vector<LayoutBox> boxes;
    // Empty unless LayoutInput::explain; then one per box, in the same order.
    std::vector<LayoutExplanation> explanations;
    bool operator==(const LayoutResult&) const = default;
};

// Everything is borrowed for one layout pass. styles[i] belongs to the node whose handle index is i.
struct LayoutInput {
    const UiTree* tree = nullptr;
    StyleView styles;
    Size viewport; // Available size for the root's margin box.
    TextShaper* text = nullptr;
    // Empty, or one requested scroll offset per node by NodeHandle::index. Layout clamps each scroll box's
    // offset into its limits and ignores entries for other nodes.
    std::span<const Point> scroll_offsets;
    // Records why each box has its size in LayoutResult::explanations, and reports overflow, unmet constraints
    // and indefinite percentages as warnings. Explaining measures more text after the pass; it never changes the
    // boxes.
    bool explain = false;
};

std::vector<Diagnostic> validate(const LayoutInput&);

// Full-tree flex/stack/grid and anchored popup layout; see docs/architecture/layout.md. Fails with validate()
// diagnostics, text measurement errors under /nodes/<index>, or non_finite_geometry. A successful result's
// diagnostics hold only warnings: aspect_ratio_unkept, and with LayoutInput::explain the layout diagnostics.
Result<LayoutResult> compute_layout(const LayoutInput&);

} // namespace kumihimo
