#pragma once

#include <kumihimo/style/resolved_style.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include <algorithm>
#include <span>

namespace kumihimo::detail {

// Resets the fields that only paint and paint-order consumers read, so that what remains is everything
// compute_layout can observe. A field missing here counts as a layout input, which only costs a relayout.
inline void clear_paint_fields(ResolvedStyle& style) {
    const ResolvedStyle neutral;
    style.opacity = neutral.opacity;
    style.background = neutral.background;
    style.border_color = neutral.border_color;
    style.corner_radius = neutral.corner_radius;
    style.color = neutral.color;
    style.z_index = neutral.z_index;
    style.composition = neutral.composition;
    style.backdrop_blur = neutral.backdrop_blur;
    style.blur = neutral.blur;
    style.effect.reset();
    style.clip_shape = neutral.clip_shape;
    style.mask.reset();
    style.color_matrix.reset();
    style.background_gradient.reset();
    style.border_gradient.reset();
    style.box_shadow.reset();
    style.extra_shadows.clear();
    style.outline.reset();
    style.background_shape = neutral.background_shape;
    style.background_antialias = neutral.background_antialias;
    style.background_procedural.reset();
    style.background_custom_shape.reset();
    style.transition.reset();
    style.child_presence.reset();
}

// Whether two styles are equal. Presentations share the styles that stand, which are one object.
inline bool same_style(const ResolvedStyle& a, const ResolvedStyle& b) { return &a == &b || a == b; }

// Whether compute_layout gives the same result for both styles of one node.
inline bool same_layout_inputs(const ResolvedStyle& a, const ResolvedStyle& b) {
    if (same_style(a, b)) return true;
    auto left = a, right = b;
    clear_paint_fields(left);
    clear_paint_fields(right);
    return left == right;
}

// The stages whose output can differ between two styles of one node. A layout input reaches every stage; the stacking
// order reaches input targeting beside paint, and every other field paint alone. Semantics read no style but through
// layout.
inline PropertyStages affected_stages(const ResolvedStyle& from, const ResolvedStyle& to) {
    using enum PropertyStages;
    if (same_style(from, to)) return none;
    if (!same_layout_inputs(from, to)) return layout | paint | input | semantics;
    return from.z_index != to.z_index ? paint | input : paint;
}

// Whether a layout computed from `a` is the layout of the same tree, viewport and offsets with `b`.
inline bool same_layout_inputs(StyleView a, StyleView b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](const ResolvedStyle& x, const ResolvedStyle& y) { return same_layout_inputs(x, y); });
}

} // namespace kumihimo::detail
