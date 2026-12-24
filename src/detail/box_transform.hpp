#pragma once

#include <kumihimo/layout/geometry.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace kumihimo::detail {

inline bool safe_scale(float scale) {
    return scale > 0 && std::isfinite(scale) && 1.0 / scale <= std::numeric_limits<float>::max();
}

inline constexpr double radians = std::numbers::pi / 180;

// x' = a*x + c*y; y' = b*x + d*y, before it is rounded to an Affine2D.
struct Linear {
    double a = 1, b = 0, c = 0, d = 1;
};

// Scale, then skew, then rotation. Quarter turns are exact, so a whole turn is upright.
inline Linear linear(const BoxTransform& t) {
    if (t.rotation == 0 && t.skew == 0) return {t.scale.x, 0, 0, t.scale.y};
    const double turn = std::remainder(double(t.rotation), 360.), angle = turn * radians;
    double cos = std::cos(angle), sin = std::sin(angle);
    if (std::remainder(turn, 90.) == 0) cos = std::round(cos), sin = std::round(sin);
    const double lean = t.skew == 0 ? 0 : std::tan(t.skew * radians);
    return {cos * t.scale.x, sin * t.scale.x, (cos * lean - sin) * t.scale.y, (sin * lean + cos) * t.scale.y};
}

// Composes a style's transform of the box with this allocation and the mapping from the parent's allocation
// coordinates.
inline Affine2D compose_box_transform(const Affine2D& parent, const BoxTransform& local, const Rect& box) {
    if (local == BoxTransform{}) return parent;
    const auto m = linear(local);
    const double x = box.origin.x + double(local.origin.x) * box.size.width,
                 y = box.origin.y + double(local.origin.y) * box.size.height;
    const double tx = local.translation.x + (1.0 - m.a) * x - m.c * y,
                 ty = local.translation.y + (1.0 - m.d) * y - m.b * x;
    return {float(parent.a * m.a + parent.c * m.b),           float(parent.b * m.a + parent.d * m.b),
            float(parent.a * m.c + parent.c * m.d),           float(parent.b * m.c + parent.d * m.d),
            float(parent.tx + parent.a * tx + parent.c * ty), float(parent.ty + parent.b * tx + parent.d * ty)};
}

// This transform of a box of this size followed by a positive scale about the box's top left corner and a
// translation, as one transform.
inline BoxTransform follow_box_transform(const BoxTransform& local, Size box, Point scale, Point translation) {
    auto m = linear(local);
    const double px = double(local.origin.x) * box.width, py = double(local.origin.y) * box.height;
    const Point moved{float(double(scale.x) * (local.translation.x + (1.0 - m.a) * px - m.c * py) + translation.x),
                      float(double(scale.y) * (local.translation.y + (1.0 - m.d) * py - m.b * px) + translation.y)};
    if (local.rotation == 0 && local.skew == 0)
        return {moved, {float(double(scale.x) * local.scale.x), float(double(scale.y) * local.scale.y)}};
    m = {scale.x * m.a, scale.y * m.b, scale.x * m.c, scale.y * m.d};
    // Taken apart again: the first column gives the rotation and x scale, the second in the rotated frame the rest.
    const double sx = std::hypot(m.a, m.b), cos = m.a / sx, sin = m.b / sx;
    const double sy = cos * m.d - sin * m.c, lean = (cos * m.c + sin * m.d) / sy;
    return {moved,
            {float(sx), float(sy)},
            float(std::atan2(m.b, m.a) / radians),
            std::clamp(float(std::atan(lean) / radians), -max_box_skew, max_box_skew)};
}

inline bool safe_box_transform(const Affine2D& t, Rect rect) {
    constexpr double limit = std::numeric_limits<float>::max();
    if (t.upright()) {
        const auto axis = [](float scale, float offset, float start, float size) {
            const double first = double(scale) * start + offset;
            const double length = double(scale) * size;
            return safe_scale(scale) && std::abs(first) <= limit && length <= limit &&
                   std::abs(first + length) <= limit;
        };
        return axis(t.a, t.tx, rect.origin.x, rect.size.width) && axis(t.d, t.ty, rect.origin.y, rect.size.height);
    }
    const double area = double(t.a) * t.d - double(t.b) * t.c;
    for (const double value : {t.a, t.b, t.c, t.d})
        if (!(area > 0) || !(std::abs(value) / area <= limit)) return false;
    for (const double x : {double(rect.origin.x), double(rect.origin.x) + rect.size.width})
        for (const double y : {double(rect.origin.y), double(rect.origin.y) + rect.size.height})
            if (!(std::abs(t.a * x + t.c * y + t.tx) <= limit) || !(std::abs(t.b * x + t.d * y + t.ty) <= limit))
                return false;
    return true;
}

} // namespace kumihimo::detail
