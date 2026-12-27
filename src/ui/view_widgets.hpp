#pragma once

// The descriptors of the built-in `.kumihimo` element kinds, which view_schema.hpp publishes and the view loader
// validates and lowers every element through. The loader's lowering table lists the same kinds in the same order,
// which a static_assert checks.

#include <kumihimo/ui/view_schema.hpp>
#include <array>

namespace kumihimo::authoring::widget_table {

using enum ViewValueType;
using P = ViewPropertyDescriptor;
using S = ViewStateTypes;

inline constexpr P element_properties[] = {
    {.name = "id", .type = identifier, .accepts = "a name or a string, unique among the view's author IDs"},
    {.name = "key",
     .type = string,
     .accepts = "a string or a number distinct among the elements one `for` repeats; only those elements take it"},
    {.name = "classes", .type = strings, .accepts = "one or more strings"},
    {.name = "style", .type = identifier, .accepts = "a style the element's file declares or imports"},
    {.name = "variant",
     .type = identifier,
     .accepts = "a variant block of the style `style` names, or an empty string for none"},
    {.name = "padding",
     .type = numbers,
     .accepts = "one number, vertical and horizontal, or top, right, bottom and left"},
    {.name = "margin",
     .type = numbers,
     .accepts = "one number, vertical and horizontal, or top, right, bottom and left, each at least 0"},
    {.name = "border",
     .type = numbers,
     .accepts = "border widths: one number, vertical and horizontal, or top, right, bottom and left, each at least 0"},
    {.name = "gap", .type = number, .accepts = "points"},
    {.name = "width",
     .type = size,
     .accepts = "points, a percentage of the parent, min_content, max_content or fit_content"},
    {.name = "height",
     .type = size,
     .accepts = "points, a percentage of the parent, min_content, max_content or fit_content"},
    {.name = "grow", .type = number, .accepts = "a share of the free space"},
    {.name = "shrink", .type = number, .accepts = "a share of the overflow a flex box takes back, at least 0"},
    {.name = "min_width", .type = number, .accepts = "points the border box is at least wide, at least 0"},
    {.name = "min_height", .type = number, .accepts = "points the border box is at least tall, at least 0"},
    {.name = "max_width", .type = number, .accepts = "points the border box is at most wide, or none"},
    {.name = "max_height", .type = number, .accepts = "points the border box is at most tall, or none"},
    {.name = "aspect_ratio", .type = number, .accepts = "width over height"},
    {.name = "display", .type = keyword, .accepts = "flex, stack, grid or none"},
    {.name = "direction", .type = keyword, .accepts = "column, or row to lay a flex box's children along a row"},
    {.name = "flex_wrap", .type = keyword, .accepts = "no_wrap, wrap or wrap_reverse"},
    {.name = "align_content",
     .type = keyword,
     .accepts = "stretch, start, center, end or space_between, packing a wrapping box's lines"},
    {.name = "justify", .type = keyword, .accepts = "start, center, end or space_between"},
    {.name = "align", .type = keyword, .accepts = "start, center, end, stretch or baseline"},
    {.name = "align_self", .type = keyword, .accepts = "auto, start, center, end, stretch or baseline"},
    {.name = "font",
     .type = identifier,
     .accepts = "a name or a string the host registered as a font, or a font the file imports"},
    {.name = "font_size", .type = number, .accepts = "points"},
    {.name = "font_role", .type = keyword, .accepts = "ui, heading, caption, mono, numeric or icon"},
    {.name = "background", .type = fill, .accepts = "a color, a gradient or a shader instance"},
    {.name = "shape",
     .type = shape,
     .accepts = "a shape shader's instance, drawn as the element's rounded rectangle where no backend has it"},
    {.name = "color", .type = color, .accepts = "a color"},
    {.name = "border_color", .type = color, .accepts = "a color"},
    {.name = "outline_color", .type = color, .accepts = "a color for a ring outside the border, which takes no space"},
    {.name = "outline_width", .type = number, .accepts = "points of the outline ring, at least 0"},
    {.name = "outline_offset", .type = number, .accepts = "points between the border and the outline ring, at least 0"},
    {.name = "box_shadow",
     .type = shadow,
     .accepts = "shadow(<x> <y>, <softness>, <color>) under the element, which takes no space, or none"},
    {.name = "corner_radius", .type = number, .accepts = "points, at least 0"},
    {.name = "antialias",
     .type = boolean,
     .accepts = "true, the default, to smooth the background's curved edges, or false"},
    {.name = "opacity", .type = number, .accepts = "from 0 to 1, multiplying the element's and its descendants' alpha"},
    {.name = "composition",
     .type = keyword,
     .accepts = "direct, or layer to fade the element and its descendants as one group"},
    {.name = "backdrop_blur", .type = number, .accepts = "a radius in points from 0 to 64 blurring what is behind"},
    {.name = "overflow", .type = keyword, .accepts = "visible, clip or scroll"},
    {.name = "clip_shape",
     .type = keyword,
     .accepts = "box, or background to clip children to the background's rounded corners"},
    {.name = "transition",
     .type = timings,
     .accepts = "all or style fields, each with a time, an optional easing and an optional delay"},
    {.name = "child_presence",
     .type = timings,
     .accepts = "enter and exit, each with a time, an optional easing and an optional delay"},
    {.name = "position", .type = keyword, .accepts = "flow, absolute or sticky"},
    {.name = "left", .type = number, .accepts = "points from the containing box's left edge, or auto"},
    {.name = "top", .type = number, .accepts = "points from the containing box's top edge, or auto"},
    {.name = "right", .type = number, .accepts = "points from the containing box's right edge, or auto"},
    {.name = "bottom", .type = number, .accepts = "points from the containing box's bottom edge, or auto"},
    {.name = "containing",
     .type = keyword,
     .accepts = "parent, or positioned for an absolute element's nearest positioned ancestor"},
    {.name = "positioned",
     .type = boolean,
     .accepts = "true to contain absolute descendants whose containing is positioned"},
    {.name = "z_index",
     .type = whole,
     .accepts = "a whole number; siblings paint and hit in ascending order, ties in source order"},
    {.name = "grid_columns",
     .type = tracks,
     .accepts = "a grid box's explicit columns, such as auto clamp(160, 1fr, 320) 120"},
    {.name = "grid_rows", .type = tracks, .accepts = "a grid box's explicit rows"},
    {.name = "grid_auto_rows", .type = track, .accepts = "the track of each row added as children need it"},
    {.name = "grid_auto_columns", .type = track, .accepts = "the track of each column added as children need it"},
    {.name = "grid_fill_columns", .type = track, .accepts = "a points or fr track repeated as often as the width fits"},
    {.name = "grid_auto_flow", .type = keyword, .accepts = "sparse, or dense to backfill earlier holes"},
    {.name = "column_gap", .type = number, .accepts = "points between a grid box's columns"},
    {.name = "row_gap", .type = number, .accepts = "points between a grid box's rows"},
    {.name = "grid_column", .type = whole, .accepts = "the first column of a Grid child's area, from 0 to 255"},
    {.name = "grid_row", .type = whole, .accepts = "the first row of a Grid child's area, from 0 to 255"},
    {.name = "grid_column_span", .type = whole, .accepts = "the columns a Grid child spans, from 1 to 256"},
    {.name = "grid_row_span", .type = whole, .accepts = "the rows a Grid child spans, from 1 to 256"},
    {.name = "grid_horizontal", .type = keyword, .accepts = "start, center, end or stretch"},
    {.name = "grid_vertical", .type = keyword, .accepts = "start, center, end or stretch"},
    {.name = "stack_horizontal", .type = keyword, .accepts = "start, center, end or stretch"},
    {.name = "stack_vertical", .type = keyword, .accepts = "start, center, end or stretch"},
};

// Of what shows or places others without taking input itself, so that a view can lay it over or around a world.
inline constexpr P pointer_through{.name = "pointer_through",
                                   .type = boolean,
                                   .fallback = "false",
                                   .accepts = "a bool, or a name or expression that reads one; true leaves the element "
                                              "itself, not its children, out of pointer hits"};
inline constexpr P container_properties[] = {pointer_through};

inline constexpr P entry_properties[] = {
    {.name = "key", .type = identifier, .required = true, .accepts = "a name or a string, distinct among the entries"},
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the entry"},
};

inline constexpr P component_properties[] = {
    {.name = "key",
     .type = identifier,
     .required = true,
     .accepts = "a name or a string, distinct among the components"},
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "draft", .type = state, .required = true, .accepts = "a text edit state", .states = S::text_edit},
    {.name = "value", .type = state, .required = true, .accepts = "a float state", .states = S::decimal},
};
inline constexpr P section_properties[] = {
    {.name = "key", .type = identifier, .required = true, .accepts = "a name or a string, distinct among the sections"},
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "expanded", .type = state, .required = true, .accepts = "a bool state", .states = S::boolean},
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the entry"},
};

inline constexpr P column_properties[] = {
    {.name = "key",
     .type = identifier,
     .required = true,
     .accepts = "the record field each cell shows, distinct among the columns"},
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "width", .type = track, .fallback = "1fr", .accepts = "points or an fr share"},
};

inline constexpr P menu_bar_menu_properties[] = {
    {.name = "key", .type = identifier, .required = true, .accepts = "a name or a string, distinct among the menus"},
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "activate",
     .type = command,
     .required = true,
     .event = true,
     .accepts = "a registered command without arguments, which opens the menu or closes it while it is open"},
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the menu and its items"},
};
inline constexpr P menu_item_properties[] = {
    {.name = "key",
     .type = identifier,
     .required = true,
     .accepts = "a name or a string, distinct among the menu's items"},
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "activate",
     .type = command,
     .required = true,
     .event = true,
     .accepts = "a registered command; of an item with a submenu, one that opens it or closes it while it is open"},
    {.name = "icon",
     .type = string,
     .fallback = "\"\"",
     .accepts = "SVG markup shown before the label, or a name or expression that reads it; empty shows none"},
    {.name = "shortcut",
     .type = string,
     .fallback = "\"\"",
     .accepts = "a string, such as the keys that run the command, shown muted at the end of the row; empty shows none, "
                "and so does an item with a submenu"},
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the item and its submenu"},
};

inline constexpr P text_properties[] = {
    {.name = "text", .type = text, .required = true, .accepts = "a string, an expression or a text the view follows"},
    pointer_through,
};
inline constexpr P card_properties[] = {
    {.name = "title",
     .type = text,
     .accepts = "a string, an expression or a text the view follows, above the children"},
};
inline constexpr P dialog_properties[] = {
    {.name = "title",
     .type = text,
     .required = true,
     .accepts = "a string, an expression or a text the view follows, above the children"},
    {.name = "open",
     .type = boolean,
     .required = true,
     .accepts = "a bool, or a name or expression that reads one; true shows the dialog"},
    {.name = "close",
     .type = command,
     .required = true,
     .event = true,
     .accepts = "a registered command without arguments, which clears what `open` reads"},
};
inline constexpr P tooltip_properties[] = {
    {.name = "anchor", .type = identifier, .required = true, .accepts = "the author ID of the control it explains"},
    {.name = "text",
     .type = text,
     .accepts = "a string, an expression or a text the view follows, in place of children"},
    {.name = "open",
     .type = boolean,
     .accepts = "a bool, or a name or expression that reads one; without it the tooltip shows while its anchor is "
                "hovered or focused"},
    {.name = "side", .type = keyword, .fallback = "bottom", .accepts = "bottom, top, left or right of the anchor"},
    {.name = "distance", .type = number, .fallback = "4", .accepts = "points between the anchor and the tooltip"},
    {.name = "delay",
     .type = number,
     .fallback = "0",
     .accepts = "seconds the anchor is hovered or focused before the tooltip shows, at least 0"},
};
inline constexpr P drag_preview_properties[] = {
    {.name = "drag",
     .type = data,
     .required = true,
     .accepts = "state of a drag the runtime routes, a std::optional of TypedDrag, CollectionDrag or DockDrag, or a "
                "std::optional<Point>"},
    {.name = "offset", .type = number, .fallback = "14", .accepts = "points between the pointer and the preview"},
};
inline constexpr P toolbar_properties[] = {
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
};
inline constexpr P menu_bar_properties[] = {
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "open",
     .type = string,
     .fallback = "\"\"",
     .accepts = "the key of the open menu, or a name or expression that reads it; empty while every menu is closed"},
    {.name = "submenus",
     .type = names,
     .accepts = "a list of strings the view names: the keys of the open submenu items, outermost first"},
};
inline constexpr P menu_properties[] = {
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "anchor", .type = identifier, .required = true, .accepts = "the author ID of the control that opens it"},
    {.name = "open",
     .type = boolean,
     .required = true,
     .accepts = "a bool, or a name or expression that reads one; true shows the menu"},
    {.name = "close",
     .type = command,
     .required = true,
     .event = true,
     .accepts = "a registered command without arguments, which clears what `open` reads"},
    {.name = "side", .type = keyword, .fallback = "bottom", .accepts = "bottom, top, left or right of the anchor"},
    {.name = "distance", .type = number, .fallback = "4", .accepts = "points between the anchor and the menu"},
};
// `open` comes before the event of its name, which `on open` gives.
inline constexpr P context_menu_properties[] = {
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "target", .type = identifier, .required = true, .accepts = "the author ID of the element it is for"},
    {.name = "at", .type = data, .required = true, .accepts = "Point"},
    {.name = "open",
     .type = boolean,
     .required = true,
     .accepts = "a bool, or a name or expression that reads one; true shows the menu"},
    {.name = "close",
     .type = command,
     .required = true,
     .event = true,
     .accepts = "a registered command without arguments, which clears what `open` reads"},
    {.name = "open",
     .type = command,
     .event = true,
     .accepts = "a registered command without arguments, which a secondary press on the target or Shift+F10 requests"},
};
inline constexpr P button_properties[] = {
    {.name = "label", .type = text, .required = true, .accepts = "a string, an expression or a text the view follows"},
    {.name = "activate", .type = command, .required = true, .event = true, .accepts = "a registered command"},
    {.name = "icon",
     .type = string,
     .fallback = "\"\"",
     .accepts = "SVG markup shown before the label, or a name or expression that reads it; empty shows none"},
    {.name = "accessible_name",
     .type = text,
     .accepts = "a string, an expression or a text the view follows, which names the control in place of its label"},
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the control"},
};
inline constexpr P checkbox_properties[] = {
    {.name = "label", .type = text, .required = true, .accepts = "a string, an expression or a text the view follows"},
    {.name = "checked", .type = state, .required = true, .accepts = "a bool state", .states = S::boolean},
    {.name = "accessible_name",
     .type = text,
     .accepts = "a string, an expression or a text the view follows, which names the control in place of its label"},
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the control"},
};
inline constexpr P switch_properties[] = {
    {.name = "label", .type = text, .required = true, .accepts = "a string, an expression or a text the view follows"},
    {.name = "on", .type = state, .required = true, .accepts = "a bool state", .states = S::boolean},
    {.name = "accessible_name",
     .type = text,
     .accepts = "a string, an expression or a text the view follows, which names the control in place of its label"},
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the control"},
};
inline constexpr P text_input_properties[] = {
    {.name = "label", .type = text, .required = true, .accepts = "a string, an expression or a text the view follows"},
    {.name = "value", .type = state, .required = true, .accepts = "a text edit state", .states = S::text_edit},
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the control"},
};
inline constexpr P number_input_properties[] = {
    {.name = "label", .type = text, .required = true, .accepts = "a string, an expression or a text the view follows"},
    {.name = "draft", .type = state, .required = true, .accepts = "a text edit state", .states = S::text_edit},
    {.name = "value", .type = state, .required = true, .accepts = "a float state", .states = S::decimal},
    {.name = "min", .type = number, .fallback = "0", .accepts = "a number"},
    {.name = "max", .type = number, .fallback = "100", .accepts = "a number"},
    {.name = "step", .type = number, .fallback = "1", .accepts = "a positive number"},
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the control"},
};
inline constexpr P vector_input_properties[] = {
    {.name = "label", .type = text, .required = true, .accepts = "a string, an expression or a text the view follows"},
    {.name = "min", .type = number, .fallback = "0", .accepts = "a number"},
    {.name = "max", .type = number, .fallback = "100", .accepts = "a number"},
    {.name = "step", .type = number, .fallback = "1", .accepts = "a positive number"},
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the control"},
};
inline constexpr P slider_properties[] = {
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "value",
     .type = state,
     .required = true,
     .accepts = "an int or float state",
     .states = S::integer | S::decimal},
    {.name = "min", .type = number, .fallback = "0", .accepts = "a number, whole for an int state"},
    {.name = "max", .type = number, .fallback = "100", .accepts = "a number, whole for an int state"},
    {.name = "step", .type = number, .fallback = "1", .accepts = "a number, whole for an int state"},
    {.name = "continuous",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true shows a float state's value between stops"},
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the control"},
};
inline constexpr P choice_properties[] = {
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "selected", .type = state, .required = true, .accepts = "a string state", .states = S::string},
    {.name = "open", .type = state, .required = true, .accepts = "a bool state", .states = S::boolean},
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the control"},
};
inline constexpr P color_picker_properties[] = {
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "value", .type = state, .required = true, .accepts = "a color state", .states = S::color},
    {.name = "open", .type = state, .required = true, .accepts = "a bool state", .states = S::boolean},
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the control"},
};
inline constexpr P radio_group_properties[] = {
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "selected", .type = state, .required = true, .accepts = "a string state", .states = S::string},
    {.name = "orientation", .type = keyword, .fallback = "vertical", .accepts = "vertical or horizontal"},
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the control"},
};
inline constexpr P tabs_properties[] = {
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "selected", .type = state, .required = true, .accepts = "a string state", .states = S::string},
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the control"},
};
inline constexpr P split_pane_properties[] = {
    {.name = "label", .type = string, .fallback = "\"Resize panes\"", .accepts = "a string"},
    {.name = "min_first", .type = number, .fallback = "80", .accepts = "points"},
    {.name = "min_second", .type = number, .fallback = "80", .accepts = "points"},
    {.name = "handle_size", .type = number, .fallback = "8", .accepts = "points"},
    {.name = "size", .type = state, .required = true, .accepts = "a float state", .states = S::decimal},
    pointer_through,
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the control"},
};
inline constexpr P scrollbar_properties[] = {
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "target", .type = identifier, .required = true, .accepts = "the scroll box's author ID"},
    {.name = "activate", .type = command, .required = true, .event = true, .accepts = "a registered command"},
    {.name = "hovered", .type = boolean, .fallback = "false", .accepts = "a bool"},
    {.name = "focused", .type = boolean, .fallback = "false", .accepts = "a bool"},
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the control"},
};
inline constexpr P accordion_properties[] = {
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the control"},
};
inline constexpr P table_properties[] = {
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "rows",
     .type = records,
     .required = true,
     .accepts = "a list of records, one per row, or host data that is a SharedRows<TableRow>"},
    {.name = "row_key",
     .type = identifier,
     .accepts = "the record field whose string or number tells the rows apart; required with a list of records, and "
                "left out with host data, whose rows have their keys"},
    {.name = "selected",
     .type = state,
     .accepts = "a string state that holds the selected row's key; rows select when it is bound",
     .states = S::string},
    {.name = "striped",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true fills every second row"},
    {.name = "virtual_rows",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true composes only the rows near the viewport"},
    {.name = "estimate",
     .type = number,
     .fallback = "24",
     .accepts = "points, the height of a virtual row until it is measured"},
    {.name = "overscan",
     .type = whole,
     .fallback = "2",
     .accepts = "the virtual rows composed beyond each edge of the viewport, from 0 to 64"},
    {.name = "follow_end",
     .type = boolean,
     .fallback = "false",
     .accepts =
         "a bool, or a name or expression that reads one; true keeps virtual rows at the end while some are added"},
    {.name = "load_before",
     .type = command,
     .event = true,
     .accepts = "a registered command, requested when the virtual rows before the first ones are near"},
    {.name = "load_after",
     .type = command,
     .event = true,
     .accepts = "a registered command, requested when the virtual rows after the last ones are near"},
    {.name = "more_before",
     .type = boolean,
     .fallback = "true",
     .accepts = "a bool, or a name or expression that reads one; false stops `on load_before`"},
    {.name = "more_after",
     .type = boolean,
     .fallback = "true",
     .accepts = "a bool, or a name or expression that reads one; false stops `on load_after`"},
    {.name = "virtual_columns",
     .type = boolean,
     .fallback = "false",
     .accepts =
         "a bool, or a name or expression that reads one; with virtual_rows, true composes only the columns near "
         "the viewport, whose widths are then all in points"},
};
inline constexpr P search_box_properties[] = {
    {.name = "label", .type = text, .required = true, .accepts = "a string, an expression or a text the view follows"},
    {.name = "value", .type = state, .required = true, .accepts = "a text edit state", .states = S::text_edit},
    {.name = "placeholder",
     .type = string,
     .fallback = "\"\"",
     .accepts = "a string shown while the query is empty, or a name or expression that reads one"},
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the control"},
};
inline constexpr P tree_view_properties[] = {
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "rows", .type = data, .required = true, .accepts = "SharedRows<TreeItem>"},
    {.name = "selected",
     .type = state,
     .accepts = "a string state that holds the selected row's key; rows without an action set it",
     .states = S::string},
    {.name = "selection",
     .type = names,
     .accepts = "a list of the selected rows' keys, in place of `selected`; several rows can then be selected"},
    {.name = "select",
     .type = command,
     .event = true,
     .accepts = "a registered command that rows without an action request, in place of `selected`"},
    {.name = "toggle",
     .type = command,
     .event = true,
     .accepts = "a registered command without arguments, which branches without a toggle action request"},
    {.name = "striped",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true fills every second shown row"},
    {.name = "virtual_rows",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true composes only the rows near the viewport"},
    {.name = "estimate",
     .type = number,
     .fallback = "24",
     .accepts = "points, the height of a virtual row until it is measured"},
    {.name = "overscan",
     .type = whole,
     .fallback = "2",
     .accepts = "the virtual rows composed beyond each edge of the viewport, from 0 to 64"},
    {.name = "follow_end",
     .type = boolean,
     .fallback = "false",
     .accepts =
         "a bool, or a name or expression that reads one; true keeps virtual rows at the end while some are added"},
    {.name = "load_before",
     .type = command,
     .event = true,
     .accepts = "a registered command, requested when the virtual rows before the first ones are near"},
    {.name = "load_after",
     .type = command,
     .event = true,
     .accepts = "a registered command, requested when the virtual rows after the last ones are near"},
    {.name = "more_before",
     .type = boolean,
     .fallback = "true",
     .accepts = "a bool, or a name or expression that reads one; false stops `on load_before`"},
    {.name = "more_after",
     .type = boolean,
     .fallback = "true",
     .accepts = "a bool, or a name or expression that reads one; false stops `on load_after`"},
    {.name = "disabled",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true disables the control"},
};
inline constexpr P virtual_grid_properties[] = {
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "item_label",
     .type = identifier,
     .accepts = "the record field whose text names each item, in place of the item's own text"},
    {.name = "columns", .type = whole, .fallback = "1", .accepts = "a whole number from 1 to 64"},
    {.name = "min_item_width",
     .type = number,
     .fallback = "0",
     .accepts = "points; positive fits as many columns as items this wide leave room for, in place of `columns`"},
    {.name = "estimate",
     .type = number,
     .fallback = "40",
     .accepts = "points, the height of a line until it is measured"},
    {.name = "overscan",
     .type = whole,
     .fallback = "2",
     .accepts = "the lines composed beyond each edge of the viewport, from 0 to 64"},
    {.name = "follow_end",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true stays at the end while items are added"},
    {.name = "load_before",
     .type = command,
     .event = true,
     .accepts = "a registered command, requested when the items before the first ones are near"},
    {.name = "load_after",
     .type = command,
     .event = true,
     .accepts = "a registered command, requested when the items after the last ones are near"},
    {.name = "more_before",
     .type = boolean,
     .fallback = "true",
     .accepts = "a bool, or a name or expression that reads one; false stops `on load_before`"},
    {.name = "more_after",
     .type = boolean,
     .fallback = "true",
     .accepts = "a bool, or a name or expression that reads one; false stops `on load_after`"},
};
inline constexpr P external_texture_properties[] = {
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "texture", .type = string, .required = true, .accepts = "the name of the host's texture slot"},
    {.name = "fit", .type = keyword, .fallback = "fill", .accepts = "fill, contain or cover"},
    pointer_through,
};
inline constexpr P host_element_properties[] = {
    {.name = "element",
     .type = element,
     .required = true,
     .accepts = "the name of an element the host composes in C++, placed as it is"},
};
inline constexpr P progress_bar_properties[] = {
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "value",
     .type = number,
     .required = true,
     .accepts = "the completed share, from 0 to 1, or a name or expression that reads one"},
    {.name = "unknown",
     .type = boolean,
     .fallback = "false",
     .accepts = "a bool, or a name or expression that reads one; true while the amount is unknown, which leaves "
                "`value` unshown"},
    {.name = "show_value",
     .type = boolean,
     .fallback = "true",
     .accepts = "a bool, or a name or expression that reads one; false leaves the percentage out"},
};
inline constexpr P notice_properties[] = {
    {.name = "message", .type = string, .required = true, .accepts = "a nonempty string that says what happened"},
    {.name = "severity",
     .type = identifier,
     .fallback = "info",
     .accepts = "info, success, warning or error, bare or as a string a name or expression reads"},
    {.name = "action_label", .type = string, .accepts = "the action button's text, given with `on action`"},
    {.name = "action", .type = command, .event = true, .accepts = "a registered command the action button requests"},
    {.name = "dismiss", .type = command, .event = true, .accepts = "a registered command the Dismiss button requests"},
};
inline constexpr P line_plot_properties[] = {
    {.name = "label", .type = string, .required = true, .accepts = "a string"},
    {.name = "series", .type = data, .required = true, .accepts = "std::vector<PlotSeries>"},
    {.name = "unit", .type = string, .accepts = "a string that follows every presented value"},
    {.name = "area_width", .type = number, .fallback = "320", .accepts = "the plot area's width in points, at least 1"},
    {.name = "area_height",
     .type = number,
     .fallback = "96",
     .accepts = "the plot area's height in points, at least 1"},
    {.name = "range", .type = range, .accepts = "the values at the bottom and top; automatic when absent"},
    {.name = "capacity", .type = whole, .fallback = "0", .accepts = "sample positions; 0 is the number of samples"},
    {.name = "keys", .type = data, .accepts = "std::vector<std::uint64_t>"},
    {.name = "selected", .type = whole, .accepts = "the key of a sample to mark"},
    {.name = "references", .type = data, .accepts = "std::vector<PlotReference>"},
};

// The public parts of the kinds that compose them; each lowers with the class `<class>::<part>` for every class of
// its widget. A part of a part is named by its path, such as `component::field`.
inline constexpr std::string_view card_parts[] = {"title"};
inline constexpr std::string_view dialog_parts[] = {"panel", "title"};
inline constexpr std::string_view button_parts[] = {"icon", "label"};
inline constexpr std::string_view checkbox_parts[] = {"marker", "label"};
inline constexpr std::string_view switch_parts[] = {"track", "thumb", "label"};
inline constexpr std::string_view radio_group_parts[] = {"title", "option", "marker", "label"};
inline constexpr std::string_view accordion_parts[] = {"section", "header", "marker", "label", "panel"};
inline constexpr std::string_view dropdown_parts[] = {"trigger", "label", "value", "marker"};
inline constexpr std::string_view combobox_parts[] = {"value", "marker", "list", "option", "check", "label"};
inline constexpr std::string_view slider_parts[] = {"caption", "label", "value", "track", "fill", "thumb", "rail"};
inline constexpr std::string_view table_parts[] = {"header_row", "header", "header_label", "row", "cell"};
inline constexpr std::string_view color_picker_parts[] = {"swatch", "value"};
inline constexpr std::string_view split_pane_parts[] = {"first", "handle", "second"};
inline constexpr std::string_view scrollbar_parts[] = {"thumb"};
inline constexpr std::string_view text_field_parts[] = {"label", "field", "value"};
inline constexpr std::string_view search_box_parts[] = {"field", "value", "placeholder", "clear"};
inline constexpr std::string_view tree_view_parts[] = {"row", "toggle", "icon", "label"};
inline constexpr std::string_view tabs_parts[] = {"list", "tab", "label", "panel"};
inline constexpr std::string_view progress_bar_parts[] = {"header", "label", "value", "track", "fill"};
inline constexpr std::string_view notice_parts[] = {"mark", "body", "message", "action", "dismiss"};
inline constexpr std::string_view vector_input_parts[] = {
    "label", "fields", "component", "component::label", "component::field", "component::value"};
inline constexpr std::string_view menu_bar_parts[] = {"trigger", "trigger_label", "menu",   "item",     "icon",
                                                      "label",   "shortcut",      "marker", "separator"};
inline constexpr std::string_view menu_parts[] = {"item", "icon", "label", "shortcut", "separator"};
inline constexpr std::string_view line_plot_parts[] = {"label",  "body",  "axis", "maximum",     "minimum", "area",
                                                       "legend", "entry", "mark", "entry_label", "summary"};

using enum ViewChildren;
using W = ViewWidgetDescriptor;
inline constexpr W widgets[] = {
    {"Box", container_properties, elements},
    {"Column", container_properties, elements},
    {"Row", container_properties, elements},
    {"ScrollView", container_properties, elements},
    {"Stack", container_properties, elements},
    {"Grid", container_properties, elements},
    {"Center", container_properties, elements},
    {"Surface", container_properties, elements},
    {"Card", card_properties, elements, card_parts},
    {"Dialog", dialog_properties, elements, dialog_parts},
    {"Tooltip", tooltip_properties, elements},
    {"DragPreview", drag_preview_properties, elements},
    {"Toolbar", toolbar_properties, elements},
    {"MenuBar", menu_bar_properties, menus, menu_bar_parts},
    {"Menu", menu_properties, menu_items, menu_parts},
    {"ContextMenu", context_menu_properties, menu_items, menu_parts},
    {"Text", text_properties, none},
    {"Button", button_properties, none, button_parts},
    {"Checkbox", checkbox_properties, none, checkbox_parts},
    {"Switch", switch_properties, none, switch_parts},
    {"TextInput", text_input_properties, none, text_field_parts},
    {"SearchBox", search_box_properties, none, search_box_parts},
    {"NumberInput", number_input_properties, none, text_field_parts},
    {"VectorInput", vector_input_properties, components, vector_input_parts},
    {"Slider", slider_properties, none, slider_parts},
    {"Tabs", tabs_properties, tabs, tabs_parts},
    {"Accordion", accordion_properties, sections, accordion_parts},
    {"Dropdown", choice_properties, options, dropdown_parts},
    {"ComboBox", choice_properties, options, combobox_parts},
    {"RadioGroup", radio_group_properties, options, radio_group_parts},
    {"ColorPicker", color_picker_properties, none, color_picker_parts},
    {"HorizontalSplitPane", split_pane_properties, two_panes, split_pane_parts},
    {"VerticalSplitPane", split_pane_properties, two_panes, split_pane_parts},
    {"VerticalScrollbar", scrollbar_properties, none, scrollbar_parts},
    {"HorizontalScrollbar", scrollbar_properties, none, scrollbar_parts},
    {"Table", table_properties, columns, table_parts},
    {"TreeView", tree_view_properties, none, tree_view_parts},
    {"VirtualGrid", virtual_grid_properties, elements},
    {"ExternalTextureView", external_texture_properties, elements},
    {"HostElement", host_element_properties, none},
    {"ProgressBar", progress_bar_properties, none, progress_bar_parts},
    {"Notice", notice_properties, none, notice_parts},
    {"LinePlot", line_plot_properties, none, line_plot_parts},
};

constexpr const W* find(std::string_view kind) {
    for (const auto& widget : widgets)
        if (widget.kind == kind) return &widget;
    return nullptr;
}

} // namespace kumihimo::authoring::widget_table
