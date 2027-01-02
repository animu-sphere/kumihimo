#include <kumihimo/style/resolved_style.hpp>
#include "../detail/style_checks.hpp"
#include "../detail/box_transform.hpp"
#include "../detail/grid_placement.hpp"
#include "../detail/width_layout.hpp"
#include <cmath>
#include <string>
#include <utility>

namespace kumihimo {

namespace detail {

void check_resolved_style(const ResolvedStyle& style, const Path& path, std::vector<Diagnostic>& errors) {
    Checker check(errors);
    check.enumeration(style.display, Display::grid, path + "/display");
    check.enumeration(style.direction, FlexDirection::row, path + "/direction");
    check.enumeration(style.flex_wrap, FlexWrap::wrap_reverse, path + "/flex_wrap");
    check.enumeration(style.align_content, AlignContent::space_between, path + "/align_content");
    check.enumeration(style.justify, Justify::space_between, path + "/justify");
    check.enumeration(style.align, Align::baseline, path + "/align");
    check.enumeration(style.align_self, AlignSelf::baseline, path + "/align_self");
    check.enumeration(style.stack_horizontal, Align::stretch, path + "/stack_horizontal");
    check.enumeration(style.stack_vertical, Align::stretch, path + "/stack_vertical");
    check.enumeration(style.grid_horizontal, Align::stretch, path + "/grid_horizontal");
    check.enumeration(style.grid_vertical, Align::stretch, path + "/grid_vertical");
    check.enumeration(style.overflow, Overflow::scroll, path + "/overflow");
    check.enumeration(style.text_overflow, TextOverflow::ellipsis, path + "/text_overflow");
    check.enumeration(style.position, Position::sticky, path + "/position");
    check.enumeration(style.containing, Containing::positioned, path + "/containing");
    check.enumeration(style.visibility, Visibility::hidden, path + "/visibility");
    check.enumeration(style.composition, Composition::layer, path + "/composition");
    check.enumeration(style.clip_shape, ClipShape::background, path + "/clip_shape");
    check.range(style.backdrop_blur, path + "/backdrop_blur", 0, max_backdrop_blur_radius, "a radius in [0, 64]");
    check.range(style.blur, path + "/blur", 0, max_blur_radius, "a radius in [0, 64]");
    if (style.effect) check.layer_effect(*style.effect, path + "/effect");

    auto dimension = [&](const Dimension& value, const Path& location) {
        check.enumeration(value.kind, Dimension::Kind::fit_content, location + "/kind");
        if (value.kind == Dimension::Kind::points || value.kind == Dimension::Kind::percent)
            check.non_negative(value.value, location + "/value");
    };
    // Maximums may be +infinity (unconstrained); a fixed size is later clamped into [min, max].
    auto constraint = [&](float minimum, float maximum, const Path& min_path, const Path& max_path,
                          std::string_view axis) {
        check.non_negative(minimum, min_path);
        if (std::isnan(maximum))
            check.error("invalid_number", max_path, "Use a number or +infinity.");
        else if (maximum < 0)
            check.error("out_of_range", max_path, "Expected a value >= 0.");
        else if (std::isfinite(minimum) && minimum > maximum)
            check.error("conflicting_constraints", min_path,
                        "min_" + std::string(axis) + " exceeds max_" + std::string(axis) +
                            "; lower the minimum or raise the maximum.");
    };
    dimension(style.width, path + "/width");
    dimension(style.height, path + "/height");
    constraint(style.min_width, style.max_width, path + "/min_width", path + "/max_width", "width");
    constraint(style.min_height, style.max_height, path + "/min_height", path + "/max_height", "height");
    check.edges(style.margin, path + "/margin");
    check.edges(style.border, path + "/border");
    check.edges(style.padding, path + "/padding");
    check.non_negative(style.gap, path + "/gap");
    check.non_negative(style.aspect_ratio, path + "/aspect_ratio");
    check.non_negative(style.grow, path + "/grow");
    check.non_negative(style.shrink, path + "/shrink");
    check.non_negative(style.column_gap, path + "/column_gap");
    check.non_negative(style.row_gap, path + "/row_gap");
    const auto track_check = [&](const GridTrack& track, const Path& at) {
        check.enumeration(track.kind, GridTrack::Kind::fraction, at + "/kind");
        check.non_negative(track.value, at + "/value");
        if (track.kind == GridTrack::Kind::fraction && track.value == 0)
            check.error("out_of_range", at + "/value", "Use a positive fractional track weight.");
        check.non_negative(track.minimum, at + "/minimum");
        if (std::isnan(track.maximum))
            check.error("invalid_number", at + "/maximum", "Use a number or +infinity.");
        else if (track.maximum < 0)
            check.error("out_of_range", at + "/maximum", "Expected a value >= 0.");
        else if (std::isfinite(track.minimum) && track.minimum > track.maximum)
            check.error("conflicting_constraints", at + "/minimum", "Lower the track minimum or raise its maximum.");
    };
    const auto tracks = [&](const std::vector<GridTrack>& values, const Path& location) {
        if (values.size() > max_grid_tracks) {
            check.error("grid_track_bound", location, "Use at most 256 explicit tracks per axis.");
            return;
        }
        for (std::size_t i = 0; i < values.size(); ++i) track_check(values[i], location.at("/", i));
    };
    tracks(style.grid_columns, path + "/grid_columns");
    tracks(style.grid_rows, path + "/grid_rows");
    if (style.grid_auto_rows) track_check(*style.grid_auto_rows, path + "/grid_auto_rows");
    if (style.grid_auto_columns) track_check(*style.grid_auto_columns, path + "/grid_auto_columns");
    check.enumeration(style.grid_auto_flow, GridAutoFlow::dense, path + "/grid_auto_flow");
    if (const auto& fill = style.grid_fill_columns) {
        track_check(*fill, path + "/grid_fill_columns");
        if (detail::fill_width(*fill) <= 0)
            check.error("out_of_range", path + "/grid_fill_columns",
                        "Give the repeated column a positive points size or fractional minimum.");
    }
    for (const auto& [index, field] :
         {std::pair{style.grid_column, "/grid_column"}, std::pair{style.grid_row, "/grid_row"}})
        if (index && *index >= max_grid_tracks)
            check.error("out_of_range", path + field, "Use a Grid track index from 0 to 255.");
    for (const auto& [span, field] :
         {std::pair{style.grid_column_span, "/grid_column_span"}, std::pair{style.grid_row_span, "/grid_row_span"}})
        if (span < 1 || span > max_grid_span)
            check.error("out_of_range", path + field, "Use a Grid span from 1 to 256 tracks.");
    const Path layouts = path + "/width_layouts";
    if (style.width_layouts.size() > max_width_layouts)
        check.error("width_layout_bound", layouts, "Declare at most 16 width layouts.");
    else
        for (std::size_t i = 0; i < style.width_layouts.size(); ++i) {
            const auto& layout = style.width_layouts[i];
            const Path at = layouts.at("/", i);
            check.non_negative(layout.at_least, at + "/at_least");
            if (std::isnan(layout.below))
                check.error("invalid_number", at + "/below", "Use a number or +infinity.");
            else if (std::isfinite(layout.at_least) && layout.below <= layout.at_least)
                check.error("out_of_range", at + "/below", "Use a width range whose end exceeds at_least.");
            if (layout.display == Display::none)
                check.error("out_of_range", at + "/display",
                            "Arrange children as flex, stack or grid; display none changes the box's own size.");
            // The declared fields are checked as they would resolve, by the rules above.
            ResolvedStyle arranged;
            arrange(arranged, arranged, &layout);
            if (arranged.display == Display::none) arranged.display = Display::flex;
            check_resolved_style(arranged, at, errors);
        }
    for (const auto& [offset, field] : {std::pair{&style.left, "/left"}, std::pair{&style.top, "/top"},
                                        std::pair{&style.right, "/right"}, std::pair{&style.bottom, "/bottom"}})
        if (*offset) check.finite(**offset, path + field);

    check.range(style.opacity, path + "/opacity", 0, 1, "an opacity in [0, 1]");
    check.color(style.background, path + "/background");
    check.enumeration(style.background_shape, FillShape::ellipse, path + "/background_shape");
    if (style.background_gradient) check.gradient(*style.background_gradient, path + "/background_gradient");
    if (style.mask) check.gradient(*style.mask, path + "/mask");
    if (style.color_matrix) check.color_matrix(*style.color_matrix, path + "/color_matrix");
    if (style.border_gradient) check.gradient(*style.border_gradient, path + "/border_gradient");
    if (style.background_procedural) check.procedural(*style.background_procedural, path + "/background_procedural");
    if (style.background_custom_shape)
        check.custom_shape(*style.background_custom_shape, path + "/background_custom_shape");
    if (style.box_shadow) check.shadow(*style.box_shadow, path + "/box_shadow");
    for (std::size_t i = 0; i < style.extra_shadows.size(); ++i)
        check.shadow(style.extra_shadows[i], path.at("/extra_shadows/", i));
    if (style.outline) check.outline(*style.outline, path + "/outline");
    check.color(style.border_color, path + "/border_color");
    check.non_negative(style.corner_radius, path + "/corner_radius");
    check.point(style.transform.translation, path + "/transform/translation");
    check.finite(style.transform.rotation, path + "/transform/rotation");
    check.range(style.transform.skew, path + "/transform/skew", -max_box_skew, max_box_skew, "a skew in [-89, 89]");
    check.point(style.transform.origin, path + "/transform/origin");
    if (!safe_scale(style.transform.scale.x) || !safe_scale(style.transform.scale.y))
        check.error("invalid_transform_scale", path + "/transform/scale",
                    "Use finite positive scales with representable reciprocals.");
    if (style.transition) {
        const auto& transition = *style.transition;
        check.non_negative(transition.duration, path + "/transition/duration");
        check.enumeration(transition.easing, Easing::ease_in_out, path + "/transition/easing");
        check.timing(transition.delay, transition.curve, path + "/transition");
        // Each field's own timing, for a field the transition names.
        const std::pair<std::optional<TransitionTiming> TransitionTimings::*, bool TransitionProperties::*> fields[] = {
            {&TransitionTimings::opacity, &TransitionProperties::opacity},
            {&TransitionTimings::background, &TransitionProperties::background},
            {&TransitionTimings::border_color, &TransitionProperties::border_color},
            {&TransitionTimings::color, &TransitionProperties::color},
            {&TransitionTimings::corner_radius, &TransitionProperties::corner_radius},
            {&TransitionTimings::box_shadow, &TransitionProperties::box_shadow},
            {&TransitionTimings::outline, &TransitionProperties::outline},
            {&TransitionTimings::width, &TransitionProperties::width},
            {&TransitionTimings::height, &TransitionProperties::height},
            {&TransitionTimings::margin, &TransitionProperties::margin},
            {&TransitionTimings::padding, &TransitionProperties::padding},
            {&TransitionTimings::gap, &TransitionProperties::gap},
            {&TransitionTimings::left, &TransitionProperties::left},
            {&TransitionTimings::top, &TransitionProperties::top},
            {&TransitionTimings::right, &TransitionProperties::right},
            {&TransitionTimings::bottom, &TransitionProperties::bottom},
            {&TransitionTimings::transform, &TransitionProperties::transform},
            {&TransitionTimings::layout, &TransitionProperties::layout},
            {&TransitionTimings::scroll, &TransitionProperties::scroll},
            {&TransitionTimings::color_matrix, &TransitionProperties::color_matrix},
            {&TransitionTimings::blur, &TransitionProperties::blur},
        };
        static constexpr const char* names[] = {
            "/opacity", "/background", "/border_color", "/color",   "/corner_radius", "/box_shadow",   "/outline",
            "/width",   "/height",     "/margin",       "/padding", "/gap",           "/left",         "/top",
            "/right",   "/bottom",     "/transform",    "/layout",  "/scroll",        "/color_matrix", "/blur"};
        static_assert(std::size(names) == std::size(fields), "Every timed field needs its name.");
        const auto timings = path + "/transition/timings";
        for (std::size_t i = 0; i < std::size(fields); ++i) {
            const auto& own = transition.timings.*fields[i].first;
            if (!own) continue;
            const auto at = timings + names[i];
            if (!(transition.properties.*fields[i].second))
                check.error("transition_timing", at, "Name the field in the transition's properties to time it.");
            check.non_negative(own->duration, at + "/duration");
            check.enumeration(own->easing, Easing::ease_in_out, at + "/easing");
            check.timing(own->delay, own->curve, at);
        }
    }
    if (style.child_presence) {
        const auto timing = [&](FadeTiming fade, const detail::Path& field) {
            check.non_negative(fade.duration, field + "/duration");
            check.enumeration(fade.easing, Easing::ease_in_out, field + "/easing");
            check.timing(fade.delay, fade.curve, field);
        };
        timing(style.child_presence->enter, path + "/child_presence/enter");
        timing(style.child_presence->exit, path + "/child_presence/exit");
    }

    check_text_style(style.text, path + "/text", errors);
    check.color(style.color, path + "/color");
}

} // namespace detail

std::vector<Diagnostic> validate(const ResolvedStyle& style, std::string_view path) {
    std::vector<Diagnostic> errors;
    detail::check_resolved_style(style, path, errors);
    return errors;
}

} // namespace kumihimo
