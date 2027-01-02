#include <kumihimo/render/cpu_renderer.hpp>
#include "../detail/checks.hpp"
#include "../detail/edge_coverage.hpp"
#include "../detail/path_geometry.hpp"
#include "../detail/pixel_snap.hpp"
#include "../detail/shadow.hpp"
#include "../detail/stroke.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <string>
#include <type_traits>

namespace kumihimo {
namespace {
bool byte_count(CaptureExtent e, std::size_t& bytes) {
    const auto count = std::uint64_t(e.width) * e.height;
    if (!e.width || !e.height || count > max_cpu_pixel_bytes / 4) return false;
    bytes = static_cast<std::size_t>(count) * 4;
    return true;
}
double decode(double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }
double encode(double c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055; }
std::uint8_t quantize(double c) { return static_cast<std::uint8_t>(std::floor(std::clamp(c, 0.0, 1.0) * 255 + 0.5)); }
using Pixel = std::array<double, 4>;
Pixel linear(Color c) { return {decode(c.r), decode(c.g), decode(c.b), c.a}; }
template<class T>
std::optional<detail::GradientProjection> gradient_projection(const PathGradient& gradient, const T& t, double scale) {
    return detail::project_gradient({gradient.start.x, gradient.start.y}, {gradient.end.x, gradient.end.y},
                                    {t.a * scale, t.b * scale, t.c * scale, t.d * scale, t.tx * scale, t.ty * scale});
}
struct Transform {
    double a = 1, b = 0, c = 0, d = 1, tx = 0, ty = 0;
};
Transform compose(Transform t, Affine2D u) {
    return {t.a * u.a + t.c * u.b, t.b * u.a + t.d * u.b,          t.a * u.c + t.c * u.d,
            t.b * u.c + t.d * u.d, t.a * u.tx + t.c * u.ty + t.tx, t.b * u.tx + t.d * u.ty + t.ty};
}
struct Bounds {
    double left, top, right, bottom;
};
Bounds intersection(Bounds a, Bounds b) {
    return {std::max(a.left, b.left), std::max(a.top, b.top), std::min(a.right, b.right), std::min(a.bottom, b.bottom)};
}
bool safe(double v) { return std::isfinite(v) && std::abs(v) <= std::numeric_limits<float>::max(); }
bool safe(Transform t) {
    const double det = t.a * t.d - t.b * t.c;
    return safe(t.a) && safe(t.b) && safe(t.c) && safe(t.d) && safe(t.tx) && safe(t.ty) && std::isfinite(det) &&
           det != 0 && safe(t.d / det) && safe(t.c / det) && safe(t.b / det) && safe(t.a / det);
}
Bounds bounds(Rect r, Transform t, double scale) {
    Bounds result{INFINITY, INFINITY, -INFINITY, -INFINITY};
    for (double x : {double(r.origin.x), double(r.origin.x) + r.size.width})
        for (double y : {double(r.origin.y), double(r.origin.y) + r.size.height}) {
            const double px = (t.a * x + t.c * y + t.tx) * scale, py = (t.b * x + t.d * y + t.ty) * scale;
            result.left = std::min(result.left, px);
            result.right = std::max(result.right, px);
            result.top = std::min(result.top, py);
            result.bottom = std::max(result.bottom, py);
        }
    return result;
}
bool safe(Rect r, Transform t, double scale) {
    if (!safe(double(r.origin.x) + r.size.width) || !safe(double(r.origin.y) + r.size.height)) return false;
    auto b = bounds(r, t, scale);
    return safe(b.left) && safe(b.top) && safe(b.right) && safe(b.bottom);
}
bool rounded(double x, double y, double w, double h, double radius) {
    const double r = std::min(radius, std::min(w, h) * 0.5);
    const double qx = std::abs(x - w * 0.5) - (w * 0.5 - r), qy = std::abs(y - h * 0.5) - (h * 0.5 - r);
    return std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) + std::min(std::max(qx, qy), 0.0) <= r;
}
// Inside the box and outside the hole its border leaves; a border that fills the box leaves none.
bool border_contains(double x, double y, double w, double h, double radius, const Edges& e) {
    if (!rounded(x, y, w, h, radius)) return false;
    const double iw = w - e.left - e.right, ih = h - e.top - e.bottom;
    const double ix = x - e.left, iy = y - e.top;
    return !(iw > 0 && ih > 0 && ix >= 0 && iy >= 0 && ix < iw && iy < ih &&
             rounded(ix, iy, iw, ih, std::max(0.0, radius - std::max({e.top, e.right, e.bottom, e.left}))));
}
// Whether every point within `reach` of (x, y) lies in the hole a border leaves.
bool border_clears(double x, double y, double w, double h, double radius, const Edges& e, double reach) {
    const double iw = w - e.left - e.right, ih = h - e.top - e.bottom;
    const double ix = x - e.left - reach, iy = y - e.top - reach;
    return iw > 2 * reach && ih > 2 * reach && ix >= 0 && iy >= 0 && ix < iw - 2 * reach && iy < ih - 2 * reach &&
           rounded(ix, iy, iw - 2 * reach, ih - 2 * reach,
                   std::max(0.0, std::min(std::max(0.0, radius - std::max({e.top, e.right, e.bottom, e.left})),
                                          std::min(iw, ih) * .5) -
                                     reach));
}
bool fill_contains(double x, double y, double w, double h, double radius, FillShape shape) {
    if (w == 0 || h == 0) return false;
    if (shape == FillShape::rectangle) return rounded(x, y, w, h, radius);
    return std::hypot(2 * x / w - 1, 2 * y / h - 1) <= 1;
}
// Clockwise turns from up around the center to (dx, dy), less the start turn, wrapped into [0, 1];
// 0 at the center itself.
double conic_progress(double dx, double dy, double start) {
    if (dx == 0 && dy == 0) return 0;
    const double turns = std::atan2(dx, -dy) / (2 * std::numbers::pi) - start;
    return turns - std::floor(turns);
}

// A box's gradient, ready to read at box-local positions.
class GradientPaint {
public:
    GradientPaint(const Gradient& gradient, Size size) : kind_(gradient.index()) {
        std::visit(
            [&](const auto& g) {
                stops_.reserve(g.stop_count());
                for (std::size_t i = 0; i < g.stop_count(); ++i) {
                    const auto stop = g.stop(i);
                    auto color = linear(stop.color);
                    for (unsigned c = 0; c < 3; ++c) color[c] *= color[3];
                    stops_.emplace_back(stop.offset, color);
                }
                using G = std::decay_t<decltype(g)>;
                if constexpr (std::is_same_v<G, RadialGradient>) {
                    geometry_ = {double(g.center.x) * size.width, double(g.center.y) * size.height,
                                 double(g.radius.width) * size.width, double(g.radius.height) * size.height};
                } else if constexpr (std::is_same_v<G, ConicGradient>) {
                    geometry_ = {double(g.center.x) * size.width, double(g.center.y) * size.height,
                                 std::fmod(double(g.start_angle), 360.0) / 360, 0};
                } else {
                    const double dx = (double(g.end.x) - g.start.x) * size.width,
                                 dy = (double(g.end.y) - g.start.y) * size.height;
                    const double length2 = dx * dx + dy * dy;
                    geometry_ = {dx / length2, dy / length2,
                                 -(double(g.start.x) * size.width * dx + double(g.start.y) * size.height * dy) /
                                     length2};
                }
            },
            gradient);
    }
    // The premultiplied linear color of the pixel centered at (x, y).
    Pixel at(double x, double y, const detail::PixelSteps& steps) const {
        const auto& g = geometry_;
        const double progress = kind_ == 1   ? std::min(std::hypot((x - g[0]) / g[2], (y - g[1]) / g[3]), 1.0)
                                : kind_ == 2 ? conic_progress(x - g[0], y - g[1], g[2])
                                             : std::clamp(x * g[0] + y * g[1] + g[2], 0.0, 1.0);
        const auto upper = std::upper_bound(stops_.begin(), stops_.end(), progress,
                                            [](double offset, const auto& stop) { return offset < stop.first; });
        Pixel color;
        if (upper == stops_.begin()) {
            color = upper->second;
        } else if (upper == stops_.end()) {
            color = stops_.back().second;
        } else {
            const auto& lower = *(upper - 1);
            const double fraction = (progress - lower.first) / (upper->first - lower.first);
            for (unsigned c = 0; c < 4; ++c) color[c] = lower.second[c] * (1 - fraction) + upper->second[c] * fraction;
        }
        if (kind_ == 2) smooth_rays(color, x - g[0], y - g[1], progress, upper - stops_.begin(), steps);
        return color;
    }

private:
    // Where a sweep's color jumps, at coincident stops and at the start, a pixel on the ray takes the share of each
    // side. Walks from the pixel's own progress both ways, at most half a turn, until the rays miss the pixel. A share
    // never exceeds that of a ray nearer the pixel, so the result stays a mix of the stops' colors. The Vulkan shader
    // does the same in sweepColor.
    void smooth_rays(Pixel& color, double dx, double dy, double progress, std::size_t upper,
                     const detail::PixelSteps& steps) const {
        const double reach = (std::hypot(steps.x.x, steps.y.x) + std::hypot(steps.x.y, steps.y.y)) / 2;
        const double distance = std::hypot(dx, dy);
        if (distance == 0) return; // The center has progress 0 and lies on no side of a ray.
        const std::size_t count = stops_.size();
        for (const bool ahead : {true, false}) {
            // The pair (from, to) of neighbouring stops, seen from the pixel; the last and first meet at the start.
            std::size_t from = ahead ? std::min(upper, count - 1) : std::max<std::size_t>(upper, 1) - 1;
            double wrap = 0, share = .5;
            for (std::size_t i = 0; i < count; ++i) {
                const std::size_t to = ahead ? (from + 1 == count ? 0 : from + 1) : (from == 0 ? count - 1 : from - 1);
                const bool start = ahead ? to == 0 : from == 0;
                const double offset = start ? (ahead ? 1 : 0) : stops_[from].first;
                const double away = ahead ? offset + wrap - progress : progress + wrap - offset;
                // sin(2 pi a) >= 4 a up to a quarter turn, past which a ray is as far as the center.
                if ((ahead ? away > .5 : away >= .5) || distance * std::min(1.0, 4 * away) >= reach) break;
                if ((start || stops_[to].first == offset) && stops_[to].second != stops_[from].second) {
                    share = std::min(share, detail::ray_share(dx, dy, offset + geometry_[2], steps));
                    for (unsigned c = 0; c < 4; ++c)
                        color[c] += (stops_[to].second[c] - stops_[from].second[c]) * share;
                }
                if (start) wrap = 1;
                from = to;
            }
        }
    }

    std::size_t kind_; // The Gradient alternative: linear, radial, conic.
    std::array<double, 4> geometry_{};
    std::vector<std::pair<double, Pixel>> stops_;
};

// Abramowitz and Stegun 7.1.26, |error| <= 1.5e-7; the Vulkan shader evaluates the same polynomial.
double erf_approx(double x) {
    const double a = std::abs(x), t = 1 / (1 + .3275911 * a);
    const double poly = t * (.254829592 + t * (-.284496736 + t * (1.421413741 + t * (-1.453152027 + t * 1.061405429))));
    const double result = 1 - poly * std::exp(-a * a);
    return x < 0 ? -result : result;
}
// Coverage at (x, y) of the rounded box [0, w) x [0, h) convolved with a Gaussian of standard deviation sigma:
// exact along x through erf, integrated along y by the midpoint rule over 16 rows within three deviations. The
// kernel is truncated there and renormalized by its retained mass erf(3 / sqrt 2), so the interior stays opaque.
double gaussian_coverage(double x, double y, double w, double h, double radius, double sigma) {
    const double r = std::min(radius, std::min(w, h) * .5);
    const double low = std::max(0.0, y - 3 * sigma), high = std::min(h, y + 3 * sigma);
    if (!(low < high)) return 0;
    constexpr int rows = 16;
    const double step = (high - low) / rows, scale = 1 / (sigma * std::sqrt(2.0));
    double sum = 0;
    for (int k = 0; k < rows; ++k) {
        const double row = low + (k + .5) * step;
        const double corner = row < r ? r - row : row > h - r ? row - (h - r) : 0;
        const double inset = r - std::sqrt(std::max(0.0, r * r - corner * corner));
        const double span = .5 * (erf_approx((x - inset) * scale) - erf_approx((x - (w - inset)) * scale));
        const double d = (y - row) / sigma;
        sum += std::exp(-.5 * d * d) * span;
    }
    constexpr double retained = .99730020393674;
    return std::clamp(sum * step / (sigma * std::sqrt(2 * std::numbers::pi) * retained), 0.0, 1.0);
}
// Shadow coverage at (x, y), relative to the caster (outer) or the cutout (inset) before spread.
double shadow_coverage(double x, double y, double w, double h, double radius, double softness, double blur,
                       double spread, bool inset) {
    if (spread != 0) {
        const double s = inset ? -spread : spread;
        const double r = std::min(radius, std::min(w, h) * .5);
        x += s;
        y += s;
        w += 2 * s;
        h += 2 * s;
        radius = std::max(0.0, r + s);
        if (!(w > 0 && h > 0)) return inset ? 1 : 0;
    }
    if (blur > 0) {
        const double covered = gaussian_coverage(x, y, w, h, radius, blur * .5);
        return inset ? 1 - covered : covered;
    }
    if (softness == 0) return rounded(x, y, w, h, radius) != inset ? 1 : 0;
    const double r = std::min(radius, std::min(w, h) * .5);
    const double qx = std::abs(x - w * .5) - (w * .5 - r), qy = std::abs(y - h * .5) - (h * .5 - r);
    const double distance = std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) + std::min(std::max(qx, qy), 0.0) - r;
    const double t = std::clamp((inset ? -distance : distance) / softness, 0.0, 1.0);
    return 1 - t * t * (3 - 2 * t);
}
// The share of a pixel inside a hard shadow's caster, or an inset one's cutout, grown by `spread`.
double caster_share(double x, double y, double w, double h, double radius, double spread,
                    const detail::PixelSteps& steps) {
    if (spread != 0) radius = std::max(0.0, std::min(radius, std::min(w, h) * .5) + spread);
    return detail::box_share(x + spread, y + spread, w + 2 * spread, h + 2 * spread, radius, steps);
}
bool outer_contains(double x, double y, double w, double h, Transform t) {
    if (x < 0 || y < 0 || x > w || y > h) return false;
    const double det = t.a * t.d - t.b * t.c;
    // Raster top/left rule in framebuffer space, including mirrored/rotated quads.
    auto included = [](double nx, double ny) { return nx < 0 || (nx == 0 && ny < 0); };
    if (x == 0 && !included(-t.d / det, t.c / det)) return false;
    if (x == w && !included(t.d / det, -t.c / det)) return false;
    if (y == 0 && !included(t.b / det, -t.a / det)) return false;
    if (y == h && !included(-t.b / det, t.a / det)) return false;
    return true;
}
// Source-over in linear light; a premultiplied source already carries its alpha in RGB.
void blend(std::uint8_t* dst, Pixel src, bool premultiplied = false) {
    const double weight = premultiplied ? 1 : src[3];
    for (unsigned c = 0; c < 3; ++c) dst[c] = quantize(encode(src[c] * weight + decode(dst[c] / 255.0) * (1 - src[3])));
    dst[3] = quantize(src[3] + dst[3] / 255.0 * (1 - src[3]));
}
// The same operator into a layer surface of unquantized premultiplied linear color.
void blend(float* dst, Pixel src, bool premultiplied = false) {
    const double weight = premultiplied ? 1 : src[3];
    for (unsigned c = 0; c < 3; ++c) dst[c] = float(src[c] * weight + dst[c] * (1 - src[3]));
    dst[3] = float(src[3] + dst[3] * (1 - src[3]));
}
template<class Image> Pixel sample(const Image& image, double u, double v) {
    // Clamp normalized coordinates before conversion to avoid unsafe integer casts.
    double x = std::clamp(u, 0.0, 1.0) * image.extent.width - 0.5,
           y = std::clamp(v, 0.0, 1.0) * image.extent.height - 0.5;
    const auto ix = static_cast<std::int64_t>(std::floor(x)), iy = static_cast<std::int64_t>(std::floor(y));
    const double fx = x - std::floor(x), fy = y - std::floor(y);
    Pixel p{};
    for (unsigned dy = 0; dy < 2; ++dy)
        for (unsigned dx = 0; dx < 2; ++dx) {
            auto sx = std::clamp<std::int64_t>(ix + dx, 0, image.extent.width - 1);
            auto sy = std::clamp<std::int64_t>(iy + dy, 0, image.extent.height - 1);
            const auto index = (std::size_t(sy) * image.extent.width + std::size_t(sx)) * 4;
            double weight = (dx ? fx : 1 - fx) * (dy ? fy : 1 - fy);
            for (unsigned c = 0; c < 4; ++c) {
                double value = image.pixels[index + c] / 255.0;
                if (c < 3 && image.encoding == CpuImageEncoding::rgba8_srgb) value = decode(value);
                p[c] += value * weight;
            }
        }
    return p;
}
struct State {
    Transform transform;
    Bounds clip;
};
// Pixels whose centers lie inside [low, high) along one axis: ceil(low - 0.5) up to ceil(high - 0.5).
std::uint32_t pixel_edge(double e, std::uint32_t limit) {
    return static_cast<std::uint32_t>(std::clamp(std::ceil(e - 0.5), 0.0, double(limit)));
}
struct PixelRect {
    std::uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool empty() const { return x0 == x1 || y0 == y1; }
    bool contains(std::uint32_t x, std::uint32_t y) const { return x >= x0 && x < x1 && y >= y0 && y < y1; }
    std::size_t offset(std::uint32_t x, std::uint32_t y) const {
        return (std::size_t(y - y0) * (x1 - x0) + (x - x0)) * 4;
    }
    std::size_t size() const { return std::size_t(x1 - x0) * (y1 - y0) * 4; }
};
PixelRect pixels_in(Bounds clip, CaptureExtent extent) {
    PixelRect s{pixel_edge(clip.left, extent.width), pixel_edge(clip.top, extent.height),
                pixel_edge(clip.right, extent.width), pixel_edge(clip.bottom, extent.height)};
    s.x1 = std::max(s.x0, s.x1);
    s.y1 = std::max(s.y0, s.y1);
    return s;
}
// A convex mask shape: a rounded rectangle or an ellipse in local logical coordinates.
struct Mask {
    Transform to_mask; // Device pixels to mask-local logical coordinates.
    Size size;
    double corner_radius;
    FillShape shape = FillShape::rectangle;
};
struct BackdropWork {
    PixelRect output, scratch;
    int radius;
    Mask mask;
};
// A layer clip and the pixels it can reach. Its coverage is computed as a DrawRect's, so a clip covers exactly what that
// fill would.
struct ClipWork {
    PixelRect output;
    Transform t; // Logical mask coordinates to logical target coordinates.
    double scale = 1;
    LayerClip clip;
};
// A layer's mask, whose gradient is read at the center of each pixel. Without a gradient its rectangle is empty.
struct MaskWork {
    std::optional<GradientPaint> gradient;
    Transform to_mask; // Device pixels to mask-local logical coordinates.
    detail::PixelSteps steps;

    double at(std::uint32_t px, std::uint32_t py) const {
        const double x = px + .5, y = py + .5;
        return gradient->at(to_mask.a * x + to_mask.c * y + to_mask.tx, to_mask.b * x + to_mask.d * y + to_mask.ty,
                            steps)[3];
    }
};
// An open layer holds transparent premultiplied linear RGBA until it composes into its parent.
struct Surface {
    PixelRect region;
    std::vector<float> pixels;
    double opacity;
    std::optional<BackdropWork> backdrop;
    std::optional<ClipWork> clip;
    std::optional<MaskWork> mask;
    std::optional<ColorMatrix> color_matrix;
    double blur = 0; // Device pixels.

    // What the layer composes with at a pixel: its opacity through its mask.
    double opacity_at(std::uint32_t x, std::uint32_t y) const { return mask ? opacity * mask->at(x, y) : opacity; }
};
Transform mask_transform(Transform outer, BoxTransform local) {
    return compose(outer, {local.scale.x, 0, 0, local.scale.y, local.translation.x, local.translation.y});
}
// Device pixels a mask's coverage samples can reach: its bounds grown by half a pixel, inside `clip`.
PixelRect mask_pixels(Rect rect, Transform t, Bounds clip, CaptureExtent extent, double scale) {
    auto region = bounds(rect, t, scale);
    // A pixel is partly covered while its square reaches the mask.
    region.left -= .5;
    region.top -= .5;
    region.right += .5;
    region.bottom += .5;
    return pixels_in(intersection(clip, region), extent);
}
detail::PixelSteps pixel_steps(Transform t, double scale) {
    const double k = 1 / ((t.a * t.d - t.b * t.c) * scale);
    return {{t.d * k, -t.c * k}, {-t.b * k, t.a * k}};
}
Mask mask_of(Rect rect, double corner_radius, FillShape shape, Transform t, double scale) {
    const double det = t.a * t.d - t.b * t.c;
    const Transform inv{t.d / det, -t.b / det, -t.c / det, t.a / det};
    const Transform to_mask{inv.a / scale,
                            inv.b / scale,
                            inv.c / scale,
                            inv.d / scale,
                            -inv.a * t.tx - inv.c * t.ty - rect.origin.x,
                            -inv.b * t.tx - inv.d * t.ty - rect.origin.y};
    return {to_mask, rect.size, corner_radius, shape};
}
MaskWork mask_work(const LayerMask& mask, Transform t, double scale) {
    if (mask.rect.size.width == 0 || mask.rect.size.height == 0) return {};
    return {GradientPaint(mask.gradient, mask.rect.size), mask_of(mask.rect, 0, FillShape::rectangle, t, scale).to_mask,
            pixel_steps(t, scale)};
}
std::optional<ClipWork> clip_work(const LayerClip& clip, Transform t, Bounds bounds, CaptureExtent extent,
                                  double scale) {
    if (clip.rect.size.width == 0 || clip.rect.size.height == 0) return ClipWork{};
    return ClipWork{mask_pixels(clip.rect, t, bounds, extent, scale), t, scale, clip};
}
constexpr double max_device_blur = 128;
std::optional<BackdropWork> backdrop_work(const LayerBackdropBlur& blur, Transform t, Bounds clip, PixelRect parent,
                                          CaptureExtent extent, double scale) {
    if (parent.empty() || blur.rect.size.width == 0 || blur.rect.size.height == 0) return {};
    const auto output = mask_pixels(blur.rect, t, clip, extent, scale);
    if (output.empty()) return {};
    const int radius = int(std::min(std::ceil(blur.radius * scale), max_device_blur));
    PixelRect scratch = output;
    scratch.y0 -= std::min(output.y0 - parent.y0, std::uint32_t(radius));
    scratch.y1 += std::min(parent.y1 - output.y1, std::uint32_t(radius));
    return BackdropWork{output, scratch, radius,
                        mask_of(blur.rect, blur.corner_radius, FillShape::rectangle, t, scale)};
}
double mask_coverage(const Mask& mask, double x, double y) {
    const auto& t = mask.to_mask;
    const auto w = mask.size.width, h = mask.size.height;
    if (mask.shape == FillShape::rectangle)
        return detail::box_share(t.a * x + t.c * y + t.tx, t.b * x + t.d * y + t.ty, w, h, mask.corner_radius,
                                 {{t.a, t.c}, {t.b, t.d}});
    const auto contains = [&](double dx, double dy) {
        return fill_contains(t.a * (x + dx) + t.c * (y + dy) + t.tx, t.b * (x + dx) + t.d * (y + dy) + t.ty, w, h,
                             mask.corner_radius, mask.shape);
    };
    // The mask is convex, so coverage of the four outer samples implies coverage of all its samples.
    if (contains(-.375, -.375) && contains(.375, -.375) && contains(-.375, .375) && contains(.375, .375)) return 1;
    int covered = 0;
    for (double dy : {-.375, -.125, .125, .375})
        for (double dx : {-.375, -.125, .125, .375}) covered += contains(dx, dy);
    return covered / 16.0;
}
// Coverage of the device pixel (x, y) by a layer clip.
double clip_coverage(const ClipWork& work, std::uint32_t x, std::uint32_t y) {
    const auto& t = work.t;
    const auto& r = work.clip.rect;
    const double det = t.a * t.d - t.b * t.c, w = r.size.width, h = r.size.height;
    if (work.clip.shape == FillShape::rectangle) {
        const double px = (x + .5) / work.scale - t.tx, py = (y + .5) / work.scale - t.ty;
        return detail::box_share((t.d * px - t.c * py) / det - r.origin.x, (-t.b * px + t.a * py) / det - r.origin.y, w,
                                 h, work.clip.corner_radius, pixel_steps(t, work.scale));
    }
    unsigned covered = 0;
    for (double sy : {-.375, -.125, .125, .375})
        for (double sx : {-.375, -.125, .125, .375}) {
            const double px = (x + .5 + sx) / work.scale - t.tx, py = (y + .5 + sy) / work.scale - t.ty;
            const double lx = (t.d * px - t.c * py) / det - r.origin.x, ly = (-t.b * px + t.a * py) / det - r.origin.y;
            covered += lx >= 0 && ly >= 0 && lx < w && ly < h &&
                       fill_contains(lx, ly, w, h, work.clip.corner_radius, work.clip.shape);
        }
    return covered / 16.0;
}
double device_blur(float radius, double scale) { return std::min(radius * scale, max_device_blur); }
// Sliding box filter along one axis. Repeat the nearest edge texel when the window leaves the surface. The texels just
// outside `radius` count by `fraction`.
template<class Read, class Write>
void blur_line(int first, int end, int low, int high, int radius, Read read, Write write, double fraction = 0) {
    const auto sample = [&](int index) { return read(std::clamp(index, low, high - 1)); };
    Pixel sum{};
    for (int index = first - radius; index <= first + radius; ++index) {
        const auto pixel = sample(index);
        for (unsigned c = 0; c < 4; ++c) sum[c] += pixel[c];
    }
    const double weight = 1.0 / (2 * (radius + fraction) + 1);
    for (int index = first; index < end; ++index) {
        Pixel filtered{};
        const auto added = sample(index + radius + 1);
        if (fraction > 0) {
            const auto before = sample(index - radius - 1);
            for (unsigned c = 0; c < 4; ++c) filtered[c] = (sum[c] + fraction * (before[c] + added[c])) * weight;
        } else {
            for (unsigned c = 0; c < 4; ++c) filtered[c] = sum[c] * weight;
        }
        write(index, filtered);
        if (index + 1 == end) break;
        const auto removed = sample(index - radius);
        for (unsigned c = 0; c < 4; ++c) sum[c] += added[c] - removed[c];
    }
}
Pixel read_pixel(const float* pixel) { return {pixel[0], pixel[1], pixel[2], pixel[3]}; }
Pixel read_pixel(const std::uint8_t* pixel) {
    return {decode(pixel[0] / 255.0), decode(pixel[1] / 255.0), decode(pixel[2] / 255.0), pixel[3] / 255.0};
}
void write_pixel(float* dest, const Pixel& pixel) {
    for (unsigned c = 0; c < 4; ++c) dest[c] = float(pixel[c]);
}
void write_pixel(std::uint8_t* dest, const Pixel& pixel) {
    for (unsigned c = 0; c < 3; ++c) dest[c] = quantize(encode(pixel[c]));
    dest[3] = quantize(pixel[3]);
}
// Recolors a layer's premultiplied pixels in place: its offsets scale with the alpha, and no channel passes it.
void recolor(std::vector<float>& pixels, const ColorMatrix& matrix) {
    const auto& m = matrix.values;
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
        const double r = pixels[i], g = pixels[i + 1], b = pixels[i + 2], a = pixels[i + 3];
        for (std::size_t row = 0; row < 3; ++row)
            pixels[i + row] =
                float(std::clamp(m[row * 4] * r + m[row * 4 + 1] * g + m[row * 4 + 2] * b + m[row * 4 + 3] * a, 0., a));
    }
}
// Blurs a layer's pixels in place. They spread by the radius inside its region, whose edge pixels repeat past it.
void blur_layer(Surface& layer) {
    const auto& region = layer.region;
    PixelRect painted{region.x1, region.y1, region.x0, region.y0};
    const auto* pixel = layer.pixels.data();
    for (auto y = region.y0; y < region.y1; ++y)
        for (auto x = region.x0; x < region.x1; ++x, pixel += 4)
            if (pixel[3] != 0)
                painted = {std::min(painted.x0, x), std::min(painted.y0, y), std::max(painted.x1, x + 1),
                           std::max(painted.y1, y + 1)};
    if (painted.empty()) return;
    const int radius = int(layer.blur);
    const double fraction = layer.blur - radius;
    const auto reach = std::uint32_t(std::ceil(layer.blur));
    const PixelRect output{
        painted.x0 - std::min(painted.x0 - region.x0, reach), painted.y0 - std::min(painted.y0 - region.y0, reach),
        painted.x1 + std::min(region.x1 - painted.x1, reach), painted.y1 + std::min(region.y1 - painted.y1, reach)};
    std::vector<float> horizontal(region.size());
    // The running sums can end a rounding error below zero.
    const auto write = [](float* dest, const Pixel& filtered) {
        for (unsigned c = 0; c < 4; ++c) dest[c] = float(std::max(filtered[c], 0.));
    };
    for (auto y = painted.y0; y < painted.y1; ++y)
        blur_line(
            output.x0, output.x1, region.x0, region.x1, radius,
            [&](int x) { return read_pixel(layer.pixels.data() + region.offset(x, y)); },
            [&](int x, const Pixel& filtered) { write(horizontal.data() + region.offset(x, y), filtered); }, fraction);
    for (auto x = output.x0; x < output.x1; ++x)
        blur_line(
            output.y0, output.y1, region.y0, region.y1, radius,
            [&](int y) { return read_pixel(horizontal.data() + region.offset(x, y)); },
            [&](int y, const Pixel& filtered) { write(layer.pixels.data() + region.offset(x, y), filtered); },
            fraction);
}
template<class Channel> void compose_backdrop(const Surface& layer, Channel* parent, PixelRect parent_region) {
    const auto& work = *layer.backdrop;
    const auto& scratch = work.scratch;
    const auto& output = work.output;
    std::vector<float> horizontal(scratch.size());
    for (auto y = scratch.y0; y < scratch.y1; ++y) {
        blur_line(
            scratch.x0, scratch.x1, parent_region.x0, parent_region.x1, work.radius,
            [&](int x) { return read_pixel(parent + parent_region.offset(x, y)); },
            [&](int x, const Pixel& pixel) { write_pixel(horizontal.data() + scratch.offset(x, y), pixel); });
    }
    // The horizontal pass has sampled all original parent pixels before the first write to that surface.
    for (auto x = output.x0; x < output.x1; ++x) {
        blur_line(
            output.y0, output.y1, scratch.y0, scratch.y1, work.radius,
            [&](int y) { return read_pixel(horizontal.data() + scratch.offset(x, y)); },
            [&](int y, const Pixel& filtered) {
                auto* dest = parent + parent_region.offset(x, y);
                const auto foreground = read_pixel(layer.pixels.data() + layer.region.offset(x, y));
                const double coverage = mask_coverage(work.mask, x + .5, y + .5);
                if (coverage == 0 && foreground == Pixel{}) return;
                const auto original = read_pixel(dest);
                Pixel result{};
                const double opacity = layer.opacity_at(x, y);
                for (unsigned c = 0; c < 4; ++c) {
                    const auto backdrop = std::lerp(original[c], filtered[c], coverage);
                    const auto composed = foreground[c] + backdrop * (1 - foreground[3]);
                    result[c] = std::lerp(original[c], composed, opacity);
                }
                write_pixel(dest, result);
            });
    }
}
template<class F> struct ScopeExit {
    F fn;
    ~ScopeExit() { fn(); }
};
std::vector<Diagnostic> reentrant_capture() {
    return {{"reentrant_capture",
             Severity::error,
             "/capture",
             "Finish the active capture before entering or changing image bindings.",
             {}}};
}
} // namespace

std::vector<Diagnostic> CpuRenderer::bind_image(ImageHandle handle, CpuImage image) {
    std::vector<Diagnostic> errors;
    detail::Checker check(errors);
    if (!handle.value) check.error("invalid_handle", "/image", "Use a nonzero image handle.");
    std::size_t bytes = 0;
    if (!byte_count(image.extent, bytes) || image.pixels.size() != bytes)
        check.error("invalid_image", "/image/pixels",
                    "Supply a positive RGBA extent and exact byte count within 256 MiB.");
    check.enumeration(image.encoding, CpuImageEncoding::rgba8_unorm, "/image/encoding");
    check.enumeration(image.alpha, ImageAlpha::premultiplied, "/image/alpha");
    auto it = images_.find(handle.value);
    if (it != images_.end() && it->second.last_frame > retired_)
        check.error("resource_in_use", "/image", "Retire the last referencing frame before replacing this image.");
    if (it == images_.end() && images_.size() >= max_cpu_images)
        check.error("image_limit", "/image", "At most 64 images may be bound.");
    std::size_t total = bytes;
    for (const auto& [id, bound] : images_)
        if (id != handle.value) {
            if (bound.pixels.size() > max_cpu_pixel_bytes - std::min(total, max_cpu_pixel_bytes)) {
                total = max_cpu_pixel_bytes + 1;
                break;
            }
            total += bound.pixels.size();
        }
    if (total > max_cpu_pixel_bytes)
        check.error("image_limit", "/image/pixels", "Total bound image bytes must fit 256 MiB.");
    if (errors.empty())
        images_.insert_or_assign(
            handle.value,
            Image{image.extent, {image.pixels.begin(), image.pixels.end()}, image.encoding, image.alpha, 0});
    return errors;
}
std::vector<Diagnostic> CpuRenderer::unbind_image(ImageHandle handle) {
    auto it = images_.find(handle.value);
    if (it == images_.end())
        return {{"invalid_handle", Severity::error, "/image", "Bind this handle before removing it.", {}}};
    if (it->second.last_frame > retired_)
        return {{"resource_in_use",
                 Severity::error,
                 "/image",
                 "Retire the last referencing frame before removing this image.",
                 {}}};
    images_.erase(it);
    return {};
}
void CpuRenderer::retire(std::uint64_t frame) { retired_ = std::max(retired_, std::min(frame, submitted_)); }

std::vector<Diagnostic> CpuRenderer::submit(const FrameInfo& frame, const UiDrawList& list) {
    auto scope = profile_stage(profiler_, CpuStage::scalar_raster);
    auto errors = validate(frame);
    auto draw_errors = validate(list);
    errors.insert(errors.end(), draw_errors.begin(), draw_errors.end());
    detail::Checker check(errors);
    auto extent = capture_extent(frame.logical_size, frame.device_scale);
    errors.insert(errors.end(), extent.diagnostics.begin(), extent.diagnostics.end());
    std::size_t bytes = 0;
    if (!byte_count(target_.extent, bytes) || target_.pixels.size() != bytes)
        check.error("invalid_target", "/target", "Set a positive RGBA target with exact byte count within 256 MiB.");
    if (extent && *extent.value != target_.extent)
        check.error("extent_mismatch", "/target/extent", "Target must equal ceil(logical size * scale).");
    if (frame.frame <= submitted_)
        check.error("stale_frame", "/frame", "Use a frame number greater than the last successful submission.");
    if (!errors.empty()) return errors;
    State state{{}, {0, 0, double(target_.extent.width), double(target_.extent.height)}};
    const auto extent_pixels = pixels_in(state.clip, target_.extent);
    std::vector<State> stack;
    std::vector<PixelRect> layer_regions;
    std::uint64_t live_layer_bytes = 0;
    std::uint64_t layers = 0;
    // Compile one settled state per command; all geometry/resources checked before pixels change.
    std::vector<State> states;
    states.reserve(list.commands.size());
    std::vector<std::optional<detail::DevicePath>> paths(list.commands.size());
    detail::BorderBoxes compiled_borders, borders;
    for (std::size_t i = 0; i < list.commands.size(); ++i) {
        const auto path = "/commands/" + std::to_string(i);
        std::visit(
            [&](const auto& command) {
                using T = std::decay_t<decltype(command)>;
                std::optional<T> aligned;
                if constexpr (std::is_same_v<T, PushLayer> || std::is_same_v<T, PushClip>)
                    aligned = detail::snapped(command, state.transform, frame.device_scale, compiled_borders);
                const T& cmd = aligned ? *aligned : command;
                compiled_borders.apply(command, state.transform, frame.device_scale);
                if constexpr (std::is_same_v<T, PushLayer>) {
                    stack.push_back(state);
                    const auto region = pixels_in(state.clip, target_.extent);
                    const auto parent = layer_regions.empty() ? extent_pixels : layer_regions.back();
                    live_layer_bytes += region.size() * sizeof(float);
                    if (live_layer_bytes > max_cpu_pixel_bytes)
                        check.error("layer_limit", path, "Open layer surfaces must fit 256 MiB.");
                    else if (cmd.blur > 0 && cmd.opacity > 0 &&
                             live_layer_bytes + region.size() * sizeof(float) > max_cpu_pixel_bytes)
                        check.error("layer_limit", path + "/blur",
                                    "Open layer surfaces and blur scratch together must fit 256 MiB.");
                    if (const auto& blur = cmd.backdrop_blur; blur && blur->radius > 0 && cmd.opacity > 0) {
                        const auto mapping = mask_transform(state.transform, blur->transform);
                        if (!safe(mapping) || !safe(blur->rect, mapping, frame.device_scale)) {
                            check.error("geometry_overflow", path + "/backdrop_blur/rect",
                                        "Transformed backdrop mask exceeds safe numeric bounds.");
                        } else if (const auto work = backdrop_work(*blur, mapping, state.clip, parent, target_.extent,
                                                                   frame.device_scale);
                                   work &&
                                   live_layer_bytes + work->scratch.size() * sizeof(float) > max_cpu_pixel_bytes) {
                            check.error("layer_limit", path + "/backdrop_blur",
                                        "Open layer surfaces and blur scratch together must fit 256 MiB.");
                        }
                    }
                    if (const auto& clip = cmd.clip) {
                        const auto mapping = mask_transform(state.transform, clip->transform);
                        if (!safe(mapping) || !safe(clip->rect, mapping, frame.device_scale))
                            check.error("geometry_overflow", path + "/clip/rect",
                                        "Transformed layer clip exceeds safe numeric bounds.");
                    }
                    if (const auto& mask = cmd.mask) {
                        const auto mapping = compose(state.transform, mask->transform);
                        if (!safe(mapping) || !safe(mask->rect, mapping, frame.device_scale))
                            check.error("geometry_overflow", path + "/mask/rect",
                                        "Transformed layer mask exceeds safe numeric bounds.");
                    }
                    layer_regions.push_back(region);
                    ++layers;
                } else if constexpr (std::is_same_v<T, PopLayer>) {
                    state = stack.back();
                    stack.pop_back();
                    live_layer_bytes -= layer_regions.back().size() * sizeof(float);
                    layer_regions.pop_back();
                } else if constexpr (std::is_same_v<T, PushTransform>) {
                    stack.push_back(state);
                    state.transform = compose(state.transform, cmd.transform);
                    if (!safe(state.transform))
                        check.error("geometry_overflow", path + "/transform",
                                    "Composed transform must be finite and invertible within float range.");
                } else if constexpr (std::is_same_v<T, PushClip>) {
                    stack.push_back(state);
                    if (!safe(cmd.rect, state.transform, frame.device_scale))
                        check.error("geometry_overflow", path + "/rect",
                                    "Transformed rectangle exceeds safe numeric bounds.");
                    state.clip = intersection(state.clip, bounds(cmd.rect, state.transform, frame.device_scale));
                } else if constexpr (std::is_same_v<T, PopTransform> || std::is_same_v<T, PopClip>) {
                    state = stack.back();
                    stack.pop_back();
                } else if constexpr (std::is_same_v<T, PushBorderBox>) {
                    if (!safe(cmd.rect, state.transform, frame.device_scale))
                        check.error("geometry_overflow", path + "/rect",
                                    "Transformed rectangle exceeds safe numeric bounds.");
                } else if constexpr (std::is_same_v<T, PopBorderBox>) {
                } else if constexpr (std::is_same_v<T, DrawPath>) {
                    const auto& t = state.transform;
                    const double scale = frame.device_scale;
                    auto& prepared = paths[i].emplace();
                    const auto problem = detail::prepare_device_path(
                        cmd.path, cmd.fill.has_value(), cmd.stroke ? &*cmd.stroke : nullptr,
                        {t.a * scale, t.b * scale, t.c * scale, t.d * scale, t.tx * scale, t.ty * scale},
                        {0, 0, target_.extent.width, target_.extent.height}, prepared);
                    if (problem == detail::PathProblem::path_limit)
                        check.error(
                            "path_limit", path + "/path",
                            "The path needs more than 1,048,576 flattened segments or 4,194,304 device edges at this scale.");
                    else if (problem == detail::PathProblem::geometry_overflow)
                        check.error("geometry_overflow", path + "/path",
                                    "Transformed path exceeds safe numeric bounds.");
                    const auto projectable = [&](const auto& paint, const char* name) {
                        if (paint && paint->gradient && !gradient_projection(*paint->gradient, t, scale))
                            check.error("geometry_overflow", path + name,
                                        "Gradient projection exceeds safe numeric bounds.");
                    };
                    projectable(cmd.fill, "/fill/gradient");
                    projectable(cmd.stroke, "/stroke/gradient");
                } else if constexpr (std::is_same_v<T, DrawGlyphRun>) {
                    check.error(
                        "unsupported_command", path,
                        "Prepare glyph atlas images before submission, or use CpuFrameCapture with a GlyphCache.");
                } else {
                    auto rect = cmd.rect;
                    if constexpr (std::is_same_v<T, DrawShadow>)
                        rect = *detail::shadow_bounds(rect, cmd.softness, cmd.inset, cmd.blur, cmd.spread);
                    if (!safe(rect, state.transform, frame.device_scale))
                        check.error("geometry_overflow", path + "/rect",
                                    "Transformed rectangle exceeds safe numeric bounds.");
                    if constexpr (std::is_same_v<T, DrawImage>) {
                        if (!images_.contains(cmd.image.value))
                            check.error("invalid_handle", path + "/image",
                                        "Bind the referenced image before submission.");
                        if (cmd.source.origin.x < 0 || cmd.source.origin.y < 0 ||
                            double(cmd.source.origin.x) + cmd.source.size.width > 1 ||
                            double(cmd.source.origin.y) + cmd.source.size.height > 1)
                            check.error("out_of_range", path + "/source",
                                        "Source rectangle must fit normalized [0,1] coordinates.");
                    }
                }
            },
            list.commands[i]);
        states.push_back(state);
    }
    if (!errors.empty()) return errors;
    std::vector<Surface> surfaces;
    // Source-over at a target pixel into the innermost open layer, or into the target itself.
    const auto paint = [&](std::uint32_t x, std::uint32_t y, Pixel color, bool premultiplied) {
        if (surfaces.empty())
            return blend(target_.pixels.data() + (std::size_t(y) * target_.extent.width + x) * 4, color, premultiplied);
        auto& top = surfaces.back();
        blend(top.pixels.data() + top.region.offset(x, y), color, premultiplied);
    };
    for (std::size_t i = 0; i < list.commands.size(); ++i) {
        const auto& s = states[i];
        std::visit(
            [&](const auto& command) {
                using T = std::decay_t<decltype(command)>;
                const std::optional<T> aligned = detail::snapped(command, s.transform, frame.device_scale, borders);
                const T& cmd = aligned ? *aligned : command;
                borders.apply(command, s.transform, frame.device_scale);
                if constexpr (std::is_same_v<T, PushLayer>) {
                    // Commands inside paint only within this clip, so the surface covers all of them.
                    const auto region = pixels_in(s.clip, target_.extent);
                    const auto parent = surfaces.empty() ? extent_pixels : surfaces.back().region;
                    Surface layer{region, std::vector<float>(region.size()), cmd.opacity};
                    if (const auto& blur = cmd.backdrop_blur; blur && blur->radius > 0 && cmd.opacity > 0)
                        layer.backdrop = backdrop_work(*blur, mask_transform(s.transform, blur->transform), s.clip,
                                                       parent, target_.extent, frame.device_scale);
                    if (const auto& clip = cmd.clip)
                        layer.clip = clip_work(*clip, mask_transform(s.transform, clip->transform), s.clip,
                                               target_.extent, frame.device_scale);
                    if (const auto& mask = cmd.mask)
                        layer.mask = mask_work(*mask, compose(s.transform, mask->transform), frame.device_scale);
                    layer.color_matrix = cmd.color_matrix;
                    layer.blur = device_blur(cmd.blur, frame.device_scale);
                    surfaces.push_back(std::move(layer));
                } else if constexpr (std::is_same_v<T, PopLayer>) {
                    // Compose the premultiplied surface once, scaled by the layer opacity.
                    auto layer = std::move(surfaces.back());
                    surfaces.pop_back();
                    if (layer.opacity == 0 || (layer.mask && !layer.mask->gradient)) return;
                    if (layer.blur > 0) blur_layer(layer);
                    if (layer.color_matrix) recolor(layer.pixels, *layer.color_matrix);
                    PixelRect blurred;
                    if (layer.backdrop) {
                        if (surfaces.empty()) {
                            compose_backdrop(layer, target_.pixels.data(), extent_pixels);
                        } else {
                            auto& parent = surfaces.back();
                            compose_backdrop(layer, parent.pixels.data(), parent.region);
                        }
                        blurred = layer.backdrop->output;
                    }
                    const auto* source = layer.pixels.data();
                    for (auto y = layer.region.y0; y < layer.region.y1; ++y)
                        for (auto x = layer.region.x0; x < layer.region.x1; ++x, source += 4) {
                            if (blurred.contains(x, y)) continue;
                            if (!source[0] && !source[1] && !source[2] && !source[3]) continue;
                            double coverage = layer.opacity_at(x, y);
                            if (layer.clip) {
                                if (!layer.clip->output.contains(x, y)) continue;
                                coverage *= clip_coverage(*layer.clip, x, y);
                            }
                            if (coverage == 0) continue;
                            Pixel color{};
                            for (unsigned c = 0; c < 4; ++c) color[c] = source[c] * coverage;
                            paint(x, y, color, true);
                        }
                } else if constexpr (std::is_same_v<T, DrawPath>) {
                    const auto& prepared = *paths[i];
                    // Fill, then stroke, each over the pixels its samples can reach.
                    const auto draw = [&](const std::vector<detail::PathEdge>& edges, detail::PathBounds b,
                                          FillRule rule, const auto& source) {
                        if (edges.empty() || !detail::paints(source)) return;
                        const Bounds reach{b.left - .5, b.top - .5, b.right + .5, b.bottom + .5};
                        const auto span = pixels_in(intersection(s.clip, reach), target_.extent);
                        if (span.empty()) return;
                        const auto base = linear(source.color);
                        const auto along = source.gradient
                                               ? gradient_projection(*source.gradient, s.transform, frame.device_scale)
                                               : std::nullopt;
                        detail::rasterize_edges(
                            edges, rule, {span.x0, span.y0, span.x1, span.y1},
                            [&](std::uint32_t x, std::uint32_t y, unsigned covered) {
                                // A gradient has one color in a pixel, its center's.
                                auto pixel =
                                    along ? linear(detail::gradient_color(*source.gradient, along->at(x + .5, y + .5)))
                                          : base;
                                pixel[3] *= covered / 16.0;
                                paint(x, y, pixel, false);
                            });
                    };
                    if (cmd.fill) draw(prepared.fill, prepared.fill_bounds, cmd.fill->rule, *cmd.fill);
                    if (cmd.stroke) draw(prepared.stroke, prepared.stroke_bounds, FillRule::nonzero, *cmd.stroke);
                } else if constexpr (std::is_same_v<T, DrawRect> || std::is_same_v<T, DrawBorder> ||
                                     std::is_same_v<T, DrawImage> || std::is_same_v<T, DrawShadow> ||
                                     std::is_same_v<T, DrawStroke>) {
                    auto rect = cmd.rect;
                    if constexpr (std::is_same_v<T, DrawShadow>)
                        rect = *detail::shadow_bounds(rect, cmd.softness, cmd.inset, cmd.blur, cmd.spread);
                    auto physical = bounds(rect, s.transform, frame.device_scale);
                    bool smooth = std::is_same_v<T, DrawStroke>;
                    if constexpr (std::is_same_v<T, DrawRect> || std::is_same_v<T, DrawBorder>) smooth = cmd.antialias;
                    [[maybe_unused]] bool hard_shadow = false;
                    if constexpr (std::is_same_v<T, DrawShadow>) {
                        hard_shadow = cmd.softness == 0 && cmd.blur == 0;
                        smooth = cmd.antialias && (cmd.inset || hard_shadow);
                    }
                    if (smooth) {
                        physical.left -= .5;
                        physical.top -= .5;
                        physical.right += .5;
                        physical.bottom += .5;
                    }
                    auto box = intersection(s.clip, physical);
                    if (box.right <= box.left || box.bottom <= box.top || cmd.rect.size.width == 0 ||
                        cmd.rect.size.height == 0)
                        return;
                    const auto x0 = pixel_edge(box.left, target_.extent.width),
                               x1 = pixel_edge(box.right, target_.extent.width);
                    const auto y0 = pixel_edge(box.top, target_.extent.height),
                               y1 = pixel_edge(box.bottom, target_.extent.height);
                    const auto& t = s.transform;
                    const double det = t.a * t.d - t.b * t.c;
                    // The farthest a pixel's corner lies from its center, in local units, and a little more.
                    const double reach = .501 *
                                         std::max(std::hypot(t.d - t.c, t.a - t.b), std::hypot(t.d + t.c, t.a + t.b)) /
                                         (std::abs(det) * frame.device_scale);
                    const auto steps = pixel_steps(t, frame.device_scale);
                    std::optional<GradientPaint> gradient;
                    if constexpr (std::is_same_v<T, DrawRect> || std::is_same_v<T, DrawBorder> ||
                                  std::is_same_v<T, DrawStroke>)
                        if (cmd.gradient) gradient.emplace(*cmd.gradient, cmd.rect.size);
                    std::optional<GradientPaint> border_gradient; // Of the border drawn over this command later.
                    if constexpr (std::is_same_v<T, DrawRect> || std::is_same_v<T, DrawShadow>)
                        if (cmd.border && cmd.border->gradient)
                            border_gradient.emplace(*cmd.border->gradient, cmd.rect.size);
                    for (auto y = y0; y < y1; ++y)
                        for (auto x = x0; x < x1; ++x) {
                            const double px = (x + 0.5) / frame.device_scale - t.tx,
                                         py = (y + 0.5) / frame.device_scale - t.ty;
                            const double lx = (t.d * px - t.c * py) / det - cmd.rect.origin.x,
                                         ly = (-t.b * px + t.a * py) / det - cmd.rect.origin.y;
                            if constexpr (std::is_same_v<T, DrawShadow>) {
                                if (smooth) {
                                    // Every edge takes its samples below.
                                } else if (cmd.inset) {
                                    if (!outer_contains(lx, ly, cmd.rect.size.width, cmd.rect.size.height, t) ||
                                        !rounded(lx, ly, cmd.rect.size.width, cmd.rect.size.height, cmd.corner_radius))
                                        continue;
                                } else {
                                    const double grow = std::max(0.0, double(cmd.spread) + cmd.softness +
                                                                          detail::shadow_blur_reach * cmd.blur);
                                    if (!outer_contains(lx + grow, ly + grow, double(cmd.rect.size.width) + 2 * grow,
                                                        double(cmd.rect.size.height) + 2 * grow, t))
                                        continue;
                                }
                            } else {
                                if (!smooth && !outer_contains(lx, ly, cmd.rect.size.width, cmd.rect.size.height, t))
                                    continue;
                            }
                            const auto coverage = [&](const auto& contains) {
                                unsigned covered = 0;
                                for (double sy : {-.375, -.125, .125, .375})
                                    for (double sx : {-.375, -.125, .125, .375}) {
                                        const double sample_x = (x + .5 + sx) / frame.device_scale - t.tx;
                                        const double sample_y = (y + .5 + sy) / frame.device_scale - t.ty;
                                        covered +=
                                            contains((t.d * sample_x - t.c * sample_y) / det - cmd.rect.origin.x,
                                                     (-t.b * sample_x + t.a * sample_y) / det - cmd.rect.origin.y);
                                    }
                                return covered / 16.0;
                            };
                            const double box_width = cmd.rect.size.width, box_height = cmd.rect.size.height;
                            // Coverage of the box, less what a border drawn over it later takes.
                            [[maybe_unused]] const auto beneath = [&](double box) {
                                if constexpr (std::is_same_v<T, DrawRect> || std::is_same_v<T, DrawShadow>)
                                    if (cmd.border && box > 0 && box < 1) {
                                        const double ring =
                                            detail::border_share(lx, ly, box_width, box_height, cmd.corner_radius,
                                                                 cmd.border->widths, steps);
                                        return detail::coverage_beneath(box, ring,
                                                                        border_gradient
                                                                            ? border_gradient->at(lx, ly, steps)[3]
                                                                            : cmd.border->alpha);
                                    }
                                return box;
                            };
                            Pixel color;
                            bool premultiplied = false;
                            // The command's gradient or color over its share of the pixel.
                            [[maybe_unused]] const auto cover = [&](Color solid, double share) {
                                premultiplied = gradient.has_value();
                                color = premultiplied ? gradient->at(lx, ly, steps) : linear(solid);
                                color[3] *= share;
                                if (premultiplied)
                                    for (unsigned c = 0; c < 3; ++c) color[c] *= share;
                            };
                            if constexpr (std::is_same_v<T, DrawStroke>) {
                                if (border_clears(lx, ly, box_width, box_height, cmd.corner_radius,
                                                  {cmd.width, cmd.width, cmd.width, cmd.width}, reach))
                                    continue;
                                double share = 0;
                                if (cmd.gap_length == 0) {
                                    const float width =
                                        std::min(cmd.width, std::min(cmd.rect.size.width, cmd.rect.size.height) * .5f);
                                    const double radius =
                                        std::min(double(cmd.corner_radius), std::min(box_width, box_height) * .5);
                                    if (width > 0)
                                        share = detail::border_share(lx, ly, box_width, box_height, radius,
                                                                     {width, width, width, width}, steps);
                                } else
                                    share = coverage([&](double sx, double sy) {
                                        return detail::stroke_contains(
                                            sx, sy, cmd.rect.size.width, cmd.rect.size.height, cmd.corner_radius,
                                            cmd.width, cmd.dash_length, cmd.gap_length, cmd.dash_offset);
                                    });
                                if (share == 0) continue;
                                cover(cmd.color, share);
                            } else if constexpr (std::is_same_v<T, DrawShadow>) {
                                double covered = 0;
                                if (!hard_shadow || !smooth)
                                    covered = shadow_coverage(lx - cmd.offset.x, ly - cmd.offset.y, box_width,
                                                              box_height, cmd.corner_radius, cmd.softness, cmd.blur,
                                                              cmd.spread, cmd.inset);
                                else
                                    covered =
                                        caster_share(lx - cmd.offset.x, ly - cmd.offset.y, box_width, box_height,
                                                     cmd.corner_radius, cmd.inset ? -cmd.spread : cmd.spread, steps);
                                if (smooth && cmd.inset) {
                                    const double share =
                                        detail::box_share(lx, ly, box_width, box_height, cmd.corner_radius, steps);
                                    if (share == 0) continue;
                                    // The part of the box in shadow, or the shadow's strength at the center.
                                    if (hard_shadow) covered = std::max(0.0, share - covered) / share;
                                    covered *= beneath(share);
                                }
                                if (covered == 0) continue;
                                color = linear(cmd.color);
                                color[3] *= covered;
                            } else if constexpr (std::is_same_v<T, DrawImage>) {
                                const auto& bound = images_.at(cmd.image.value);
                                color = sample(
                                    bound, cmd.source.origin.x + lx / cmd.rect.size.width * cmd.source.size.width,
                                    cmd.source.origin.y + ly / cmd.rect.size.height * cmd.source.size.height);
                                auto tint = linear(cmd.tint);
                                for (unsigned c = 0; c < 4; ++c) color[c] *= tint[c];
                                // The straight tint's alpha scales premultiplied RGB as well.
                                premultiplied = bound.alpha == ImageAlpha::premultiplied;
                                if (premultiplied)
                                    for (unsigned c = 0; c < 3; ++c) color[c] *= tint[3];
                            } else {
                                double fill_coverage = 1;
                                if constexpr (std::is_same_v<T, DrawRect>) {
                                    if (smooth && cmd.shape == FillShape::rectangle) {
                                        fill_coverage = beneath(
                                            detail::box_share(lx, ly, box_width, box_height, cmd.corner_radius, steps));
                                        if (fill_coverage == 0) continue;
                                    } else if (smooth) {
                                        const auto inside = [&](double sx, double sy) {
                                            return sx >= 0 && sy >= 0 && sx < cmd.rect.size.width &&
                                                   sy < cmd.rect.size.height &&
                                                   fill_contains(sx, sy, cmd.rect.size.width, cmd.rect.size.height,
                                                                 cmd.corner_radius, cmd.shape);
                                        };
                                        // An ellipse is convex, so the four outer samples decide a whole pixel.
                                        const auto outer = [&](double dx, double dy) {
                                            const double ox = (x + .5 + dx) / frame.device_scale - t.tx;
                                            const double oy = (y + .5 + dy) / frame.device_scale - t.ty;
                                            return inside((t.d * ox - t.c * oy) / det - cmd.rect.origin.x,
                                                          (-t.b * ox + t.a * oy) / det - cmd.rect.origin.y);
                                        };
                                        const bool whole = outer(-.375, -.375) && outer(.375, -.375) &&
                                                           outer(-.375, .375) && outer(.375, .375);
                                        if (!whole) fill_coverage = coverage(inside);
                                        if (fill_coverage == 0) continue;
                                    } else if (!fill_contains(lx, ly, cmd.rect.size.width, cmd.rect.size.height,
                                                              cmd.corner_radius, cmd.shape))
                                        continue;
                                }
                                if constexpr (std::is_same_v<T, DrawBorder>) {
                                    if (!smooth) {
                                        if (!border_contains(lx, ly, box_width, box_height, cmd.corner_radius,
                                                             cmd.widths))
                                            continue;
                                    } else {
                                        if (border_clears(lx, ly, box_width, box_height, cmd.corner_radius, cmd.widths,
                                                          reach))
                                            continue;
                                        fill_coverage = detail::border_share(lx, ly, box_width, box_height,
                                                                             cmd.corner_radius, cmd.widths, steps);
                                        if (fill_coverage == 0) continue;
                                    }
                                }
                                cover(cmd.color, fill_coverage);
                            }
                            paint(x, y, color, premultiplied);
                        }
                }
            },
            list.commands[i]);
    }
    procedural_fallbacks_ = custom_shape_fallbacks_ = layer_effect_fallbacks_ = 0;
    layers_ = layers;
    for (const auto& command : list.commands) {
        if (auto image = std::get_if<DrawImage>(&command)) images_.at(image->image.value).last_frame = frame.frame;
        if (auto rect = std::get_if<DrawRect>(&command)) {
            if (rect->procedural) ++procedural_fallbacks_;
            if (rect->custom_shape) ++custom_shape_fallbacks_;
        }
        if (auto layer = std::get_if<PushLayer>(&command))
            layer_effect_fallbacks_ += layer->effect && layer->opacity > 0;
    }
    submitted_ = frame.frame;
    if (profiler_) {
        profiler_->submitted(frame.frame);
        profiler_->count(WorkCounter::raster_pixels, std::uint64_t(target_.extent.width) * target_.extent.height);
        profiler_->count(WorkCounter::layers, layers);
    }
    return {};
}

std::vector<Diagnostic> CpuFrameCapture::bind_image(ImageHandle handle, CpuImage image) {
    return capturing_ ? reentrant_capture() : renderer_.bind_image(handle, image);
}
std::vector<Diagnostic> CpuFrameCapture::unbind_image(ImageHandle handle) {
    return capturing_ ? reentrant_capture() : renderer_.unbind_image(handle);
}
Result<CapturedImage> CpuFrameCapture::capture(const CaptureRequest& request) {
    if (capturing_) return {{}, reentrant_capture()};
    capturing_ = true;
    ScopeExit entry{[&] { capturing_ = false; }};
    auto extent = capture_extent(request.logical_size, request.device_scale);
    if (!extent) return {{}, std::move(extent.diagnostics)};
    if (*extent.value != request.extent)
        return {{},
                {{"extent_mismatch",
                  Severity::error,
                  "/extent",
                  "Supply the extent computed from logical size and scale.",
                  {}}}};
    if (!request.paint) return {{}, {{"missing_input", Severity::error, "/paint", "Supply a draw list.", {}}}};
    std::size_t bytes = 0;
    if (!byte_count(request.extent, bytes))
        return {{}, {{"capture_limit", Severity::error, "/extent", "CPU target bytes must fit 256 MiB.", {}}}};
    if (renderer_.submitted_ == UINT64_MAX)
        return {{}, {{"out_of_range", Severity::error, "/frame", "CPU frame numbers are exhausted.", {}}}};
    std::optional<GlyphAtlasFrame> atlas;
    std::vector<Diagnostic> diagnostics;
    const auto* list = request.paint;
    bool has_glyphs = std::any_of(list->commands.begin(), list->commands.end(),
                                  [](const auto& c) { return std::holds_alternative<DrawGlyphRun>(c); });
    if (has_glyphs && glyphs_) {
        // Find a free consecutive range, including source handles not bound by the host.
        std::uint64_t first = 1;
        for (;;) {
            bool collision = false;
            bool exhausted = false;
            auto advance = [&](std::uint64_t id) {
                if (id >= first && id - first < 16) {
                    if (id == UINT64_MAX)
                        exhausted = true;
                    else
                        first = id + 1;
                    collision = true;
                }
            };
            if (first > UINT64_MAX - 16)
                return {{}, {{"image_limit", Severity::error, "/images", "No atlas handle range is available.", {}}}};
            for (const auto& [id, image] : renderer_.images_) advance(id);
            for (const auto& command : list->commands) {
                if (auto image = std::get_if<DrawImage>(&command)) advance(image->image.value);
                if (auto rect = std::get_if<DrawRect>(&command); rect && rect->procedural) {
                    const auto& fill = *rect->procedural;
                    const auto reserve_texture = [&](const ProceduralValue& value) {
                        if (auto texture = std::get_if<ImageHandle>(&value)) advance(texture->value);
                    };
                    for (const auto& parameter : fill.parameters) reserve_texture(parameter);
                    if (fill.named_parameters)
                        for (const auto& binding : *fill.named_parameters) reserve_texture(binding.second);
                }
            }
            if (exhausted)
                return {{}, {{"image_limit", Severity::error, "/images", "No atlas handle range is available.", {}}}};
            if (!collision) break;
        }
        auto prepared = prepare_glyph_atlas(*list, *glyphs_, request.device_scale, {first}, {}, profiler_);
        if (!prepared) return {{}, std::move(prepared.diagnostics)};
        diagnostics = std::move(prepared.diagnostics);
        atlas = std::move(*prepared.value);
        list = &atlas->draw_list;
    }
    std::vector<ImageHandle> temporary;
    temporary.reserve(16);
    auto release = [&] {
        for (auto handle : temporary) renderer_.unbind_image(handle);
    };
    ScopeExit resources{[&] {
        renderer_.set_target({});
        release();
    }};
    // All copies precede rendering. Roll back temporary bindings on rejection.
    if (atlas)
        for (const auto& page : atlas->pages) {
            std::vector<std::uint8_t> pixels(page.coverage.size() * 4, 255);
            for (std::size_t i = 0; i < page.coverage.size(); ++i) pixels[i * 4 + 3] = page.coverage[i];
            auto errors =
                renderer_.bind_image(page.image, {{page.size, page.size}, pixels, CpuImageEncoding::rgba8_unorm});
            if (!errors.empty()) return {{}, std::move(errors)};
            temporary.push_back(page.image);
        }
    CapturedImage image{request.extent, CaptureFormat::rgba8_srgb, std::vector<std::uint8_t>(bytes, 0)};
    renderer_.set_target({image.extent, image.pixels});
    const auto frame = renderer_.submitted_ + 1;
    auto errors = renderer_.submit({frame, request.logical_size, request.device_scale}, *list);
    if (!errors.empty()) return {{}, std::move(errors)};
    renderer_.retire(frame);
    return {std::move(image), std::move(diagnostics)};
}
} // namespace kumihimo
