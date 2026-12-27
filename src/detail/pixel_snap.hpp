#pragma once

#include <kumihimo/render/draw_list.hpp>
#include "stroke.hpp"
#include <algorithm>
#include <cmath>
#include <optional>

namespace kumihimo::detail {

// Paint-time snapping of the straight edges of boxes, shared by the renderers. Under an upright transform a snapped
// edge lies on the pixel boundary the pixel-center rule gives a hard edge at the same place, so boxes sharing an edge
// keep meeting. Local coordinates come back in float: samples lie at least an eighth of a pixel from a boundary,
// far beyond that rounding. Geometry outside the exact range stays continuous.

// One axis: device = local * scale + offset.
struct SnapAxis {
    double scale, offset;

    // A box with a size covers at least one pixel.
    bool edges(float& origin, float& size) const {
        if (!(size > 0)) return false;
        const double a = double(origin) * scale + offset, b = (double(origin) + size) * scale + offset;
        const double low = std::min(a, b), high = std::max(a, b);
        constexpr double exact = 1 << 20;
        if (!(low > -exact && high < exact)) return false;
        const double first = std::ceil(low - .5), last = std::max(std::ceil(high - .5), first + 1);
        if (first == low && last == high) return false;
        const double from = ((scale < 0 ? last : first) - offset) / scale;
        const float snapped_origin = float(from), snapped_size = float((last - first) / std::abs(scale));
        if (!std::isfinite(snapped_origin) || !std::isnormal(snapped_size)) return false;
        origin = snapped_origin;
        size = snapped_size;
        return true;
    }
    // A line width: whole pixels, rounded down but at least one, so every side of a box gets the same width.
    float width(float value) const {
        if (value == 0) return 0;
        const double pixels = std::abs(double(value) * scale);
        if (!(pixels < 1 << 20)) return value;
        const double whole = std::max(1.0, std::floor(pixels + 1e-3)); // 1.2 at 2.5 is three pixels.
        if (whole == pixels) return value;
        const float result = float(std::copysign(whole / scale, value));
        return std::isnormal(result) ? result : value;
    }
    // A distance between edges: whole pixels, to the nearest.
    float distance(float value) const {
        const double pixels = double(value) * scale;
        if (!(std::abs(pixels) < 1 << 20) || std::floor(pixels) == pixels) return value;
        return float(std::floor(pixels + .5) / scale);
    }
};
struct Snap {
    SnapAxis x, y;

    bool rect(Rect& value) const {
        const bool horizontal = x.edges(value.origin.x, value.size.width);
        return y.edges(value.origin.y, value.size.height) || horizontal;
    }
    Edges widths(const Edges& value) const {
        return {y.width(value.top), x.width(value.right), y.width(value.bottom), x.width(value.left)};
    }
};

template<class Transform> std::optional<Snap> snap_of(const Transform& t, double scale) {
    if (t.b != 0 || t.c != 0 || t.a == 0 || t.d == 0) return {};
    return Snap{{t.a * scale, t.tx * scale}, {t.d * scale, t.ty * scale}};
}
// The mapping of a layer mask with its own box transform.
inline Snap within(const Snap& snap, const BoxTransform& t) {
    return {{snap.x.scale * t.scale.x, snap.x.scale * t.translation.x + snap.x.offset},
            {snap.y.scale * t.scale.y, snap.y.scale * t.translation.y + snap.y.offset}};
}

// The command to rasterize in place of `command`, or nothing when its geometry stays as it is.
template<class Command, class Transform> std::optional<Command> snapped(const Command&, const Transform&, double) {
    return {};
}
template<class Transform> std::optional<DrawRect> snapped(const DrawRect& command, const Transform& t, double scale) {
    // A hard edge already follows the pixel-center rule, an ellipse has no straight edge, and coverage on a square's
    // edges is what its antialiasing asks for. A renderer that executes the command's custom shape does not snap it.
    if (!command.antialias || command.shape != FillShape::rectangle || command.corner_radius == 0) return {};
    const auto snap = snap_of(t, scale);
    if (!snap) return {};
    auto rect = command.rect;
    const bool moved = snap->rect(rect);
    if (!moved && !command.border) return {};
    std::optional<DrawRect> result = command;
    result->rect = rect;
    if (result->border) result->border->widths = snap->widths(result->border->widths);
    return result;
}
template<class Transform>
std::optional<DrawBorder> snapped(const DrawBorder& command, const Transform& t, double scale) {
    const auto snap = snap_of(t, scale);
    if (!snap) return {};
    auto result = command;
    snap->rect(result.rect);
    result.widths = snap->widths(result.widths);
    return result;
}
template<class Transform>
std::optional<DrawShadow> snapped(const DrawShadow& command, const Transform& t, double scale) {
    const bool hard = command.softness == 0 && command.blur == 0;
    if (!command.antialias || (!hard && !command.inset)) return {}; // A soft outer shadow has no edge.
    const auto snap = snap_of(t, scale);
    if (!snap) return {};
    auto result = command;
    snap->rect(result.rect);
    if (result.border) result.border->widths = snap->widths(result.border->widths);
    if (hard) {
        result.spread = snap->x.width(result.spread);
        result.offset = {snap->x.distance(result.offset.x), snap->y.distance(result.offset.y)};
    }
    return result;
}
// An outline follows the box it surrounds, at a whole distance and width. Scaled differently along each axis, one
// width cannot be whole on both, so the outline stays continuous.
template<class Transform>
std::optional<DrawStroke> snapped(const DrawStroke& command, const Transform& t, double scale) {
    if (!command.around || command.width == 0) return {};
    const auto snap = snap_of(t, scale);
    if (!snap || std::abs(snap->x.scale) != std::abs(snap->y.scale)) return {};
    auto around = *command.around;
    snap->rect(around.box);
    around.offset = SnapAxis{std::abs(snap->x.scale), 0}.distance(around.offset); // Alike when mirrored.
    const float width = snap->x.width(command.width);
    const double expansion = double(around.offset) + width;
    const auto rect = expanded_stroke_bounds(around.box, expansion, expansion);
    if (!rect) return {};
    auto result = command;
    result.rect = *rect;
    result.width = width;
    if (around.corner_radius > 0)
        result.corner_radius =
            float(std::min(double(around.corner_radius), std::min(around.box.size.width, around.box.size.height) * .5) +
                  expansion);
    result.around = around;
    return result;
}
template<class Transform> std::optional<PushLayer> snapped(const PushLayer& command, const Transform& t, double scale) {
    if (!command.clip && !command.backdrop_blur) return {};
    const auto snap = snap_of(t, scale);
    if (!snap) return {};
    auto result = command;
    if (auto& clip = result.clip; clip && clip->shape == FillShape::rectangle)
        within(*snap, clip->transform).rect(clip->rect);
    if (auto& blur = result.backdrop_blur) within(*snap, blur->transform).rect(blur->rect);
    return result;
}

// Coverage of a fill that a border of opacity `alpha` will be painted over, from the shares of the pixel inside the
// box (`box`) and inside the border (`ring`). Source-over of the border's ring * alpha then leaves what lies behind
// the box exactly its uncovered share, so the fill neither shows outside the border nor thins it.
inline double coverage_beneath(double box, double ring, double alpha) {
    if (box >= 1) return 1;
    return std::max(0.0, (box - ring * alpha) / (1 - ring * alpha));
}

} // namespace kumihimo::detail
