#include <kumihimo/render/external_texture.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include "../detail/checks.hpp"
#include "../detail/gradient.hpp"
#include "../detail/layout_snapshot.hpp"
#include "../detail/pixel_snap.hpp"
#include "../ui/json_detail.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace kumihimo {
namespace {

// One axis of a border around a content box: the border box and the widths before and after what is inside.
struct Frame {
    float origin, size, before, after;
};
// The most pixels that content fills. Where it meets a border, it also fills what the border leaves of its width by
// being drawn in whole pixels; `frames` are the borders around it, innermost first.
std::optional<std::uint32_t> physical(float origin, float size, float scale, std::span<const Frame> frames) {
    constexpr double same = 1. / 64;
    double low = double(origin) * scale, high = (double(origin) + size) * scale, left = 0;
    for (const auto& frame : frames) {
        const double before = double(frame.before) * scale, after = double(frame.after) * scale;
        const double start = double(frame.origin) * scale, end = (double(frame.origin) + frame.size) * scale;
        if (std::abs(start + before - low) <= same) {
            left += before - detail::SnapAxis::whole(before);
            low = start;
        }
        if (std::abs(end - after - high) <= same) {
            left += after - detail::SnapAxis::whole(after);
            high = end;
        }
    }
    double value = double(size) * double(scale);
    // The sums of a border's edges round, unlike the length alone.
    value = left == 0 || value == 0 ? std::ceil(value) : std::max(std::ceil(value + left - 1e-3), 1.);
    if (!(value >= 0) || value > double(std::numeric_limits<std::uint32_t>::max())) return std::nullopt;
    return static_cast<std::uint32_t>(value);
}
// The borders painted around a box's content, its own first, that the box's transform leaves in place.
std::vector<const LayoutBox*> borders_around(const ExternalTextureInput& input, std::uint32_t index) {
    std::vector<const LayoutBox*> found;
    const auto& transform = input.layout->boxes[index].transform;
    if (!transform.upright()) return found;
    for (auto at = index; at != no_layout_parent; at = input.layout->boxes[at].parent) {
        const auto& box = input.layout->boxes[at];
        const auto& border = box.border;
        if (box.visible && box.transform == transform && detail::shows_border_paint(input.styles[box.node.index]) &&
            (border.top > 0 || border.right > 0 || border.bottom > 0 || border.left > 0))
            found.push_back(&box);
    }
    return found;
}

} // namespace

ExternalTextureFit external_texture_fit(const UiNode& node) noexcept {
    const auto* value = effective_property(node, property_names::external_texture_fit);
    const auto* name = value ? std::get_if<std::string>(value) : nullptr;
    if (name && *name == "contain") return ExternalTextureFit::contain;
    if (name && *name == "cover") return ExternalTextureFit::cover;
    return ExternalTextureFit::fill;
}

std::vector<Diagnostic> validate(const ExternalTexture& texture) {
    std::vector<Diagnostic> errors;
    detail::Checker check(errors);
    const bool controls =
        std::any_of(texture.name.begin(), texture.name.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; });
    if (texture.name.empty() || controls)
        check.error("invalid_identifier", "/name", "Name the slot with a nonempty identifier without controls.");
    else if (!detail::valid_utf8(texture.name))
        check.error("invalid_utf8", "/name", "Use valid UTF-8 text.");
    if (texture.image.value == 0)
        check.error("invalid_handle", "/image", "Use an image handle issued by the host resource system.");
    if (texture.size.width == 0) check.error("out_of_range", "/size/width", "Expected a texel width > 0.");
    if (texture.size.height == 0) check.error("out_of_range", "/size/height", "Expected a texel height > 0.");
    const auto& source = texture.source;
    check.range(source.origin.x, "/source/origin/x", 0, 1, "a normalized coordinate in [0, 1]");
    check.range(source.origin.y, "/source/origin/y", 0, 1, "a normalized coordinate in [0, 1]");
    if (check.finite(source.size.width, "/source/size/width") &&
        (source.size.width <= 0 || double(source.origin.x) + source.size.width > 1))
        check.error("out_of_range", "/source/size/width", "Expected a positive width ending inside [0, 1].");
    if (check.finite(source.size.height, "/source/size/height") &&
        (source.size.height <= 0 || double(source.origin.y) + source.size.height > 1))
        check.error("out_of_range", "/source/size/height", "Expected a positive height ending inside [0, 1].");
    for (auto diagnostic : validate(texture.overlay)) {
        diagnostic.path = "/overlay" + diagnostic.path;
        errors.push_back(std::move(diagnostic));
    }
    return errors;
}

std::optional<ExternalTexturePlacement> place_external_texture(Rect content, ExternalTextureFit fit,
                                                               const ExternalTexture& texture) {
    if (!(content.size.width > 0) || !(content.size.height > 0) || texture.size.width == 0 || texture.size.height == 0)
        return std::nullopt;
    const double width = content.size.width, height = content.size.height;
    const double texels_x = double(texture.size.width) * texture.source.size.width,
                 texels_y = double(texture.size.height) * texture.source.size.height;
    if (!(texels_x > 0) || !(texels_y > 0)) return std::nullopt;
    ExternalTexturePlacement placement{content, texture.source};
    if (fit == ExternalTextureFit::contain) {
        const double scale = std::min(width / texels_x, height / texels_y);
        const double w = texels_x * scale, h = texels_y * scale;
        placement.destination = {
            {float(content.origin.x + (width - w) * .5), float(content.origin.y + (height - h) * .5)},
            {float(w), float(h)}};
    } else if (fit == ExternalTextureFit::cover) {
        const double scale = std::max(width / texels_x, height / texels_y);
        const double w = texture.source.size.width * (width / scale) / texels_x,
                     h = texture.source.size.height * (height / scale) / texels_y;
        placement.source = {{float(texture.source.origin.x + (texture.source.size.width - w) * .5),
                             float(texture.source.origin.y + (texture.source.size.height - h) * .5)},
                            {float(w), float(h)}};
    }
    return placement;
}

std::optional<ExternalTexturePlacement> place_external_texture(const ExternalTextureRequest& request,
                                                               const ExternalTexture& texture) {
    auto placement = place_external_texture(request.content, request.fit, texture);
    if (!placement) return placement;
    const double scale = request.device_scale;
    const DrawImage image{
        placement->destination, texture.image, placement->source,
        {1, 1, 1, 1},           true,          {float(texture.size.width), float(texture.size.height)}};
    // The borders that meet the content box, as the pixels they gave it. An edge that has its own pixel met none.
    detail::InnerBox inner;
    const auto edges = [&](float origin, float size, float pixel, float pixels) -> std::optional<detail::InnerEdges> {
        const detail::InnerEdges at{origin * scale, (double(origin) + size) * scale, pixel, double(pixel) + pixels};
        if (!(pixels > 0) || (at.first == std::ceil(at.low - .5) && at.last == std::ceil(at.high - .5))) return {};
        return at;
    };
    const auto& [origin, size] = request.content;
    inner.x = edges(origin.x, size.width, request.pixels.origin.x, request.pixels.size.width);
    inner.y = edges(origin.y, size.height, request.pixels.origin.y, request.pixels.size.height);
    if (const auto drawn = detail::snapped(image, Affine2D{}, scale, {&inner, 1})) {
        placement->destination = drawn->rect;
        placement->source = drawn->source;
    }
    return placement;
}

std::vector<Diagnostic> validate(const ExternalTextureInput& input) {
    auto errors = detail::validate_layout_snapshot(input.tree, input.styles, input.layout);
    detail::Checker(errors).positive(input.device_scale, "/device_scale");
    return errors;
}

Result<std::vector<ExternalTextureRequest>> external_texture_requests(const ExternalTextureInput& input) {
    auto errors = validate(input);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    const auto& boxes = input.layout->boxes;
    std::vector<float> opacity(boxes.size());
    std::vector<ExternalTextureRequest> requests;
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        const auto& box = boxes[i];
        opacity[i] =
            (box.parent == no_layout_parent ? 1.f : opacity[box.parent]) * input.styles[box.node.index].opacity;
        const auto& node = *input.tree->get(box.node);
        const auto found = node.properties.find(property_names::external_texture);
        if (found == node.properties.end()) continue;
        const auto content = box.content_box();
        const auto around = borders_around(input, std::uint32_t(i));
        std::vector<Frame> across, down;
        for (const auto* outer : around) {
            const auto& [origin, size] = outer->border_box;
            across.push_back({origin.x, size.width, outer->border.left, outer->border.right});
            down.push_back({origin.y, size.height, outer->border.top, outer->border.bottom});
        }
        const auto width = physical(content.origin.x, content.size.width, input.device_scale, across);
        const auto height = physical(content.origin.y, content.size.height, input.device_scale, down);
        if (!width || !height) {
            errors.push_back({"out_of_range",
                              Severity::error,
                              "/nodes/" + std::to_string(box.node.index) + "/extent",
                              "The physical extent of the content box must fit 32 bits per axis.",
                              {}});
            continue;
        }
        const bool area = content.size.width > 0 && content.size.height > 0;
        detail::BorderBoxes borders;
        for (auto outer = around.rbegin(); outer != around.rend(); ++outer)
            borders.apply(PushBorderBox{(*outer)->border_box, (*outer)->border}, Affine2D{}, input.device_scale);
        const auto snap = detail::snap_of(Affine2D{}, input.device_scale, borders);
        const auto x = snap->x.pixels(content.origin.x, content.size.width);
        const auto y = snap->y.pixels(content.origin.y, content.size.height);
        Rect pixels;
        if (area && x && y)
            pixels = {{float(x->first), float(y->first)}, {float(x->last - x->first), float(y->last - y->first)}};
        const auto shown = box.clip ? intersect(content, *box.clip) : content;
        ExternalTextureRequest request{box.node,
                                       std::get<std::string>(found->second),
                                       external_texture_fit(node),
                                       content,
                                       {*width, *height},
                                       box.visible && opacity[i] > 0 && area && shown.size.width > 0 &&
                                           shown.size.height > 0,
                                       input.device_scale,
                                       pixels};
        requests.push_back(std::move(request));
    }
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    return {std::move(requests), {}};
}

std::optional<Point> external_texture_texel(const ExternalTextureRequest& request, const ExternalTexture& texture,
                                            Point point) {
    const auto placement = place_external_texture(request, texture);
    if (!placement) return std::nullopt;
    const auto& to = placement->destination;
    if (!(point.x >= to.origin.x && point.x < double(to.origin.x) + to.size.width && point.y >= to.origin.y &&
          point.y < double(to.origin.y) + to.size.height))
        return std::nullopt;
    const auto& from = placement->source;
    const double u = from.origin.x + (double(point.x) - to.origin.x) / to.size.width * from.size.width;
    const double v = from.origin.y + (double(point.y) - to.origin.y) / to.size.height * from.size.height;
    return Point{float((u - texture.source.origin.x) * texture.size.width),
                 float((v - texture.source.origin.y) * texture.size.height)};
}

std::optional<Point> external_texture_point(const ExternalTextureRequest& request, const ExternalTexture& texture,
                                            Point texel) {
    const auto placement = place_external_texture(request, texture);
    if (!placement) return std::nullopt;
    const auto& to = placement->destination;
    const auto& from = placement->source;
    const double u = texture.source.origin.x + double(texel.x) / texture.size.width;
    const double v = texture.source.origin.y + double(texel.y) / texture.size.height;
    return Point{
        float(double(to.origin.x) - request.content.origin.x + (u - from.origin.x) / from.size.width * to.size.width),
        float(double(to.origin.y) - request.content.origin.y +
              (v - from.origin.y) / from.size.height * to.size.height)};
}

} // namespace kumihimo
