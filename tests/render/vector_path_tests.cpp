#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/style/vector_image.hpp>
#include <kumihimo/ui/serialization.hpp>
#include "../check.hpp"
#include "../../src/detail/path_geometry.hpp"
#include "../../src/detail/vector_image_cache.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <random>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;

namespace {

template<class T> T take(Result<T> result) {
    if (!result) {
        std::string message;
        for (const auto& error : result.diagnostics)
            message += error.code + " at " + error.path + " (" + std::to_string(error.byte_offset.value_or(0)) +
                       "): " + error.message + "\n";
        throw std::runtime_error(message);
    }
    return std::move(*result.value);
}

bool near(float a, float b, float tolerance = 1e-4f) { return std::abs(a - b) <= tolerance; }
bool near(Point a, Point b, float tolerance = 1e-4f) { return near(a.x, b.x, tolerance) && near(a.y, b.y, tolerance); }

bool fails(const Result<VectorPath>& result, std::string_view code, std::size_t offset) {
    return !result && result.diagnostics.size() == 1 && result.diagnostics[0].code == code &&
           result.diagnostics[0].byte_offset == offset && !result.diagnostics[0].message.empty();
}
bool fails(const Result<VectorImage>& result, std::string_view code) {
    if (!result && !result.diagnostics.empty() && result.diagnostics[0].code != code)
        std::cerr << result.diagnostics[0].code << ": " << result.diagnostics[0].message << '\n';
    return !result && result.diagnostics.size() == 1 && result.diagnostics[0].code == code &&
           result.diagnostics[0].byte_offset && !result.diagnostics[0].message.empty();
}

void path_data() {
    using V = PathVerb;
    auto path = take(parse_svg_path("M10 20 L30,40 h5 v-5 Z"));
    check(path.verbs == std::vector<V>{V::move, V::line, V::line, V::line, V::close} &&
              path.points == std::vector<Point>{{10, 20}, {30, 40}, {35, 40}, {35, 35}},
          "Absolute, horizontal and vertical lines differ");
    path = take(parse_svg_path("m1 1 2 2 3 3"));
    check(path.verbs == std::vector<V>{V::move, V::line, V::line} &&
              path.points == std::vector<Point>{{1, 1}, {3, 3}, {6, 6}},
          "Implicit relative lines after moveto differ");
    path = take(parse_svg_path("M.5.5-1-1e1L+2E-1 3"));
    check(path.points == std::vector<Point>{{.5f, .5f}, {-1, -10}, {.2f, 3}}, "Compact number syntax differs");
    path = take(parse_svg_path("M0 0C1 0 2 1 2 2S3 4 4 4Q5 4 5 5T6 6"));
    check(path.verbs == std::vector<V>{V::move, V::cubic, V::cubic, V::quadratic, V::quadratic}, "Curve verbs differ");
    check(path.points[4] == Point{2, 3} && path.points[9] == Point{5, 6},
          "Smooth curves must reflect the previous control point");
    path = take(parse_svg_path("M0 0S1 1 2 0T4 0"));
    check(path.points[1] == Point{0, 0} && path.points[4] == Point{2, 0},
          "Smooth curves without a matching predecessor start at the current point");
    path = take(parse_svg_path("M1 1L2 1Z L3 3 z m1 1 l1 0"));
    check(path.verbs == std::vector<V>{V::move, V::line, V::close, V::move, V::line, V::close, V::move, V::line} &&
              path.points == std::vector<Point>{{1, 1}, {2, 1}, {1, 1}, {3, 3}, {2, 2}, {3, 2}},
          "Commands after closepath must start at the subpath start");
    check(take(parse_svg_path(" \n\t")).verbs.empty(), "Whitespace is an empty path");

    // Arcs: compact flags, exact endpoints and at most a quarter turn per cubic.
    path = take(parse_svg_path("M0 0A5 5 0 0110 0"));
    check(path.verbs == std::vector<V>{V::move, V::cubic, V::cubic} && path.points.back() == Point{10, 0},
          "A half-circle arc must become two cubics ending exactly at the endpoint");
    check(near(path.points[3], {5, -5}, 1e-3f), "Sweep flag 1 with large flag 0 must pass above the chord");
    path = take(parse_svg_path("M0 0a1 1 0 0 0 10 0"));
    check(near(path.points[3], {5, 5}, 1e-3f), "Radii scale up to reach the endpoint and sweep 0 passes below");
    path = take(parse_svg_path("M0 0A0 5 0 0 0 10 0A5 5 0 0 0 10 0"));
    check(path.verbs == std::vector<V>{V::move, V::line}, "A zero radius is a line and a zero-length arc nothing");
    path = take(parse_svg_path("M0 0A10 5 90 1 1 0 20"));
    for (std::size_t i = 1; i < path.verbs.size(); ++i) check(path.verbs[i] == V::cubic, "Arc verbs differ");
    check(path.verbs.size() >= 3 && path.verbs.size() <= 4 && path.points.back() == Point{0, 20},
          "A rotated full-height arc differs");

    check(fails(parse_svg_path("L1 1"), "invalid_path_data", 0), "Path data must start with moveto");
    check(fails(parse_svg_path("M1 1 L"), "invalid_path_data", 6), "A command without arguments is an error");
    check(fails(parse_svg_path("M1 1 X"), "invalid_path_data", 5), "Unknown commands are errors");
    check(fails(parse_svg_path("M1 1 A1 1 0 2 0 3 3"), "invalid_path_data", 12), "Arc flags must be 0 or 1");
    check(fails(parse_svg_path("M1e39 0"), "invalid_path_data", 1), "Numbers beyond float range are errors");
    check(fails(parse_svg_path("M1 1 l3e38 0 3e38 0"), "invalid_path_data", 19),
          "Relative coordinates leaving float range are errors");

    std::string many = "M0 0";
    for (int i = 0; i < 65536; ++i) many += "L1 1";
    const auto limited = parse_svg_path(many);
    check(!limited && limited.diagnostics[0].code == "path_limit", "Point limit differs");

    check(validate(take(parse_svg_path("M0 0C1 1 2 2 3 3Z"))).empty(), "Parsed paths must validate");
    VectorPath bad;
    bad.verbs = {V::line};
    bad.points = {{0, 0}};
    check(has(validate(bad, "/p"), "invalid_path", "/p/verbs"), "Paths must start with move");
    bad.verbs = {V::move, V::cubic};
    bad.points = {{0, 0}, {1, 1}};
    check(has(validate(bad), "invalid_path", "/verbs"), "Verb point counts must agree");
    bad.points = {{0, 0}, {1, 1}, {2, std::numeric_limits<float>::quiet_NaN()}, {3, 3}};
    check(has(validate(bad), "invalid_number", "/points/2/y"), "Points must be finite");
}

void svg_images() {
    // A stroked icon in the style of common icon sets.
    auto image = take(parse_svg_image(
        R"svg(<?xml version="1.0"?><!-- icon --><svg xmlns="http://www.w3.org/2000/svg" width="24" height="24"
            viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round"
            stroke-linejoin="round" class="icon"><title>Check</title><path d="M20 6 9 17l-5-5"/>
            <circle cx="12" cy="12" r="10" stroke-opacity=".5"/></svg>)svg"));
    check(image.view_box == Rect{{0, 0}, {24, 24}} && image.aspect == VectorAspect{} && image.elements.size() == 2,
          "Icon structure differs");
    const auto& check_mark = std::get<VectorShape>(image.elements[0]);
    check(!check_mark.fill && check_mark.stroke && !check_mark.stroke->color && check_mark.stroke_width == 2 &&
              check_mark.stroke_cap == StrokeCap::round && check_mark.stroke_join == StrokeJoin::round &&
              check_mark.path.points == std::vector<Point>{{20, 6}, {9, 17}, {4, 12}},
          "Inherited stroke presentation differs");
    const auto& ring = std::get<VectorShape>(image.elements[1]);
    check(ring.stroke->opacity == .5f && ring.path.verbs.size() == 6 && ring.path.points.front() == Point{22, 12},
          "Circles become four cubics with stroke opacity");

    // Fills, style declarations, transforms, rect corners and group opacity.
    image = take(parse_svg_image(
        R"svg(<svg viewBox="-1 -2 10 20" preserveAspectRatio="xMinYMax slice" color="#336699">
             <g transform="translate(1 2) scale(2)" style="fill: rgb(255, 0, 0); fill-rule: evenodd">
               <rect x="1" y="1" width="4" height="2" rx="1" opacity="0.25"/>
               <polygon points="0,0 1,0 1,1" fill="currentColor" stroke="#0f08" opacity=".5"/>
             </g>
             <line x1="0" y1="0" x2="5" y2="5" stroke="blue" stroke-linecap="square"/>
             <ellipse rx="2" ry="1" fill="none"/>
           </svg>)svg"));
    check(image.view_box == Rect{{-1, -2}, {10, 20}} && image.aspect.x == VectorAspect::Align::min &&
              image.aspect.y == VectorAspect::Align::max && image.aspect.slice,
          "View box or aspect differs");
    check(image.elements.size() == 5 && std::holds_alternative<VectorGroup>(image.elements[1]) &&
              std::get<VectorGroup>(image.elements[1]).opacity == .5f &&
              std::holds_alternative<VectorGroupEnd>(image.elements[3]),
          "Opacity over fill and stroke must become a group; a single paint absorbs it");
    const auto& rect = std::get<VectorShape>(image.elements[0]);
    check(rect.fill && rect.fill->color == Color{1, 0, 0, 1} && rect.fill->opacity == .25f && !rect.stroke &&
              rect.fill_rule == FillRule::even_odd && rect.transform == Affine2D{2, 0, 0, 2, 1, 2} &&
              rect.path.verbs.size() == 10,
          "Rect fill, style declarations or transform differ");
    const auto& triangle = std::get<VectorShape>(image.elements[2]);
    check(triangle.fill->color == Color{.2f, .4f, .6f, 1} && triangle.fill->opacity == 1 &&
              triangle.stroke->color == Color{0, 1, 0, 136 / 255.0f} && triangle.path.verbs.back() == PathVerb::close,
          "currentColor must resolve against the color attribute; #rgba strokes differ");
    const auto& line = std::get<VectorShape>(image.elements[4]);
    check(line.fill && line.fill->color == Color{0, 0, 0, 1} && line.stroke->color == Color{0, 0, 1, 1} &&
              line.stroke_cap == StrokeCap::square,
          "Default black fill or line stroke differs");

    // Invisible content and descriptive elements produce nothing.
    image = take(parse_svg_image(R"svg(<svg width="8px" height="4"><desc>d</desc><g display="none"><path d="M0 0h1"/>
        </g><g opacity="0"><rect width="1" height="1"/></g><g visibility="hidden"><rect width="1" height="1"/>
        </g><g opacity=".5"><rect width="1" height="1" fill="none"/></g><rect width="0" height="1"/>
        <path d="M0 0L1 1" transform="scale(0)"/></svg>)svg"));
    check(image.view_box == Rect{{0, 0}, {8, 4}} && image.elements.size() == 1, "Hidden content must be dropped");
    check(std::get<VectorShape>(image.elements[0]).transform == Affine2D{0, 0, 0, 0, 0, 0},
          "A singular shape transform is kept for paint to skip");

    check(fails(parse_svg_image("<svg viewBox='0 0 1 1'><text>x</text></svg>"), "unsupported_svg"),
          "Unknown elements must be reported");
    check(fails(parse_svg_image("<svg viewBox='0 0 1 1'><path d='M0 0h1' fill='url(#g)'/></svg>"), "invalid_svg"),
          "A reference without its gradient must be reported");
    check(fails(parse_svg_image("<svg viewBox='0 0 1 1'><path d='M0 0h1' stroke-dasharray='1 2'/></svg>"),
                "unsupported_svg"),
          "Dashes must be reported");
    check(fails(parse_svg_image("<svg viewBox='0 0 1 1'><rect width='50%' height='1'/></svg>"), "unsupported_svg"),
          "Percent lengths must be reported");
    check(fails(parse_svg_image("<svg viewBox='0 0 1 1'><rect onclick='x' width='1' height='1'/></svg>"),
                "unsupported_svg"),
          "Unknown attributes must be reported");
    check(fails(parse_svg_image("<svg><path d='M0 0h1'/></svg>"), "invalid_svg"), "A view box is required");
    check(fails(parse_svg_image("<svg viewBox='0 0 1 1'><path d='M0 0h1'></svg>"), "invalid_svg"),
          "Mismatched end tags are errors");
    check(fails(parse_svg_image("<svg viewBox='0 0 1 1'><path d='M0 0 Q'/></svg>"), "invalid_svg"),
          "Invalid path data is reported in the document");
    check(fails(parse_svg_image("<svg viewBox='0 0 1 1'/><svg viewBox='0 0 1 1'/>"), "invalid_svg"),
          "A second root is an error");
    const auto located = parse_svg_image("<svg viewBox='0 0 1 1'><path d='M0 0 X'/></svg>");
    check(!located && located.diagnostics[0].byte_offset == 37, "Path data errors must locate the SVG byte");
    std::string nested = "<svg viewBox='0 0 1 1'>";
    for (int i = 0; i < 5; ++i) nested += "<g opacity='.5'>";
    nested += "<rect width='1' height='1'/>";
    for (int i = 0; i < 5; ++i) nested += "</g>";
    check(fails(parse_svg_image(nested + "</svg>"), "svg_limit"), "Group nesting is limited");
    image = take(parse_svg_image("<svg viewBox='0 0 1 1'><path d='M0 0h1v1z' fill='&#x23;00f'/></svg>"));
    check(std::get<VectorShape>(image.elements[0]).fill->color == Color{0, 0, 1, 1},
          "Character references must decode in attribute values");
}

const VectorShape& shape(const VectorImage& image, std::size_t index = 0) {
    return std::get<VectorShape>(image.elements[index]);
}

// A linearGradient reaches each shape's paint in the shape's own coordinates, wherever the document declares it.
void svg_gradients() {
    // As the Kumihimo mark: one gradient in the document's units over several paths, inherited from a group.
    auto image = take(parse_svg_image(
        R"svg(<svg viewBox="0 0 10 10"><defs><linearGradient id="cord" gradientUnits="userSpaceOnUse" x1="1" y1="2"
            x2="9" y2="8"><stop offset="0" stop-color="#ff0000"/><stop offset="100%" style="stop-color:currentColor;
            stop-opacity:.5"/></linearGradient></defs><g fill="url(#cord)" fill-opacity=".5"><path d="M0 0h5v5z"/>
            <path d="M5 5h5v5z" transform="scale(2)"/></g></svg>)svg"));
    const VectorGradient cord{{1, 2}, {9, 8}, {{0, Color{1, 0, 0, 1}, 1}, {1, {}, .5f}}};
    check(image.elements.size() == 2 && shape(image).fill == VectorPaint{{}, .5f, cord} &&
              shape(image, 1).fill == shape(image).fill && !shape(image).stroke,
          "userSpaceOnUse must keep the gradient's coordinates in each shape's user space");

    const auto painted = [](const std::string& gradient, const std::string& body) {
        return take(parse_svg_image("<svg viewBox='0 0 20 10' color='#00ff00'>" + body + "<linearGradient id='g' " +
                                    gradient + "</linearGradient></svg>"));
    };
    const std::string two = "><stop stop-color='red'/><stop offset='1' stop-color='blue'/>";
    const std::string rect = "<rect x='2' y='4' width='8' height='4' fill='url(#g)'/>";
    const auto line = [](const std::optional<VectorPaint>& paint, Point start, Point end) {
        return paint && paint->gradient && near(paint->gradient->start, start) && near(paint->gradient->end, end);
    };
    check(line(shape(painted(two, rect)).fill, {2, 4}, {10, 4}),
          "A gradient after its shape must run across the shape's bounds by default");
    check(line(shape(painted("x1='25%' x2='.75'" + two, rect)).fill, {4, 4}, {8, 4}),
          "Percentages must be shares of the bounds");
    // Across the diagonal of a wide box, lines of one color run along its other diagonal, not square to the first.
    const auto diagonal = *shape(painted("x2='1' y2='1'" + two, rect)).fill->gradient;
    const auto progress = [&](Point p) {
        const Point d{diagonal.end.x - diagonal.start.x, diagonal.end.y - diagonal.start.y};
        return ((p.x - diagonal.start.x) * d.x + (p.y - diagonal.start.y) * d.y) / (d.x * d.x + d.y * d.y);
    };
    check(near(progress({2, 4}), 0) && near(progress({10, 8}), 1) && near(progress({10, 4}), .5f) &&
              near(progress({2, 8}), .5f),
          "A bounding box must slant the lines of one color with it");
    check(line(shape(painted("gradientUnits='userSpaceOnUse' x1='50%' y1='10%' x2='100%' y2='10%'" + two, rect)).fill,
               {10, 1}, {20, 1}) &&
              line(shape(painted("gradientUnits='userSpaceOnUse' x2='4' gradientTransform='translate(1 2) rotate(90)'" +
                                     two,
                                 rect))
                       .fill,
                   {1, 2}, {1, 6}),
          "View box percentages and gradientTransform differ");
    // Curves count by their extremes: a circle of four cubics, a quadratic bulge and a stroke's path without its width.
    check(line(shape(painted(two, "<circle cx='5' cy='5' r='3' fill='url(#g)'/>")).fill, {2, 2}, {8, 2}) &&
              line(shape(painted("x2='0' y2='1'" + two, "<path d='M0 0Q4 8 8 0' fill='url(#g)'/>")).fill, {0, 0},
                   {0, 4}) &&
              line(shape(painted(two, "<path d='M1 1C1 9 9 -7 9 1' fill='none' stroke='url(#g)' stroke-width='3'/>"))
                       .stroke,
                   {1, -1.3094f}, {9, -1.3094f}),
          "Bounds must follow what the path draws, without its control points or stroke width");
    // Where SVG gives one color or none.
    const Color blue{0, 0, 1, 1};
    check(shape(painted("x2='0'" + two, rect)).fill == VectorPaint{blue, 1, {}} &&
              shape(painted("><stop stop-color='blue' stop-opacity='.5'/>", rect)).fill == VectorPaint{blue, .5f, {}} &&
              !shape(painted(">", rect)).fill && !shape(painted("gradientTransform='scale(0)'" + two, rect)).fill,
          "Degenerate gradients must paint their last stop, or nothing without stops or an inverse");
    const std::string flat = "<path d='M0 0h5' stroke='url(#g) currentColor' fill='url( \"#g\" )'/>";
    check(!shape(painted(two, flat)).fill && shape(painted(two, flat)).stroke == VectorPaint{Color{0, 1, 0, 1}, 1, {}},
          "Bounds without an area must leave the fallback, or nothing");
    check(shape(take(parse_svg_image("<svg viewBox='0 0 1 1'><path d='M0 0h1v1' fill='url(#x) #00f'/></svg>"))).fill ==
              VectorPaint{blue, 1, {}},
          "A fallback must paint for a gradient that is not there");
    // Stops keep within [0, 1] and in order.
    const auto stops =
        shape(painted("><stop offset='-1'/><stop offset='70%'/><stop offset='.4'/><stop offset='3'/>", rect))
            .fill->gradient->stops;
    check(stops.size() == 4 && stops[0].offset == 0 && stops[1].offset == .7f && stops[2].offset == .7f &&
              stops[3].offset == 1 && stops[0].color == Color{0, 0, 0, 1},
          "Offsets must be clamped and never fall; a stop is black by default");
    // Opacity over a gradient fill and a stroke composes them as one group, whose shape still finds its gradient.
    image = painted(two, "<rect width='4' height='4' fill='url(#g)' stroke='red' opacity='.5'/>");
    check(image.elements.size() == 3 && line(shape(image, 1).fill, {0, 0}, {4, 0}), "A group must keep the reference");

    const auto rejects = [&](const std::string& svg, std::string_view code, std::string_view at) {
        const auto result = parse_svg_image(svg);
        check(fails(result, code) && result.diagnostics[0].byte_offset == svg.find(at), "Must be reported: " + svg);
    };
    const auto within = [](const std::string& content) { return "<svg viewBox='0 0 1 1'>" + content + "</svg>"; };
    rejects(within("<defs><radialGradient id='g'/></defs>"), "unsupported_svg", "<radialGradient");
    rejects(within("<defs><clipPath id='g'/></defs>"), "unsupported_svg", "<clipPath");
    rejects(within("<linearGradient id='g' xlink:href='#h'/>"), "unsupported_svg", "#h");
    rejects(within("<linearGradient id='g' href='#h'/>"), "unsupported_svg", "#h");
    rejects(within("<linearGradient spreadMethod='reflect'/>"), "unsupported_svg", "reflect");
    rejects(within("<linearGradient color-interpolation='linearRGB'/>"), "unsupported_svg", "<linearGradient");
    rejects(within("<linearGradient><rect/></linearGradient>"), "unsupported_svg", "<rect");
    rejects(within("<linearGradient><stop stop-color='hotpink'/></linearGradient>"), "unsupported_svg", "hotpink");
    rejects(within("<path d='M0 0h1' fill='url(other.svg#g)'/>"), "unsupported_svg", "url(");
    rejects(within("<path d='M0 0h1' fill='url(#g'/>"), "invalid_svg", "url(");
    std::string many = "<linearGradient>";
    for (std::size_t i = 0; i <= max_vector_gradient_stops; ++i) many += "<stop/>";
    check(fails(parse_svg_image(within(many + "</linearGradient>")), "svg_limit"), "Stops must be limited");
}

void image_transform() {
    VectorImage image;
    image.view_box = {{0, 0}, {24, 12}};
    check(*vector_image_transform(image, {{10, 20}, {48, 48}}) == Affine2D{2, 0, 0, 2, 10, 32},
          "Meet must center the scaled view box");
    image.aspect.slice = true;
    image.aspect.x = VectorAspect::Align::min;
    check(*vector_image_transform(image, {{10, 20}, {48, 48}}) == Affine2D{4, 0, 0, 4, 10, 20},
          "Slice with min alignment differs");
    image.aspect = {true};
    check(*vector_image_transform(image, {{0, 0}, {48, 48}}) == Affine2D{2, 0, 0, 4, 0, 0}, "none stretches");
    check(!vector_image_transform(image, {{0, 0}, {0, 48}}), "An empty viewport has no mapping");
    image.view_box.size.width = 0;
    check(!vector_image_transform(image, {{0, 0}, {48, 48}}), "An empty view box has no mapping");
}

std::array<std::uint8_t, 4> pixel(const CapturedImage& image, unsigned x, unsigned y) {
    const auto i = (std::size_t(y) * image.extent.width + x) * 4;
    return {image.pixels[i], image.pixels[i + 1], image.pixels[i + 2], image.pixels[i + 3]};
}
std::uint8_t alpha(const CapturedImage& image, unsigned x, unsigned y) { return pixel(image, x, y)[3]; }
CapturedImage capture(CpuFrameCapture& renderer, const UiDrawList& list, Size size = {8, 8}, float scale = 1) {
    auto extent = capture_extent(size, scale);
    auto result = renderer.capture({0, size, scale, *extent.value, &list});
    if (!result)
        for (const auto& d : result.diagnostics) std::cerr << d.code << ' ' << d.path << ' ' << d.message << '\n';
    check(bool(result), "CPU capture rejected valid fixture");
    return std::move(*result.value);
}
DrawPath filled(std::string_view data, FillRule rule = FillRule::nonzero) {
    return {take(parse_svg_path(data)), PathFill{{1, 1, 1, 1}, rule}, {}};
}
DrawPath stroked(std::string_view data, float width, StrokeCap cap = StrokeCap::butt,
                 StrokeJoin join = StrokeJoin::miter, float miter_limit = 4) {
    return {take(parse_svg_path(data)), {}, PathStroke{{1, 1, 1, 1}, width, cap, join, miter_limit}};
}

void cpu_fills() {
    CpuFrameCapture frames;
    auto image = capture(frames, {{filled("M2 2H6V6H2Z")}});
    check(alpha(image, 2, 2) == 255 && alpha(image, 5, 5) == 255 && alpha(image, 1, 3) == 0 &&
              alpha(image, 6, 3) == 0 && alpha(image, 3, 6) == 0,
          "Square fill pixels differ");
    image = capture(frames, {{filled("M2.5 2H6V6H2.5")}});
    check(alpha(image, 2, 3) == 128 && alpha(image, 3, 3) == 255, "Half-pixel edges must cover eight samples");
    check(capture(frames, {{filled("M2.5 2H6V6H2.5")}}) == image, "Repeated path rendering differs");

    const auto rings = "M0 0H8V8H0Z M2 2H6V6H2Z";
    image = capture(frames, {{filled(rings)}});
    check(alpha(image, 4, 4) == 255 && alpha(image, 0, 0) == 255, "Nonzero fills same-direction inner contours");
    image = capture(frames, {{filled(rings, FillRule::even_odd)}});
    check(alpha(image, 4, 4) == 0 && alpha(image, 0, 0) == 255 && alpha(image, 1, 4) == 255, "Even-odd leaves a hole");
    image = capture(frames, {{filled("M0 0H8V8H0Z M2 2V6H6V2Z")}});
    check(alpha(image, 4, 4) == 0, "Nonzero leaves an opposite contour unfilled");

    // Inscribed flattening covers at most the 812 of 1024 samples inside the true circle, losing at most its
    // perimeter times the 1/32 pixel tolerance.
    image = capture(frames, {{filled("M4 0A4 4 0 0 1 4 8A4 4 0 0 1 4 0Z")}});
    double area = 0;
    for (unsigned y = 0; y < 8; ++y)
        for (unsigned x = 0; x < 8; ++x) area += alpha(image, x, y) / 255.0;
    // Alpha rounding adds under 1/510 per pixel.
    check(area < 812 / 16.0 + .1 && area > 812 / 16.0 - 8 * 3.1416 / 32 && alpha(image, 4, 4) == 255 &&
              alpha(image, 0, 0) == 0 && alpha(image, 1, 1) > 0 && alpha(image, 1, 1) < 255,
          "Circle coverage differs");

    // Colors blend like other commands; transforms and clips apply.
    image = capture(frames, {{DrawRect{{{0, 0}, {8, 8}}, {1, 0, 0, 1}},
                              DrawPath{take(parse_svg_path("M0 0H4V4H0Z")), PathFill{{0, 0, 1, .5f}}, {}}}});
    check(pixel(image, 1, 1) == std::array<std::uint8_t, 4>{188, 0, 188, 255}, "Path fills must blend in linear light");
    image = capture(frames, {{PushClip{{{0, 0}, {3, 8}}}, PushTransform{{2, 0, 0, 2, 0, 0}}, filled("M0 0H2V2H0Z"),
                              PopTransform{}, PopClip{}}});
    check(alpha(image, 2, 3) == 255 && alpha(image, 3, 3) == 0 && alpha(image, 2, 4) == 0,
          "Path transforms and clips differ");
    image = capture(frames, {{filled("M1 1H3V3H1Z")}}, {4, 4}, 2);
    check(alpha(image, 2, 2) == 255 && alpha(image, 1, 2) == 0 && alpha(image, 5, 5) == 255 && alpha(image, 6, 5) == 0,
          "Device scale must apply to paths");
    image = capture(frames, {{filled("M1 1H7"), DrawPath{take(parse_svg_path("M1 1H7V7Z")), {}, {}}}});
    check(std::all_of(image.pixels.begin(), image.pixels.end(), [](auto v) { return v == 0; }),
          "Degenerate fills and paintless paths draw nothing");
}

// Path gradients against SVG's rule, evaluated here at the pixel's center: sRGB components and alpha interpolate
// apart, in the path's coordinates under any transform.
void cpu_gradients() {
    CpuFrameCapture frames;
    const Color from{1, .2f, 0, 1}, to{0, .6f, 1, 1};
    const auto matches = [](const CapturedImage& image, unsigned x, unsigned y, const Color& a, const Color& b,
                            double t) {
        t = std::clamp(t, 0.0, 1.0);
        const auto got = pixel(image, x, y);
        const double want[]{a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
        for (int c = 0; c < 3; ++c)
            if (std::abs(got[c] - want[c] * 255) > 1) return false;
        return got[3] == 255;
    };
    const auto square = take(parse_svg_path("M0 0H8V8H0Z"));
    const auto fill = [&](PathGradient gradient) {
        PathFill result;
        result.gradient = std::move(gradient);
        return DrawCommand{DrawPath{square, result, {}}};
    };
    const auto everywhere = [&](const CapturedImage& image, unsigned size, const auto& progress) {
        for (unsigned y = 0; y < size; ++y)
            for (unsigned x = 0; x < size; ++x)
                if (!matches(image, x, y, from, to, progress(x + .5, y + .5))) return false;
        return true;
    };
    const std::vector<GradientStop> two{{0, from}, {1, to}};
    check(everywhere(capture(frames, {{fill({{1, 3}, {7, 3}, two})}}), 8, [](double x, double) { return (x - 1) / 6; }),
          "A horizontal gradient must interpolate in sRGB and continue beyond its ends");
    check(everywhere(capture(frames, {{fill({{0, 0}, {4, 8}, two})}}), 8,
                     [](double x, double y) { return (4 * x + 8 * y) / 80; }),
          "A slanting gradient differs");
    check(
        everywhere(capture(frames, {{PushTransform{{0, 1, -1, 0, 8, 0}}, fill({{1, 3}, {7, 3}, two}), PopTransform{}}}),
                   8, [](double, double y) { return (y - 1) / 6; }) &&
            everywhere(capture(frames, {{fill({{1, 3}, {7, 3}, two})}}, {8, 8}, 2), 16,
                       [](double x, double) { return (x / 2 - 1) / 6; }),
        "A gradient must follow its path's transform and the device scale");
    // Under a skew x' = x + y / 2, the lines of one color slant as the path does.
    const auto skewed =
        capture(frames, {{PushTransform{{1, 0, .5f, 1, 0, 0}}, fill({{0, 0}, {8, 0}, two}), PopTransform{}}});
    check(matches(skewed, 6, 1, from, to, (6.5 - .75) / 8) && matches(skewed, 6, 5, from, to, (6.5 - 2.75) / 8),
          "A gradient must stay constant along the path's own axis under a skew");

    // Hard edges, unequal spans, and a stroke with its own gradient over a fill of one color.
    const Color white{1, 1, 1, 1};
    const auto steps = capture(frames, {{fill({{0, 0}, {8, 0}, {{.25f, from}, {.5f, to}, {.5f, white}, {1, white}}})}});
    check(matches(steps, 0, 0, from, to, 0) && matches(steps, 2, 0, from, to, .25) &&
              matches(steps, 3, 0, from, to, .75) && matches(steps, 4, 0, white, white, 0),
          "Stops at one offset must make a hard edge");
    PathStroke stroke{{0, 0, 0, 1}, 2};
    stroke.gradient = PathGradient{{0, 0}, {8, 0}, two};
    const auto both = capture(frames, {{DrawPath{take(parse_svg_path("M1 1H7V7H1Z")), PathFill{white}, stroke}}});
    check(matches(both, 1, 0, from, to, 1.5 / 8) && matches(both, 7, 4, from, to, 7.5 / 8) &&
              matches(both, 4, 4, white, white, 0),
          "A stroke must paint its gradient");
    // Alpha interpolates apart from the color.
    const auto fading = capture(frames, {{fill({{0, 0}, {8, 0}, {{0, from}, {1, {from.r, from.g, from.b, 0}}}})}});
    for (unsigned x = 0; x < 8; ++x)
        check(std::abs(alpha(fading, x, 2) - 255 * (1 - (x + .5) / 8)) <= 1, "Gradient alpha differs");

    // The CPU renderer rejects what it cannot evaluate, at the gradient.
    std::vector<std::uint8_t> pixels(8 * 8 * 4);
    const auto rejects = [&](PathGradient gradient, std::string_view path, float scale = 1) {
        CpuRenderer renderer;
        renderer.set_target({{8, 8}, pixels});
        PathStroke bad;
        bad.gradient = gradient;
        for (const auto& [command, part] :
             {std::pair{fill(gradient), "/fill"}, std::pair{DrawCommand{DrawPath{square, {}, bad}}, "/stroke"}}) {
            const auto errors =
                renderer.submit({1, {8, 8}, 1}, {{PushTransform{{scale, 0, 0, scale, 0, 0}}, command, PopTransform{}}});
            if (errors.empty() || !errors[0].path.starts_with("/commands/1" + std::string(part) + std::string(path)))
                return false;
        }
        return true;
    };
    const float infinity = std::numeric_limits<float>::infinity();
    check(rejects({{1, 1}, {1, 1}, two}, "/gradient") && rejects({{0, 0}, {infinity, 1}, two}, "/gradient") &&
              rejects({{0, 0}, {1, 1}, {{0, from}}}, "/gradient/stops") &&
              rejects({{0, 0}, {1, 1}, {{.5f, from}, {.2f, to}}}, "/gradient/stops/1") &&
              rejects({{0, 0}, {1, 1}, {{0, from}, {1, {2, 0, 0, 1}}}}, "/gradient/stops/1"),
          "Invalid gradients must be rejected at the gradient");
}

void cpu_strokes() {
    CpuFrameCapture frames;
    auto image = capture(frames, {{stroked("M1 4H7", 2)}});
    check(alpha(image, 1, 3) == 255 && alpha(image, 6, 4) == 255 && alpha(image, 0, 4) == 0 &&
              alpha(image, 7, 4) == 0 && alpha(image, 3, 2) == 0 && alpha(image, 3, 5) == 0,
          "Butt caps end at the endpoints");
    image = capture(frames, {{stroked("M1 4H7", 2, StrokeCap::square)}});
    check(alpha(image, 0, 4) == 255 && alpha(image, 7, 3) == 255, "Square caps extend half the width");
    image = capture(frames, {{stroked("M1 4H7", 2, StrokeCap::round)}});
    check(alpha(image, 0, 4) > 0 && alpha(image, 0, 4) < 255 && alpha(image, 0, 3) > 0 &&
              alpha(image, 0, 3) == alpha(image, 0, 4) && alpha(image, 7, 3) == alpha(image, 0, 4),
          "Round caps are symmetric half discs");
    image = capture(frames, {{stroked("M4 4Z", 4, StrokeCap::round), stroked("M1 1", 4, StrokeCap::round)}});
    check(alpha(image, 3, 3) == 255 && alpha(image, 4, 4) == 255 && alpha(image, 0, 0) == 0 && alpha(image, 1, 1) == 0,
          "A zero-length subpath paints a dot; a lone moveto paints nothing");

    // Joins at a right-angle corner whose outer square is pixel (6, 0).
    const auto corner = "M1 1H6V6";
    image = capture(frames, {{stroked(corner, 2, StrokeCap::butt, StrokeJoin::miter)}});
    const auto mitered = alpha(image, 6, 0);
    check(mitered == 255 && alpha(image, 5, 0) == 255 && alpha(image, 6, 5) == 255, "Miter corner differs");
    image = capture(frames, {{stroked(corner, 2, StrokeCap::butt, StrokeJoin::bevel)}});
    const auto beveled = alpha(image, 6, 0);
    image = capture(frames, {{stroked(corner, 2, StrokeCap::butt, StrokeJoin::round)}});
    const auto round = alpha(image, 6, 0);
    check(beveled > 0 && beveled < round && round < mitered, "Bevel < round < miter at the outer corner");
    image = capture(frames, {{stroked(corner, 2, StrokeCap::butt, StrokeJoin::miter, 1.4f)}});
    check(alpha(image, 6, 0) == beveled, "A miter beyond its limit becomes a bevel");
    image = capture(frames, {{stroked("M1 1H6V6H1Z", 2)}});
    check(alpha(image, 0, 0) == 255 && alpha(image, 6, 6) == 255 && alpha(image, 3, 3) == 0,
          "Closed outlines join every vertex");

    // Overlapping pieces paint once; strokes paint over fills.
    image = capture(frames, {{DrawPath{take(parse_svg_path("M1 4H7H1")), {}, PathStroke{{1, 1, 1, .5f}, 2}}}});
    check(alpha(image, 3, 4) == 128, "Overlapping stroke pieces must not double alpha");
    image = capture(
        frames, {{DrawPath{take(parse_svg_path("M2 2H6V6H2Z")), PathFill{{1, 0, 0, 1}}, PathStroke{{0, 0, 1, 1}, 2}}}});
    check(pixel(image, 2, 2) == std::array<std::uint8_t, 4>{0, 0, 255, 255} &&
              pixel(image, 3, 3) == std::array<std::uint8_t, 4>{255, 0, 0, 255},
          "The stroke must paint over the fill");

    // Strokes are built in path coordinates: a transform scales their width.
    image = capture(frames, {{PushTransform{{1, 0, 0, 2, 0, 0}}, stroked("M0 2H8", 1), PopTransform{}}});
    check(alpha(image, 3, 3) == 255 && alpha(image, 3, 4) == 255 && alpha(image, 3, 2) == 0 && alpha(image, 3, 5) == 0,
          "Transformed stroke width differs");
}

// The shader's evaluation of one tile pixel in single precision, as primitive.slang performs it.
unsigned float_tile_coverage(const detail::PathEdge* edges, std::size_t count, FillRule rule, std::uint32_t x,
                             std::uint32_t y) {
    std::array<int, 16> winding{};
    for (std::size_t e = 0; e < count; ++e) {
        const float x0 = float(edges[e].x0), y0 = float(edges[e].y0), x1 = float(edges[e].x1), y1 = float(edges[e].y1);
        const bool down = y1 > y0;
        const float tx = down ? x0 : x1, ty = down ? y0 : y1, bx = down ? x1 : x0, by = down ? y1 : y0;
        for (int row = 0; row < 4; ++row) {
            const float sy = float(y) + .125f + .25f * float(row);
            if (sy < ty || sy >= by) continue;
            for (int column = 0; column < 4; ++column) {
                const float sx = float(x) + .125f + .25f * float(column);
                // Separate roundings, as the shader's products are not contracted into fused operations.
                volatile float right = (sx - tx) * (by - ty), along = (bx - tx) * (sy - ty);
                if (right >= along) winding[std::size_t(row * 4 + column)] += down ? 1 : -1;
            }
        }
    }
    unsigned covered = 0;
    for (const int w : winding) covered += rule == FillRule::nonzero ? w != 0 : (w & 1) != 0;
    return covered;
}

// Tiles give every pixel exactly the samples rasterize_edges counts, whatever the edge budget and visible span, and
// so does the shader's single-precision evaluation of them.
void path_tiles() {
    const auto compare = [](const std::vector<detail::PathEdge>& device, FillRule rule, detail::PixelSpan visible,
                            std::size_t budget, const std::string& what) {
        std::map<std::pair<std::uint32_t, std::uint32_t>, unsigned> expected;
        detail::rasterize_edges(device, rule, visible,
                                [&](std::uint32_t x, std::uint32_t y, unsigned n) { expected[{x, y}] = n; });
        std::vector<detail::PathTile> tiles;
        std::vector<detail::PathEdge> edges;
        detail::tile_edges(device, visible, budget, tiles, edges);
        std::map<std::pair<std::uint32_t, std::uint32_t>, unsigned> actual;
        bool disjoint = true, bounded = true, single = true;
        for (const auto& tile : tiles) {
            const auto& p = tile.pixels;
            bounded = bounded && p.x0 >= visible.x0 && p.x1 <= visible.x1 && p.y0 >= visible.y0 && p.y1 <= visible.y1 &&
                      p.x0 < p.x1 && p.y0 < p.y1 && tile.first + tile.count <= edges.size() &&
                      (tile.count <= budget || (p.x1 - p.x0 == 1 && p.y1 - p.y0 == 1));
            for (auto y = p.y0; y < p.y1; ++y)
                for (auto x = p.x0; x < p.x1; ++x) {
                    const auto n =
                        detail::tile_coverage(edges.data() + tile.first, tile.count, rule, x - p.x0, y - p.y0);
                    single = single &&
                             n == float_tile_coverage(edges.data() + tile.first, tile.count, rule, x - p.x0, y - p.y0);
                    disjoint = disjoint && !actual.contains({x, y});
                    actual[{x, y}] = n;
                }
        }
        std::erase_if(actual, [](const auto& entry) { return entry.second == 0; });
        check(bounded && disjoint, what + ": tiles must partition visible pixels within the budget");
        check(single, what + ": single precision must decide every sample as double precision does");
        bool equal = true;
        for (auto y = visible.y0; y < visible.y1; ++y)
            for (auto x = visible.x0; x < visible.x1; ++x) {
                const auto e = expected.contains({x, y}) ? expected.at({x, y}) : 0u;
                const auto a = actual.contains({x, y}) ? actual.at({x, y}) : 0u;
                if (e != a) {
                    equal = false;
                    std::cerr << what << ": pixel " << x << "," << y << " expected " << e << " got " << a << '\n';
                }
            }
        check(equal, what + ": tile coverage must equal the reference rasterization");
    };
    const auto device = [](const VectorPath& path, const std::optional<PathStroke>& stroke, double scale, double angle,
                           detail::PixelSpan region) {
        detail::DevicePath out;
        const double c = std::cos(angle) * scale, s = std::sin(angle) * scale;
        check(detail::prepare_device_path(path, true, stroke ? &*stroke : nullptr,
                                          {c, s, -s, c, 3.3 * (angle != 0), 2.7 * (angle != 0)}, region,
                                          out) == detail::PathProblem::none,
              "Test path must prepare");
        return out;
    };
    const auto ring = take(parse_svg_path("M12 2a10 10 0 1 0 .01 0zM12 6a6 6 0 1 1-.01 0z"));
    const auto star = take(parse_svg_path("M12 1l3 9h9l-7 6 3 9-8-6-8 6 3-9-7-6h9z"));
    const auto squiggle = take(parse_svg_path("M2 12c4-10 6 10 10 0s6 10 10 0M4 4l16 16M20 4 4 20"));
    // Grid-aligned icons at fractional scales put many crossings on samples (angle 0); rational slopes with decimal
    // stroke widths put whole rows of samples within float rounding of an edge (the 1.3 miter stroke).
    for (const double scale : {1.0, 1.25, 1.5, 2.0, 7.0})
        for (const double angle : {0.0, .3}) {
            const auto size = std::uint32_t(std::ceil(32 * scale));
            const detail::PixelSpan target{0, 0, size, size};
            const auto a =
                device(ring, PathStroke{{}, 1.5f, StrokeCap::round, StrokeJoin::round}, scale, angle, target);
            const auto b =
                device(star, PathStroke{{}, 1.3f, StrokeCap::square, StrokeJoin::miter, 4}, scale, angle, target);
            const auto c =
                device(squiggle, PathStroke{{}, 3, StrokeCap::butt, StrokeJoin::bevel}, scale, angle, target);
            for (const auto& visible :
                 {target, detail::PixelSpan{size / 3, size / 4, size - size / 5, size - size / 3}})
                for (const std::size_t budget :
                     {std::size_t(1), std::size_t(5), detail::max_path_tile_edges, std::size_t(100000)}) {
                    const auto at = " at scale " + std::to_string(scale) + " angle " + std::to_string(angle);
                    compare(a.fill, FillRule::even_odd, visible, budget, "ring even-odd fill" + at);
                    compare(a.fill, FillRule::nonzero, visible, budget, "ring nonzero fill" + at);
                    compare(a.stroke, FillRule::nonzero, visible, budget, "ring round stroke" + at);
                    compare(b.fill, FillRule::nonzero, visible, budget, "star fill" + at);
                    compare(b.stroke, FillRule::nonzero, visible, budget, "star miter stroke" + at);
                    compare(c.fill, FillRule::even_odd, visible, budget, "squiggle even-odd fill" + at);
                    compare(c.stroke, FillRule::nonzero, visible, budget, "crossing bevel stroke" + at);
                }
        }
    // Random polygons with many overlapping windings, partly outside the target.
    std::mt19937 random(7);
    std::uniform_real_distribution<double> coordinate(-6, 46);
    for (int trial = 0; trial < 40; ++trial) {
        std::vector<detail::PathPolygon> polygons(1 + trial % 3);
        for (auto& polygon : polygons)
            for (int i = 0; i < 3 + trial % 9; ++i) polygon.push_back({coordinate(random), coordinate(random)});
        std::vector<detail::PathEdge> edges;
        detail::PathBounds bounds;
        check(detail::device_edges(polygons, {0, 0, 40, 40}, edges, bounds), "Random edges must fit the limit");
        for (const std::size_t budget : {std::size_t(2), std::size_t(7), detail::max_path_tile_edges}) {
            compare(edges, FillRule::nonzero, {0, 0, 40, 40}, budget, "random nonzero");
            compare(edges, FillRule::even_odd, {5, 3, 31, 38}, budget, "random even-odd");
        }
    }

    // Device edges lie on the grid, are short, and keep the coverage of parts beyond the target on its sides.
    const std::vector<detail::PathPolygon> wide{{{-500.3, -7.1}, {900.2, 13.37}, {14.6, 600.9}},
                                                {{2.2, 30.1}, {-90.4, 5.5}, {37.7, -3.3}}};
    std::vector<detail::PathEdge> clipped, whole;
    detail::PathBounds bounds;
    check(detail::device_edges(wide, {0, 0, 40, 40}, clipped, bounds) &&
              detail::device_edges(wide, {0, 0, 2000, 2000}, whole, bounds),
          "Wide polygons must fit the limit");
    bool on_grid = true, short_edges = true, inside = true;
    for (const auto& e : clipped) {
        for (const double v : {e.x0, e.y0, e.x1, e.y1}) on_grid = on_grid && v * 64 == std::round(v * 64);
        short_edges = short_edges && std::abs(e.x1 - e.x0) <= 32 + 1.0 / 64 && std::abs(e.y1 - e.y0) <= 32 + 1.0 / 64;
        for (const double v : {e.x0, e.y0, e.x1, e.y1}) inside = inside && v >= -1 && v <= 41;
    }
    check(on_grid && short_edges && inside, "Device edges must be short grid edges within the grown target");
    std::vector<unsigned> near(1600), far(1600);
    detail::rasterize_edges(clipped, FillRule::nonzero, {0, 0, 40, 40},
                            [&](std::uint32_t x, std::uint32_t y, unsigned n) { near[y * 40 + x] = n; });
    detail::rasterize_edges(whole, FillRule::nonzero, {0, 0, 40, 40},
                            [&](std::uint32_t x, std::uint32_t y, unsigned n) { far[y * 40 + x] = n; });
    check(near == far && std::count(near.begin(), near.end(), 16u) > 100,
          "Edges kept on the target's sides must cover as the whole polygons do");

    // A large convex fill needs few edges per tile: its interior is covered through the left side.
    const auto square = device(take(parse_svg_path("M0.3 0.3h400v300h-400z")), std::nullopt, 1, 0, {0, 0, 500, 400});
    std::vector<detail::PathTile> tiles;
    std::vector<detail::PathEdge> edges;
    detail::tile_edges(square.fill, {0, 0, 500, 400}, detail::max_path_tile_edges, tiles, edges);
    check(square.fill.size() == 20 && tiles.size() == 1 && tiles[0].count == 20,
          "A 300-pixel-tall rectangle must be one tile of its two sides in 32-pixel pieces");
    compare(square.fill, FillRule::nonzero, {0, 0, 500, 400}, 1, "rectangle split to single edges");
}

void cpu_rejection() {
    CpuFrameCapture frames;
    CpuRenderer renderer;
    std::vector<std::uint8_t> pixels(8 * 8 * 4);
    renderer.set_target({{8, 8}, pixels});
    auto errors = renderer.submit(
        {1, {8, 8}, 1}, {{PushTransform{{1e30f, 0, 0, 1e30f, 0, 0}}, filled("M0 0H1e10V1Z"), PopTransform{}}});
    check(has(errors, "geometry_overflow", "/commands/1/path"), "Overflowing paths must be rejected");
    check(renderer.submit({1, {8, 8}, 1}, {}).empty(), "A rejected path must not consume the frame");

    std::string wild = "M0 0";
    for (int i = 0; i < 3000; ++i) wild += "C1e6 -1e6 -1e6 1e6 0 0";
    errors = renderer.submit({2, {8, 8}, 1}, {{filled(wild)}});
    check(has(errors, "path_limit", "/commands/0/path"), "Excessive flattening must be rejected");

    UiDrawList invalid{{DrawPath{VectorPath{{PathVerb::line}, {{0, 0}}}, PathFill{}, {}},
                        DrawPath{{},
                                 PathFill{{0, 0, 0, 2}, static_cast<FillRule>(7)},
                                 PathStroke{{}, -1, StrokeCap::round, StrokeJoin::bevel, .5f}}}};
    errors = validate(invalid);
    check(has(errors, "invalid_path", "/commands/0/path/verbs") &&
              has(errors, "out_of_range", "/commands/1/fill/color/a") &&
              has(errors, "unknown_value", "/commands/1/fill/rule") &&
              has(errors, "out_of_range", "/commands/1/stroke/width") &&
              has(errors, "out_of_range", "/commands/1/stroke/miter_limit"),
          "Draw list validation of paths differs");
    check(!time_dependent(UiDrawList{{filled("M0 0H1V1Z")}}), "Paths are static");
}

struct Fixture {
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper shaper;
    LayoutResult layout;
    explicit Fixture(std::string svg) {
        UiDocument document;
        UiNode icon;
        icon.id = "icon";
        icon.properties["vector_image"] = std::move(svg);
        document.root.children.push_back(std::move(icon));
        tree = take(UiTree::create(document));
        styles.resize(tree->size());
        styles[0].padding = {20, 0, 0, 10};
        styles[0].align = Align::start;
        styles[1].width = Dimension::points(52);
        styles[1].height = Dimension::points(28);
        styles[1].padding = {2, 2, 2, 2};
        styles[1].color = {1, 0, 0, 1};
    }
    UiDrawList paint() {
        layout = take(compute_layout({tree.get(), styles, {100, 80}, &shaper}));
        auto list = take(build_paint_list({tree.get(), styles, &layout, &shaper}));
        check(validate(list).empty(), "Paint produced an invalid draw list");
        return list;
    }
};

void paint_vector_images() {
    Fixture f(R"svg(<svg viewBox="0 0 24 24"><path d="M2 2h20v20H2z" fill="currentColor"/></svg>)svg");
    f.styles[1].opacity = .5f;
    f.styles[1].background = {0, 0, 1, 1};
    auto list = f.paint();
    const auto at = std::find_if(list.commands.begin(), list.commands.end(),
                                 [](const DrawCommand& c) { return std::holds_alternative<DrawPath>(c); });
    check(at != list.commands.end() && at - list.commands.begin() >= 3, "The icon must paint a path");
    const Rect content{{12, 22}, {48, 24}};
    check(std::holds_alternative<DrawRect>(*(at - 3)) && *(at - 2) == DrawCommand{PushClip{content}} &&
              *(at - 1) == DrawCommand{PushTransform{{1, 0, 0, 1, 24, 22}}} &&
              std::get<DrawPath>(*at).fill == PathFill{{1, 0, 0, .5f}} && !std::get<DrawPath>(*at).stroke &&
              *(at + 1) == DrawCommand{PopTransform{}} && *(at + 2) == DrawCommand{PopClip{}},
          "The icon must fit its content box above the background with currentColor at the node's opacity");

    Fixture grouped(R"svg(<svg viewBox="0 0 10 10"><g opacity=".5" transform="translate(1 0)">
        <rect width="4" height="4" fill="#00f"/><rect x="2" width="4" height="4" fill="none" stroke="red"/></g>
        <rect width="1" height="1" fill="none"/></svg>)svg");
    list = grouped.paint();
    const auto layer = std::find_if(list.commands.begin(), list.commands.end(),
                                    [](const DrawCommand& c) { return std::holds_alternative<PushLayer>(c); });
    check(layer != list.commands.end() && std::get<PushLayer>(*layer).opacity == .5f &&
              *(layer + 1) == DrawCommand{PushTransform{{1, 0, 0, 1, 1, 0}}} &&
              std::holds_alternative<DrawPath>(*(layer + 2)) && std::holds_alternative<PopTransform>(*(layer + 3)) &&
              std::get<DrawPath>(*(layer + 5)).stroke->color == Color{1, 0, 0, 1} &&
              std::holds_alternative<PopLayer>(*(layer + 7)) && std::holds_alternative<PopTransform>(*(layer + 8)),
          "Group opacity must become a layer around the group's paths");

    Fixture hidden(R"svg(<svg viewBox="0 0 10 10"><path d="M0 0h1v1z"/></svg>)svg");
    hidden.styles[1].visibility = Visibility::hidden;
    list = hidden.paint();
    check(std::none_of(list.commands.begin(), list.commands.end(),
                       [](const DrawCommand& c) { return std::holds_alternative<DrawPath>(c); }),
          "Hidden boxes paint no icon");
    Fixture transparent(R"svg(<svg viewBox="0 0 10 10"><path d="M0 0h1v1z" fill="currentColor"/></svg>)svg");
    transparent.styles[1].color.a = 0;
    list = transparent.paint();
    check(std::none_of(list.commands.begin(), list.commands.end(),
                       [](const DrawCommand& c) { return std::holds_alternative<PushClip>(c); }),
          "An icon without visible paint emits nothing");

    // A gradient takes the node's color where a stop says currentColor, and every opacity.
    Fixture shaded(R"svg(<svg viewBox="0 0 10 10"><defs><linearGradient id="g" gradientUnits="userSpaceOnUse">
        <stop stop-color="currentColor" stop-opacity=".5"/><stop offset="1" stop-color="#00f"/></linearGradient></defs>
        <path d="M0 0h9v9z" fill="url(#g)" fill-opacity=".5"/><path d="M0 0h9" stroke="url(#g)"/></svg>)svg");
    shaded.styles[1].opacity = .5f;
    list = shaded.paint();
    std::vector<DrawPath> paths;
    for (const auto& command : list.commands)
        if (const auto* path = std::get_if<DrawPath>(&command)) paths.push_back(*path);
    check(paths.size() == 2 && paths[0].fill &&
              paths[0].fill->gradient == PathGradient{{0, 0}, {10, 0}, {{0, {1, 0, 0, .125f}}, {1, {0, 0, 1, .25f}}}} &&
              paths[1].stroke && paths[1].stroke->gradient->stops[1].color == Color{0, 0, 1, .5f},
          "A gradient's stops must resolve currentColor and opacity");
    shaded.styles[1].opacity = 0;
    list = shaded.paint();
    check(std::none_of(list.commands.begin(), list.commands.end(),
                       [](const DrawCommand& c) { return std::holds_alternative<DrawPath>(c); }),
          "A gradient without visible stops paints nothing");

    // The CPU renderer draws the painted icon.
    Fixture drawn(R"svg(<svg viewBox="0 0 4 4"><path d="M0 0h4v4H0z" fill="currentColor"/></svg>)svg");
    drawn.styles[1].width = Dimension::points(8);
    drawn.styles[1].height = Dimension::points(8);
    drawn.styles[1].padding = {};
    list = drawn.paint();
    CpuFrameCapture frames;
    const auto image = capture(frames, list, {100, 80});
    check(pixel(image, 10, 20) == std::array<std::uint8_t, 4>{255, 0, 0, 255} &&
              pixel(image, 17, 27) == std::array<std::uint8_t, 4>{255, 0, 0, 255} && alpha(image, 18, 20) == 0,
          "The CPU renderer must draw the icon in the Box");
}

void document_vocabulary() {
    UiDocument document;
    document.root.properties["vector_image"] = std::string("<svg><path d='M0 0h1'/></svg>");
    check(has(validate(document), "invalid_svg", "/root/properties/vector_image"),
          "Invalid SVG must be reported at the property");
    document.root.properties["vector_image"] = std::string("<svg viewBox='0 0 1 1'><text/></svg>");
    const auto errors = validate(document);
    check(has(errors, "unsupported_svg", "/root/properties/vector_image") &&
              errors[0].message.find("SVG byte 23") != std::string::npos,
          "Unsupported SVG must be reported with its byte");
    document.root.kind = NodeKind::text;
    document.root.properties = {{"text", std::string("x")}, {"vector_image", std::string("<svg viewBox='0 0 1 1'/>")}};
    check(!validate(document).empty(), "vector_image is Box-only");

    const std::string json = R"svg({"version":1,"root":{"type":"Box","properties":{"vector_image":)svg"
                             R"svg("<svg viewBox=\"0 0 1 1\"><path d=\"M0 0h1v1z\"/></svg>"}}})svg";
    const auto loaded = take(load_document(json));
    const auto saved = take(save_document(loaded));
    check(take(load_document(saved)) == loaded && saved.find("vector_image") != std::string::npos,
          "vector_image must round trip through JSON v1");
}

// Paint and document validation parse each icon's markup once while it stays in the bounded cache.
void parse_cache() {
    const std::string svg = "<svg viewBox='0 0 4 4'><path d='M0 0h4v4z' data-cache='first'/></svg>";
    const auto first = detail::cached_svg_image(svg);
    check(first && first->value && *first->value == take(parse_svg_image(svg)),
          "A cached image must equal a fresh parse");
    check(detail::cached_svg_image(std::string(svg)) == first, "Equal markup must reuse the cached result");
    const auto rejected = detail::cached_svg_image("<svg viewBox='0 0 1 1'><text>x</text></svg>");
    check(rejected && fails(*rejected, "unsupported_svg") &&
              detail::cached_svg_image("<svg viewBox='0 0 1 1'><text>x</text></svg>") == rejected,
          "Rejections are cached with their diagnostics");
    // Enough other markup to push the first entry out; it is then parsed again into a new result.
    for (std::size_t i = 0; i < detail::vector_image_cache_entries; ++i)
        detail::cached_svg_image("<svg viewBox='0 0 1 1' data-n='" + std::to_string(i) + "'/>");
    const auto again = detail::cached_svg_image(svg);
    check(again != first && again->value && *again->value == *first->value,
          "The least recently used entry must be evicted at the entry limit");
    const std::string large(detail::vector_image_cache_bytes + 1, ' ');
    check(detail::cached_svg_image(large) != detail::cached_svg_image(large), "Oversized markup is not cached");

    // Paint leaves the icon in the cache, and painting again reuses it.
    const std::string icon = "<svg viewBox='0 0 4 4'><path d='M0 0h4v4z' data-cache='paint'/></svg>";
    Fixture painted(icon);
    const auto list = painted.paint();
    const auto held = detail::cached_svg_image(icon);
    check(painted.paint() == list && detail::cached_svg_image(icon) == held,
          "Repeated paint must produce the same list from the cached parse");
}

} // namespace

int main() {
    try {
        path_data();
        svg_images();
        svg_gradients();
        image_transform();
        cpu_fills();
        cpu_strokes();
        cpu_gradients();
        path_tiles();
        cpu_rejection();
        paint_vector_images();
        document_vocabulary();
        parse_cache();
        std::cout << "Vector path parsing, SVG icons, CPU coverage and paint checks passed.\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
