#pragma once

#include <kumihimo/style/vector_path.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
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

struct PixelSpan {
    std::uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};
struct PathEdge {
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0; // Direction kept: y1 > y0 adds one to the winding, y1 < y0 subtracts one.
};
struct PathBounds {
    double left = INFINITY, top = INFINITY, right = -INFINITY, bottom = -INFINITY;
};

// Device vertices lie on this grid, and no edge is wider or taller than max_path_edge_extent (plus rounding to the
// grid). The coverage comparison below then needs at most 24 significant bits near any crossing, so single and
// double precision decide every sample alike, including samples exactly on an edge.
inline constexpr double path_grid = 1.0 / 64;
inline constexpr double max_path_edge_extent = 32;
// Edges a path may have after splitting before a backend rejects it with `path_limit`.
inline constexpr std::size_t max_device_path_edges = std::size_t(1) << 22;

// The edges of closed device polygons as every backend evaluates them: vertices snapped to path_grid, kept within
// `region` grown by one pixel and split into pieces of at most max_path_edge_extent at snapped points. Parts above or
// below the grown region are dropped, and parts left or right of it become vertical edges on its sides, which keeps
// every sample's winding. Appends to `out` and grows `bounds`; false when the edges would exceed
// max_device_path_edges.
bool device_edges(const std::vector<PathPolygon>& device, PixelSpan region, std::vector<PathEdge>& out,
                  PathBounds& bounds);

// Coverage of edges under `rule`: 4x4 samples per pixel at offsets of +-1/8 and +-3/8 from its center. A sample is
// inside when the crossings at or left of it on its row give a winding the rule accepts. An edge from its top
// (tx, ty) down to (bx, by) is active on rows ty <= sy < by and crosses at or left of the sample (sx, sy) when
// (sx - tx) * (by - ty) >= (bx - tx) * (sy - ty).
// `emit(x, y, covered)` receives each pixel in [x0, x1) x [y0, y1) with 1-16 covered samples, row by row.
void rasterize_edges(const std::vector<PathEdge>& device, FillRule rule, PixelSpan pixels,
                     const std::function<void(std::uint32_t, std::uint32_t, unsigned)>& emit);

// x' = a*x + c*y + tx; y' = b*x + d*y + ty, in double precision.
struct PathTransform {
    double a = 1, b = 0, c = 0, d = 1, tx = 0, ty = 0;
};
// A DrawPath's fill (every subpath implicitly closed) and stroke as device_edges.
struct DevicePath {
    std::vector<PathEdge> fill, stroke;
    PathBounds fill_bounds, stroke_bounds; // Of the edges.
};
enum class PathProblem { none, geometry_overflow, path_limit };
// Flattens within path_tolerance device pixels under `device` (the current transform times the device scale) and
// gives the device edges of the fill (when `fill`) and of the stroke (when given) inside `region`, the target's
// pixels. A path whose control points, grown by the stroke's farthest reach, leave float range reports
// geometry_overflow. One that flattens to more than max_flattened_path_segments segments, whose stroke pieces hold
// four times as many points or whose fill or stroke exceeds max_device_path_edges reports path_limit.
PathProblem prepare_device_path(const VectorPath&, bool fill, const PathStroke* stroke, const PathTransform& device,
                                PixelSpan region, DevicePath& out);

// A gradient's progress at device pixel coordinates: a * x + b * y + c, zero at the gradient's start and one at its end.
struct GradientProjection {
    double a = 0, b = 0, c = 0;
    double at(double x, double y) const { return a * x + b * y + c; }
};
// The progress of the line from `start` to `end`, whose coordinates `device` maps to pixels. Empty when that is not
// finite, such as for a transform without an inverse.
std::optional<GradientProjection> project_gradient(PathPoint start, PathPoint end, const PathTransform& device);
// Whether anything a path paints with is visible.
template<class Paint> bool paints(const Paint& paint) {
    if (!paint.gradient) return paint.color.a > 0;
    for (const auto& stop : paint.gradient->stops)
        if (stop.color.a > 0) return true;
    return false;
}
// The straight sRGB color at `progress`, before its components are decoded to linear light.
Color gradient_color(const PathGradient&, double progress);

// Tiles that let a backend evaluate coverage per pixel with only nearby edges. Each tile lists the edges that cross
// its sample rows and are not wholly left or right of it, relative to its top left pixel. Edges left of every sample
// become vertical edges on its left side, so every sample keeps its winding, and edges right of every sample are
// dropped. Pixels of `visible` outside every tile have no covered sample. A tile holds at most `max_edges` edges
// unless it is a single pixel.
struct PathTile {
    PixelSpan pixels;
    std::size_t first = 0, count = 0; // Range of the tile's edges.
};
inline constexpr std::size_t max_path_tile_edges = 32;
void tile_edges(const std::vector<PathEdge>& device, PixelSpan visible, std::size_t max_edges,
                std::vector<PathTile>& tiles, std::vector<PathEdge>& edges);
// Covered samples of the pixel at (x, y) relative to a tile, under `rule`, from the tile's edges: the evaluation a
// backend's shader performs, with the same comparison. It equals rasterize_edges' count for the pixel.
unsigned tile_coverage(const PathEdge* edges, std::size_t count, FillRule rule, std::uint32_t x, std::uint32_t y);

} // namespace kumihimo::detail
