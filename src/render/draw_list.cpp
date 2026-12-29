#include <kumihimo/render/draw_list.hpp>
#include <kumihimo/render/renderer.hpp>
#include <kumihimo/style/resolved_style.hpp>
#include "../detail/box_transform.hpp"
#include "../detail/checks.hpp"
#include "../detail/paint_pass.hpp"
#include "../detail/shadow.hpp"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <type_traits>
#include <utility>

namespace kumihimo {

namespace {

bool moving(const DrawCommand& command) {
    if (const auto* layer = std::get_if<PushLayer>(&command))
        return layer->effect && layer->opacity > 0 &&
               (layer->effect->parameter_animation_active || layer->effect->request.time_rate != 0);
    const auto* rect = std::get_if<DrawRect>(&command);
    return rect && (rect->parameter_animation_active || (rect->procedural && rect->procedural->time_rate != 0) ||
                    (rect->custom_shape && rect->custom_shape->time_rate != 0));
}

// Axis-aligned bounds in root coordinates, in double precision so large or transformed lists stay conservative.
struct Bounds {
    double left = 0, top = 0, right = 0, bottom = 0;
    bool empty() const { return !(left < right && top < bottom); }
    Bounds meet(const Bounds& other) const {
        return {std::max(left, other.left), std::max(top, other.top), std::min(right, other.right),
                std::min(bottom, other.bottom)};
    }
    Bounds grown(double by) const { return {left - by, top - by, right + by, bottom + by}; }
};

Bounds map(const Affine2D& m, const Bounds& r) {
    const double x0 = r.left, y0 = r.top, x1 = r.right, y1 = r.bottom;
    Bounds out{std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(),
               -std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
    const std::pair<double, double> corners[]{{x0, y0}, {x1, y0}, {x0, y1}, {x1, y1}};
    for (const auto& [x, y] : corners) {
        const double px = m.a * x + m.c * y + m.tx, py = m.b * x + m.d * y + m.ty;
        out = {std::min(out.left, px), std::min(out.top, py), std::max(out.right, px), std::max(out.bottom, py)};
    }
    return out;
}

Bounds map(const Affine2D& m, const Rect& r) {
    return map(m,
               Bounds{r.origin.x, r.origin.y, double(r.origin.x) + r.size.width, double(r.origin.y) + r.size.height});
}

// current * next: `next` applies first.
Affine2D compose(const Affine2D& m, const Affine2D& n) {
    return {m.a * n.a + m.c * n.b, m.b * n.a + m.d * n.b,          m.a * n.c + m.c * n.d,
            m.b * n.c + m.d * n.d, m.a * n.tx + m.c * n.ty + m.tx, m.b * n.tx + m.d * n.ty + m.ty};
}

} // namespace

bool time_dependent(const UiDrawList& list) { return std::any_of(list.commands.begin(), list.commands.end(), moving); }

bool time_dependent(const UiDrawList& list, Rect visible) {
    const Bounds view{visible.origin.x, visible.origin.y, double(visible.origin.x) + visible.size.width,
                      double(visible.origin.y) + visible.size.height};
    if (view.empty()) return false;
    constexpr double unbounded = std::numeric_limits<double>::infinity();
    struct State {
        Affine2D transform;
        Bounds clip{-unbounded, -unbounded, unbounded, unbounded};
        bool transparent = false; // Inside a layer whose accumulated opacity is zero.
        double spread = 0;        // How far the blurs of the open layers carry a pixel, and where the outermost ends.
        Bounds reach{-unbounded, -unbounded, unbounded, unbounded};
        // The region of the outermost open effect, which any motion inside it can change throughout, as it shows
        // through the blurs of the layers around it.
        std::optional<Bounds> region;
    };
    enum class Kind : std::uint8_t { clip, transform, layer };
    std::vector<std::pair<Kind, State>> stack; // Each entry holds the state its push replaced.
    State state;
    bool hidden_motion = false; // A drawn moving command outside `visible` that a later backdrop blur may sample.
    // Where drawing within `bounds`, already clipped, shows through the open layers.
    const auto shown = [&](Bounds bounds) {
        if (bounds.empty()) return bounds;
        if (state.region) return *state.region;
        return state.spread > 0 ? bounds.grown(state.spread).meet(state.reach) : bounds;
    };
    for (const auto& command : list.commands) {
        if (const auto* clip = std::get_if<PushClip>(&command)) {
            stack.emplace_back(Kind::clip, state);
            state.clip = state.clip.meet(map(state.transform, clip->rect));
        } else if (const auto* transform = std::get_if<PushTransform>(&command)) {
            stack.emplace_back(Kind::transform, state);
            state.transform = compose(state.transform, transform->transform);
        } else if (const auto* layer = std::get_if<PushLayer>(&command)) {
            stack.emplace_back(Kind::layer, state);
            if (layer->backdrop_blur && layer->backdrop_blur->radius > 0 && hidden_motion && !state.transparent) {
                const auto& blur = *layer->backdrop_blur;
                if (!map(state.transform, blur.transform.map(blur.rect)).meet(state.clip).meet(view).empty())
                    return true;
            }
            state.transparent = state.transparent || !(layer->opacity > 0);
            if (const auto& effect = layer->effect; effect && !state.transparent) {
                const auto& r = effect->rect;
                const auto box = Bounds{r.origin.x, r.origin.y, double(r.origin.x) + r.size.width,
                                        double(r.origin.y) + r.size.height}
                                     .grown(effect->request.reach);
                const auto region =
                    shown(map(compose(state.transform, effect->transform), box).grown(1).meet(state.clip));
                if (moving(command) && !region.empty()) {
                    if (!region.meet(view).empty()) return true;
                    hidden_motion = true;
                }
                state.region = region;
            }
            if (layer->blur > 0) {
                if (state.spread == 0) state.reach = state.clip;
                state.spread += double(layer->blur) + 1; // A device pixel of rounding.
            }
            // A clipped layer shows nothing outside its clip's bounds; what it paints there can still blur into them.
            if (const auto& mask = layer->clip) {
                auto& limit = state.spread > 0 || state.region ? state.reach : state.clip;
                limit = limit.meet(map(state.transform, mask->transform.map(mask->rect)));
            }
        } else if (std::holds_alternative<PopClip>(command) || std::holds_alternative<PopTransform>(command) ||
                   std::holds_alternative<PopLayer>(command)) {
            const auto kind = std::holds_alternative<PopClip>(command)        ? Kind::clip
                              : std::holds_alternative<PopTransform>(command) ? Kind::transform
                                                                              : Kind::layer;
            if (!stack.empty() && stack.back().first == kind) {
                state = stack.back().second;
                stack.pop_back();
            }
        } else if (!state.transparent && moving(command)) {
            const auto& rect = std::get<DrawRect>(command);
            // Shape effects extend past the box in local units; antialiased coverage adds a root-unit fringe.
            double effect = 0;
            if (const auto& shape = rect.custom_shape) {
                if (shape->stroke) effect = std::max(effect, double(shape->stroke->width) / 2);
                if (shape->glow) effect = std::max(effect, double(shape->glow->radius));
            }
            const auto local =
                Bounds{rect.rect.origin.x, rect.rect.origin.y, double(rect.rect.origin.x) + rect.rect.size.width,
                       double(rect.rect.origin.y) + rect.rect.size.height}
                    .grown(effect);
            const auto bounds = shown(map(state.transform, local).grown(1).meet(state.clip));
            if (bounds.empty()) continue;
            if (!bounds.meet(view).empty()) return true;
            hidden_motion = true;
        }
    }
    return false;
}

namespace {
// Layer clips and backdrop blurs take translation and scale; paint has already applied a style's origin.
bool mask_transform(const BoxTransform& t) { return t.rotation == 0 && t.skew == 0 && t.origin == Point{}; }
constexpr const char* mask_message = "Give a layer clip or backdrop blur translation and scale only.";
} // namespace

std::vector<Diagnostic> validate(const UiDrawList& list) { return detail::validate_commands(list.commands); }

std::vector<Diagnostic> detail::validate_commands(std::span<const DrawCommand> commands) {
    std::vector<Diagnostic> errors;
    detail::Checker check(errors);
    enum class Kind : std::uint8_t { clip, transform, layer };
    struct Entry {
        Kind kind;
        bool axis_aligned; // No rotation/skew in the composed transform.
    };
    std::vector<Entry> stack;
    std::size_t layers = 0;
    std::size_t border_boxes = 0;              // Open ones.
    std::vector<std::size_t> layer_borders{0}; // Those open where each layer around the command started.
    auto axis_aligned = [&] { return stack.empty() || stack.back().axis_aligned; };
    auto push = [&](Entry entry, const detail::Path& path) {
        stack.push_back(entry);
        if (stack.size() == max_draw_stack_depth + 1)
            check.error("stack_limit", path, "Clip/transform/layer nesting exceeds the limit (64).");
    };
    auto pop = [&](Kind kind, const detail::Path& path) {
        if (stack.empty() || stack.back().kind != kind) {
            check.error("unbalanced_stack", path,
                        kind == Kind::clip        ? "PopClip must close the innermost PushClip."
                        : kind == Kind::transform ? "PopTransform must close the innermost PushTransform."
                                                  : "PopLayer must close the innermost PushLayer.");
        } else {
            if (kind == Kind::layer) {
                --layers;
                if (border_boxes != layer_borders.back())
                    check.error("unbalanced_stack", path, "Pop every border box pushed inside a layer before it.");
                border_boxes = layer_borders.back();
                layer_borders.pop_back();
            }
            stack.pop_back();
        }
    };
    const auto border_over = [&](const std::optional<BorderOver>& border, const detail::Path& path) {
        if (!border) return;
        check.edges(border->widths, path + "/border/widths");
        check.range(border->alpha, path + "/border/alpha", 0, 1, "an alpha in [0, 1]");
        if (border->gradient) check.gradient(*border->gradient, path + "/border/gradient");
    };
    const auto transform = [&](const Affine2D& t, const detail::Path& path) {
        const std::pair<float, const char*> values[] = {{t.a, "/a"}, {t.b, "/b"},   {t.c, "/c"},
                                                        {t.d, "/d"}, {t.tx, "/tx"}, {t.ty, "/ty"}};
        bool finite = true;
        for (const auto& [value, name] : values) finite = check.finite(value, path + name) && finite;
        if (finite && double(t.a) * t.d - double(t.b) * t.c == 0)
            check.error("singular_transform", path, "Use an invertible transform.");
    };
    const detail::Path root = "";
    for (std::size_t i = 0; i < commands.size(); ++i) {
        const auto path = root.at("/commands/", i);
        std::visit(
            [&](const auto& command) {
                using T = std::decay_t<decltype(command)>;
                if constexpr (std::is_same_v<T, DrawRect> || std::is_same_v<T, DrawBorder> ||
                              std::is_same_v<T, DrawShadow> || std::is_same_v<T, DrawStroke>) {
                    check.rect(command.rect, path + "/rect");
                    check.color(command.color, path + "/color");
                    check.non_negative(command.corner_radius, path + "/corner_radius");
                    if constexpr (std::is_same_v<T, DrawRect>) {
                        check.enumeration(command.shape, FillShape::ellipse, path + "/shape");
                        border_over(command.border, path);
                        if (command.gradient) check.gradient(*command.gradient, path + "/gradient");
                        if (command.procedural) check.procedural(*command.procedural, path + "/procedural", true);
                        if (command.custom_shape)
                            check.custom_shape(*command.custom_shape, path + "/custom_shape", true);
                    }
                    if constexpr (std::is_same_v<T, DrawBorder>) {
                        check.edges(command.widths, path + "/widths");
                        if (command.gradient) check.gradient(*command.gradient, path + "/gradient");
                    }
                    if constexpr (std::is_same_v<T, DrawStroke>) {
                        check.stroke(command.width, command.dash_length, command.gap_length, command.dash_offset, path);
                        if (command.gradient) check.gradient(*command.gradient, path + "/gradient");
                        if (const auto& around = command.around) {
                            check.rect(around->box, path + "/around/box");
                            check.non_negative(around->corner_radius, path + "/around/corner_radius");
                            check.non_negative(around->offset, path + "/around/offset");
                        }
                    }
                    if constexpr (std::is_same_v<T, DrawShadow>) {
                        check.non_negative(command.softness, path + "/softness");
                        border_over(command.border, path);
                        check.shadow_blur(command.softness, command.blur, command.spread, path);
                        check.point(command.offset, path + "/offset");
                        if (!command.inset && command.offset != Point{})
                            check.error("out_of_range", path + "/offset",
                                        "Outer shadows use an already offset caster rectangle; offset must be zero.");
                        if (std::isfinite(command.softness) && command.softness >= 0 && std::isfinite(command.blur) &&
                            command.blur >= 0 && std::isfinite(command.spread) &&
                            std::isfinite(command.rect.origin.x) && std::isfinite(command.rect.origin.y) &&
                            std::isfinite(command.rect.size.width) && std::isfinite(command.rect.size.height) &&
                            !detail::shadow_bounds(command.rect, command.softness, command.inset, command.blur,
                                                   command.spread))
                            check.error("geometry_overflow", path + "/rect",
                                        "Expanded shadow bounds must fit finite float coordinates.");
                    }
                } else if constexpr (std::is_same_v<T, DrawImage>) {
                    check.rect(command.rect, path + "/rect");
                    if (command.image.value == 0)
                        check.error("invalid_handle", path + "/image",
                                    "Use an image handle issued by the host resource system.");
                    check.rect(command.source, path + "/source");
                    check.color(command.tint, path + "/tint");
                    check.size(command.texels, path + "/texels");
                } else if constexpr (std::is_same_v<T, DrawGlyphRun>) {
                    check.point(command.origin, path + "/origin");
                    check.positive(command.run.size, path + "/run/size");
                    for (std::size_t g = 0; g < command.run.glyphs.size(); ++g) {
                        const auto glyph = path.at("/run/glyphs/", g);
                        check.point(command.run.glyphs[g].position, glyph + "/position");
                    }
                    check.color(command.color, path + "/color");
                } else if constexpr (std::is_same_v<T, DrawPath>) {
                    check.vector_path(command.path, path + "/path");
                    if (command.fill) check.path_fill(*command.fill, path + "/fill");
                    if (command.stroke) check.path_stroke(*command.stroke, path + "/stroke");
                } else if constexpr (std::is_same_v<T, PushClip>) {
                    check.rect(command.rect, path + "/rect");
                    if (!axis_aligned())
                        check.error("unsupported_clip", path,
                                    "Clipping under a rotated or skewed transform is not supported.");
                    push({Kind::clip, axis_aligned()}, path);
                } else if constexpr (std::is_same_v<T, PushTransform>) {
                    const auto& t = command.transform;
                    transform(t, path + "/transform");
                    push({Kind::transform, axis_aligned() && t.b == 0 && t.c == 0}, path);
                } else if constexpr (std::is_same_v<T, PushLayer>) {
                    check.range(command.opacity, path + "/opacity", 0, 1, "an opacity in [0, 1]");
                    if (command.backdrop_blur) {
                        const auto& blur = *command.backdrop_blur;
                        const auto at = path + "/backdrop_blur";
                        check.rect(blur.rect, at + "/rect");
                        check.range(blur.radius, at + "/radius", 0, max_backdrop_blur_radius, "a radius in [0, 64]");
                        check.non_negative(blur.corner_radius, at + "/corner_radius");
                        if (!mask_transform(blur.transform))
                            check.error("unsupported_transform", at + "/transform", mask_message);
                        check.point(blur.transform.translation, at + "/transform/translation");
                        if (!detail::safe_scale(blur.transform.scale.x) || !detail::safe_scale(blur.transform.scale.y))
                            check.error("invalid_transform_scale", at + "/transform/scale",
                                        "Use finite positive scales with representable reciprocals.");
                    }
                    if (command.clip) {
                        const auto& clip = *command.clip;
                        const auto at = path + "/clip";
                        if (command.backdrop_blur)
                            check.error("unsupported_combination", at,
                                        "Clip a layer or blur its backdrop, not both; nest a second layer.");
                        check.rect(clip.rect, at + "/rect");
                        check.non_negative(clip.corner_radius, at + "/corner_radius");
                        check.enumeration(clip.shape, FillShape::ellipse, at + "/shape");
                        if (!mask_transform(clip.transform))
                            check.error("unsupported_transform", at + "/transform", mask_message);
                        check.point(clip.transform.translation, at + "/transform/translation");
                        if (!detail::safe_scale(clip.transform.scale.x) || !detail::safe_scale(clip.transform.scale.y))
                            check.error("invalid_transform_scale", at + "/transform/scale",
                                        "Use finite positive scales with representable reciprocals.");
                    }
                    if (command.mask) {
                        const auto at = path + "/mask";
                        check.rect(command.mask->rect, at + "/rect");
                        check.gradient(command.mask->gradient, at + "/gradient");
                        transform(command.mask->transform, at + "/transform");
                    }
                    if (command.color_matrix) check.color_matrix(*command.color_matrix, path + "/color_matrix");
                    check.range(command.blur, path + "/blur", 0, max_blur_radius, "a radius in [0, 64]");
                    if (command.effect) {
                        const auto at = path + "/effect";
                        check.layer_effect(command.effect->request, at, true);
                        check.rect(command.effect->rect, at + "/rect");
                        transform(command.effect->transform, at + "/transform");
                    }
                    if (++layers == max_draw_layer_depth + 1)
                        check.error("layer_limit", path, "Layer nesting exceeds the limit (8).");
                    push({Kind::layer, axis_aligned()}, path);
                    layer_borders.push_back(border_boxes);
                } else if constexpr (std::is_same_v<T, PushBorderBox>) {
                    check.rect(command.rect, path + "/rect");
                    check.edges(command.widths, path + "/widths");
                    ++border_boxes;
                } else if constexpr (std::is_same_v<T, PopBorderBox>) {
                    if (border_boxes == layer_borders.back())
                        check.error("unbalanced_stack", path,
                                    "PopBorderBox must close a PushBorderBox of the same layer.");
                    else
                        --border_boxes;
                } else if constexpr (std::is_same_v<T, PopClip>) {
                    pop(Kind::clip, path);
                } else if constexpr (std::is_same_v<T, PopLayer>) {
                    pop(Kind::layer, path);
                } else {
                    pop(Kind::transform, path);
                }
            },
            commands[i]);
    }
    if (!stack.empty())
        check.error("unbalanced_stack", "/commands",
                    std::to_string(stack.size()) + " pushed clip/transform/layer entries are never popped.");
    else if (border_boxes)
        check.error("unbalanced_stack", "/commands",
                    std::to_string(border_boxes) + " pushed border boxes are never popped.");
    return errors;
}

std::vector<Diagnostic> validate(const FrameInfo& frame) {
    std::vector<Diagnostic> errors;
    detail::Checker check(errors);
    if (frame.frame == 0) check.error("out_of_range", "/frame", "Frame numbers start at 1 and strictly increase.");
    check.positive(frame.logical_size.width, "/logical_size/width");
    check.positive(frame.logical_size.height, "/logical_size/height");
    check.positive(frame.device_scale, "/device_scale");
    return errors;
}

} // namespace kumihimo
