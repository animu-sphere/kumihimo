#include "../detail/path_geometry.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

namespace kumihimo::detail {

namespace {

constexpr std::size_t max_curve_segments = 512;

double second_difference(PathPoint a, PathPoint b, PathPoint c) {
    return std::hypot(a.x - 2 * b.x + c.x, a.y - 2 * b.y + c.y);
}

std::size_t curve_segments(double k, double m, double tolerance) {
    if (!(m > 0)) return 1;
    const double n = std::ceil(std::sqrt(k * m / tolerance));
    return std::clamp<std::size_t>(std::isfinite(n) ? std::size_t(std::min(n, 1e9)) : max_curve_segments, 1,
                                   max_curve_segments);
}

PathPoint point(Point p) { return {p.x, p.y}; }

double cross(PathPoint a, PathPoint b) { return a.x * b.y - a.y * b.x; }
double dot(PathPoint a, PathPoint b) { return a.x * b.x + a.y * b.y; }
PathPoint add(PathPoint a, PathPoint b, double scale = 1) { return {a.x + b.x * scale, a.y + b.y * scale}; }

// Steps of an arc of `radius` within `tolerance` of the true circle, at least one per quarter turn.
std::size_t arc_steps(double angle, double radius, double tolerance) {
    double step = std::numbers::pi / 2;
    if (radius > tolerance) step = std::min(step, 2 * std::acos(1 - tolerance / radius));
    if (!(step > 1e-3)) step = 1e-3;
    return std::max<std::size_t>(1, std::size_t(std::ceil(std::abs(angle) / step)));
}

// Appends points on the circle around `center` from angle `from` turning by `sweep`, excluding the first.
void arc(PathPolygon& out, PathPoint center, double radius, double from, double sweep, double tolerance) {
    const auto steps = arc_steps(sweep, radius, tolerance);
    for (std::size_t i = 1; i <= steps; ++i) {
        const double angle = from + sweep * double(i) / double(steps);
        out.push_back({center.x + radius * std::cos(angle), center.y + radius * std::sin(angle)});
    }
}

double signed_area(const PathPolygon& polygon) {
    double area = 0;
    for (std::size_t i = 0; i < polygon.size(); ++i) {
        const auto& a = polygon[i];
        const auto& b = polygon[(i + 1) % polygon.size()];
        area += a.x * b.y - b.x * a.y;
    }
    return area / 2;
}

void keep(std::vector<PathPolygon>& out, PathPolygon polygon) {
    if (polygon.size() < 3) return;
    const double area = signed_area(polygon);
    if (!(area != 0) || !std::isfinite(area)) return;
    if (area < 0) std::reverse(polygon.begin(), polygon.end());
    out.push_back(std::move(polygon));
}

} // namespace

double max_scale(double a, double b, double c, double d) {
    const double s = a * a + b * b + c * c + d * d, det = a * d - b * c;
    return std::sqrt(std::max(0.0, (s + std::sqrt(std::max(0.0, s * s - 4 * det * det))) / 2));
}

bool flatten_path(const VectorPath& path, double tolerance, std::vector<PathContour>& out) {
    out.clear();
    std::size_t segments = 0;
    std::size_t index = 0;
    PathPoint current{}, start{};
    bool reopen = false; // A drawing verb after close starts a new contour at the subpath start.
    const auto vertex = [&](PathPoint p, bool corner) {
        if (reopen) {
            out.push_back({{{start.x, start.y, true}}, false});
            reopen = false;
        }
        out.back().points.push_back({p.x, p.y, corner});
        ++segments;
    };
    for (const auto verb : path.verbs) {
        switch (verb) {
            case PathVerb::move:
                current = start = point(path.points[index++]);
                out.push_back({{{current.x, current.y, true}}, false});
                reopen = false;
                break;
            case PathVerb::line:
                current = point(path.points[index++]);
                vertex(current, true);
                break;
            case PathVerb::quadratic: {
                const auto c = point(path.points[index]), p = point(path.points[index + 1]);
                index += 2;
                const auto n = curve_segments(.25, second_difference(current, c, p), tolerance);
                for (std::size_t i = 1; i <= n; ++i) {
                    const double t = double(i) / double(n), u = 1 - t;
                    vertex(i == n ? p
                                  : PathPoint{u * u * current.x + 2 * u * t * c.x + t * t * p.x,
                                              u * u * current.y + 2 * u * t * c.y + t * t * p.y},
                           i == n);
                }
                current = p;
                break;
            }
            case PathVerb::cubic: {
                const auto c1 = point(path.points[index]), c2 = point(path.points[index + 1]),
                           p = point(path.points[index + 2]);
                index += 3;
                const double m = std::max(second_difference(current, c1, c2), second_difference(c1, c2, p));
                const auto n = curve_segments(.75, m, tolerance);
                for (std::size_t i = 1; i <= n; ++i) {
                    const double t = double(i) / double(n), u = 1 - t;
                    const double a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
                    vertex(i == n ? p
                                  : PathPoint{a * current.x + b * c1.x + c * c2.x + d * p.x,
                                              a * current.y + b * c1.y + c * c2.y + d * p.y},
                           i == n);
                }
                current = p;
                break;
            }
            case PathVerb::close:
                if (!reopen) out.back().closed = true;
                current = start;
                reopen = true;
                break;
        }
        if (segments > max_flattened_path_segments) return false;
    }
    return true;
}

std::vector<PathPolygon> stroke_polygons(const std::vector<PathContour>& contours, const PathStroke& stroke,
                                         double tolerance) {
    std::vector<PathPolygon> out;
    const double hw = double(stroke.width) / 2;
    if (!(hw > 0)) return out;
    for (const auto& contour : contours) {
        // A lone moveto is not a zero-length subpath and paints nothing.
        if (contour.points.size() == 1 && !contour.closed) continue;
        // Distinct consecutive vertices; a repeated point keeps the stronger corner flag.
        std::vector<PathVertex> p;
        for (const auto& v : contour.points) {
            if (!p.empty() && p.back().x == v.x && p.back().y == v.y) {
                p.back().corner = p.back().corner || v.corner;
                continue;
            }
            p.push_back(v);
        }
        bool closed = contour.closed;
        if (closed && p.size() > 1 && p.back().x == p.front().x && p.back().y == p.front().y) {
            p.front().corner = p.front().corner || p.back().corner;
            p.pop_back();
        }
        if (p.empty()) continue;
        if (p.size() == 1) {
            // Zero-length subpath: round and square caps still paint.
            const PathPoint c{p[0].x, p[0].y};
            if (stroke.cap == StrokeCap::round) {
                PathPolygon disc;
                arc(disc, c, hw, 0, 2 * std::numbers::pi, tolerance);
                keep(out, std::move(disc));
            } else if (stroke.cap == StrokeCap::square) {
                keep(out, {{c.x - hw, c.y - hw}, {c.x + hw, c.y - hw}, {c.x + hw, c.y + hw}, {c.x - hw, c.y + hw}});
            }
            continue;
        }
        if (p.size() == 2) closed = false; // A closed two-point outline strokes as its single segment and back.
        const auto n = p.size();
        const auto segment_count = closed ? n : n - 1;
        const auto at = [&](std::size_t i) { return PathPoint{p[i % n].x, p[i % n].y}; };
        const auto direction = [&](std::size_t i) {
            const auto a = at(i), b = at(i + 1);
            const double length = std::hypot(b.x - a.x, b.y - a.y);
            return PathPoint{(b.x - a.x) / length, (b.y - a.y) / length};
        };
        for (std::size_t i = 0; i < segment_count; ++i) {
            const auto a = at(i), b = at(i + 1), d = direction(i);
            const PathPoint normal{-d.y * hw, d.x * hw};
            keep(out, {add(a, normal), add(b, normal), add(b, normal, -1), add(a, normal, -1)});
        }
        // Joins.
        const auto join = [&](std::size_t vertex, std::size_t incoming, std::size_t outgoing) {
            const auto v = at(vertex);
            const auto d0 = direction(incoming), d1 = direction(outgoing);
            const double turn = cross(d0, d1), straight = dot(d0, d1);
            if (std::abs(turn) < 1e-12 && straight > 0) return;
            const double side = turn > 0 ? -1 : 1; // Outer side: away from the turn.
            const PathPoint n0{-d0.y * side, d0.x * side}, n1{-d1.y * side, d1.x * side};
            const auto a = add(v, n0, hw), b = add(v, n1, hw);
            const auto kind = p[vertex % n].corner ? stroke.join : StrokeJoin::round;
            if (kind == StrokeJoin::round) {
                PathPolygon fan{v, a};
                const double from = std::atan2(n0.y, n0.x);
                double sweep = std::atan2(n1.y, n1.x) - from;
                // The outer arc turns the short way from n0 to n1; a reversal turns half a circle.
                while (sweep > std::numbers::pi) sweep -= 2 * std::numbers::pi;
                while (sweep < -std::numbers::pi) sweep += 2 * std::numbers::pi;
                if (std::abs(turn) < 1e-12) sweep = -std::numbers::pi * side; // Through d0, beyond the vertex.
                arc(fan, v, hw, from, sweep, tolerance);
                keep(out, std::move(fan));
                return;
            }
            if (kind == StrokeJoin::miter) {
                // Miter length over stroke width is 1 / sin(theta / 2), theta the angle between the segments.
                const double cos_theta = -straight;
                const double sin_half = std::sqrt(std::max(0.0, (1 - cos_theta) / 2));
                if (sin_half > 0 && 1 / sin_half <= stroke.miter_limit) {
                    const double scale = hw / (1 + dot(n0, n1));
                    const PathPoint tip{v.x + (n0.x + n1.x) * scale, v.y + (n0.y + n1.y) * scale};
                    keep(out, {v, a, tip, b});
                    return;
                }
            }
            keep(out, {v, a, b});
        };
        if (closed) {
            for (std::size_t i = 0; i < n; ++i) join(i, (i + n - 1) % n, i);
        } else {
            for (std::size_t i = 1; i + 1 < n; ++i) join(i, i - 1, i);
            // Caps at the open ends, facing away from the path.
            const auto cap = [&](PathPoint end, PathPoint outward) {
                const PathPoint normal{-outward.y * hw, outward.x * hw};
                if (stroke.cap == StrokeCap::square) {
                    const auto far = add(end, outward, hw);
                    keep(out, {add(end, normal), add(far, normal), add(far, normal, -1), add(end, normal, -1)});
                } else if (stroke.cap == StrokeCap::round) {
                    PathPolygon fan{end, add(end, normal)};
                    arc(fan, end, hw, std::atan2(normal.y, normal.x), -std::numbers::pi, tolerance);
                    keep(out, std::move(fan));
                }
            };
            const auto first = direction(0), last = direction(n - 2);
            cap(at(0), {-first.x, -first.y});
            cap(at(n - 1), last);
        }
    }
    return out;
}

namespace {

bool sample_covered(const PathEdge& top_down, double sx, double sy) {
    // The crossing at sy of the edge from (x0, y0) down to (x1, y1) is at or left of sx, decided without division.
    const auto& e = top_down;
    return (sx - e.x0) * (e.y1 - e.y0) >= (e.x1 - e.x0) * (sy - e.y0);
}

double snap(double v) { return std::round(v / path_grid) * path_grid; }

} // namespace

bool device_edges(const std::vector<PathPolygon>& polygons, PixelSpan region, std::vector<PathEdge>& out,
                  PathBounds& bounds) {
    const double left = double(region.x0) - 1, right = double(region.x1) + 1;
    const double top = double(region.y0) - 1, bottom = double(region.y1) + 1;
    const auto start = out.size();
    // Appends a ... b, both on the grid, in pieces no wider or taller than max_path_edge_extent.
    const auto add = [&](PathPoint a, PathPoint b) {
        if (a.y == b.y) return true;
        const double extent = std::max(std::abs(b.x - a.x), std::abs(b.y - a.y));
        const auto n = std::max<std::size_t>(1, std::size_t(std::ceil(extent / max_path_edge_extent)));
        if (n > max_device_path_edges - (out.size() - start)) return false;
        auto from = a;
        for (std::size_t i = 1; i <= n; ++i) {
            const double t = double(i) / double(n);
            const auto to = i == n ? b : PathPoint{snap(a.x + (b.x - a.x) * t), snap(a.y + (b.y - a.y) * t)};
            if (to.y != from.y) {
                out.push_back({from.x, from.y, to.x, to.y});
                bounds = {std::min({bounds.left, from.x, to.x}), std::min({bounds.top, from.y, to.y}),
                          std::max({bounds.right, from.x, to.x}), std::max({bounds.bottom, from.y, to.y})};
            }
            from = to;
        }
        return true;
    };
    for (const auto& polygon : polygons)
        for (std::size_t i = 0; i < polygon.size(); ++i) {
            PathPoint a{snap(polygon[i].x), snap(polygon[i].y)};
            const auto& next = polygon[(i + 1) % polygon.size()];
            PathPoint b{snap(next.x), snap(next.y)};
            if (a.y == b.y || std::max(a.y, b.y) <= top || std::min(a.y, b.y) >= bottom) continue;
            // Rows outside the grown region are never sampled.
            const auto x_at = [&, a0 = a, b0 = b](double y) {
                return snap(a0.x + (b0.x - a0.x) * ((y - a0.y) / (b0.y - a0.y)));
            };
            if (a.y < top || a.y > bottom) a = {x_at(std::clamp(a.y, top, bottom)), std::clamp(a.y, top, bottom)};
            if (b.y < top || b.y > bottom) b = {x_at(std::clamp(b.y, top, bottom)), std::clamp(b.y, top, bottom)};
            // Points where the edge meets the region's sides, in order along it.
            std::array<std::pair<double, PathPoint>, 4> points{{{0, a}, {1, b}, {1, b}, {1, b}}};
            std::size_t n = 1;
            if (a.x != b.x)
                for (const double x : {left, right}) {
                    const double t = (x - a.x) / (b.x - a.x);
                    if (t > 0 && t < 1) points[n++] = {t, {x, snap(a.y + (b.y - a.y) * t)}};
                }
            std::sort(points.begin() + 1, points.begin() + std::ptrdiff_t(n),
                      [](const auto& p, const auto& q) { return p.first < q.first; });
            points[n] = {1, b};
            for (std::size_t k = 0; k < n; ++k) {
                const auto p = points[k].second, q = points[k + 1].second;
                const double middle = (p.x + q.x) / 2;
                // Parts beside the region keep their winding on its sides, outside every sample.
                const bool kept = middle < left    ? add({left, p.y}, {left, q.y})
                                  : middle > right ? add({right, p.y}, {right, q.y})
                                                   : add(p, q);
                if (!kept) return false;
            }
        }
    return true;
}

void rasterize_edges(const std::vector<PathEdge>& device, FillRule rule, PixelSpan pixels,
                     const std::function<void(std::uint32_t, std::uint32_t, unsigned)>& emit) {
    if (pixels.x0 >= pixels.x1 || pixels.y0 >= pixels.y1) return;
    struct Edge {
        PathEdge line; // From top to bottom.
        int winding;
    };
    std::vector<Edge> edges;
    for (const auto& e : device) {
        if (e.y0 == e.y1) continue;
        edges.push_back(e.y0 < e.y1 ? Edge{e, 1} : Edge{{e.x1, e.y1, e.x0, e.y0}, -1});
    }
    if (edges.empty()) return;
    std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) { return a.line.y0 < b.line.y0; });
    const auto width = pixels.x1 - pixels.x0;
    const long long first_sample = 4ll * pixels.x0, end_sample = 4ll * pixels.x1;
    std::vector<std::uint8_t> counts(width);
    // Winding changes per sample of one row: a crossing adds its winding from the first sample at or right of it.
    std::vector<int> changes(std::size_t(end_sample - first_sample) + 1);
    std::vector<std::size_t> active;
    std::size_t next = 0;
    const auto sample_x = [](long long sample) { return double(sample) / 4 + .125; };
    for (auto y = pixels.y0; y < pixels.y1; ++y) {
        std::fill(counts.begin(), counts.end(), std::uint8_t{0});
        bool any = false;
        for (int row = 0; row < 4; ++row) {
            const double sy = y + .125 + .25 * row;
            while (next < edges.size() && edges[next].line.y0 <= sy) active.push_back(next++);
            std::erase_if(active, [&](std::size_t e) { return edges[e].line.y1 <= sy; });
            bool crossed = false;
            for (const auto e : active) {
                const auto& [line, winding] = edges[e];
                if (sy < line.y0) continue;
                // Estimate the first sample from the crossing, then settle it with the exact comparison.
                const double crossing = line.x0 + (line.x1 - line.x0) * ((sy - line.y0) / (line.y1 - line.y0));
                const double estimate = std::clamp(std::ceil((crossing - .125) * 4), -1e15, 1e15);
                auto s = std::clamp((long long)estimate, first_sample, end_sample);
                while (s > first_sample && sample_covered(line, sample_x(s - 1), sy)) --s;
                while (s < end_sample && !sample_covered(line, sample_x(s), sy)) ++s;
                changes[std::size_t(s - first_sample)] += winding;
                crossed = true;
            }
            if (!crossed) continue;
            int winding = 0;
            for (long long s = first_sample; s < end_sample; ++s) {
                auto& change = changes[std::size_t(s - first_sample)];
                winding += change;
                change = 0;
                if (rule == FillRule::nonzero ? winding != 0 : (winding & 1) != 0) {
                    ++counts[std::size_t(s / 4 - pixels.x0)];
                    any = true;
                }
            }
            changes.back() = 0;
        }
        if (!any) continue;
        for (std::uint32_t i = 0; i < width; ++i)
            if (counts[i]) emit(pixels.x0 + i, y, counts[i]);
    }
}

std::optional<GradientProjection> project_gradient(PathPoint start, PathPoint end, const PathTransform& t) {
    const double x = end.x - start.x, y = end.y - start.y;
    const double scale = (t.a * t.d - t.b * t.c) * (x * x + y * y);
    GradientProjection result{(t.d * x - t.b * y) / scale, (t.a * y - t.c * x) / scale};
    result.c = -result.at(t.a * start.x + t.c * start.y + t.tx, t.b * start.x + t.d * start.y + t.ty);
    if (!std::isfinite(result.a) || !std::isfinite(result.b) || !std::isfinite(result.c)) return std::nullopt;
    return result;
}

Color gradient_color(const PathGradient& gradient, double progress) {
    const auto& stops = gradient.stops;
    const auto upper = std::upper_bound(stops.begin(), stops.end(), progress,
                                        [](double at, const GradientStop& stop) { return at < stop.offset; });
    if (upper == stops.begin()) return upper->color;
    const auto& from = *(upper - 1);
    if (upper == stops.end()) return from.color;
    const double share = (progress - from.offset) / (double(upper->offset) - from.offset);
    const auto mix = [&](float a, float b) { return float(a + (double(b) - a) * share); };
    return {mix(from.color.r, upper->color.r), mix(from.color.g, upper->color.g), mix(from.color.b, upper->color.b),
            mix(from.color.a, upper->color.a)};
}

PathProblem prepare_device_path(const VectorPath& path, bool fill, const PathStroke* stroke,
                                const PathTransform& device, PixelSpan region, DevicePath& out) {
    out = {};
    if (path.points.empty()) return PathProblem::none;
    const auto safe = [](double v) { return std::isfinite(v) && std::abs(v) <= std::numeric_limits<float>::max(); };
    // Control points bound the curves; a stroke reaches at most half its width times the miter limit (or the
    // square-cap diagonal) beyond them.
    double reach = 0;
    if (stroke && stroke->width > 0)
        reach = double(stroke->width) / 2 *
                std::max({1.0, std::sqrt(2.0), stroke->join == StrokeJoin::miter ? double(stroke->miter_limit) : 1.0});
    PathBounds local;
    for (const auto& p : path.points)
        local = {std::min(local.left, double(p.x)), std::min(local.top, double(p.y)),
                 std::max(local.right, double(p.x)), std::max(local.bottom, double(p.y))};
    local = {local.left - reach, local.top - reach, local.right + reach, local.bottom + reach};
    bool representable = safe(local.left) && safe(local.top) && safe(local.right) && safe(local.bottom);
    for (const double x : {local.left, local.right})
        for (const double y : {local.top, local.bottom})
            representable = representable && safe(device.a * x + device.c * y + device.tx) &&
                            safe(device.b * x + device.d * y + device.ty);
    if (!representable) return PathProblem::geometry_overflow;
    const double tolerance = path_tolerance / max_scale(device.a, device.b, device.c, device.d);
    std::vector<PathContour> contours;
    if (!flatten_path(path, tolerance, contours)) return PathProblem::path_limit;
    const auto map = [&](double x, double y) {
        return PathPoint{device.a * x + device.c * y + device.tx, device.b * x + device.d * y + device.ty};
    };
    if (fill) {
        std::vector<PathPolygon> polygons;
        for (const auto& contour : contours) {
            auto& polygon = polygons.emplace_back();
            for (const auto& v : contour.points) polygon.push_back(map(v.x, v.y));
        }
        if (!device_edges(polygons, region, out.fill, out.fill_bounds)) return PathProblem::path_limit;
    }
    if (stroke) {
        auto polygons = stroke_polygons(contours, *stroke, tolerance);
        std::size_t points = 0;
        for (auto& polygon : polygons) {
            points += polygon.size();
            for (auto& p : polygon) p = map(p.x, p.y);
        }
        if (points > 4 * max_flattened_path_segments || !device_edges(polygons, region, out.stroke, out.stroke_bounds))
            return PathProblem::path_limit;
    }
    return PathProblem::none;
}

namespace {

struct Tiler {
    std::size_t max_edges;
    std::vector<PathTile>& tiles;
    std::vector<PathEdge>& edges;

    // Tiles pixels [x0, x1) x [y0, y1) from `candidates`, edges that may cross its sample rows.
    void tile(std::uint32_t x0, std::uint32_t x1, std::uint32_t y0, std::uint32_t y1,
              const std::vector<PathEdge>& candidates) {
        const double top = y0, bottom = y1;
        std::vector<PathEdge> rows, inside;              // Candidates crossing the tile's sample rows; those it keeps.
        std::vector<int> left(4 * std::size_t(y1 - y0)); // Winding of the edges left of every sample, per row.
        bool right = false;
        double min_x = INFINITY, max_x = -INFINITY;
        const auto sample = [&](std::size_t r) { return top + .125 + .25 * double(r); };
        for (const auto& edge : candidates) {
            const double low = std::min(edge.y0, edge.y1), high = std::max(edge.y0, edge.y1);
            // Sample rows lie at top + 1/8 through bottom - 1/8; an edge is active at y when low <= y < high.
            if (low > bottom - .125 || high <= top + .125) continue;
            rows.push_back(edge);
            // The edge's horizontal extent within the rows, within rounding error. Samples lie at least 1/8 inside
            // the tile, so an edge at or left of x0 there precedes every sample and one at or right of x1 none.
            const auto x_at = [&](double y) {
                return edge.x0 + (edge.x1 - edge.x0) * ((y - edge.y0) / (edge.y1 - edge.y0));
            };
            const double a = low < top ? x_at(top) : low == edge.y0 ? edge.x0 : edge.x1;
            const double b = high > bottom ? x_at(bottom) : high == edge.y0 ? edge.x0 : edge.x1;
            const double from = std::min(a, b), to = std::max(a, b);
            if (from >= x1) {
                right = true;
            } else if (to <= x0) {
                // Sample rows r with low <= sample(r) < high, found from an estimate and the exact test.
                const auto first_row = [&](double y) {
                    auto r = std::size_t(std::clamp(std::ceil((y - top - .125) * 4), 0.0, double(left.size())));
                    while (r > 0 && sample(r - 1) >= y) --r;
                    while (r < left.size() && sample(r) < y) ++r;
                    return r;
                };
                const int direction = edge.y1 > edge.y0 ? 1 : -1;
                for (auto r = first_row(low), end = first_row(high); r < end; ++r) left[r] += direction;
            } else {
                inside.push_back(edge);
                min_x = std::min(min_x, from);
                max_x = std::max(max_x, to);
            }
        }
        // Runs of sample rows with one nonzero left winding become that many vertical edges on the left side.
        std::vector<std::array<std::size_t, 2>> runs; // First row and end row.
        std::size_t summary = 0;
        for (std::size_t r = 0; r < left.size();) {
            std::size_t end = r + 1;
            while (end < left.size() && left[end] == left[r]) ++end;
            if (left[r]) {
                runs.push_back({r, end});
                summary += std::size_t(std::abs(left[r]));
            }
            r = end;
        }
        if (inside.empty() && runs.empty()) return;
        if (inside.size() + summary > max_edges && (x1 - x0 > 1 || y1 - y0 > 1)) {
            // Halve the longer side; each half reclassifies the edges of these rows.
            if (x1 - x0 >= y1 - y0) {
                const auto middle = x0 + (x1 - x0) / 2;
                tile(x0, middle, y0, y1, rows);
                tile(middle, x1, y0, y1, rows);
            } else {
                const auto middle = y0 + (y1 - y0) / 2;
                tile(x0, x1, y0, middle, rows);
                tile(x0, x1, middle, y1, rows);
            }
            return;
        }
        // Without left winding no pixel before the first crossing is covered; without edges right of the tile,
        // none after the last one, since every row's windings sum to zero.
        auto from = x0, to = x1;
        if (runs.empty()) from = std::uint32_t(std::clamp(std::floor(min_x), double(x0), double(x1)));
        if (!right) to = std::uint32_t(std::clamp(std::floor(max_x) + 1, double(x0), double(x1)));
        if (from >= to) return;
        PathTile tile{{from, y0, to, y1}, edges.size(), 0};
        for (const auto& run : runs) {
            const int winding = left[run[0]];
            const double a = .25 * double(run[0]), b = .25 * double(run[1]);
            for (int k = 0; k < std::abs(winding); ++k)
                edges.push_back(winding > 0 ? PathEdge{0, a, 0, b} : PathEdge{0, b, 0, a});
        }
        // The edges themselves, translated by whole pixels, which keeps their grid coordinates exact.
        for (const auto& edge : inside) edges.push_back({edge.x0 - from, edge.y0 - top, edge.x1 - from, edge.y1 - top});
        tile.count = edges.size() - tile.first;
        tiles.push_back(tile);
    }
};

} // namespace

void tile_edges(const std::vector<PathEdge>& device, PixelSpan visible, std::size_t max_edges,
                std::vector<PathTile>& tiles, std::vector<PathEdge>& edges) {
    tiles.clear();
    edges.clear();
    std::vector<PathEdge> all;
    PathBounds bounds;
    for (const auto& e : device) {
        if (e.y0 == e.y1) continue;
        all.push_back(e);
        bounds = {std::min({bounds.left, e.x0, e.x1}), std::min({bounds.top, e.y0, e.y1}),
                  std::max({bounds.right, e.x0, e.x1}), std::max({bounds.bottom, e.y0, e.y1})};
    }
    if (all.empty()) return;
    const auto edge = [](double v, std::uint32_t low, std::uint32_t high) {
        return std::uint32_t(std::clamp(v, double(low), double(high)));
    };
    const auto x0 = edge(std::floor(bounds.left), visible.x0, visible.x1);
    const auto x1 = edge(std::floor(bounds.right) + 1, visible.x0, visible.x1);
    const auto y0 = edge(std::floor(bounds.top), visible.y0, visible.y1);
    const auto y1 = edge(std::floor(bounds.bottom) + 1, visible.y0, visible.y1);
    if (x0 >= x1 || y0 >= y1) return;
    // Columns left of the visible span still contribute their winding through the tiles' left sides.
    Tiler{std::max<std::size_t>(max_edges, 1), tiles, edges}.tile(x0, x1, y0, y1, all);
}

unsigned tile_coverage(const PathEdge* edges, std::size_t count, FillRule rule, std::uint32_t x, std::uint32_t y) {
    std::array<int, 16> winding{};
    for (std::size_t e = 0; e < count; ++e) {
        const auto& edge = edges[e];
        const bool down = edge.y1 > edge.y0;
        const PathEdge line = down ? edge : PathEdge{edge.x1, edge.y1, edge.x0, edge.y0};
        for (int row = 0; row < 4; ++row) {
            const double sy = y + .125 + .25 * row;
            if (sy < line.y0 || sy >= line.y1) continue;
            for (int column = 0; column < 4; ++column)
                if (sample_covered(line, x + .125 + .25 * column, sy))
                    winding[std::size_t(row * 4 + column)] += down ? 1 : -1;
        }
    }
    unsigned covered = 0;
    for (const int w : winding) covered += rule == FillRule::nonzero ? w != 0 : (w & 1) != 0;
    return covered;
}

} // namespace kumihimo::detail
