#include <kumihimo/render/external_texture.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include "../detail/checks.hpp"
#include "../detail/layout_snapshot.hpp"
#include "../ui/json_detail.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace kumihimo {
namespace {

std::optional<std::uint32_t> physical(float logical, float scale) {
    const double value = std::ceil(double(logical) * double(scale));
    if (!(value >= 0) || value > double(std::numeric_limits<std::uint32_t>::max())) return std::nullopt;
    return static_cast<std::uint32_t>(value);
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
        const auto width = physical(content.size.width, input.device_scale);
        const auto height = physical(content.size.height, input.device_scale);
        if (!width || !height) {
            errors.push_back({"out_of_range",
                              Severity::error,
                              "/nodes/" + std::to_string(box.node.index) + "/extent",
                              "The physical extent ceil(content size * scale) must fit 32 bits per axis.",
                              {}});
            continue;
        }
        const bool area = content.size.width > 0 && content.size.height > 0;
        const auto shown = box.clip ? intersect(content, *box.clip) : content;
        ExternalTextureRequest request{box.node,
                                       std::get<std::string>(found->second),
                                       external_texture_fit(node),
                                       content,
                                       {*width, *height},
                                       box.visible && opacity[i] > 0 && area && shown.size.width > 0 &&
                                           shown.size.height > 0};
        requests.push_back(std::move(request));
    }
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    return {std::move(requests), {}};
}

std::optional<Point> external_texture_texel(const ExternalTextureRequest& request, const ExternalTexture& texture,
                                            Point point) {
    const auto placement = place_external_texture(request.content, request.fit, texture);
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
    const auto placement = place_external_texture(request.content, request.fit, texture);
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
