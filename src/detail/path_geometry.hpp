#pragma once

#include <kumihimo/style/vector_path.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

// Backend-neutral geometry of DrawPath: curve flattening, stroke outlines and 4x4 sample coverage. Backends share it
// so that fill rules, joins, caps and flattening tolerance mean the same thing everywhere.
namespace kumihimo::detail {

struct PathPoint {
    double x = 0, y = 0;
};
struct PathVertex {
    double x = 0, y = 0;
    bool corner = false; // Ends a verb: strokes join here with the requested join; curve interiors join round.
};
struct PathContour {
    std::vector<PathVertex> points;
    bool closed = false;
};
using PathPolygon = std::vector<PathPoint>;

// The linear part's largest singular value, for converting device tolerance to path units.
double max_scale(double a, double b, double c, double d);

// Largest distance in device pixels between a curve or round join and the lines that replace it.
inline constexpr double path_tolerance = 1.0 / 32;

// Segments one path may flatten to before a backend rejects it with `path_limit`.
inline constexpr std::size_t max_flattened_path_segments = std::size_t(1) << 20;

// Flattens each subpath; curves are split uniformly into ceil(sqrt(k * M / tolerance)) lines, k being 1/4 for
// quadratics and 3/4 for cubics and M the largest second difference of their control points (Wang's bound).
// Returns false when the segment budget is exceeded.
bool flatten_path(const VectorPath&, double tolerance, std::vector<PathContour>& out);

// Positively oriented convex pieces whose union under the nonzero rule is the stroke: one quad per segment, a
// join at each interior vertex (each closed vertex), caps at open ends and a dot or square for zero-length
// subpaths with round or square caps. Round joins and caps become arcs within `tolerance`.
std::vector<PathPolygon> stroke_polygons(const std::vector<PathContour>&, const PathStroke&, double tolerance);

// Device-space coverage of polygons under `rule`: 4x4 samples per pixel at offsets of +-1/8 and +-3/8 from its
// center. A sample at x is inside when the crossings at or left of it give a winding the rule accepts.
// `emit(x, y, covered)` receives each pixel in [x0, x1) x [y0, y1) with 1-16 covered samples, row by row.
struct PixelSpan {
    std::uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};
void rasterize_polygons(const std::vector<PathPolygon>& device, FillRule rule, PixelSpan pixels,
                        const std::function<void(std::uint32_t, std::uint32_t, unsigned)>& emit);

} // namespace kumihimo::detail
