#pragma once

#include <kumihimo/layout/geometry.hpp>
#include <kumihimo/style/color.hpp>
#include <kumihimo/style/gradient.hpp>
#include <kumihimo/ui/document.hpp>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string_view>
#include <vector>

namespace kumihimo {

// Each verb consumes points in order: move 1, line 1, quadratic 2 (control, end), cubic 3 (two controls, end),
// close 0. A subpath starts with move; close joins its current point to the subpath's start, and a later verb
// other than move continues from that start.
enum class PathVerb : std::uint8_t { move, line, quadratic, cubic, close };

// Outline geometry in the coordinates of the command that draws it.
struct VectorPath {
    std::vector<PathVerb> verbs;
    std::vector<Point> points;

    void move_to(Point p) { add(PathVerb::move, {p}); }
    void line_to(Point p) { add(PathVerb::line, {p}); }
    void quadratic_to(Point control, Point end) { add(PathVerb::quadratic, {control, end}); }
    void cubic_to(Point control1, Point control2, Point end) { add(PathVerb::cubic, {control1, control2, end}); }
    void close() { verbs.push_back(PathVerb::close); }
    bool operator==(const VectorPath&) const = default;

private:
    void add(PathVerb verb, std::initializer_list<Point> added) {
        verbs.push_back(verb);
        points.insert(points.end(), added);
    }
};
inline constexpr std::size_t max_vector_path_points = 65536;

// Points a verb consumes.
constexpr std::size_t verb_points(PathVerb verb) noexcept {
    switch (verb) {
        case PathVerb::move:
        case PathVerb::line:
            return 1;
        case PathVerb::quadratic:
            return 2;
        case PathVerb::cubic:
            return 3;
        default:
            return 0;
    }
}

// Parses SVG path data (the `d` attribute): M, L, H, V, C, S, Q, T, A and Z in absolute and relative forms,
// with implicit repetition and the compact number and arc-flag syntax. Arcs become cubic Béziers of at most a
// quarter turn each; zero radii become lines. Whitespace alone is an empty path. Errors report
// `invalid_path_data` with the byte offset of the offending character and no partial path; more than
// max_vector_path_points points report `path_limit`. Values must be finite floats.
Result<VectorPath> parse_svg_path(std::string_view data);

// Which points a closed outline covers: nonzero winding, or an odd number of crossings.
enum class FillRule : std::uint8_t { nonzero, even_odd };
// The shape added at each open end of a stroked subpath. `square` extends it by half the width.
enum class StrokeCap : std::uint8_t { butt, round, square };
// The shape added on the outside of a corner between two segments. A miter longer than `miter_limit` times the
// width becomes a bevel, as in SVG.
enum class StrokeJoin : std::uint8_t { miter, round, bevel };

// A linear gradient along the line from `start` to `end`, in the path's coordinates, and constant across it. As in SVG,
// and unlike the gradients of a box, colors interpolate between their sRGB components and apart from alpha, and the
// first and last stops continue beyond the line. Needs distinct ends and at least two stops of nondecreasing offsets
// in [0, 1].
struct PathGradient {
    Point start;
    Point end;
    std::vector<GradientStop> stops;
    bool operator==(const PathGradient&) const = default;
};

// Fill of every subpath, each implicitly closed.
struct PathFill {
    Color color;
    FillRule rule = FillRule::nonzero;
    std::optional<PathGradient> gradient; // Replaces color when present.
    bool operator==(const PathFill&) const = default;
};
// Uniform stroke centered on the outline, in the path's coordinates: a transform scales its width.
struct PathStroke {
    Color color;
    float width = 1;
    StrokeCap cap = StrokeCap::butt;
    StrokeJoin join = StrokeJoin::miter;
    float miter_limit = 4;                // At least 1.
    std::optional<PathGradient> gradient; // Replaces color when present.
    bool operator==(const PathStroke&) const = default;
};

// Structural and numeric checks of a path: verb/point counts agree, every subpath starts with move, every point
// is finite and the point count stays within the limit. Diagnostic paths are `path` followed by "/verbs" or
// "/points/<i>".
std::vector<Diagnostic> validate(const VectorPath&, std::string_view path = "");

} // namespace kumihimo
