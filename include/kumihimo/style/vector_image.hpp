#pragma once

#include <kumihimo/layout/geometry.hpp>
#include <kumihimo/style/color.hpp>
#include <kumihimo/style/vector_path.hpp>
#include <kumihimo/ui/document.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <variant>
#include <vector>

namespace kumihimo {

// One stop of a VectorGradient: a fixed color, or currentColor, with an opacity multiplying its alpha.
struct VectorStop {
    float offset = 0;           // In [0, 1], not below the previous one's.
    std::optional<Color> color; // Empty: currentColor.
    float opacity = 1;          // In [0, 1].
    bool operator==(const VectorStop&) const = default;
};
// An SVG linearGradient as one shape uses it: a PathGradient in the shape path's coordinates.
struct VectorGradient {
    Point start;
    Point end;
    std::vector<VectorStop> stops; // At least two.
    bool operator==(const VectorGradient&) const = default;
};
inline constexpr std::size_t max_vector_gradient_stops = 64;

// A fixed color, or the painting node's `color` style for SVG `currentColor`, with an opacity multiplying its alpha.
struct VectorPaint {
    std::optional<Color> color;             // Empty: currentColor.
    float opacity = 1;                      // In [0, 1].
    std::optional<VectorGradient> gradient; // Replaces color when present.
    bool operator==(const VectorPaint&) const = default;
};

// One SVG shape element as a path in its own coordinates.
struct VectorShape {
    VectorPath path;
    Affine2D transform; // Maps the path into the image's user space (view box coordinates).
    std::optional<VectorPaint> fill;
    FillRule fill_rule = FillRule::nonzero;
    std::optional<VectorPaint> stroke;
    float stroke_width = 1;
    StrokeCap stroke_cap = StrokeCap::butt;
    StrokeJoin stroke_join = StrokeJoin::miter;
    float miter_limit = 4;
    bool operator==(const VectorShape&) const = default;
};
// Elements up to the matching VectorGroupEnd paint as one isolated group that composes once with `opacity`.
struct VectorGroup {
    float opacity = 1;
    bool operator==(const VectorGroup&) const = default;
};
struct VectorGroupEnd {
    bool operator==(const VectorGroupEnd&) const = default;
};
using VectorElement = std::variant<VectorShape, VectorGroup, VectorGroupEnd>;

// SVG preserveAspectRatio: how the view box maps into a viewport.
struct VectorAspect {
    enum class Align : std::uint8_t { min, mid, max };
    bool none = false; // Scale each axis independently to fill the viewport.
    Align x = Align::mid;
    Align y = Align::mid;
    bool slice = false; // Cover the viewport instead of fitting inside it.
    bool operator==(const VectorAspect&) const = default;
};

// A parsed SVG icon: elements paint in document order.
struct VectorImage {
    Rect view_box;
    VectorAspect aspect;
    std::vector<VectorElement> elements;
    bool operator==(const VectorImage&) const = default;
};
inline constexpr std::size_t max_vector_image_elements = 4096;
inline constexpr std::size_t max_vector_group_depth = 4;

// Parses the SVG subset used by icon sets. The root is `svg` with `viewBox` (or numeric `width` and `height`)
// and optional `preserveAspectRatio`. Shapes are `path`, `rect` (with `rx`/`ry`), `circle`, `ellipse`, `line`,
// `polyline` and `polygon`, grouped by `g`; `title`, `desc` and `metadata` are ignored. Presentation attributes
// and `style` declarations: `fill`, `fill-rule`, `fill-opacity`, `stroke`, `stroke-width`, `stroke-opacity`,
// `stroke-linecap`, `stroke-linejoin`, `stroke-miterlimit`, `opacity`, `color`, `transform`, `display` and
// `visibility`, inherited as in SVG. Paints are `none`, `currentColor`, hex, `rgb()`/`rgba()` and the basic
// color keywords, or `url(#id)` of a `linearGradient` anywhere in the document, optionally followed by a fallback paint.
// A gradient takes `x1`, `y1`, `x2`, `y2`, both `gradientUnits`, `gradientTransform` and `stop` children with `offset`,
// `stop-color` and `stop-opacity`; it stands in `defs` or beside the shapes. Lengths are unitless or `px`.
// Any other element, attribute value or paint server reports `unsupported_svg` at the byte
// where it starts; malformed markup reports `invalid_svg`, element, point and group limits `svg_limit`. A shape or
// group with opacity below one that would paint overlapping parts becomes a VectorGroup.
Result<VectorImage> parse_svg_image(std::string_view svg);

// Maps the image's view box into `viewport` by its aspect. An empty view box or viewport has no mapping.
std::optional<Affine2D> vector_image_transform(const VectorImage&, Rect viewport);

} // namespace kumihimo
