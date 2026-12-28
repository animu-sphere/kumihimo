#pragma once

#include <kumihimo/layout/geometry.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>

// The share of a device pixel that straight edges and rounded boxes cover, without samples. The shader functions of
// the same names in primitive_common.slang evaluate the same formulas.
namespace kumihimo::detail {

// How a local coordinate changes with one device pixel to the right (`x`) and down (`y`).
struct PixelStep {
    double x = 0, y = 0;
};
struct PixelSteps {
    PixelStep x, y; // Of the local x and of the local y.
};

// The share of a pixel on the negative side of a straight edge: `distance` is the pixel center's to the edge, and
// `step` its change per pixel, in the same units. Exact: the area on one side of a line that divides the pixel's square.
inline double edge_share(double distance, PixelStep step) {
    const double a = std::max(std::abs(step.x), std::abs(step.y)), b = std::min(std::abs(step.x), std::abs(step.y));
    const double away = std::abs(distance);
    double beyond = 0; // The share on the side away from the center.
    if (away <= (a - b) / 2)
        beyond = .5 - away / a;
    else if (const double corner = (a + b) / 2 - away; corner > 0)
        beyond = corner * corner / (2 * a * b);
    return distance < 0 ? 1 - beyond : beyond;
}

// The share of a pixel, whose center is at (x, y), inside the rounded box [0, w) x [0, h). Exact for upright boxes
// with square corners. A turned corner multiplies the shares of its two edges, and an arc counts as its tangent at
// the point nearest the pixel, blended in while its radius is under a pixel.
inline double box_share(double x, double y, double w, double h, double radius, const PixelSteps& steps) {
    if (!(w > 0 && h > 0)) return 0;
    const auto between = [](double p, double size, PixelStep step) {
        return std::max(0.0, edge_share(-p, step) + edge_share(p - size, step) - 1);
    };
    const double share = between(x, w, steps.x) * between(y, h, steps.y);
    const double r = std::min(radius, std::min(w, h) * .5);
    const double qx = std::abs(x - w * .5) - (w * .5 - r), qy = std::abs(y - h * .5) - (h * .5 - r);
    if (!(share > 0 && r > 0 && qx > 0 && qy > 0)) return share;
    const double length = std::hypot(qx, qy);
    const double nx = std::copysign(qx / length, x - w * .5), ny = std::copysign(qy / length, y - h * .5);
    const PixelStep step{nx * steps.x.x + ny * steps.y.x, nx * steps.x.y + ny * steps.y.y};
    const double arc = std::min(share, edge_share(length - r, step));
    return share + (arc - share) * std::min(1.0, r / std::hypot(step.x, step.y));
}

// The share of a pixel beyond a ray from a gradient's center, seen from the pixel's own center, which lies at (dx, dy)
// from the gradient's: the pixel's part past the ray's line times its part ahead of the center. `turn` is the ray's
// direction in turns clockwise from up. Exact away from the center, and there for upright pixels and upright rays.
inline double ray_share(double dx, double dy, double turn, const PixelSteps& steps) {
    const double angle = turn * 2 * std::numbers::pi, ux = std::sin(angle), uy = -std::cos(angle);
    const auto along = [&](double x, double y) {
        return PixelStep{x * steps.x.x + y * steps.y.x, x * steps.x.y + y * steps.y.y};
    };
    return edge_share(std::abs(dy * ux - dx * uy), along(-uy, ux)) * edge_share(-(dx * ux + dy * uy), along(ux, uy));
}

// The share of a pixel inside the box and outside the hole a border of these widths leaves; one that fills the box
// leaves none.
inline double border_share(double x, double y, double w, double h, double radius, const Edges& widths,
                           const PixelSteps& steps) {
    const double box = box_share(x, y, w, h, radius, steps);
    if (box == 0) return 0;
    const double inner = radius - std::max({widths.top, widths.right, widths.bottom, widths.left});
    return std::max(0.0, box - box_share(x - widths.left, y - widths.top, w - widths.left - widths.right,
                                         h - widths.top - widths.bottom, std::max(0.0, inner), steps));
}

} // namespace kumihimo::detail
