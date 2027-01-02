#include <kumihimo/replay/replay_serialization.hpp>
#include "replay_detail.hpp"
#include "../detail/checks.hpp"
#include "../ui/json_detail.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <functional>
#include <limits>
#include <type_traits>
#include <utility>

namespace kumihimo {
namespace {
using Object = JsonValue::Object;
using Array = JsonValue::Array;
struct Failure {
    std::vector<Diagnostic> diagnostics;
};

// Largest integer whose binary64 value is exact; timestamps beyond it are not serializable.
constexpr double max_exact_integer = 9007199254740991.0;

[[noreturn]] void fail(std::string code, std::string path, std::string message) {
    throw Failure{{{std::move(code), Severity::error, std::move(path), std::move(message), {}}}};
}
template<class T> const T& as(const JsonValue& value, const std::string& path, std::string_view expected) {
    if (const auto* result = std::get_if<T>(&value.value)) return *result;
    fail("schema_type", path, "Expected " + std::string(expected) + ".");
}
const Object& object(const JsonValue& value, const std::string& path, std::initializer_list<std::string_view> fields,
                     std::initializer_list<std::string_view> optional = {}) {
    const auto& result = as<Object>(value, path, "an object");
    for (const auto& [key, child] : result) {
        (void)child;
        if (std::find(fields.begin(), fields.end(), key) == fields.end() &&
            std::find(optional.begin(), optional.end(), key) == optional.end())
            fail("unknown_field", path + "/" + detail::pointer_token(key), "Remove this unknown replay field.");
    }
    for (auto field : fields)
        if (!result.contains(field))
            fail("missing_field", path + "/" + std::string(field), "Supply this required field.");
    return result;
}
const Array& array(const JsonValue& value, const std::string& path) { return as<Array>(value, path, "an array"); }
const std::string& string(const JsonValue& value, const std::string& path) {
    return as<std::string>(value, path, "a string");
}
// The discriminator of a tagged object, read before its field set is known.
const std::string& tag(const JsonValue& value, const std::string& path, const std::string& field) {
    const auto& o = as<Object>(value, path, "an object");
    const auto found = o.find(field);
    if (found == o.end()) fail("missing_field", path + "/" + field, "Supply this required field.");
    return string(found->second, path + "/" + field);
}
bool boolean(const JsonValue& value, const std::string& path) { return as<bool>(value, path, "a boolean"); }
double integer(const JsonValue& value, const std::string& path, double minimum, double maximum,
               std::string_view expected) {
    const auto result = as<double>(value, path, expected);
    if (std::floor(result) != result || result < minimum || result > maximum)
        fail("schema_type", path, "Expected " + std::string(expected) + ".");
    return result;
}
std::uint32_t unsigned32(const JsonValue& value, const std::string& path) {
    return static_cast<std::uint32_t>(
        integer(value, path, 0, std::numeric_limits<std::uint32_t>::max(), "an unsigned 32-bit integer"));
}
float real(const JsonValue& value, const std::string& path) {
    const auto result = as<double>(value, path, "a number");
    if (std::abs(result) > std::numeric_limits<float>::max())
        fail("out_of_range", path, "Expected a number representable as a finite binary32 value.");
    return static_cast<float>(result);
}
// A number, or the keyword selecting the field's non-numeric value.
bool keyword(const JsonValue& value, const std::string& path, std::string_view word) {
    const auto* text = std::get_if<std::string>(&value.value);
    if (!text) return false;
    if (*text != word) fail("unknown_value", path, "Expected a number or \"" + std::string(word) + "\".");
    return true;
}
template<class E, std::size_t N>
E choice(const JsonValue& value, const std::string& path, const std::array<std::string_view, N>& names) {
    const auto& text = string(value, path);
    for (std::size_t i = 0; i < N; ++i)
        if (names[i] == text) return static_cast<E>(i);
    std::string expected;
    for (std::size_t i = 0; i < N; ++i) expected += (i ? ", " : "") + std::string(names[i]);
    fail("unknown_value", path, "Expected one of: " + expected + ".");
}

// Names are indexed by enumeration value.
constexpr std::array<std::string_view, 4> display_names{"flex", "none", "stack", "grid"};
constexpr std::array<std::string_view, 3> track_names{"auto", "points", "fraction"};
constexpr std::array<std::string_view, 2> direction_names{"column", "row"};
constexpr std::array<std::string_view, 3> wrap_names{"no_wrap", "wrap", "wrap_reverse"};
constexpr std::array<std::string_view, 5> align_content_names{"stretch", "start", "center", "end", "space_between"};
constexpr std::array<std::string_view, 2> grid_auto_flow_names{"sparse", "dense"};
constexpr std::array<std::string_view, 4> justify_names{"start", "center", "end", "space_between"};
constexpr std::array<std::string_view, 5> align_names{"start", "center", "end", "stretch", "baseline"};
// Stack and Grid child placement takes no baseline.
constexpr std::array<std::string_view, 4> cell_align_names{"start", "center", "end", "stretch"};
constexpr std::array<std::string_view, 6> align_self_names{"auto", "start", "center", "end", "stretch", "baseline"};
constexpr std::array<std::string_view, 3> overflow_names{"visible", "clip", "scroll"};
constexpr std::array<std::string_view, 3> position_names{"flow", "absolute", "sticky"};
constexpr std::array<std::string_view, 2> containing_names{"parent", "positioned"};
constexpr std::array<std::string_view, 2> composition_names{"direct", "layer"};
constexpr std::array<std::string_view, 2> clip_shape_names{"box", "background"};
constexpr std::array<std::string_view, 2> text_overflow_names{"wrap", "ellipsis"};
constexpr std::array<std::string_view, 4> inset_names{"left", "top", "right", "bottom"};
constexpr std::array<std::string_view, 5> easing_names{"linear", "ease", "ease_in", "ease_out", "ease_in_out"};
// TransitionProperties fields in declaration order.
constexpr std::array<std::string_view, 21> transition_property_names{
    "opacity", "background", "border_color", "color",   "corner_radius", "box_shadow",   "outline",
    "width",   "height",     "margin",       "padding", "gap",           "left",         "top",
    "right",   "bottom",     "transform",    "layout",  "scroll",        "color_matrix", "blur"};
constexpr std::array<bool TransitionProperties::*, transition_property_names.size()> transition_property_fields{
    &TransitionProperties::opacity, &TransitionProperties::background,    &TransitionProperties::border_color,
    &TransitionProperties::color,   &TransitionProperties::corner_radius, &TransitionProperties::box_shadow,
    &TransitionProperties::outline, &TransitionProperties::width,         &TransitionProperties::height,
    &TransitionProperties::margin,  &TransitionProperties::padding,       &TransitionProperties::gap,
    &TransitionProperties::left,    &TransitionProperties::top,           &TransitionProperties::right,
    &TransitionProperties::bottom,  &TransitionProperties::transform,     &TransitionProperties::layout,
    &TransitionProperties::scroll,  &TransitionProperties::color_matrix,  &TransitionProperties::blur};
constexpr std::array<std::optional<TransitionTiming> TransitionTimings::*, transition_property_names.size()>
    transition_timing_fields{
        &TransitionTimings::opacity, &TransitionTimings::background,    &TransitionTimings::border_color,
        &TransitionTimings::color,   &TransitionTimings::corner_radius, &TransitionTimings::box_shadow,
        &TransitionTimings::outline, &TransitionTimings::width,         &TransitionTimings::height,
        &TransitionTimings::margin,  &TransitionTimings::padding,       &TransitionTimings::gap,
        &TransitionTimings::left,    &TransitionTimings::top,           &TransitionTimings::right,
        &TransitionTimings::bottom,  &TransitionTimings::transform,     &TransitionTimings::layout,
        &TransitionTimings::scroll,  &TransitionTimings::color_matrix,  &TransitionTimings::blur};
constexpr std::array<std::string_view, 2> visibility_names{"visible", "hidden"};
constexpr std::array<std::string_view, 3> button_names{"primary", "secondary", "middle"};
constexpr std::array<std::string_view, 4> direction_key_names{"up", "down", "left", "right"};
constexpr std::array<std::string_view, 46> role_names{
    "root",           "button",      "text",         "separator",     "dialog",
    "list",           "tree",        "list_item",    "tree_item",     "menu",
    "menu_item",      "scrollbar",   "radio_group",  "radio",         "checkbox",
    "switch",         "text_input",  "number_input", "tab_list",      "tab",
    "toolbar",        "combobox",    "listbox",      "option",        "group",
    "color_picker",   "text_editor", "search_input", "image",         "progress_bar",
    "menu_bar",       "status",      "alert",        "status_bar",    "breadcrumb",
    "table",          "data_grid",   "table_row",    "column_header", "cell",
    "grid_cell",      "tree_table",  "paragraph",    "link",          "menu_item_checkbox",
    "menu_item_radio"};
constexpr std::array<std::string_view, 5> readiness_names{"idle", "loading", "ready", "failed", "cancelled"};

ReplayHostSlot host_slot(const JsonValue& value, const std::string& path) {
    const auto& o = object(value, path, {"id", "owner", "request", "readiness", "value"});
    return {string(o.at("id"), path + "/id"), string(o.at("owner"), path + "/owner"),
            unsigned32(o.at("request"), path + "/request"),
            choice<ReplayReadiness>(o.at("readiness"), path + "/readiness", readiness_names),
            boolean(o.at("value"), path + "/value")};
}
constexpr std::array<std::string_view, 2> text_kind_names{"placeholder", "font_profile"};
constexpr std::array<std::string_view, 2> animation_names{"fixed", "clock"};

Point point(const JsonValue& value, const std::string& path) {
    const auto& o = object(value, path, {"x", "y"});
    return {real(o.at("x"), path + "/x"), real(o.at("y"), path + "/y")};
}
Size size(const JsonValue& value, const std::string& path) {
    const auto& o = object(value, path, {"width", "height"});
    return {real(o.at("width"), path + "/width"), real(o.at("height"), path + "/height")};
}
Edges edges(const JsonValue& value, const std::string& path) {
    const auto& o = object(value, path, {"top", "right", "bottom", "left"});
    return {real(o.at("top"), path + "/top"), real(o.at("right"), path + "/right"),
            real(o.at("bottom"), path + "/bottom"), real(o.at("left"), path + "/left")};
}
Color color(const JsonValue& value, const std::string& path) {
    const auto& o = object(value, path, {"r", "g", "b", "a"});
    return {real(o.at("r"), path + "/r"), real(o.at("g"), path + "/g"), real(o.at("b"), path + "/b"),
            real(o.at("a"), path + "/a")};
}
constexpr std::array<std::pair<std::string_view, Dimension>, 3> intrinsic_sizes{
    std::pair{"min_content", Dimension::min_content()}, std::pair{"max_content", Dimension::max_content()},
    std::pair{"fit_content", Dimension::fit_content()}};
// A number of points, "auto", an intrinsic keyword, or a percentage written "<number>%".
Dimension dimension(const JsonValue& value, const std::string& path) {
    if (const auto* text = std::get_if<std::string>(&value.value))
        for (const auto& [word, size] : intrinsic_sizes)
            if (*text == word) return size;
    if (const auto* text = std::get_if<std::string>(&value.value); text && text->ends_with('%')) {
        float share = 0;
        const auto end = text->data() + text->size() - 1;
        const auto parsed = std::from_chars(text->data(), end, share);
        if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(share))
            fail("unknown_value", path,
                 "Expected a number, \"auto\", \"min_content\", \"max_content\", \"fit_content\" or a percentage "
                 "such as \"50%\".");
        return Dimension::percent(share);
    }
    if (keyword(value, path, "auto")) return {};
    return Dimension::points(real(value, path));
}
float maximum(const JsonValue& value, const std::string& path) {
    if (keyword(value, path, "none")) return std::numeric_limits<float>::infinity();
    return real(value, path);
}
GridTrack track(const JsonValue& value, const std::string& at) {
    const auto& o = object(value, at, {"kind", "value", "minimum", "maximum"});
    return {choice<GridTrack::Kind>(o.at("kind"), at + "/kind", track_names), real(o.at("value"), at + "/value"),
            real(o.at("minimum"), at + "/minimum"), maximum(o.at("maximum"), at + "/maximum")};
}
std::vector<GridTrack> tracks(const JsonValue& value, const std::string& path) {
    const auto& values = array(value, path);
    if (values.size() > max_grid_tracks) fail("grid_track_bound", path, "Use at most 256 explicit tracks per axis.");
    std::vector<GridTrack> result;
    for (std::size_t i = 0; i < values.size(); ++i) result.push_back(track(values[i], path + "/" + std::to_string(i)));
    return result;
}
// Arrangements a box takes in ranges of its own width; each object names its range and the fields it replaces.
std::vector<WidthLayout> width_layouts(const JsonValue& value, const std::string& path) {
    const auto& values = array(value, path);
    if (values.size() > max_width_layouts) fail("width_layout_bound", path, "Declare at most 16 width layouts.");
    std::vector<WidthLayout> result;
    for (std::size_t i = 0; i < values.size(); ++i) {
        const auto at = path + "/" + std::to_string(i);
        const auto& o = object(values[i], at, {"at_least", "below"},
                               {"display", "direction", "flex_wrap", "align_content", "justify", "align", "gap",
                                "column_gap", "row_gap", "grid_columns", "grid_fill_columns"});
        WidthLayout layout{real(o.at("at_least"), at + "/at_least"), maximum(o.at("below"), at + "/below")};
        const auto field = [&](std::string_view key) {
            const auto found = o.find(key);
            return found == o.end() ? nullptr : &found->second;
        };
        const auto key = [&](std::string_view name) { return at + "/" + std::string(name); };
        if (const auto* v = field("display")) layout.display = choice<Display>(*v, key("display"), display_names);
        if (const auto* v = field("direction"))
            layout.direction = choice<FlexDirection>(*v, key("direction"), direction_names);
        if (const auto* v = field("flex_wrap")) layout.flex_wrap = choice<FlexWrap>(*v, key("flex_wrap"), wrap_names);
        if (const auto* v = field("align_content"))
            layout.align_content = choice<AlignContent>(*v, key("align_content"), align_content_names);
        if (const auto* v = field("justify")) layout.justify = choice<Justify>(*v, key("justify"), justify_names);
        if (const auto* v = field("align")) layout.align = choice<Align>(*v, key("align"), align_names);
        if (const auto* v = field("gap")) layout.gap = real(*v, key("gap"));
        if (const auto* v = field("column_gap")) layout.column_gap = real(*v, key("column_gap"));
        if (const auto* v = field("row_gap")) layout.row_gap = real(*v, key("row_gap"));
        if (const auto* v = field("grid_columns")) layout.grid_columns = tracks(*v, key("grid_columns"));
        if (const auto* v = field("grid_fill_columns"))
            layout.grid_fill_columns = std::holds_alternative<std::nullptr_t>(v->value)
                                           ? std::optional<GridTrack>{}
                                           : std::optional(track(*v, key("grid_fill_columns")));
        result.push_back(std::move(layout));
    }
    return result;
}

Modifiers modifiers(const JsonValue& value, const std::string& path) {
    const auto& o = object(value, path, {"shift", "control", "alt", "super"});
    return {boolean(o.at("shift"), path + "/shift"), boolean(o.at("control"), path + "/control"),
            boolean(o.at("alt"), path + "/alt"), boolean(o.at("super"), path + "/super")};
}

ProceduralValue shader_value(const JsonValue& value, const std::string& path) {
    const auto& typed = as<Object>(value, path, "an object");
    if (typed.contains("number")) return real(object(value, path, {"number"}).at("number"), path + "/number");
    if (typed.contains("point")) return point(object(value, path, {"point"}).at("point"), path + "/point");
    if (typed.contains("texture")) {
        return ImageHandle{
            static_cast<std::uint64_t>(integer(object(value, path, {"texture"}).at("texture"), path + "/texture", 1,
                                               max_exact_integer, "a positive image handle of at most 2^53 - 1"))};
    }
    return color(object(value, path, {"color"}).at("color"), path + "/color");
}

template<class Request>
void read_shader_parameters(Request& request, const JsonValue& value, const std::string& path, std::string_view kind) {
    const auto check_size = [&](std::size_t size) {
        if (size > max_procedural_parameters)
            fail(std::string(kind) + "_parameter_limit", path, "Use at most 16 " + std::string(kind) + " parameters.");
    };
    if (const auto* members = std::get_if<Object>(&value.value)) {
        check_size(members->size());
        auto& named = request.named_parameters.emplace();
        for (const auto& [name, entry] : *members)
            named.emplace(name, shader_value(entry, path + "/" + detail::pointer_token(name)));
    } else {
        const auto& values = as<Array>(value, path, "an array or an object keyed by parameter name");
        check_size(values.size());
        for (std::size_t i = 0; i < values.size(); ++i)
            request.parameters.push_back(shader_value(values[i], path + "/" + std::to_string(i)));
    }
}

// The optional delay and curve of a transition or a fade.
void read_timing(const Object& encoded, const std::string& path, auto& timing) {
    if (const auto delay = encoded.find("delay"); delay != encoded.end())
        timing.delay = real(delay->second, path + "/delay");
    if (const auto given = encoded.find("curve"); given != encoded.end()) {
        const auto at = path + "/curve";
        const auto& curve = object(given->second, at, {"x1", "y1", "x2", "y2"});
        timing.curve = CubicBezier{real(curve.at("x1"), at + "/x1"), real(curve.at("y1"), at + "/y1"),
                                   real(curve.at("x2"), at + "/x2"), real(curve.at("y2"), at + "/y2")};
    }
}
ShaderParameterAnimation read_parameter_animation(const JsonValue& value, const std::string& path) {
    const auto& tracks = as<Object>(value, path, "an object keyed by parameter name");
    if (tracks.size() > max_procedural_parameters)
        fail("parameter_animation_limit", path, "Use at most 16 shader parameter tracks.");
    ShaderParameterAnimation result;
    for (const auto& [name, entry] : tracks) {
        const auto at = path + "/" + detail::pointer_token(name);
        const auto& fields = object(entry, at, {"keyframes"}, {"easing", "repeat"});
        const auto keys_path = at + "/keyframes";
        const auto& keys = array(fields.at("keyframes"), keys_path);
        if (keys.size() < 2 || keys.size() > max_shader_parameter_keyframes)
            fail("keyframe_limit", keys_path, "Use between 2 and 64 keyframes per track.");
        ShaderParameterTrack track;
        if (const auto easing = fields.find("easing"); easing != fields.end())
            track.easing = choice<Easing>(easing->second, at + "/easing", easing_names);
        if (const auto repeat = fields.find("repeat"); repeat != fields.end())
            track.repeat = boolean(repeat->second, at + "/repeat");
        track.keyframes.reserve(keys.size());
        for (std::size_t i = 0; i < keys.size(); ++i) {
            const auto key_path = keys_path + "/" + std::to_string(i);
            const auto& key = object(keys[i], key_path, {"time", "value"});
            track.keyframes.push_back(
                {real(key.at("time"), key_path + "/time"), shader_value(key.at("value"), key_path + "/value")});
        }
        result.emplace(name, std::move(track));
    }
    return result;
}

template<class Style> auto& inset_field(Style& s, std::string_view key) {
    return key == "left" ? s.left : key == "top" ? s.top : key == "right" ? s.right : s.bottom;
}

Gradient gradient(const JsonValue& value, const std::string& path) {
    Gradient result;
    const auto& fields = as<Object>(value, path, "an object");
    const auto kind = fields.find("kind");
    if (kind != fields.end()) {
        const auto name = string(kind->second, path + "/kind");
        if (name == "conic") {
            const auto& g =
                object(value, path, {"kind", "center", "start_angle", "start_color", "end_color"}, {"stops"});
            result = ConicGradient{
                point(g.at("center"), path + "/center"), real(g.at("start_angle"), path + "/start_angle"),
                color(g.at("start_color"), path + "/start_color"), color(g.at("end_color"), path + "/end_color")};
        } else if (name == "radial") {
            const auto& g = object(value, path, {"kind", "center", "radius", "start_color", "end_color"}, {"stops"});
            result = RadialGradient{point(g.at("center"), path + "/center"), size(g.at("radius"), path + "/radius"),
                                    color(g.at("start_color"), path + "/start_color"),
                                    color(g.at("end_color"), path + "/end_color")};
        } else {
            fail("unknown_value", path + "/kind", "Expected radial or conic, or omit kind for a linear gradient.");
        }
    } else {
        const auto& g = object(value, path, {"start", "end", "start_color", "end_color"}, {"stops"});
        result = LinearGradient{point(g.at("start"), path + "/start"), point(g.at("end"), path + "/end"),
                                color(g.at("start_color"), path + "/start_color"),
                                color(g.at("end_color"), path + "/end_color")};
    }
    if (const auto stops = fields.find("stops"); stops != fields.end()) {
        const auto& values = array(stops->second, path + "/stops");
        for (std::size_t i = 0; i < values.size(); ++i) {
            const auto where = path + "/stops/" + std::to_string(i);
            const auto& stop = object(values[i], where, {"offset", "color"});
            const GradientStop parsed{real(stop.at("offset"), where + "/offset"),
                                      color(stop.at("color"), where + "/color")};
            std::visit([&](auto& g) { g.stops.push_back(parsed); }, result);
        }
    }
    return result;
}

ResolvedStyle style(const JsonValue& value, const std::string& path) {
    const auto& o =
        object(value, path, {"display", "direction",  "justify",      "align",         "overflow",   "width",
                             "height",  "min_width",  "min_height",   "max_width",     "max_height", "margin",
                             "border",  "padding",    "gap",          "grow",          "shrink",     "visibility",
                             "opacity", "background", "border_color", "corner_radius", "text",       "color"},
               {"flex_wrap",
                "align_content",
                "align_self",
                "aspect_ratio",
                "stack_horizontal",
                "stack_vertical",
                "grid_columns",
                "grid_rows",
                "column_gap",
                "row_gap",
                "grid_horizontal",
                "grid_vertical",
                "grid_column_span",
                "grid_row_span",
                "grid_auto_rows",
                "grid_auto_columns",
                "grid_auto_flow",
                "grid_fill_columns",
                "width_layouts",
                "grid_column",
                "grid_row",
                "position",
                "left",
                "top",
                "right",
                "bottom",
                "z_index",
                "containing",
                "positioned",
                "composition",
                "backdrop_blur",
                "blur",
                "effect",
                "clip_shape",
                "text_overflow",
                "mask",
                "color_matrix",
                "background_gradient",
                "border_gradient",
                "box_shadow",
                "extra_shadows",
                "outline",
                "background_shape",
                "background_antialias",
                "background_procedural",
                "background_custom_shape",
                "transition",
                "transform",
                "child_presence"});
    ResolvedStyle s;
    if (const auto field = o.find("transition"); field != o.end()) {
        const auto at = path + "/transition";
        const auto& encoded =
            object(field->second, at, {"properties", "duration", "easing"}, {"timings", "delay", "curve"});
        Transition transition;
        const auto& names = array(encoded.at("properties"), at + "/properties");
        for (std::size_t i = 0; i < names.size(); ++i) {
            const auto item = at + "/properties/" + std::to_string(i);
            const auto index =
                static_cast<std::size_t>(choice<std::uint8_t>(names[i], item, transition_property_names));
            auto& named = transition.properties.*transition_property_fields[index];
            if (named) fail("duplicate_value", item, "Name each transition property once.");
            named = true;
        }
        transition.duration = real(encoded.at("duration"), at + "/duration");
        transition.easing = choice<Easing>(encoded.at("easing"), at + "/easing", easing_names);
        read_timing(encoded, at, transition);
        if (const auto timings = encoded.find("timings"); timings != encoded.end())
            for (const auto& [name, given] : as<Object>(timings->second, at + "/timings", "an object")) {
                const auto location = at + "/timings/" + detail::pointer_token(name);
                const auto found = std::find(transition_property_names.begin(), transition_property_names.end(), name);
                if (found == transition_property_names.end())
                    fail("unknown_value", location, "Name a transition property.");
                const auto& timing = object(given, location, {"duration", "easing"}, {"delay", "curve"});
                TransitionTiming own{real(timing.at("duration"), location + "/duration"),
                                     choice<Easing>(timing.at("easing"), location + "/easing", easing_names)};
                read_timing(timing, location, own);
                transition.timings.*transition_timing_fields[std::size_t(found - transition_property_names.begin())] =
                    own;
            }
        s.transition = transition;
    }
    if (const auto field = o.find("child_presence"); field != o.end()) {
        const auto at = path + "/child_presence";
        const auto& encoded = object(field->second, at, {"enter", "exit"});
        const auto fade = [&](const char* phase) {
            const auto location = at + '/' + phase;
            const auto& timing = object(encoded.at(phase), location, {"duration", "easing"}, {"delay", "curve"});
            FadeTiming made{real(timing.at("duration"), location + "/duration"),
                            choice<Easing>(timing.at("easing"), location + "/easing", easing_names)};
            read_timing(timing, location, made);
            return made;
        };
        s.child_presence = ChildPresence{fade("enter"), fade("exit")};
    }
    if (const auto field = o.find("background_shape"); field != o.end())
        s.background_shape = choice<FillShape>(field->second, path + "/background_shape",
                                               std::array<std::string_view, 2>{"rectangle", "ellipse"});
    if (const auto field = o.find("background_antialias"); field != o.end())
        s.background_antialias = boolean(field->second, path + "/background_antialias");
    s.display = choice<Display>(o.at("display"), path + "/display", display_names);
    s.direction = choice<FlexDirection>(o.at("direction"), path + "/direction", direction_names);
    if (const auto field = o.find("flex_wrap"); field != o.end())
        s.flex_wrap = choice<FlexWrap>(field->second, path + "/flex_wrap", wrap_names);
    if (const auto field = o.find("align_content"); field != o.end())
        s.align_content = choice<AlignContent>(field->second, path + "/align_content", align_content_names);
    s.justify = choice<Justify>(o.at("justify"), path + "/justify", justify_names);
    s.align = choice<Align>(o.at("align"), path + "/align", align_names);
    if (const auto field = o.find("align_self"); field != o.end())
        s.align_self = choice<AlignSelf>(field->second, path + "/align_self", align_self_names);
    if (const auto field = o.find("stack_horizontal"); field != o.end())
        s.stack_horizontal = choice<Align>(field->second, path + "/stack_horizontal", cell_align_names);
    if (const auto field = o.find("stack_vertical"); field != o.end())
        s.stack_vertical = choice<Align>(field->second, path + "/stack_vertical", cell_align_names);
    if (const auto field = o.find("grid_columns"); field != o.end())
        s.grid_columns = tracks(field->second, path + "/grid_columns");
    if (const auto field = o.find("grid_rows"); field != o.end())
        s.grid_rows = tracks(field->second, path + "/grid_rows");
    if (const auto field = o.find("grid_auto_rows"); field != o.end())
        s.grid_auto_rows = track(field->second, path + "/grid_auto_rows");
    if (const auto field = o.find("grid_auto_columns"); field != o.end())
        s.grid_auto_columns = track(field->second, path + "/grid_auto_columns");
    if (const auto field = o.find("grid_auto_flow"); field != o.end())
        s.grid_auto_flow = choice<GridAutoFlow>(field->second, path + "/grid_auto_flow", grid_auto_flow_names);
    if (const auto field = o.find("grid_fill_columns"); field != o.end())
        s.grid_fill_columns = track(field->second, path + "/grid_fill_columns");
    if (const auto field = o.find("width_layouts"); field != o.end())
        s.width_layouts = width_layouts(field->second, path + "/width_layouts");
    for (const auto& [key, index] : {std::pair{"grid_column", &s.grid_column}, std::pair{"grid_row", &s.grid_row}})
        if (const auto field = o.find(key); field != o.end())
            *index = static_cast<std::uint16_t>(integer(field->second, path + "/" + key, 0,
                                                        std::numeric_limits<std::uint16_t>::max(),
                                                        "an unsigned 16-bit integer"));
    if (const auto field = o.find("column_gap"); field != o.end())
        s.column_gap = real(field->second, path + "/column_gap");
    if (const auto field = o.find("row_gap"); field != o.end()) s.row_gap = real(field->second, path + "/row_gap");
    if (const auto field = o.find("grid_horizontal"); field != o.end())
        s.grid_horizontal = choice<Align>(field->second, path + "/grid_horizontal", cell_align_names);
    if (const auto field = o.find("grid_vertical"); field != o.end())
        s.grid_vertical = choice<Align>(field->second, path + "/grid_vertical", cell_align_names);
    for (const auto& [key, span] :
         {std::pair{"grid_column_span", &s.grid_column_span}, std::pair{"grid_row_span", &s.grid_row_span}})
        if (const auto field = o.find(key); field != o.end())
            *span = static_cast<std::uint16_t>(integer(field->second, path + "/" + key, 0,
                                                       std::numeric_limits<std::uint16_t>::max(),
                                                       "an unsigned 16-bit integer"));
    if (const auto field = o.find("position"); field != o.end())
        s.position = choice<Position>(field->second, path + "/position", position_names);
    for (const auto key : inset_names)
        if (const auto field = o.find(std::string(key)); field != o.end())
            inset_field(s, key) = real(field->second, path + "/" + std::string(key));
    if (const auto field = o.find("containing"); field != o.end())
        s.containing = choice<Containing>(field->second, path + "/containing", containing_names);
    if (const auto field = o.find("positioned"); field != o.end())
        s.positioned = boolean(field->second, path + "/positioned");
    if (const auto field = o.find("z_index"); field != o.end())
        s.z_index = static_cast<std::int32_t>(
            integer(field->second, path + "/z_index", std::numeric_limits<std::int32_t>::min(),
                    std::numeric_limits<std::int32_t>::max(), "a signed 32-bit integer"));
    if (const auto field = o.find("composition"); field != o.end())
        s.composition = choice<Composition>(field->second, path + "/composition", composition_names);
    if (const auto field = o.find("backdrop_blur"); field != o.end())
        s.backdrop_blur = real(field->second, path + "/backdrop_blur");
    if (const auto field = o.find("blur"); field != o.end()) s.blur = real(field->second, path + "/blur");
    if (const auto field = o.find("effect"); field != o.end()) {
        const auto at = path + "/effect";
        const auto& effect =
            object(field->second, at, {"shader", "parameters", "time"}, {"time_rate", "reach", "parameter_animation"});
        LayerEffect parsed{string(effect.at("shader"), at + "/shader"), {}, real(effect.at("time"), at + "/time")};
        read_shader_parameters(parsed, effect.at("parameters"), at + "/parameters", "effect");
        if (const auto rate = effect.find("time_rate"); rate != effect.end())
            parsed.time_rate = real(rate->second, at + "/time_rate");
        if (const auto reach = effect.find("reach"); reach != effect.end())
            parsed.reach = real(reach->second, at + "/reach");
        if (const auto animation = effect.find("parameter_animation"); animation != effect.end())
            parsed.parameter_animation = read_parameter_animation(animation->second, at + "/parameter_animation");
        s.effect = std::move(parsed);
    }
    if (const auto field = o.find("text_overflow"); field != o.end())
        s.text_overflow = choice<TextOverflow>(field->second, path + "/text_overflow", text_overflow_names);
    if (const auto field = o.find("clip_shape"); field != o.end())
        s.clip_shape = choice<ClipShape>(field->second, path + "/clip_shape", clip_shape_names);
    if (const auto field = o.find("transform"); field != o.end()) {
        const auto at = path + "/transform";
        const auto& t = object(field->second, at, {"translation", "scale"}, {"rotation", "skew", "origin"});
        s.transform = {point(t.at("translation"), at + "/translation"), point(t.at("scale"), at + "/scale")};
        if (const auto own = t.find("rotation"); own != t.end())
            s.transform.rotation = real(own->second, at + "/rotation");
        if (const auto own = t.find("skew"); own != t.end()) s.transform.skew = real(own->second, at + "/skew");
        if (const auto own = t.find("origin"); own != t.end()) s.transform.origin = point(own->second, at + "/origin");
    }
    s.overflow = choice<Overflow>(o.at("overflow"), path + "/overflow", overflow_names);
    s.width = dimension(o.at("width"), path + "/width");
    s.height = dimension(o.at("height"), path + "/height");
    s.min_width = real(o.at("min_width"), path + "/min_width");
    s.min_height = real(o.at("min_height"), path + "/min_height");
    s.max_width = maximum(o.at("max_width"), path + "/max_width");
    s.max_height = maximum(o.at("max_height"), path + "/max_height");
    if (const auto field = o.find("aspect_ratio"); field != o.end())
        s.aspect_ratio = real(field->second, path + "/aspect_ratio");
    s.margin = edges(o.at("margin"), path + "/margin");
    s.border = edges(o.at("border"), path + "/border");
    s.padding = edges(o.at("padding"), path + "/padding");
    s.gap = real(o.at("gap"), path + "/gap");
    s.grow = real(o.at("grow"), path + "/grow");
    s.shrink = real(o.at("shrink"), path + "/shrink");
    s.visibility = choice<Visibility>(o.at("visibility"), path + "/visibility", visibility_names);
    s.opacity = real(o.at("opacity"), path + "/opacity");
    s.background = color(o.at("background"), path + "/background");
    if (const auto field = o.find("mask"); field != o.end()) s.mask = gradient(field->second, path + "/mask");
    if (const auto field = o.find("color_matrix"); field != o.end()) {
        const auto at = path + "/color_matrix";
        const auto& values = array(field->second, at);
        auto& made = s.color_matrix.emplace().values;
        if (values.size() != made.size()) fail("schema_type", at, "Expected an array of 12 numbers.");
        for (std::size_t i = 0; i < made.size(); ++i) made[i] = real(values[i], at + "/" + std::to_string(i));
    }
    if (const auto field = o.find("background_gradient"); field != o.end())
        s.background_gradient = gradient(field->second, path + "/background_gradient");
    if (const auto field = o.find("border_gradient"); field != o.end())
        s.border_gradient = gradient(field->second, path + "/border_gradient");
    if (const auto field = o.find("background_procedural"); field != o.end()) {
        const auto at = path + "/background_procedural";
        const auto& fill = object(field->second, at, {"shader", "parameters", "time", "opacity"},
                                  {"time_rate", "parameter_animation"});
        ProceduralFill parsed{string(fill.at("shader"), at + "/shader"),
                              {},
                              real(fill.at("time"), at + "/time"),
                              real(fill.at("opacity"), at + "/opacity")};
        if (const auto rate = fill.find("time_rate"); rate != fill.end())
            parsed.time_rate = real(rate->second, at + "/time_rate");
        read_shader_parameters(parsed, fill.at("parameters"), at + "/parameters", "procedural");
        if (const auto animation = fill.find("parameter_animation"); animation != fill.end())
            parsed.parameter_animation = read_parameter_animation(animation->second, at + "/parameter_animation");
        s.background_procedural = std::move(parsed);
    }
    if (const auto field = o.find("background_custom_shape"); field != o.end()) {
        const auto at = path + "/background_custom_shape";
        const auto& shape = object(field->second, at, {"shader", "parameters", "time"},
                                   {"time_rate", "stroke", "glow", "parameter_animation"});
        CustomShape parsed{string(shape.at("shader"), at + "/shader"), {}, real(shape.at("time"), at + "/time")};
        read_shader_parameters(parsed, shape.at("parameters"), at + "/parameters", "shape");
        if (const auto rate = shape.find("time_rate"); rate != shape.end())
            parsed.time_rate = real(rate->second, at + "/time_rate");
        if (const auto animation = shape.find("parameter_animation"); animation != shape.end())
            parsed.parameter_animation = read_parameter_animation(animation->second, at + "/parameter_animation");
        if (const auto stroke = shape.find("stroke"); stroke != shape.end()) {
            const auto where = at + "/stroke";
            const auto& values = object(stroke->second, where, {"width", "color"});
            parsed.stroke =
                SdfStroke{real(values.at("width"), where + "/width"), color(values.at("color"), where + "/color")};
        }
        if (const auto glow = shape.find("glow"); glow != shape.end()) {
            const auto where = at + "/glow";
            const auto& values = object(glow->second, where, {"radius", "color"});
            parsed.glow =
                SdfGlow{real(values.at("radius"), where + "/radius"), color(values.at("color"), where + "/color")};
        }
        s.background_custom_shape = std::move(parsed);
    }
    s.border_color = color(o.at("border_color"), path + "/border_color");
    const auto parse_shadow = [&](const JsonValue& value, const std::string& at) {
        const auto& shadow = object(value, at, {"offset", "softness", "color"}, {"inset", "blur", "spread"});
        BoxShadow parsed{point(shadow.at("offset"), at + "/offset"), real(shadow.at("softness"), at + "/softness"),
                         color(shadow.at("color"), at + "/color")};
        if (const auto inset = shadow.find("inset"); inset != shadow.end())
            parsed.inset = boolean(inset->second, at + "/inset");
        if (const auto blur = shadow.find("blur"); blur != shadow.end()) parsed.blur = real(blur->second, at + "/blur");
        if (const auto spread = shadow.find("spread"); spread != shadow.end())
            parsed.spread = real(spread->second, at + "/spread");
        return parsed;
    };
    if (const auto field = o.find("box_shadow"); field != o.end())
        s.box_shadow = parse_shadow(field->second, path + "/box_shadow");
    if (const auto field = o.find("extra_shadows"); field != o.end()) {
        const auto& values = array(field->second, path + "/extra_shadows");
        for (std::size_t i = 0; i < values.size(); ++i)
            s.extra_shadows.push_back(parse_shadow(values[i], path + "/extra_shadows/" + std::to_string(i)));
    }
    if (const auto field = o.find("outline"); field != o.end()) {
        const auto at = path + "/outline";
        const auto& outline = object(
            field->second, at, {"width", "offset", "color", "dash_length", "gap_length", "dash_offset"}, {"gradient"});
        s.outline = Outline{
            real(outline.at("width"), at + "/width"),           real(outline.at("offset"), at + "/offset"),
            color(outline.at("color"), at + "/color"),          real(outline.at("dash_length"), at + "/dash_length"),
            real(outline.at("gap_length"), at + "/gap_length"), real(outline.at("dash_offset"), at + "/dash_offset")};
        if (const auto paint = outline.find("gradient"); paint != outline.end())
            s.outline->gradient = gradient(paint->second, at + "/gradient");
    }
    s.corner_radius = real(o.at("corner_radius"), path + "/corner_radius");
    const auto text_path = path + "/text";
    const auto& text = object(o.at("text"), text_path, {"font", "size", "line_height", "weight"}, {"letter_spacing"});
    s.text.font = {unsigned32(text.at("font"), text_path + "/font")};
    s.text.size = real(text.at("size"), text_path + "/size");
    if (!keyword(text.at("line_height"), text_path + "/line_height", "normal"))
        s.text.line_height = real(text.at("line_height"), text_path + "/line_height");
    s.text.weight =
        static_cast<std::uint16_t>(integer(text.at("weight"), text_path + "/weight", 0,
                                           std::numeric_limits<std::uint16_t>::max(), "an unsigned 16-bit integer"));
    if (const auto field = text.find("letter_spacing"); field != text.end())
        s.text.letter_spacing = real(field->second, text_path + "/letter_spacing");
    s.color = color(o.at("color"), path + "/color");
    return s;
}
std::vector<ResolvedStyle> styles(const JsonValue& value, const std::string& path) {
    const auto& values = array(value, path);
    if (values.size() > max_document_nodes)
        fail("out_of_range", path, "Use at most one style per document node (10000).");
    std::vector<ResolvedStyle> result;
    for (std::size_t i = 0; i < values.size(); ++i) result.push_back(style(values[i], path + "/" + std::to_string(i)));
    return result;
}
UiDocument document(const JsonValue& value, const std::string& path, const ValidationContext& context) {
    auto result = detail::read_document_json(value, path, context);
    if (!result) throw Failure{std::move(result.diagnostics)};
    return std::move(*result.value);
}

// A reload's optional requested scroll offsets, by author ID. Any order loads; saving writes them sorted by ID.
std::optional<std::map<std::string, Point, std::less<>>> offsets(const Object& o, const std::string& path) {
    const auto found = o.find("offsets");
    if (found == o.end()) return std::nullopt;
    const auto& values = array(found->second, path + "/offsets");
    if (values.size() > max_document_nodes)
        fail("out_of_range", path + "/offsets", "Use at most one offset per document node (10000).");
    std::map<std::string, Point, std::less<>> result;
    for (std::size_t i = 0; i < values.size(); ++i) {
        const auto at = path + "/offsets/" + std::to_string(i);
        const auto& item = object(values[i], at, {"id", "offset"});
        const auto& id = string(item.at("id"), at + "/id");
        if (!result.emplace(id, point(item.at("offset"), at + "/offset")).second)
            fail("duplicate_value", at + "/id", "Name each scroll box once.");
    }
    return result;
}

std::chrono::microseconds clock_time(const JsonValue& value, const std::string& path, double least) {
    return std::chrono::microseconds{
        static_cast<std::int64_t>(integer(value, path, least, max_exact_integer,
                                          least > 0 ? "a positive integer microsecond count within 2^53 - 1"
                                                    : "a nonnegative integer microsecond count within 2^53 - 1"))};
}

// A text field's editing state, on a view or as a step of its own; absent shows none.
std::optional<ReplayTextEditing> text_editing(const Object& o, const std::string& path) {
    const auto found = o.find("text_editing");
    if (found == o.end()) return std::nullopt;
    const auto at = path + "/text_editing";
    const auto& editing = object(found->second, at, {"node", "caret"},
                                 {"begin", "end", "composing", "clauses", "caret_color", "range_color", "blink"});
    ReplayTextEditing result;
    result.node = string(editing.at("node"), at + "/node");
    result.caret = unsigned32(editing.at("caret"), at + "/caret");
    if (editing.contains("begin")) result.begin = unsigned32(editing.at("begin"), at + "/begin");
    if (editing.contains("end")) result.end = unsigned32(editing.at("end"), at + "/end");
    if (editing.contains("composing")) result.composing = boolean(editing.at("composing"), at + "/composing");
    if (editing.contains("clauses")) {
        const auto& clauses = array(editing.at("clauses"), at + "/clauses");
        for (std::size_t i = 0; i < clauses.size(); ++i) {
            const auto where = at + "/clauses/" + std::to_string(i);
            const auto& clause = object(clauses[i], where, {"begin", "end"}, {"target"});
            result.clauses.push_back({unsigned32(clause.at("begin"), where + "/begin"),
                                      unsigned32(clause.at("end"), where + "/end"),
                                      clause.contains("target") && boolean(clause.at("target"), where + "/target")});
        }
    }
    if (editing.contains("caret_color")) result.caret_color = color(editing.at("caret_color"), at + "/caret_color");
    if (editing.contains("range_color")) result.range_color = color(editing.at("range_color"), at + "/range_color");
    if (editing.contains("blink")) {
        const auto& blink = object(editing.at("blink"), at + "/blink", {"from", "interval"}, {"timeout"});
        result.blink = {clock_time(blink.at("from"), at + "/blink/from", 0),
                        clock_time(blink.at("interval"), at + "/blink/interval", 1), std::nullopt};
        if (blink.contains("timeout"))
            result.blink->timeout = clock_time(blink.at("timeout"), at + "/blink/timeout", 1);
    }
    return result;
}

// A view's recorded command arguments: `[{"id": <author ID>, "values": {<name>: <value>}}]`, where a value is a
// bool, a number, a string, `{"object_id": <string>}`, a list as an array of values or `{"record": {<name>:
// <value>}}`. Any order loads; saving writes them sorted by ID.
CommandArguments command_values(const JsonValue& value, const std::string& path);
CommandValue command_value(const JsonValue& value, const std::string& path) {
    if (const auto* flag = std::get_if<bool>(&value.value)) return *flag;
    if (const auto* number = std::get_if<double>(&value.value)) return *number;
    if (const auto* text = std::get_if<std::string>(&value.value)) return *text;
    if (const auto* items = std::get_if<Array>(&value.value)) {
        if (items->size() > max_command_list_items) fail("out_of_range", path, "Record at most 256 list items.");
        CommandList list;
        for (std::size_t i = 0; i < items->size(); ++i)
            list.items.push_back(command_value((*items)[i], path + "/" + std::to_string(i)));
        return list;
    }
    if (const auto* o = std::get_if<Object>(&value.value)) {
        if (o->contains("record")) {
            object(value, path, {"record"});
            return CommandRecord{command_values(o->at("record"), path + "/record")};
        }
        object(value, path, {"object_id"});
        return CommandObjectId{string(o->at("object_id"), path + "/object_id")};
    }
    fail("schema_type", path, "Expected a boolean, a number, a string, an object ID, a list or a record.");
}
CommandArguments command_values(const JsonValue& value, const std::string& path) {
    const auto& named = as<Object>(value, path, "an object");
    if (named.size() > max_command_parameters) fail("out_of_range", path, "Record at most 64 arguments or fields.");
    CommandArguments made;
    for (const auto& [name, field] : named)
        made.emplace(name, command_value(field, path + "/" + detail::pointer_token(name)));
    return made;
}
ReplayArguments arguments(const Object& o, const std::string& path) {
    const auto found = o.find("arguments");
    if (found == o.end()) return {};
    const auto& values = array(found->second, path + "/arguments");
    if (values.size() > max_document_nodes)
        fail("out_of_range", path + "/arguments", "Record at most one argument set per document node (10000).");
    ReplayArguments result;
    for (std::size_t i = 0; i < values.size(); ++i) {
        const auto at = path + "/arguments/" + std::to_string(i);
        const auto& item = object(values[i], at, {"id", "values"});
        auto made = command_values(item.at("values"), at + "/values");
        if (!result.emplace(string(item.at("id"), at + "/id"), std::move(made)).second)
            fail("duplicate_value", at + "/id", "Record each control's arguments once.");
    }
    return result;
}

InspectionTarget target(const JsonValue& value, const std::string& path) {
    const auto& kind = tag(value, path, "kind");
    if (kind == "id") {
        const auto& o = object(value, path, {"kind", "id"});
        return AuthorIdTarget{string(o.at("id"), path + "/id")};
    }
    if (kind == "semantic") {
        const auto& o = object(value, path, {"kind", "role", "name"});
        return SemanticTarget{choice<SemanticRole>(o.at("role"), path + "/role", role_names),
                              string(o.at("name"), path + "/name")};
    }
    if (kind == "path") {
        const auto& o = object(value, path, {"kind", "children"});
        PathTarget result;
        const auto& children = array(o.at("children"), path + "/children");
        for (std::size_t i = 0; i < children.size(); ++i)
            result.children.push_back(unsigned32(children[i], path + "/children/" + std::to_string(i)));
        return result;
    }
    if (kind == "point") {
        const auto& o = object(value, path, {"kind", "position"});
        return PointTarget{point(o.at("position"), path + "/position")};
    }
    fail("unknown_value", path + "/kind", "Expected one of: id, semantic, path, point.");
}

std::chrono::microseconds timestamp(const Object& o, const std::string& path) {
    return std::chrono::microseconds{
        static_cast<std::int64_t>(integer(o.at("timestamp"), path + "/timestamp", -max_exact_integer, max_exact_integer,
                                          "an integer microsecond count within +/-(2^53 - 1)"))};
}

ReplayStep step(const JsonValue& value, const std::string& path, const ValidationContext& context) {
    const auto& type = tag(value, path, "type");
    auto fields = [&](std::initializer_list<std::string_view> names) -> const Object& {
        return object(value, path, names);
    };
    if (type == "pointer_move") {
        const auto& o = fields({"type", "timestamp", "pointer", "position", "modifiers"});
        return InputEvent{timestamp(o, path), PointerMove{{unsigned32(o.at("pointer"), path + "/pointer")},
                                                          point(o.at("position"), path + "/position"),
                                                          modifiers(o.at("modifiers"), path + "/modifiers")}};
    }
    if (type == "pointer_down" || type == "pointer_up") {
        const auto& o = fields({"type", "timestamp", "pointer", "position", "button", "modifiers"});
        const PointerId pointer{unsigned32(o.at("pointer"), path + "/pointer")};
        const auto position = point(o.at("position"), path + "/position");
        const auto button = choice<PointerButton>(o.at("button"), path + "/button", button_names);
        const auto keys = modifiers(o.at("modifiers"), path + "/modifiers");
        if (type == "pointer_down") return InputEvent{timestamp(o, path), PointerDown{pointer, position, button, keys}};
        return InputEvent{timestamp(o, path), PointerUp{pointer, position, button, keys}};
    }
    if (type == "pointer_cancel") {
        const auto& o = fields({"type", "timestamp", "pointer"});
        return InputEvent{timestamp(o, path), PointerCancel{{unsigned32(o.at("pointer"), path + "/pointer")}}};
    }
    if (type == "scroll") {
        const auto& o = fields({"type", "timestamp", "position", "delta", "modifiers"});
        return InputEvent{timestamp(o, path),
                          Scroll{point(o.at("position"), path + "/position"), point(o.at("delta"), path + "/delta"),
                                 modifiers(o.at("modifiers"), path + "/modifiers")}};
    }
    if (type == "navigate") {
        const auto& o = object(value, path, {"type", "timestamp", "direction", "repeat"}, {"leave_groups"});
        return InputEvent{
            timestamp(o, path),
            Navigate{choice<Direction>(o.at("direction"), path + "/direction", direction_key_names),
                     boolean(o.at("repeat"), path + "/repeat"),
                     o.contains("leave_groups") && boolean(o.at("leave_groups"), path + "/leave_groups")}};
    }
    if (type == "focus_next") return InputEvent{timestamp(fields({"type", "timestamp"}), path), FocusNext{}};
    if (type == "focus_previous") return InputEvent{timestamp(fields({"type", "timestamp"}), path), FocusPrevious{}};
    if (type == "activate") {
        const auto& o = object(value, path, {"type", "timestamp"}, {"modifiers"});
        return InputEvent{
            timestamp(o, path),
            Activate{o.contains("modifiers") ? modifiers(o.at("modifiers"), path + "/modifiers") : Modifiers{}}};
    }
    if (type == "cancel") return InputEvent{timestamp(fields({"type", "timestamp"}), path), Cancel{}};
    if (type == "resize") return ReplayResize{size(fields({"type", "viewport"}).at("viewport"), path + "/viewport")};
    if (type == "scale") return ReplayScale{real(fields({"type", "scale"}).at("scale"), path + "/scale")};
    if (type == "tick") {
        const auto& o = fields({"type", "time"});
        return ReplayTick{std::chrono::microseconds{
            static_cast<std::int64_t>(integer(o.at("time"), path + "/time", 0, max_exact_integer,
                                              "a nonnegative integer microsecond count within 2^53 - 1"))}};
    }
    if (type == "reload") {
        const auto& o = object(value, path, {"type", "document", "styles"}, {"offsets", "arguments", "text_editing"});
        auto replacement = document(o.at("document"), path + "/document", context);
        return ReplayReload{std::move(replacement), styles(o.at("styles"), path + "/styles"), offsets(o, path),
                            arguments(o, path), text_editing(o, path)};
    }
    if (type == "host_update") {
        const auto& o = fields({"type", "slot", "view"});
        const auto& view =
            object(o.at("view"), path + "/view", {"document", "styles"}, {"offsets", "arguments", "text_editing"});
        return ReplayHostUpdate{host_slot(o.at("slot"), path + "/slot"),
                                {document(view.at("document"), path + "/view/document", context),
                                 styles(view.at("styles"), path + "/view/styles"), offsets(view, path + "/view"),
                                 arguments(view, path + "/view"), text_editing(view, path + "/view")}};
    }
    if (type == "text_editing")
        return ReplayEditing{text_editing(object(value, path, {"type"}, {"text_editing"}), path)};
    if (type == "focus") return ReplayFocus{target(fields({"type", "target"}).at("target"), path + "/target")};
    if (type == "semantic_action") {
        const auto& o = fields({"type", "target", "binding"});
        return ReplaySemanticAction{target(o.at("target"), path + "/target"),
                                    string(o.at("binding"), path + "/binding")};
    }
    if (type == "key_down" || type == "key_up" || type == "text_input")
        fail("unsupported_event", path + "/type",
             "Replay accepts host-translated commands; record navigate, "
             "focus_next, focus_previous, activate, or cancel instead of keys or text.");
    fail(
        "unknown_value", path + "/type",
        "Expected a pointer, scroll, command, resize, scale, tick, reload, text_editing, focus, or semantic_action step type.");
}

bool identifier(std::string_view value) {
    return !value.empty() && detail::valid_utf8(value) &&
           std::none_of(value.begin(), value.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}

ReplayRecording read(const JsonValue& value) {
    const auto& root =
        object(value, "", {"version", "actions", "policy", "environment", "viewport", "document", "styles", "steps"},
               {"arguments"});
    ReplayRecording result;
    result.version = unsigned32(root.at("version"), "/version");
    if (result.version != replay_version && result.version != replay_host_version)
        fail("unsupported_version", "/version", "Expected replay version 1 or 2.");
    const auto& actions = array(root.at("actions"), "/actions");
    for (std::size_t i = 0; i < actions.size(); ++i) {
        const auto location = "/actions/" + std::to_string(i);
        const auto& action = string(actions[i], location);
        if (!identifier(action))
            fail("invalid_identifier", location, "Action names must be nonempty and contain no control characters.");
        if (!result.context.actions.insert(action).second)
            fail("duplicate_action", location, "Declare each host action once.");
    }
    const auto& policy = object(root.at("policy"), "/policy", {"press_focus", "reveal_focus"}, {"compatible_pointer"});
    result.policy = {boolean(policy.at("press_focus"), "/policy/press_focus"),
                     boolean(policy.at("reveal_focus"), "/policy/reveal_focus")};
    if (policy.contains("compatible_pointer"))
        result.policy.compatible_pointer = boolean(policy.at("compatible_pointer"), "/policy/compatible_pointer");
    const auto& environment =
        result.version == replay_host_version
            ? object(root.at("environment"), "/environment", {"scale", "locale", "text", "host"}, {"animation"})
            : object(root.at("environment"), "/environment", {"scale", "locale", "text"}, {"animation"});
    // Absent means fixed, so recordings without the declaration keep their bytes; only clock is written.
    if (const auto field = environment.find("animation"); field != environment.end())
        result.environment.animation =
            choice<ReplayAnimation>(field->second, "/environment/animation", animation_names);
    if (result.version == replay_host_version) {
        const auto& slots = array(environment.at("host"), "/environment/host");
        if (slots.size() > max_replay_host_slots)
            fail("out_of_range", "/environment/host", "Declare at most 64 slots.");
        for (std::size_t i = 0; i < slots.size(); ++i)
            result.environment.host.push_back(host_slot(slots[i], "/environment/host/" + std::to_string(i)));
    }
    result.environment.scale = real(environment.at("scale"), "/environment/scale");
    result.environment.locale = string(environment.at("locale"), "/environment/locale");
    const auto& kind = tag(environment.at("text"), "/environment/text", "kind");
    if (kind == "placeholder") {
        object(environment.at("text"), "/environment/text", {"kind"});
    } else if (kind == "font_profile") {
        const auto& text = object(environment.at("text"), "/environment/text", {"kind", "id", "sha256"});
        result.environment.text = {ReplayText::Kind::font_profile, string(text.at("id"), "/environment/text/id"),
                                   string(text.at("sha256"), "/environment/text/sha256")};
    } else {
        fail("unknown_value", "/environment/text/kind", "Expected one of: placeholder, font_profile.");
    }
    result.viewport = size(root.at("viewport"), "/viewport");
    result.document = document(root.at("document"), "/document", result.context);
    result.styles = styles(root.at("styles"), "/styles");
    result.arguments = arguments(root, "");
    const auto& steps = array(root.at("steps"), "/steps");
    if (steps.size() > max_replay_steps)
        fail("out_of_range", "/steps", "Use at most " + std::to_string(max_replay_steps) + " replay steps.");
    for (std::size_t i = 0; i < steps.size(); ++i)
        result.steps.push_back(step(steps[i], "/steps/" + std::to_string(i), result.context));
    return result;
}

void relocate(std::vector<Diagnostic>& out, std::vector<Diagnostic> diagnostics, const std::string& prefix) {
    for (auto& diagnostic : diagnostics) {
        diagnostic.path = prefix + diagnostic.path;
        out.push_back(std::move(diagnostic));
    }
}

void check_offsets(const std::optional<std::map<std::string, Point, std::less<>>>& offsets, const std::string& path,
                   detail::Checker& check) {
    if (!offsets) return;
    if (offsets->size() > max_document_nodes)
        check.error("out_of_range", path + "/offsets", "Use at most one offset per document node (10000).");
    std::size_t index = 0;
    for (const auto& [id, offset] : *offsets) {
        const auto at = path + "/offsets/" + std::to_string(index++);
        if (!identifier(id))
            check.error("invalid_identifier", at + "/id",
                        "Author IDs must be nonempty valid UTF-8 without control characters.");
        check.point(offset, at + "/offset");
    }
}

void check_command_values(const CommandArguments& values, const std::string& path, detail::Checker& check,
                          std::size_t depth) {
    if (values.size() > max_command_parameters)
        check.error("out_of_range", path, "Record at most 64 arguments or fields.");
    const std::function<void(const CommandValue&, const std::string&, std::size_t)> one =
        [&](const CommandValue& value, const std::string& where, std::size_t level) {
            if (level > max_command_parameter_depth) {
                check.error("out_of_range", where, "Nest lists and records at most 8 deep.");
                return;
            }
            if (const auto* number = std::get_if<double>(&value); number && !std::isfinite(*number))
                check.error("invalid_number", where, "Record finite numbers.");
            const auto* text = std::get_if<std::string>(&value);
            const auto* object = std::get_if<CommandObjectId>(&value);
            if ((text && !detail::valid_utf8(*text)) || (object && !detail::valid_utf8(object->value)))
                check.error("invalid_utf8", where, "Use valid UTF-8.");
            if (const auto* list = std::get_if<CommandList>(&value)) {
                if (list->items.size() > max_command_list_items)
                    check.error("out_of_range", where, "Record at most 256 list items.");
                for (std::size_t i = 0; i < list->items.size(); ++i)
                    one(list->items[i], where + "/" + std::to_string(i), level + 1);
            } else if (const auto* record = std::get_if<CommandRecord>(&value)) {
                check_command_values(record->fields, where + "/record", check, level + 1);
            }
        };
    for (const auto& [name, value] : values) {
        const auto where = path + "/" + detail::pointer_token(name);
        if (!detail::valid_utf8(name)) check.error("invalid_utf8", where, "Use valid UTF-8 names.");
        one(value, where, depth);
    }
}
void check_arguments(const ReplayArguments& recorded, const std::string& path, detail::Checker& check) {
    if (recorded.size() > max_document_nodes)
        check.error("out_of_range", path + "/arguments", "Record at most one argument set per document node (10000).");
    std::size_t index = 0;
    for (const auto& [id, values] : recorded) {
        const auto at = path + "/arguments/" + std::to_string(index++);
        if (!identifier(id))
            check.error("invalid_identifier", at + "/id",
                        "Author IDs must be nonempty valid UTF-8 without control characters.");
        check_command_values(values, at + "/values", check, 1);
    }
}

void check_target(const InspectionTarget& value, const std::string& path, detail::Checker& check) {
    if (const auto* id = std::get_if<AuthorIdTarget>(&value)) {
        if (!detail::valid_utf8(id->id)) check.error("invalid_utf8", path + "/id", "Use valid UTF-8.");
    } else if (const auto* semantic = std::get_if<SemanticTarget>(&value)) {
        check.enumeration(semantic->role, SemanticRole::menu_item_radio, path + "/role");
        if (!detail::valid_utf8(semantic->name)) check.error("invalid_utf8", path + "/name", "Use valid UTF-8.");
    } else if (const auto* position = std::get_if<PointTarget>(&value)) {
        check.point(position->position, path + "/position");
    }
}

// Every value check that needs no shaper or snapshot, at playback's diagnostic paths. Loaded documents were
// already validated while reading.
std::vector<Diagnostic> check_values(const ReplayRecording& recording, bool documents) {
    auto errors = detail::check_recording(recording);
    detail::Checker check(errors);
    std::size_t index = 0;
    for (const auto& action : recording.context.actions) {
        if (!identifier(action))
            check.error("invalid_identifier", "/actions/" + std::to_string(index),
                        "Action names must be nonempty UTF-8 and contain no control characters.");
        ++index;
    }
    check.size(recording.viewport, "/viewport");
    if (documents) relocate(errors, validate(recording.document, recording.context), "/document");
    auto styles = [&](const std::vector<ResolvedStyle>& values, const std::string& path) {
        if (values.size() > max_document_nodes)
            check.error("out_of_range", path, "Use at most one style per document node (10000).");
        for (std::size_t i = 0; i < values.size(); ++i) {
            relocate(errors, validate(values[i], path + "/" + std::to_string(i)), "");
            if (!values[i].background_procedural) continue;
            const auto& fill = *values[i].background_procedural;
            const auto base = path + "/" + std::to_string(i) + "/background_procedural/parameters/";
            const auto check_texture = [&](const ProceduralValue& value, const std::string& key) {
                if (const auto* texture = std::get_if<ImageHandle>(&value);
                    texture && texture->value > 9007199254740991ull)
                    check.error("out_of_range", base + key,
                                "Texture handles must stay within 2^53 - 1 to be exact in JSON.");
            };
            for (std::size_t j = 0; j < fill.parameters.size(); ++j)
                check_texture(fill.parameters[j], std::to_string(j));
            if (fill.named_parameters)
                for (const auto& [name, value] : *fill.named_parameters)
                    check_texture(value, detail::pointer_token(name));
        }
    };
    const auto editing = [&](const std::optional<ReplayTextEditing>& value, const std::string& at) {
        if (value) relocate(errors, detail::check_text_editing(*value, at + "/text_editing"), "");
    };
    styles(recording.styles, "/styles");
    check_arguments(recording.arguments, "", check);
    for (std::size_t i = 0; i < recording.steps.size(); ++i) {
        const auto at = "/steps/" + std::to_string(i);
        std::visit(
            [&](const auto& step) {
                using T = std::decay_t<decltype(step)>;
                if constexpr (std::is_same_v<T, InputEvent>) {
                    relocate(errors, validate(step), at);
                    if (std::holds_alternative<KeyDown>(step.data) || std::holds_alternative<KeyUp>(step.data) ||
                        std::holds_alternative<TextInput>(step.data))
                        check.error("unsupported_event", at + "/event",
                                    "Replay accepts host-translated commands, not keys or text.");
                    if (std::abs(static_cast<double>(step.timestamp.count())) > max_exact_integer)
                        check.error("out_of_range", at + "/timestamp",
                                    "Timestamps must stay within +/-(2^53 - 1) microseconds to be exact in JSON.");
                } else if constexpr (std::is_same_v<T, ReplayResize>) {
                    check.size(step.viewport, at + "/viewport");
                } else if constexpr (std::is_same_v<T, ReplayScale>) {
                    check.positive(step.scale, at + "/scale");
                } else if constexpr (std::is_same_v<T, ReplayTick>) {
                    if (step.time.count() < 0 || step.time.count() > 9007199254740991LL)
                        check.error("out_of_range", at + "/time",
                                    "Animation time must be within [0, 2^53 - 1] microseconds to be exact in JSON.");
                } else if constexpr (std::is_same_v<T, ReplayReload>) {
                    if (documents) relocate(errors, validate(step.document, recording.context), at + "/document");
                    styles(step.styles, at + "/styles");
                    check_offsets(step.offsets, at, check);
                    check_arguments(step.arguments, at, check);
                    editing(step.text_editing, at);
                } else if constexpr (std::is_same_v<T, ReplayHostUpdate>) {
                    if (recording.version != replay_host_version)
                        check.error("unsupported_event", at, "Host updates require Replay version 2.");
                    relocate(errors, detail::check_host_slot(step.slot, at + "/slot"), "");
                    if (documents)
                        relocate(errors, validate(step.view.document, recording.context), at + "/view/document");
                    styles(step.view.styles, at + "/view/styles");
                    check_offsets(step.view.offsets, at + "/view", check);
                    check_arguments(step.view.arguments, at + "/view", check);
                    editing(step.view.text_editing, at + "/view");
                } else if constexpr (std::is_same_v<T, ReplayEditing>) {
                    editing(step.text_editing, at);
                } else if constexpr (std::is_same_v<T, ReplayFocus>) {
                    check_target(step.target, at + "/target", check);
                } else {
                    check_target(step.target, at + "/target", check);
                    if (!detail::valid_utf8(step.binding))
                        check.error("invalid_utf8", at + "/binding", "Use valid UTF-8.");
                }
            },
            recording.steps[i]);
    }
    return errors;
}

// The shortest binary32 spelling when it reads back to the same float through binary64, else the exact value.
JsonValue real_json(float value) {
    if (value == 0) return JsonValue{0.0};
    char buffer[32];
    const auto written = std::to_chars(buffer, buffer + sizeof(buffer), value);
    double shortest = 0;
    std::from_chars(buffer, written.ptr, shortest);
    return JsonValue{static_cast<float>(shortest) == value ? shortest : static_cast<double>(value)};
}
JsonValue number(double value) { return JsonValue{value}; }
JsonValue text(std::string_view value) { return JsonValue{std::string(value)}; }
JsonValue point_json(const Point& p) { return JsonValue{Object{{"x", real_json(p.x)}, {"y", real_json(p.y)}}}; }
JsonValue size_json(const Size& s) {
    return JsonValue{Object{{"width", real_json(s.width)}, {"height", real_json(s.height)}}};
}
JsonValue edges_json(const Edges& e) {
    return JsonValue{Object{{"top", real_json(e.top)},
                            {"right", real_json(e.right)},
                            {"bottom", real_json(e.bottom)},
                            {"left", real_json(e.left)}}};
}
JsonValue color_json(const Color& c) {
    return JsonValue{
        Object{{"r", real_json(c.r)}, {"g", real_json(c.g)}, {"b", real_json(c.b)}, {"a", real_json(c.a)}}};
}
JsonValue modifiers_json(const Modifiers& m) {
    return JsonValue{Object{{"shift", JsonValue{m.shift}},
                            {"control", JsonValue{m.control}},
                            {"alt", JsonValue{m.alt}},
                            {"super", JsonValue{m.super}}}};
}
template<class E, std::size_t N> JsonValue name(E value, const std::array<std::string_view, N>& names) {
    return text(names[static_cast<std::size_t>(value)]);
}
JsonValue dimension_json(const Dimension& d) {
    if (d.kind == Dimension::Kind::percent) {
        char buffer[32];
        const auto written = std::to_chars(buffer, buffer + sizeof(buffer), d.value);
        return text(std::string(buffer, written.ptr) + "%");
    }
    for (const auto& [word, size] : intrinsic_sizes)
        if (d.kind == size.kind) return text(std::string(word));
    return d.kind == Dimension::Kind::automatic ? text("auto") : real_json(d.value);
}
JsonValue maximum_json(float value) { return std::isinf(value) ? text("none") : real_json(value); }

JsonValue track_json(const GridTrack& track) {
    return JsonValue{Object{{"kind", name(track.kind, track_names)},
                            {"value", real_json(track.value)},
                            {"minimum", real_json(track.minimum)},
                            {"maximum", maximum_json(track.maximum)}}};
}
JsonValue tracks_json(const std::vector<GridTrack>& tracks) {
    Array result;
    for (const auto& track : tracks) result.push_back(track_json(track));
    return JsonValue{std::move(result)};
}

JsonValue shader_value_json(const ProceduralValue& value) {
    return std::visit(
        [](const auto& v) -> JsonValue {
            using V = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<V, float>)
                return JsonValue{Object{{"number", real_json(v)}}};
            else if constexpr (std::is_same_v<V, Point>)
                return JsonValue{Object{{"point", point_json(v)}}};
            else if constexpr (std::is_same_v<V, Color>)
                return JsonValue{Object{{"color", color_json(v)}}};
            else
                return JsonValue{Object{{"texture", number(double(v.value))}}};
        },
        value);
}

// A transition's or a fade's delay and curve, written only where given so other recordings keep their bytes.
void write_timing(const auto& timing, Object& encoded) {
    if (timing.delay != 0) encoded["delay"] = real_json(timing.delay);
    if (const auto& curve = timing.curve)
        encoded["curve"] = JsonValue{Object{{"x1", real_json(curve->x1)},
                                            {"y1", real_json(curve->y1)},
                                            {"x2", real_json(curve->x2)},
                                            {"y2", real_json(curve->y2)}}};
}
JsonValue parameter_animation_json(const ShaderParameterAnimation& animation) {
    Object tracks;
    for (const auto& [name, track] : animation) {
        Array keys;
        keys.reserve(track.keyframes.size());
        for (const auto& [time, value] : track.keyframes)
            keys.push_back(JsonValue{Object{{"time", real_json(time)}, {"value", shader_value_json(value)}}});
        Object encoded{{"keyframes", JsonValue{std::move(keys)}}};
        if (track.easing != Easing::linear) encoded["easing"] = text(easing_names[std::size_t(track.easing)]);
        if (track.repeat) encoded["repeat"] = JsonValue{true};
        tracks.emplace(name, JsonValue{std::move(encoded)});
    }
    return JsonValue{std::move(tracks)};
}

JsonValue gradient_json(const Gradient& value) {
    return std::visit(
        [&](const auto& g) {
            Object gradient{{"start_color", color_json(g.start_color)}, {"end_color", color_json(g.end_color)}};
            using G = std::decay_t<decltype(g)>;
            if constexpr (std::is_same_v<G, RadialGradient>) {
                gradient["kind"] = text("radial");
                gradient["center"] = point_json(g.center);
                gradient["radius"] = size_json(g.radius);
            } else if constexpr (std::is_same_v<G, ConicGradient>) {
                gradient["kind"] = text("conic");
                gradient["center"] = point_json(g.center);
                gradient["start_angle"] = real_json(g.start_angle);
            } else {
                gradient["start"] = point_json(g.start);
                gradient["end"] = point_json(g.end);
            }
            if (!g.stops.empty()) {
                Array stops;
                for (const auto& stop : g.stops)
                    stops.push_back(
                        JsonValue{Object{{"offset", real_json(stop.offset)}, {"color", color_json(stop.color)}}});
                gradient["stops"] = JsonValue{std::move(stops)};
            }
            return JsonValue{std::move(gradient)};
        },
        value);
}
JsonValue style_json(const ResolvedStyle& s) {
    Object text_style{{"font", number(s.text.font.value)},
                      {"size", real_json(s.text.size)},
                      {"line_height", s.text.line_height ? real_json(*s.text.line_height) : text("normal")},
                      {"weight", number(s.text.weight)}};
    if (s.text.letter_spacing != 0) text_style["letter_spacing"] = real_json(s.text.letter_spacing);
    Object result{{"display", name(s.display, display_names)},
                  {"direction", name(s.direction, direction_names)},
                  {"justify", name(s.justify, justify_names)},
                  {"align", name(s.align, align_names)},
                  {"overflow", name(s.overflow, overflow_names)},
                  {"width", dimension_json(s.width)},
                  {"height", dimension_json(s.height)},
                  {"min_width", real_json(s.min_width)},
                  {"min_height", real_json(s.min_height)},
                  {"max_width", maximum_json(s.max_width)},
                  {"max_height", maximum_json(s.max_height)},
                  {"margin", edges_json(s.margin)},
                  {"border", edges_json(s.border)},
                  {"padding", edges_json(s.padding)},
                  {"gap", real_json(s.gap)},
                  {"grow", real_json(s.grow)},
                  {"shrink", real_json(s.shrink)},
                  {"visibility", name(s.visibility, visibility_names)},
                  {"opacity", real_json(s.opacity)},
                  {"background", color_json(s.background)},
                  {"border_color", color_json(s.border_color)},
                  {"corner_radius", real_json(s.corner_radius)},
                  {"text", JsonValue{std::move(text_style)}},
                  {"color", color_json(s.color)}};
    if (s.flex_wrap != FlexWrap::no_wrap) result["flex_wrap"] = name(s.flex_wrap, wrap_names);
    if (s.align_content != AlignContent::stretch) result["align_content"] = name(s.align_content, align_content_names);
    if (s.align_self != AlignSelf::automatic) result["align_self"] = name(s.align_self, align_self_names);
    if (s.aspect_ratio != 0) result["aspect_ratio"] = real_json(s.aspect_ratio);
    if (s.stack_horizontal != Align::stretch) result["stack_horizontal"] = name(s.stack_horizontal, cell_align_names);
    if (s.stack_vertical != Align::stretch) result["stack_vertical"] = name(s.stack_vertical, cell_align_names);
    if (!s.grid_columns.empty()) result["grid_columns"] = tracks_json(s.grid_columns);
    if (!s.grid_rows.empty()) result["grid_rows"] = tracks_json(s.grid_rows);
    if (s.column_gap != 0) result["column_gap"] = real_json(s.column_gap);
    if (s.row_gap != 0) result["row_gap"] = real_json(s.row_gap);
    if (s.grid_horizontal != Align::stretch) result["grid_horizontal"] = name(s.grid_horizontal, cell_align_names);
    if (s.grid_vertical != Align::stretch) result["grid_vertical"] = name(s.grid_vertical, cell_align_names);
    if (s.grid_column_span != 1) result["grid_column_span"] = number(s.grid_column_span);
    if (s.grid_row_span != 1) result["grid_row_span"] = number(s.grid_row_span);
    if (s.grid_auto_rows) result["grid_auto_rows"] = track_json(*s.grid_auto_rows);
    if (s.grid_auto_columns) result["grid_auto_columns"] = track_json(*s.grid_auto_columns);
    if (s.grid_auto_flow != GridAutoFlow::sparse)
        result["grid_auto_flow"] = name(s.grid_auto_flow, grid_auto_flow_names);
    if (s.grid_fill_columns) result["grid_fill_columns"] = track_json(*s.grid_fill_columns);
    if (!s.width_layouts.empty()) {
        Array layouts;
        for (const auto& layout : s.width_layouts) {
            Object o{{"at_least", real_json(layout.at_least)}, {"below", maximum_json(layout.below)}};
            if (layout.display) o["display"] = name(*layout.display, display_names);
            if (layout.direction) o["direction"] = name(*layout.direction, direction_names);
            if (layout.flex_wrap) o["flex_wrap"] = name(*layout.flex_wrap, wrap_names);
            if (layout.align_content) o["align_content"] = name(*layout.align_content, align_content_names);
            if (layout.justify) o["justify"] = name(*layout.justify, justify_names);
            if (layout.align) o["align"] = name(*layout.align, align_names);
            if (layout.gap) o["gap"] = real_json(*layout.gap);
            if (layout.column_gap) o["column_gap"] = real_json(*layout.column_gap);
            if (layout.row_gap) o["row_gap"] = real_json(*layout.row_gap);
            if (layout.grid_columns) o["grid_columns"] = tracks_json(*layout.grid_columns);
            if (layout.grid_fill_columns)
                o["grid_fill_columns"] =
                    *layout.grid_fill_columns ? track_json(**layout.grid_fill_columns) : JsonValue{};
            layouts.push_back(JsonValue{std::move(o)});
        }
        result["width_layouts"] = JsonValue{std::move(layouts)};
    }
    if (s.grid_column) result["grid_column"] = number(*s.grid_column);
    if (s.grid_row) result["grid_row"] = number(*s.grid_row);
    if (s.position != Position::flow) result["position"] = name(s.position, position_names);
    for (const auto key : inset_names)
        if (const auto& value = inset_field(s, key)) result[std::string(key)] = real_json(*value);
    if (s.containing != Containing::parent) result["containing"] = name(s.containing, containing_names);
    if (s.positioned) result["positioned"] = JsonValue{true};
    if (s.z_index != 0) result["z_index"] = number(s.z_index);
    if (s.composition != Composition::direct) result["composition"] = name(s.composition, composition_names);
    if (s.backdrop_blur != 0) result["backdrop_blur"] = real_json(s.backdrop_blur);
    if (s.blur != 0) result["blur"] = real_json(s.blur);
    if (s.text_overflow != TextOverflow::wrap) result["text_overflow"] = name(s.text_overflow, text_overflow_names);
    if (s.clip_shape != ClipShape::box) result["clip_shape"] = name(s.clip_shape, clip_shape_names);
    if (s.transform != BoxTransform{}) {
        Object transform{{"translation", point_json(s.transform.translation)},
                         {"scale", point_json(s.transform.scale)}};
        if (s.transform.rotation != 0) transform["rotation"] = real_json(s.transform.rotation);
        if (s.transform.skew != 0) transform["skew"] = real_json(s.transform.skew);
        if (s.transform.origin != Point{}) transform["origin"] = point_json(s.transform.origin);
        result["transform"] = JsonValue{std::move(transform)};
    }
    if (s.background_gradient) result["background_gradient"] = gradient_json(*s.background_gradient);
    if (s.mask) result["mask"] = gradient_json(*s.mask);
    if (s.color_matrix) {
        Array values;
        for (const float value : s.color_matrix->values) values.push_back(real_json(value));
        result["color_matrix"] = JsonValue{std::move(values)};
    }
    if (s.border_gradient) result["border_gradient"] = gradient_json(*s.border_gradient);
    const auto shadow_json = [](const BoxShadow& shadow) {
        Object fields{{"offset", point_json(shadow.offset)},
                      {"softness", real_json(shadow.softness)},
                      {"color", color_json(shadow.color)}};
        if (shadow.inset) fields["inset"] = JsonValue{true};
        if (shadow.blur != 0) fields["blur"] = real_json(shadow.blur);
        if (shadow.spread != 0) fields["spread"] = real_json(shadow.spread);
        return JsonValue{std::move(fields)};
    };
    if (s.box_shadow) result["box_shadow"] = shadow_json(*s.box_shadow);
    if (!s.extra_shadows.empty()) {
        Array shadows;
        for (const auto& shadow : s.extra_shadows) shadows.push_back(shadow_json(shadow));
        result["extra_shadows"] = JsonValue{std::move(shadows)};
    }
    if (s.outline) {
        const auto& outline = *s.outline;
        Object fields{{"width", real_json(outline.width)},           {"offset", real_json(outline.offset)},
                      {"color", color_json(outline.color)},          {"dash_length", real_json(outline.dash_length)},
                      {"gap_length", real_json(outline.gap_length)}, {"dash_offset", real_json(outline.dash_offset)}};
        if (outline.gradient) fields["gradient"] = gradient_json(*outline.gradient);
        result["outline"] = JsonValue{std::move(fields)};
    }
    if (s.background_shape != FillShape::rectangle) result["background_shape"] = JsonValue{std::string("ellipse")};
    if (!s.background_antialias) result["background_antialias"] = JsonValue{false};
    const auto parameters_json = [](const auto& request) {
        if (request.named_parameters) {
            Object parameters;
            for (const auto& [name, value] : *request.named_parameters)
                parameters.emplace(name, shader_value_json(value));
            return JsonValue{std::move(parameters)};
        }
        Array parameters;
        for (const auto& value : request.parameters) parameters.push_back(shader_value_json(value));
        return JsonValue{std::move(parameters)};
    };
    if (s.background_procedural) {
        const auto& fill = *s.background_procedural;
        Object encoded{{"shader", text(fill.shader)},
                       {"parameters", parameters_json(fill)},
                       {"time", real_json(fill.time)},
                       {"opacity", real_json(fill.opacity)}};
        if (fill.time_rate != 0) encoded["time_rate"] = real_json(fill.time_rate);
        if (!fill.parameter_animation.empty())
            encoded["parameter_animation"] = parameter_animation_json(fill.parameter_animation);
        result["background_procedural"] = JsonValue{std::move(encoded)};
    }
    if (s.background_custom_shape) {
        const auto& shape = *s.background_custom_shape;
        Object encoded{
            {"shader", text(shape.shader)}, {"parameters", parameters_json(shape)}, {"time", real_json(shape.time)}};
        if (shape.time_rate != 0) encoded["time_rate"] = real_json(shape.time_rate);
        if (!shape.parameter_animation.empty())
            encoded["parameter_animation"] = parameter_animation_json(shape.parameter_animation);
        if (shape.stroke)
            encoded["stroke"] = JsonValue{
                Object{{"width", real_json(shape.stroke->width)}, {"color", color_json(shape.stroke->color)}}};
        if (shape.glow)
            encoded["glow"] =
                JsonValue{Object{{"radius", real_json(shape.glow->radius)}, {"color", color_json(shape.glow->color)}}};
        result["background_custom_shape"] = JsonValue{std::move(encoded)};
    }
    if (s.effect) {
        const auto& effect = *s.effect;
        Object encoded{
            {"shader", text(effect.shader)}, {"parameters", parameters_json(effect)}, {"time", real_json(effect.time)}};
        if (effect.time_rate != 0) encoded["time_rate"] = real_json(effect.time_rate);
        if (effect.reach != 0) encoded["reach"] = real_json(effect.reach);
        if (!effect.parameter_animation.empty())
            encoded["parameter_animation"] = parameter_animation_json(effect.parameter_animation);
        result["effect"] = JsonValue{std::move(encoded)};
    }
    if (s.transition) {
        Array properties;
        for (std::size_t i = 0; i < transition_property_names.size(); ++i)
            if (s.transition->properties.*transition_property_fields[i])
                properties.push_back(text(transition_property_names[i]));
        Object transition{{"properties", JsonValue{std::move(properties)}},
                          {"duration", real_json(s.transition->duration)},
                          {"easing", text(easing_names[std::size_t(s.transition->easing)])}};
        write_timing(*s.transition, transition);
        // Each field's own timing, written only where one is given so other recordings keep their bytes.
        if (s.transition->timings.any()) {
            Object timings;
            for (std::size_t i = 0; i < transition_property_names.size(); ++i)
                if (const auto& own = s.transition->timings.*transition_timing_fields[i]) {
                    Object timing{{"duration", real_json(own->duration)},
                                  {"easing", text(easing_names[std::size_t(own->easing)])}};
                    write_timing(*own, timing);
                    timings[std::string(transition_property_names[i])] = JsonValue{std::move(timing)};
                }
            transition["timings"] = JsonValue{std::move(timings)};
        }
        result["transition"] = JsonValue{std::move(transition)};
    }
    if (s.child_presence) {
        const auto fade = [](FadeTiming timing) {
            Object made{{"duration", real_json(timing.duration)},
                        {"easing", text(easing_names[std::size_t(timing.easing)])}};
            write_timing(timing, made);
            return JsonValue{std::move(made)};
        };
        result["child_presence"] =
            JsonValue{Object{{"enter", fade(s.child_presence->enter)}, {"exit", fade(s.child_presence->exit)}}};
    }
    return JsonValue{std::move(result)};
}
JsonValue styles_json(const std::vector<ResolvedStyle>& values) {
    Array result;
    for (const auto& value : values) result.push_back(style_json(value));
    return JsonValue{std::move(result)};
}
JsonValue target_json(const InspectionTarget& value) {
    return std::visit(
        [](const auto& t) -> JsonValue {
            using T = std::decay_t<decltype(t)>;
            if constexpr (std::is_same_v<T, AuthorIdTarget>)
                return JsonValue{Object{{"kind", text("id")}, {"id", text(t.id)}}};
            else if constexpr (std::is_same_v<T, SemanticTarget>)
                return JsonValue{
                    Object{{"kind", text("semantic")}, {"role", name(t.role, role_names)}, {"name", text(t.name)}}};
            else if constexpr (std::is_same_v<T, PathTarget>) {
                Array children;
                for (const auto child : t.children) children.push_back(number(child));
                return JsonValue{Object{{"kind", text("path")}, {"children", JsonValue{std::move(children)}}}};
            } else
                return JsonValue{Object{{"kind", text("point")}, {"position", point_json(t.position)}}};
        },
        value);
}
JsonValue event_json(const InputEvent& event) {
    Object result{{"timestamp", number(static_cast<double>(event.timestamp.count()))}};
    std::visit(
        [&](const auto& data) {
            using T = std::decay_t<decltype(data)>;
            if constexpr (std::is_same_v<T, PointerMove>) {
                result["type"] = text("pointer_move");
                result["pointer"] = number(data.pointer.value);
                result["position"] = point_json(data.position);
                result["modifiers"] = modifiers_json(data.modifiers);
            } else if constexpr (std::is_same_v<T, PointerDown> || std::is_same_v<T, PointerUp>) {
                result["type"] = text(std::is_same_v<T, PointerDown> ? "pointer_down" : "pointer_up");
                result["pointer"] = number(data.pointer.value);
                result["position"] = point_json(data.position);
                result["button"] = name(data.button, button_names);
                result["modifiers"] = modifiers_json(data.modifiers);
            } else if constexpr (std::is_same_v<T, PointerCancel>) {
                result["type"] = text("pointer_cancel");
                result["pointer"] = number(data.pointer.value);
            } else if constexpr (std::is_same_v<T, Scroll>) {
                result["type"] = text("scroll");
                result["position"] = point_json(data.position);
                result["delta"] = point_json(data.delta);
                result["modifiers"] = modifiers_json(data.modifiers);
            } else if constexpr (std::is_same_v<T, Navigate>) {
                result["type"] = text("navigate");
                result["direction"] = name(data.direction, direction_key_names);
                result["repeat"] = JsonValue{data.repeat};
                // Absent means false, so recordings without it keep their bytes.
                if (data.leave_groups) result["leave_groups"] = JsonValue{true};
            } else if constexpr (std::is_same_v<T, FocusNext>)
                result["type"] = text("focus_next");
            else if constexpr (std::is_same_v<T, FocusPrevious>)
                result["type"] = text("focus_previous");
            else if constexpr (std::is_same_v<T, Activate>) {
                result["type"] = text("activate");
                // Absent means none, so recordings without them keep their bytes.
                if (data.modifiers != Modifiers{}) result["modifiers"] = modifiers_json(data.modifiers);
            } else if constexpr (std::is_same_v<T, Cancel>)
                result["type"] = text("cancel");
            // check_values rejects keys and text before writing.
        },
        event.data);
    return JsonValue{std::move(result)};
}
JsonValue host_json(const ReplayHostSlot& slot) {
    return JsonValue{Object{{"id", text(slot.id)},
                            {"owner", text(slot.owner)},
                            {"request", number(slot.request)},
                            {"readiness", name(slot.readiness, readiness_names)},
                            {"value", JsonValue{slot.value}}}};
}
JsonValue command_values_json(const CommandArguments& values);
JsonValue command_value_json(const CommandValue& value) {
    return std::visit(
        [](const auto& v) -> JsonValue {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, CommandObjectId>) {
                return JsonValue{Object{{"object_id", text(v.value)}}};
            } else if constexpr (std::is_same_v<T, CommandList>) {
                Array items;
                for (const auto& item : v.items) items.push_back(command_value_json(item));
                return JsonValue{std::move(items)};
            } else if constexpr (std::is_same_v<T, CommandRecord>) {
                return JsonValue{Object{{"record", command_values_json(v.fields)}}};
            } else {
                return JsonValue{v};
            }
        },
        value.base());
}
JsonValue command_values_json(const CommandArguments& values) {
    Object named;
    for (const auto& [name, value] : values) named[name] = command_value_json(value);
    return JsonValue{std::move(named)};
}
// A view's recorded command arguments sorted by author ID, written only when it has some so recordings without
// them keep their bytes.
void write_arguments(Object& out, const ReplayArguments& recorded) {
    if (recorded.empty()) return;
    Array items;
    for (const auto& [id, values] : recorded) {
        items.push_back(JsonValue{Object{{"id", text(id)}, {"values", command_values_json(values)}}});
    }
    out["arguments"] = JsonValue{std::move(items)};
}
// Writes only what is not the default.
void write_editing(Object& result, const std::optional<ReplayTextEditing>& editing) {
    if (!editing) return;
    Object value{{"node", text(editing->node)}, {"caret", number(editing->caret)}};
    if (editing->begin) value["begin"] = number(editing->begin);
    if (editing->end) value["end"] = number(editing->end);
    if (editing->composing) value["composing"] = JsonValue{true};
    if (!editing->clauses.empty()) {
        Array clauses;
        for (const auto& clause : editing->clauses) {
            Object written{{"begin", number(static_cast<double>(clause.begin))},
                           {"end", number(static_cast<double>(clause.end))}};
            if (clause.target) written["target"] = JsonValue{true};
            clauses.push_back(JsonValue{std::move(written)});
        }
        value["clauses"] = JsonValue{std::move(clauses)};
    }
    if (editing->caret_color) value["caret_color"] = color_json(*editing->caret_color);
    if (editing->range_color) value["range_color"] = color_json(*editing->range_color);
    if (editing->blink) {
        const auto time = [](std::chrono::microseconds t) { return number(static_cast<double>(t.count())); };
        Object blink{{"from", time(editing->blink->from)}, {"interval", time(editing->blink->interval)}};
        if (editing->blink->timeout) blink["timeout"] = time(*editing->blink->timeout);
        value["blink"] = JsonValue{std::move(blink)};
    }
    result["text_editing"] = JsonValue{std::move(value)};
}
// A replacement view's document and styles, and its requested offsets sorted by author ID when it has them.
Object view_json(const ReplayReload& view) {
    Object result{{"document", detail::write_document_json(view.document)}, {"styles", styles_json(view.styles)}};
    if (view.offsets) {
        Array offsets;
        for (const auto& [id, offset] : *view.offsets)
            offsets.push_back(JsonValue{Object{{"id", text(id)}, {"offset", point_json(offset)}}});
        result["offsets"] = JsonValue{std::move(offsets)};
    }
    write_arguments(result, view.arguments);
    write_editing(result, view.text_editing);
    return result;
}
JsonValue step_json(const ReplayStep& step) {
    return std::visit(
        [](const auto& s) -> JsonValue {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, InputEvent>)
                return event_json(s);
            else if constexpr (std::is_same_v<T, ReplayResize>)
                return JsonValue{Object{{"type", text("resize")}, {"viewport", size_json(s.viewport)}}};
            else if constexpr (std::is_same_v<T, ReplayScale>)
                return JsonValue{Object{{"type", text("scale")}, {"scale", real_json(s.scale)}}};
            else if constexpr (std::is_same_v<T, ReplayTick>)
                return JsonValue{Object{{"type", text("tick")}, {"time", number(static_cast<double>(s.time.count()))}}};
            else if constexpr (std::is_same_v<T, ReplayReload>) {
                auto view = view_json(s);
                view["type"] = text("reload");
                return JsonValue{std::move(view)};
            } else if constexpr (std::is_same_v<T, ReplayHostUpdate>)
                return JsonValue{Object{{"type", text("host_update")},
                                        {"slot", host_json(s.slot)},
                                        {"view", JsonValue{view_json(s.view)}}}};
            else if constexpr (std::is_same_v<T, ReplayEditing>) {
                Object step{{"type", text("text_editing")}};
                write_editing(step, s.text_editing);
                return JsonValue{std::move(step)};
            } else if constexpr (std::is_same_v<T, ReplayFocus>)
                return JsonValue{Object{{"type", text("focus")}, {"target", target_json(s.target)}}};
            else
                return JsonValue{Object{{"type", text("semantic_action")},
                                        {"target", target_json(s.target)},
                                        {"binding", text(s.binding)}}};
        },
        step);
}

JsonValue write(const ReplayRecording& recording) {
    Array actions, steps;
    for (const auto& action : recording.context.actions) actions.push_back(text(action));
    for (const auto& step : recording.steps) steps.push_back(step_json(step));
    const auto& service = recording.environment.text;
    Object text_service{{"kind", name(service.kind, text_kind_names)}};
    if (service.kind == ReplayText::Kind::font_profile) {
        text_service["id"] = text(service.id);
        text_service["sha256"] = text(service.sha256);
    }
    Object environment{{"scale", real_json(recording.environment.scale)},
                       {"locale", text(recording.environment.locale)},
                       {"text", JsonValue{std::move(text_service)}}};
    if (recording.environment.animation != ReplayAnimation::fixed)
        environment["animation"] = name(recording.environment.animation, animation_names);
    if (recording.version == replay_host_version) {
        Array slots;
        for (const auto& slot : recording.environment.host) slots.push_back(host_json(slot));
        environment["host"] = JsonValue{std::move(slots)};
    }
    Object policy{{"press_focus", JsonValue{recording.policy.press_focus}},
                  {"reveal_focus", JsonValue{recording.policy.reveal_focus}}};
    if (recording.policy.compatible_pointer) policy["compatible_pointer"] = JsonValue{true};
    Object root{
        {"version", number(recording.version)},      {"actions", JsonValue{std::move(actions)}},
        {"policy", JsonValue{std::move(policy)}},    {"environment", JsonValue{std::move(environment)}},
        {"viewport", size_json(recording.viewport)}, {"document", detail::write_document_json(recording.document)},
        {"styles", styles_json(recording.styles)},   {"steps", JsonValue{std::move(steps)}}};
    write_arguments(root, recording.arguments);
    return JsonValue{std::move(root)};
}

} // namespace

Result<ReplayRecording> load_replay(std::string_view source) {
    auto json = detail::parse_json(source, max_serialized_replay_bytes, max_replay_json_values);
    if (!json) return {std::nullopt, std::move(json.diagnostics)};
    try {
        auto recording = read(json.value->root);
        auto errors = check_values(recording, false);
        if (!errors.empty()) {
            detail::annotate_json(errors, *json.value);
            return {std::nullopt, std::move(errors)};
        }
        return {std::move(recording), {}};
    } catch (Failure& failure) {
        detail::annotate_json(failure.diagnostics, *json.value);
        return {std::nullopt, std::move(failure.diagnostics)};
    }
}

Result<std::string> save_replay(const ReplayRecording& recording) {
    auto errors = check_values(recording, true);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    auto output = detail::write_json_value(write(recording));
    output += '\n';
    if (output.size() > max_serialized_replay_bytes)
        return {std::nullopt,
                {{"size_limit", Severity::error, "", "Canonical replay exceeds the byte limit (64 MiB).", {}}}};
    return {std::move(output), {}};
}

} // namespace kumihimo
