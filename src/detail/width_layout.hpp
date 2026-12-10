#pragma once

#include <kumihimo/style/resolved_style.hpp>

namespace kumihimo::detail {

// The first of a style's width layouts whose range holds `width`, or none.
inline const WidthLayout* width_layout(const ResolvedStyle& style, float width) {
    for (const auto& layout : style.width_layouts)
        if (width >= layout.at_least && width < layout.below) return &layout;
    return nullptr;
}

// Gives `target` the arrangement of `base`, then the fields `layout` declares.
inline void arrange(ResolvedStyle& target, const ResolvedStyle& base, const WidthLayout* layout) {
    target.display = base.display;
    target.direction = base.direction;
    target.flex_wrap = base.flex_wrap;
    target.align_content = base.align_content;
    target.justify = base.justify;
    target.align = base.align;
    target.gap = base.gap;
    target.column_gap = base.column_gap;
    target.row_gap = base.row_gap;
    target.grid_columns = base.grid_columns;
    target.grid_fill_columns = base.grid_fill_columns;
    if (!layout) return;
    if (layout->display) target.display = *layout->display;
    if (layout->direction) target.direction = *layout->direction;
    if (layout->flex_wrap) target.flex_wrap = *layout->flex_wrap;
    if (layout->align_content) target.align_content = *layout->align_content;
    if (layout->justify) target.justify = *layout->justify;
    if (layout->align) target.align = *layout->align;
    if (layout->gap) target.gap = *layout->gap;
    if (layout->column_gap) target.column_gap = *layout->column_gap;
    if (layout->row_gap) target.row_gap = *layout->row_gap;
    if (layout->grid_columns) target.grid_columns = *layout->grid_columns;
    if (layout->grid_fill_columns) target.grid_fill_columns = *layout->grid_fill_columns;
}

} // namespace kumihimo::detail
