#pragma once

#include <kumihimo/layout/geometry.hpp>
#include <kumihimo/style/color.hpp>
#include <kumihimo/style/color_matrix.hpp>
#include <kumihimo/style/custom_shape.hpp>
#include <kumihimo/style/gradient.hpp>
#include <kumihimo/style/outline.hpp>
#include <kumihimo/style/layer_effect.hpp>
#include <kumihimo/style/procedural_fill.hpp>
#include <kumihimo/style/shader_parameters.hpp>
#include <kumihimo/style/shadow.hpp>
#include <kumihimo/style/vector_path.hpp>
#include <kumihimo/ui/document.hpp>
#include "../ui/json_detail.hpp"
#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace kumihimo::detail {

inline constexpr std::string_view shader_parameter_identifier_hint =
    "Use an ASCII identifier of 1-64 bytes: a letter or '_', then letters, digits or '_'.";

inline bool shader_parameter_identifier(std::string_view name) {
    const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
    return !name.empty() && name.size() <= max_shader_parameter_name_bytes && letter(name.front()) &&
           std::all_of(name.begin(), name.end(), [&](char c) { return letter(c) || (c >= '0' && c <= '9'); });
}

// A diagnostic path that is only spelled out when a diagnostic needs it. Validation
// runs on every frame and nearly always passes, so building each field's path string
// eagerly would dominate unoptimized builds. A Path refers to its parent and its
// text without owning them: keep it within the expression or scope of what it
// refers to. Appending to a temporary Path is refused at compile time, so
// `path + "/a" + "/b"` cannot leave a dangling parent; name the intermediate Path.
class Path {
public:
    Path(const char* text) : text_(text) {}
    Path(std::string_view text) : text_(text) {}
    Path(const std::string& text) : text_(text) {}

    // This path followed by `segment`.
    Path operator+(std::string_view segment) const& { return Path(this, segment, no_index); }
    Path operator+(std::string_view) && = delete;
    // This path followed by `segment` and the decimal `index`, such as "/boxes/" and 3.
    Path at(std::string_view segment, std::size_t index) const& { return Path(this, segment, index); }
    Path at(std::string_view, std::size_t) && = delete;

    std::string str() const {
        std::vector<const Path*> chain;
        for (const Path* p = this; p; p = p->parent_) chain.push_back(p);
        std::string out;
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            out += (*it)->text_;
            if ((*it)->index_ != no_index) out += std::to_string((*it)->index_);
        }
        return out;
    }

private:
    static constexpr std::size_t no_index = static_cast<std::size_t>(-1);
    Path(const Path* parent, std::string_view text, std::size_t index) : parent_(parent), text_(text), index_(index) {}

    const Path* parent_ = nullptr;
    std::string_view text_;
    std::size_t index_ = no_index;
};

// Shared numeric checks for contract validation. Each value reports at most one diagnostic.
class Checker {
public:
    explicit Checker(std::vector<Diagnostic>& out) : out_(out) {}

    void error(std::string code, const Path& path, std::string message) {
        out_.push_back({std::move(code), Severity::error, path.str(), std::move(message), {}});
    }
    template<class Enum> void enumeration(Enum value, Enum last, const Path& path) {
        if (static_cast<unsigned>(value) > static_cast<unsigned>(last))
            error("unknown_value", std::move(path), "Use one of the declared enumeration values.");
    }
    bool finite(float value, const Path& path) {
        if (std::isfinite(value)) return true;
        error("invalid_number", path, "Numbers must be finite.");
        return false;
    }
    void range(float value, const Path& path, float minimum, float maximum, std::string_view expected) {
        if (finite(value, path) && (value < minimum || value > maximum))
            error("out_of_range", path, "Expected " + std::string(expected) + ".");
    }
    // The delay and curve of a transition or a fade.
    void timing(float delay, const std::optional<CubicBezier>& curve, const Path& path) {
        non_negative(delay, path + "/delay");
        if (!curve) return;
        const auto at = path + "/curve";
        const auto unit = [&](float value, const Path& where) {
            if (finite(value, where) && (value < 0 || value > 1))
                error("out_of_range", where, "Keep a curve's x1 and x2 within 0 to 1.");
        };
        unit(curve->x1, at + "/x1");
        finite(curve->y1, at + "/y1");
        unit(curve->x2, at + "/x2");
        finite(curve->y2, at + "/y2");
    }
    void non_negative(float value, const Path& path) {
        if (finite(value, path) && value < 0) error("out_of_range", path, "Expected a value >= 0.");
    }
    void positive(float value, const Path& path) {
        if (finite(value, path) && value <= 0) error("out_of_range", path, "Expected a value > 0.");
    }
    void point(const Point& value, const Path& path) {
        finite(value.x, path + "/x");
        finite(value.y, path + "/y");
    }
    void size(const Size& value, const Path& path) {
        non_negative(value.width, path + "/width");
        non_negative(value.height, path + "/height");
    }
    void rect(const Rect& value, const Path& path) {
        point(value.origin, path + "/origin");
        size(value.size, path + "/size");
    }
    void edges(const Edges& value, const Path& path) {
        non_negative(value.top, path + "/top");
        non_negative(value.right, path + "/right");
        non_negative(value.bottom, path + "/bottom");
        non_negative(value.left, path + "/left");
    }
    void color(const Color& value, const Path& path) {
        range(value.r, path + "/r", 0, 1, "a component in [0, 1]");
        range(value.g, path + "/g", 0, 1, "a component in [0, 1]");
        range(value.b, path + "/b", 0, 1, "a component in [0, 1]");
        range(value.a, path + "/a", 0, 1, "a component in [0, 1]");
    }
    void color_matrix(const ColorMatrix& value, const Path& path) {
        for (std::size_t i = 0; i < value.values.size(); ++i)
            range(value.values[i], path.at("/", i), -max_color_matrix_value, max_color_matrix_value,
                  "a value in [-16, 16]");
    }
    void gradient(const Gradient& value, const Path& path) {
        std::visit([&](const auto& fill) { gradient_fill(fill, path); }, value);
    }
    void shadow(const BoxShadow& value, const Path& path) {
        point(value.offset, path + "/offset");
        non_negative(value.softness, path + "/softness");
        color(value.color, path + "/color");
        shadow_blur(value.softness, value.blur, value.spread, path);
    }
    // Gaussian blur and spread of a shadow; blur excludes the distance-based softness.
    void shadow_blur(float softness, float blur, float spread, const Path& path) {
        non_negative(blur, path + "/blur");
        finite(spread, path + "/spread");
        if (softness > 0 && blur > 0)
            error("unsupported_combination", path + "/blur", "Use softness or blur for a shadow, not both.");
    }
    void stroke(float width, float dash, float gap, float offset, const Path& path) {
        non_negative(width, path + "/width");
        non_negative(dash, path + "/dash_length");
        non_negative(gap, path + "/gap_length");
        finite(offset, path + "/dash_offset");
        if (dash == 0 && gap > 0)
            error("invalid_dash", path + "/dash_length", "Use a positive dash length when a gap is present.");
    }
    void outline(const Outline& value, const Path& path) {
        stroke(value.width, value.dash_length, value.gap_length, value.dash_offset, path);
        non_negative(value.offset, path + "/offset");
        color(value.color, path + "/color");
        if (value.gradient) gradient(*value.gradient, path + "/gradient");
    }
    void vector_path(const VectorPath& value, const Path& path) {
        std::size_t expected = 0;
        bool structured = value.verbs.empty() || value.verbs.front() == PathVerb::move;
        for (const auto verb : value.verbs) {
            if (static_cast<unsigned>(verb) > static_cast<unsigned>(PathVerb::close)) structured = false;
            expected += verb_points(verb);
        }
        if (!structured || expected != value.points.size())
            error("invalid_path", path + "/verbs",
                  "Start with move and supply exactly the points the verbs consume (move/line 1, quadratic 2, "
                  "cubic 3, close 0).");
        if (value.points.size() > max_vector_path_points)
            error("path_limit", path + "/points", "Use at most 65536 path points.");
        const auto points = path + "/points/";
        for (std::size_t i = 0; i < value.points.size(); ++i)
            if (!std::isfinite(value.points[i].x) || !std::isfinite(value.points[i].y)) {
                point(value.points[i], points.at("", i));
                break;
            }
    }
    void path_gradient(const PathGradient& value, const Path& path) {
        point(value.start, path + "/start");
        point(value.end, path + "/end");
        if (value.start == value.end) error("degenerate_gradient", path + "/end", "Use distinct gradient endpoints.");
        if (value.stops.size() < 2) error("invalid_gradient_stops", path + "/stops", "Supply at least two stops.");
        gradient_stops(value.stops, path);
    }
    void path_fill(const PathFill& value, const Path& path) {
        color(value.color, path + "/color");
        if (value.gradient) path_gradient(*value.gradient, path + "/gradient");
        enumeration(value.rule, FillRule::even_odd, path + "/rule");
    }
    void path_stroke(const PathStroke& value, const Path& path) {
        color(value.color, path + "/color");
        if (value.gradient) path_gradient(*value.gradient, path + "/gradient");
        non_negative(value.width, path + "/width");
        enumeration(value.cap, StrokeCap::square, path + "/cap");
        enumeration(value.join, StrokeJoin::bevel, path + "/join");
        if (finite(value.miter_limit, path + "/miter_limit") && value.miter_limit < 1)
            error("out_of_range", path + "/miter_limit", "Expected a miter limit >= 1.");
    }
    void procedural(const ProceduralFill& value, const Path& path, bool draw_command = false) {
        shader_request(value, path, "procedural", draw_command);
        range(value.opacity, path + "/opacity", 0, 1, "an opacity in [0, 1]");
    }
    void custom_shape(const CustomShape& value, const Path& path, bool draw_command = false) {
        shader_request(value, path, "shape", draw_command);
        if (value.stroke) {
            const auto at = path + "/stroke";
            non_negative(value.stroke->width, at + "/width");
            color(value.stroke->color, at + "/color");
        }
        if (value.glow) {
            const auto at = path + "/glow";
            non_negative(value.glow->radius, at + "/radius");
            color(value.glow->color, at + "/color");
        }
    }
    void layer_effect(const LayerEffect& value, const Path& path, bool draw_command = false) {
        shader_request(value, path, "effect", draw_command);
        range(value.reach, path + "/reach", 0, max_layer_effect_reach, "a reach in [0, 256]");
    }

private:
    // Shared by procedural fills, custom shapes and layer effects: identity, typed parameters and host-time fields.
    // `kind` names the request in messages and prefixes the parameter-limit code.
    template<class Request>
    void shader_request(const Request& request, const Path& path, std::string_view kind, bool draw_command) {
        const auto& shader = request.shader;
        if (shader.empty() || shader.size() > max_procedural_shader_bytes ||
            std::any_of(shader.begin(), shader.end(), [](unsigned char c) { return c <= 0x20 || c >= 0x7f; }))
            error("invalid_identifier", path + "/shader",
                  "Use 1-128 printable ASCII bytes without spaces for a " + std::string(kind) + " shader identity.");
        const auto& parameters = request.parameters;
        const auto& named = request.named_parameters;
        if (named && !parameters.empty())
            error("conflicting_parameters", path + "/parameters", "Supply shader parameters by slot or by name.");
        if (parameters.size() > max_procedural_parameters || (named && named->size() > max_procedural_parameters))
            error(std::string(kind) + "_parameter_limit", path + "/parameters",
                  "Use at most 16 " + std::string(kind) + " parameters.");
        const auto parameter = [&](const ProceduralValue& value, const Path& at) {
            std::visit(
                [&](const auto& v) {
                    using V = std::decay_t<decltype(v)>;
                    if constexpr (std::is_same_v<V, float>)
                        finite(v, at);
                    else if constexpr (std::is_same_v<V, Point>)
                        point(v, at);
                    else if constexpr (std::is_same_v<V, Color>)
                        color(v, at);
                    else if (kind != "procedural")
                        error("unsupported_combination", at,
                              "Custom shapes and layer effects take numbers, points and colors; sample textures in a "
                              "procedural fill.");
                    else if (!v.value)
                        error("invalid_handle", at, "Use a nonzero image handle for a texture parameter.");
                },
                value);
        };
        for (std::size_t i = 0; i < parameters.size(); ++i) parameter(parameters[i], path.at("/parameters/", i));
        if (named) {
            const auto base = path + "/parameters/";
            for (const auto& [name, value] : *named) {
                if (shader_parameter_identifier(name))
                    parameter(value, base + name);
                else
                    error("invalid_identifier", base + pointer_token(name),
                          std::string(shader_parameter_identifier_hint));
            }
        }
        finite(request.time, path + "/time");
        finite(request.time_rate, path + "/time_rate");
        if (request.parameter_animation.empty()) return;
        const auto animation_path = path + "/parameter_animation";
        if (draw_command)
            error("unevaluated_animation", animation_path, "Sample shader parameter tracks before drawing.");
        else
            shader_parameter_animation(named, request.parameter_animation, animation_path, parameter);
    }

    template<class CheckValue>
    void shader_parameter_animation(const std::optional<NamedShaderParameters>& parameters,
                                    const ShaderParameterAnimation& animation, const Path& path,
                                    CheckValue check_value) {
        if (animation.size() > max_procedural_parameters) {
            error("parameter_animation_limit", path, "Use at most 16 shader parameter tracks.");
            return;
        }
        const auto base = path + "/";
        for (const auto& [name, track] : animation) {
            if (!shader_parameter_identifier(name)) {
                error("invalid_identifier", base + pointer_token(name), std::string(shader_parameter_identifier_hint));
                continue;
            }
            const auto at = base + name;
            const auto parameter = parameters ? parameters->find(name) : NamedShaderParameters::const_iterator{};
            if (!parameters || parameter == parameters->end()) {
                error("unknown_parameter", at, "Animate a parameter supplied by name in the shader request.");
                continue;
            }
            const auto kind = kind_of(parameter->second);
            if (kind == ProceduralValueKind::texture) {
                error("unsupported_combination", at, "Animate numbers, points or colors.");
                continue;
            }
            enumeration(track.easing, Easing::ease_in_out, at + "/easing");
            const auto& keys = track.keyframes;
            if (keys.size() < 2 || keys.size() > max_shader_parameter_keyframes) {
                error("keyframe_limit", at + "/keyframes", "Use between 2 and 64 keyframes per track.");
                continue;
            }
            for (std::size_t i = 0; i < keys.size(); ++i) {
                const auto key = at.at("/keyframes/", i);
                const auto& [time, value] = keys[i];
                if (finite(time, key + "/time") && (i == 0 ? time != 0 : time <= keys[i - 1].time))
                    error("keyframe_time", key + "/time", "Start at zero and use strictly increasing times.");
                if (kind_of(value) == kind)
                    check_value(value, key + "/value");
                else
                    error("parameter_kind", key + "/value", "Use the same kind as the named shader parameter.");
            }
        }
    }
    template<class T> void gradient_fill(const T& value, const Path& path) {
        if constexpr (std::is_same_v<T, LinearGradient>) {
            for (const auto& [point, name] : {std::pair{value.start, "/start"}, std::pair{value.end, "/end"}}) {
                const Path at = path + name;
                range(point.x, at + "/x", 0, 1, "a coordinate in [0, 1]");
                range(point.y, at + "/y", 0, 1, "a coordinate in [0, 1]");
            }
            if (value.start == value.end)
                error("degenerate_gradient", path + "/end", "Use distinct gradient endpoints.");
        } else {
            range(value.center.x, path + "/center/x", 0, 1, "a coordinate in [0, 1]");
            range(value.center.y, path + "/center/y", 0, 1, "a coordinate in [0, 1]");
            if constexpr (std::is_same_v<T, RadialGradient>) {
                positive(value.radius.width, path + "/radius/width");
                positive(value.radius.height, path + "/radius/height");
            } else {
                finite(value.start_angle, path + "/start_angle");
            }
        }
        color(value.start_color, path + "/start_color");
        color(value.end_color, path + "/end_color");
        if (value.stops.size() == 1)
            error("invalid_gradient_stops", path + "/stops",
                  "Supply at least two stops, or use the two-color shorthand.");
        gradient_stops(value.stops, path);
    }
    void gradient_stops(const std::vector<GradientStop>& stops, const Path& path) {
        for (std::size_t i = 0; i < stops.size(); ++i) {
            const Path at = path.at("/stops/", i);
            range(stops[i].offset, at + "/offset", 0, 1, "an offset in [0, 1]");
            color(stops[i].color, at + "/color");
            if (i && stops[i].offset < stops[i - 1].offset)
                error("invalid_gradient_stops", at + "/offset", "Keep stops in nondecreasing offset order.");
        }
    }

    std::vector<Diagnostic>& out_;
};

} // namespace kumihimo::detail
