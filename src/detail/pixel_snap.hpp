#pragma once

#include <kumihimo/render/draw_list.hpp>
#include "stroke.hpp"
#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <vector>

namespace kumihimo::detail {

// Paint-time snapping of the straight edges of boxes, shared by the renderers. Under an upright transform a snapped
// edge lies on the pixel boundary the pixel-center rule gives a hard edge at the same place, so boxes sharing an edge
// keep meeting. Local coordinates come back in float: samples lie at least an eighth of a pixel from a boundary,
// far beyond that rounding. Geometry outside the exact range stays continuous.

// Where the inner edges of a border lie along one device axis, and the pixel edges they are painted at.
struct InnerEdges {
    double low, high, first, last;
};
// The inner edges of the border boxes pushed around a command, outermost first; empty where one has none.
struct InnerBox {
    std::optional<InnerEdges> x, y;
};

// One axis: device = local * scale + offset.
struct SnapAxis {
    double scale, offset;
    std::span<const InnerBox> around{};
    std::optional<InnerEdges> InnerBox::* axis = nullptr;

    // The device edges and pixel edges of a box with a size. An edge on the inner edge of a border around it takes that
    // border's pixel; `joined` tells whether one did. The box covers at least one pixel.
    struct Pixels {
        double low, high, first, last;
        bool joined;
    };
    std::optional<Pixels> pixels(float origin, float size) const {
        if (!(size > 0)) return {};
        const double a = double(origin) * scale + offset, b = (double(origin) + size) * scale + offset;
        const double low = std::min(a, b), high = std::max(a, b);
        constexpr double exact = 1 << 20;
        if (!(low > -exact && high < exact)) return {};
        // Layout sums floats, so edges that meet can differ by their rounding.
        constexpr double same = 1. / 64;
        std::optional<double> first, last;
        for (auto box = around.rbegin(); box != around.rend() && !(first && last); ++box)
            if (const auto& inner = (*box).*axis) {
                if (!first && std::abs(inner->low - low) <= same) first = inner->first;
                if (!last && std::abs(inner->high - high) <= same) last = inner->last;
            }
        Pixels result{low, high, first.value_or(std::ceil(low - .5)), last.value_or(std::ceil(high - .5)),
                      first || last};
        if (result.last <= result.first) {
            if (last && !first)
                result.first = result.last - 1;
            else
                result.last = result.first + 1;
        }
        return result;
    }
    // The inner edges of a border with these widths on a box, unless the border covers the box.
    std::optional<InnerEdges> inner(float origin, float size, float before, float after) const {
        const auto box = pixels(origin, size);
        if (!box) return {};
        if (scale < 0) std::swap(before, after);
        const double unit = std::abs(scale);
        const InnerEdges result{box->low + before * unit, box->high - after * unit, box->first + whole(before * unit),
                                box->last - whole(after * unit)};
        if (!(result.low < result.high && result.first < result.last)) return {};
        return result;
    }
    bool edges(float& origin, float& size, bool only_joined = false) const {
        const auto at = pixels(origin, size);
        if (!at || (only_joined && !at->joined)) return false;
        const auto [low, high, first, last, joined] = *at;
        if (first == low && last == high) return false;
        const double from = ((scale < 0 ? last : first) - offset) / scale;
        const float snapped_origin = float(from), snapped_size = float((last - first) / std::abs(scale));
        if (!std::isfinite(snapped_origin) || !std::isnormal(snapped_size)) return false;
        origin = snapped_origin;
        size = snapped_size;
        return true;
    }
    // Draws an image over the pixels of its box at one texel for each, from the texel its source starts nearest to, when
    // the source, of an image `texels` long, holds one for each pixel or up to one more. A box of fractional size covers
    // one pixel more or less with its position, so a source sized for the most is not stretched over fewer.
    bool whole_texels(float& origin, float& size, float& source, float& source_size, double texels) const {
        const auto at = pixels(origin, size);
        if (!at || !(texels > 0) || !(scale > 0) || !(at->high - at->low >= 1)) return false;
        constexpr double rounding = 1. / 64;
        const double count = at->last - at->first, held = source_size * texels;
        if (!(held > count - 1 + rounding && held < count + 1 + rounding)) return false;
        const double start = std::min(std::ceil(source * texels - .5), texels - count);
        const float from = float((at->first - offset) / scale), length = float(count / scale);
        if (!(start >= 0) || !std::isfinite(from) || !std::isnormal(length)) return false;
        origin = from;
        size = length;
        source = float(start / texels);
        source_size = float(count / texels);
        while (double(source) + source_size > 1) source_size = std::nextafter(source_size, 0.f);
        return true;
    }
    // Device pixels of a line width: whole, rounded down but at least one, so every side of a box gets the same width.
    static double whole(double pixels) {
        if (pixels == 0 || !(pixels < 1 << 20)) return pixels;
        return std::max(1.0, std::floor(pixels + 1e-3)); // 1.2 at 2.5 is three pixels.
    }
    float width(float value) const {
        if (value == 0) return 0;
        const double pixels = std::abs(double(value) * scale);
        const double snapped = whole(pixels);
        if (snapped == pixels) return value;
        const float result = float(std::copysign(snapped / scale, value));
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

    // `only_joined` moves an axis only where the box meets a border around it.
    bool rect(Rect& value, bool only_joined = false) const {
        const bool horizontal = x.edges(value.origin.x, value.size.width, only_joined);
        return y.edges(value.origin.y, value.size.height, only_joined) || horizontal;
    }
    Edges widths(const Edges& value) const {
        return {y.width(value.top), x.width(value.right), y.width(value.bottom), x.width(value.left)};
    }
};

template<class Transform>
std::optional<Snap> snap_of(const Transform& t, double scale, std::span<const InnerBox> around) {
    if (t.b != 0 || t.c != 0 || t.a == 0 || t.d == 0) return {};
    return Snap{{t.a * scale, t.tx * scale, around, &InnerBox::x}, {t.d * scale, t.ty * scale, around, &InnerBox::y}};
}

// The border boxes open at a command. Each is placed among the ones around it, so nested borders that touch stay
// together. One that is turned joins nothing.
class BorderBoxes {
public:
    template<class Command, class Transform> void apply(const Command& command, const Transform& t, double scale) {
        if constexpr (std::is_same_v<Command, PushBorderBox>) {
            InnerBox inner;
            if (const auto snap = snap_of(t, scale, boxes_)) {
                const auto& [rect, widths] = command;
                inner.x = snap->x.inner(rect.origin.x, rect.size.width, widths.left, widths.right);
                inner.y = snap->y.inner(rect.origin.y, rect.size.height, widths.top, widths.bottom);
            }
            boxes_.push_back(inner);
        } else if constexpr (std::is_same_v<Command, PopBorderBox>) {
            boxes_.pop_back();
        }
    }
    operator std::span<const InnerBox>() const { return boxes_; }

private:
    std::vector<InnerBox> boxes_;
};
// The mapping of a layer mask with its own box transform.
inline Snap within(const Snap& snap, const BoxTransform& t) {
    return {{snap.x.scale * t.scale.x, snap.x.scale * t.translation.x + snap.x.offset, snap.x.around, snap.x.axis},
            {snap.y.scale * t.scale.y, snap.y.scale * t.translation.y + snap.y.offset, snap.y.around, snap.y.axis}};
}

// The command to rasterize in place of `command`, or nothing when its geometry stays as it is.
template<class Command, class Transform>
std::optional<Command> snapped(const Command&, const Transform&, double, std::span<const InnerBox> = {}) {
    return {};
}
template<class Transform>
std::optional<DrawRect> snapped(const DrawRect& command, const Transform& t, double scale,
                                std::span<const InnerBox> around = {}) {
    // A hard edge already follows the pixel-center rule and coverage on a square's edges is what its antialiasing asks
    // for, so these move only to meet a border. An ellipse has no straight edge. A renderer that executes the
    // command's custom shape does not snap it.
    if (command.shape != FillShape::rectangle) return {};
    const bool only_joined = !command.antialias || command.corner_radius == 0;
    if (only_joined && around.empty()) return {};
    const auto snap = snap_of(t, scale, around);
    if (!snap) return {};
    auto rect = command.rect;
    const bool moved = snap->rect(rect, only_joined);
    if (!moved && !command.border) return {};
    std::optional<DrawRect> result = command;
    result->rect = rect;
    if (result->border) result->border->widths = snap->widths(result->border->widths);
    return result;
}
template<class Transform>
std::optional<DrawBorder> snapped(const DrawBorder& command, const Transform& t, double scale,
                                  std::span<const InnerBox> around = {}) {
    const auto snap = snap_of(t, scale, around);
    if (!snap) return {};
    auto result = command;
    snap->rect(result.rect);
    result.widths = snap->widths(result.widths);
    return result;
}
template<class Transform>
std::optional<DrawShadow> snapped(const DrawShadow& command, const Transform& t, double scale,
                                  std::span<const InnerBox> around = {}) {
    const bool hard = command.softness == 0 && command.blur == 0;
    if (!hard && !command.inset) return {}; // A soft outer shadow has no edge.
    if (!command.antialias) {
        if (around.empty()) return {};
        auto result = command;
        const auto snap = snap_of(t, scale, around);
        if (!snap || !snap->rect(result.rect, true)) return {};
        return result;
    }
    const auto snap = snap_of(t, scale, around);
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
std::optional<DrawStroke> snapped(const DrawStroke& command, const Transform& t, double scale,
                                  std::span<const InnerBox> boxes = {}) {
    if (!command.around || command.width == 0) return {};
    const auto snap = snap_of(t, scale, boxes);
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
// An image's edges follow the pixel-center rule as they are, so it moves only to meet a border, which all of its source
// still covers, or to put each texel on a pixel.
template<class Transform>
std::optional<DrawImage> snapped(const DrawImage& command, const Transform& t, double scale,
                                 std::span<const InnerBox> around = {}) {
    const bool joins = command.joins_border && !around.empty();
    if (!joins && command.texels == Size{}) return {};
    const auto snap = snap_of(t, scale, command.joins_border ? around : std::span<const InnerBox>{});
    if (!snap) return {};
    auto result = command;
    auto& [origin, size] = result.rect;
    auto& source = result.source;
    const auto place = [&](const SnapAxis& axis, float& from, float& length, float& start, float& held, float texels) {
        return axis.whole_texels(from, length, start, held, texels) || (joins && axis.edges(from, length, true));
    };
    const bool x = place(snap->x, origin.x, size.width, source.origin.x, source.size.width, command.texels.width);
    const bool y = place(snap->y, origin.y, size.height, source.origin.y, source.size.height, command.texels.height);
    if (!x && !y) return {};
    return result;
}
// A clip follows the pixel-center rule once every clip around it is known, so it moves only to meet a border.
template<class Transform>
std::optional<PushClip> snapped(const PushClip& command, const Transform& t, double scale,
                                std::span<const InnerBox> around = {}) {
    if (around.empty()) return {};
    auto result = command;
    const auto snap = snap_of(t, scale, around);
    if (!snap || !snap->rect(result.rect, true)) return {};
    return result;
}
template<class Transform>
std::optional<PushLayer> snapped(const PushLayer& command, const Transform& t, double scale,
                                 std::span<const InnerBox> around = {}) {
    if (!command.clip && !command.backdrop_blur) return {};
    const auto snap = snap_of(t, scale, around);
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
