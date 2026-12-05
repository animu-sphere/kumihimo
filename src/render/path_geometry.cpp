#include "../detail/path_geometry.hpp"
#include <algorithm>
#include <cmath>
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

void rasterize_polygons(const std::vector<PathPolygon>& polygons, FillRule rule, PixelSpan pixels,
                        const std::function<void(std::uint32_t, std::uint32_t, unsigned)>& emit) {
    if (pixels.x0 >= pixels.x1 || pixels.y0 >= pixels.y1) return;
    struct Edge {
        double x0, y0, x1, y1;
        int winding;
    };
    std::vector<Edge> edges;
    for (const auto& polygon : polygons)
        for (std::size_t i = 0; i < polygon.size(); ++i) {
            const auto& a = polygon[i];
            const auto& b = polygon[(i + 1) % polygon.size()];
            if (a.y == b.y) continue;
            edges.push_back(a.y < b.y ? Edge{a.x, a.y, b.x, b.y, 1} : Edge{b.x, b.y, a.x, a.y, -1});
        }
    if (edges.empty()) return;
    std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) { return a.y0 < b.y0; });
    const auto width = pixels.x1 - pixels.x0;
    std::vector<std::uint8_t> counts(width);
    std::vector<std::size_t> active;
    std::vector<std::pair<double, int>> crossings;
    std::size_t next = 0;
    const long long first_sample = 4ll * pixels.x0, end_sample = 4ll * pixels.x1;
    for (auto y = pixels.y0; y < pixels.y1; ++y) {
        std::fill(counts.begin(), counts.end(), std::uint8_t{0});
        bool any = false;
        for (int row = 0; row < 4; ++row) {
            const double sy = y + .125 + .25 * row;
            while (next < edges.size() && edges[next].y0 <= sy) active.push_back(next++);
            std::erase_if(active, [&](std::size_t e) { return edges[e].y1 <= sy; });
            crossings.clear();
            for (const auto e : active) {
                const auto& edge = edges[e];
                if (sy < edge.y0) continue;
                const double t = (sy - edge.y0) / (edge.y1 - edge.y0);
                crossings.emplace_back(edge.x0 + (edge.x1 - edge.x0) * t, edge.winding);
            }
            if (crossings.empty()) continue;
            std::sort(crossings.begin(), crossings.end(),
                      [](const auto& a, const auto& b) { return a.first < b.first; });
            int winding = 0;
            for (std::size_t i = 0; i + 1 < crossings.size(); ++i) {
                winding += crossings[i].second;
                const bool inside = rule == FillRule::nonzero ? winding != 0 : (winding & 1) != 0;
                if (!inside) continue;
                // Samples at x = s/4 + 1/8 with crossings[i] <= x < crossings[i + 1].
                const double from = std::ceil((crossings[i].first - .125) * 4);
                const double to = std::ceil((crossings[i + 1].first - .125) * 4);
                const long long s0 = std::max<long long>(first_sample, (long long)std::max(from, -1e15));
                const long long s1 = std::min<long long>(end_sample, (long long)std::min(to, 1e15));
                for (long long s = s0; s < s1; ++s) ++counts[std::size_t(s / 4 - pixels.x0)];
                any = any || s0 < s1;
            }
        }
        if (!any) continue;
        for (std::uint32_t i = 0; i < width; ++i)
            if (counts[i]) emit(pixels.x0 + i, y, counts[i]);
    }
}

} // namespace kumihimo::detail
