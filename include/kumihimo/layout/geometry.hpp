#pragma once

#include <algorithm>
#include <cmath>

namespace kumihimo {

// Logical units: origin at the top left, +X right, +Y down. Renderers apply device scale.
struct Point {
    float x = 0;
    float y = 0;
    bool operator==(const Point&) const = default;
};

struct Size {
    float width = 0;
    float height = 0;
    bool operator==(const Size&) const = default;
};

struct Rect {
    Point origin;
    Size size;
    bool operator==(const Rect&) const = default;
};

struct Edges {
    float top = 0;
    float right = 0;
    float bottom = 0;
    float left = 0;
    bool operator==(const Edges&) const = default;
};

// x' = a*x + c*y + tx; y' = b*x + d*y + ty.
struct Affine2D {
    float a = 1;
    float b = 0;
    float c = 0;
    float d = 1;
    float tx = 0;
    float ty = 0;

    // Whether it only translates and scales by positive factors, so rectangles stay upright rectangles.
    bool upright() const noexcept { return b == 0 && c == 0 && a > 0 && d > 0; }
    Point map(Point p) const noexcept {
        return {float(double(a) * p.x + double(c) * p.y + tx), float(double(b) * p.x + double(d) * p.y + ty)};
    }
    // The smallest upright rectangle around the mapped one; the mapped one itself when upright().
    Rect bounds(Rect r) const noexcept {
        if (*this == Affine2D{}) return r;
        if (upright()) return {map(r.origin), {float(double(a) * r.size.width), float(double(d) * r.size.height)}};
        const double w = r.size.width, h = r.size.height;
        const double x =
            double(a) * r.origin.x + double(c) * r.origin.y + tx + std::min(0., a * w) + std::min(0., c * h);
        const double y =
            double(b) * r.origin.x + double(d) * r.origin.y + ty + std::min(0., b * w) + std::min(0., d * h);
        return {{float(x), float(y)},
                {float(std::abs(a * w) + std::abs(c * h)), float(std::abs(b * w) + std::abs(d * h))}};
    }
    // The point that maps to p. The transform must be invertible.
    Point unmap(Point p) const noexcept {
        if (*this == Affine2D{}) return p;
        const double x = double(p.x) - tx, y = double(p.y) - ty, area = double(a) * d - double(b) * c;
        return {float((d * x - c * y) / area), float((a * y - b * x) / area)};
    }
    bool operator==(const Affine2D&) const = default;
};

// How a style presents its box and descendants: scaled by a positive factor on each axis, skewed, rotated, then
// translated in logical units. Scale, skew and rotation keep `origin` in place. LayoutBox::transform holds the mapping
// composed from these. A draw list's layer clips and backdrop blurs take translation and scale only.
struct BoxTransform {
    Point translation;
    Point scale{1, 1};
    float rotation = 0; // Degrees clockwise. Any finite value, so 0 to 360 eases through a whole turn.
    float skew = 0;     // Degrees within max_box_skew that lean vertical edges, as CSS skewX() does.
    Point origin;       // As fractions of the border box from its top left corner; {.5f, .5f} is its center.

    // Translation and scale alone, about the coordinate origin, as layer clips and backdrop blurs apply them.
    Point map(Point p) const noexcept {
        return {float(double(scale.x) * p.x + translation.x), float(double(scale.y) * p.y + translation.y)};
    }
    Rect map(Rect r) const noexcept {
        if (*this == BoxTransform{}) return r;
        return {map(r.origin), {float(double(scale.x) * r.size.width), float(double(scale.y) * r.size.height)}};
    }
    bool operator==(const BoxTransform&) const = default;
};
inline constexpr float max_box_skew = 89;

// Whether content passes the room it has by more than rounding. A box sized to its content adds its insets, margins and
// gaps and takes them away again, which can leave the content less room than it asked for; a line breaks only past that.
inline constexpr float rounding_allowance = 1.0f / 64;
constexpr bool exceeds(float content, float room) noexcept { return content - room > rounding_allowance; }

// Moves each side inward; an overconstrained axis keeps its origin offset and clamps size to zero.
constexpr Rect inset(const Rect& rect, const Edges& edges) noexcept {
    return {{rect.origin.x + edges.left, rect.origin.y + edges.top},
            {std::max(0.0f, rect.size.width - edges.left - edges.right),
             std::max(0.0f, rect.size.height - edges.top - edges.bottom)}};
}

// Overlap of two rectangles. Disjoint axes keep the larger origin and clamp size to zero.
constexpr Rect intersect(const Rect& a, const Rect& b) noexcept {
    const Point origin{std::max(a.origin.x, b.origin.x), std::max(a.origin.y, b.origin.y)};
    return {origin,
            {std::max(0.0f, std::min(a.origin.x + a.size.width, b.origin.x + b.size.width) - origin.x),
             std::max(0.0f, std::min(a.origin.y + a.size.height, b.origin.y + b.size.height) - origin.y)}};
}

} // namespace kumihimo
