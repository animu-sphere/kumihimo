#pragma once

#include <kumihimo/layout/layout_box.hpp>
#include <kumihimo/render/draw_list.hpp>
#include <kumihimo/style/image_handle.hpp>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kumihimo {

// A Box whose `external_texture` property names a texture slot shows an image that the host, or a renderer it
// embeds, produces outside Kumihimo: a 3D viewport, a video frame or another engine's output. The document holds
// only the slot name; the host binds the image for each frame, so no GPU object crosses the core boundary.

// How the image is placed in the Box's content box (`external_texture_fit`; absent: fill).
enum class ExternalTextureFit : std::uint8_t {
    fill,    // Stretched to the content box.
    contain, // Whole image, aspect ratio kept, centered; the rest of the content box shows the Box's own paint.
    cover,   // Content box covered, aspect ratio kept, centered; the image is cropped instead of clipped.
};

// The node's effective `external_texture_fit`; an unknown value, which validation rejects, reads as fill.
ExternalTextureFit external_texture_fit(const UiNode&) noexcept;

// Physical texel extent.
struct TextureExtent {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool operator==(const TextureExtent&) const = default;
};

// One frame's binding of a slot to a host image, passed in PaintInput::external_textures. `image` is the handle
// the host bound with the backend (Vulkan bind_image or CpuRenderer::bind_image), which also fixes its alpha
// convention. `size` is the image's texel extent and `source` the normalized region of it that holds the content,
// so a pooled or oversized target can carry a smaller frame.
struct ExternalTexture {
    std::string name;
    ImageHandle image;
    TextureExtent size;
    Rect source{{0, 0}, {1, 1}};
    // What the host paints over the image, such as diagnostics projected from the producer's scene: above the image,
    // clipped to where it is drawn, and below the Box's inset shadow, border, outline and children. Commands are in
    // logical units from the top left of the Box's content box, where external_texture_point() maps a texel, and fade
    // with the Box's opacity as one group. They follow the draw list rules, so clips, transforms and layers balance.
    // Every Box that shows the slot paints them, whatever its size.
    UiDrawList overlay;
    bool operator==(const ExternalTexture&) const = default;
};

// Nonempty identifier without ASCII controls (`invalid_identifier`), nonzero image (`invalid_handle`), positive
// size (`out_of_range`), a source of positive size inside [0, 1] (`out_of_range`) and a valid overlay, reported under
// /overlay; paths are relative to the binding.
std::vector<Diagnostic> validate(const ExternalTexture&);

// Where the image paints: `destination` in root logical coordinates and `source` in normalized image coordinates,
// as DrawImage takes them. Empty when the content box has no area.
struct ExternalTexturePlacement {
    Rect destination;
    Rect source;
    bool operator==(const ExternalTexturePlacement&) const = default;
};
// Before the image meets device pixels, which the overload below knows.
std::optional<ExternalTexturePlacement> place_external_texture(Rect content, ExternalTextureFit,
                                                               const ExternalTexture&);

// Borrowed for one call; use the same tree/styles/layout snapshot that paint uses.
struct ExternalTextureInput {
    const UiTree* tree = nullptr;
    StyleView styles;
    const LayoutResult* layout = nullptr;
    float device_scale = 1; // Physical pixels per logical unit, as FrameInfo carries it.
};

// What one displayed slot needs from its producer after layout.
struct ExternalTextureRequest {
    NodeHandle node;
    std::string name;
    ExternalTextureFit fit = ExternalTextureFit::fill;
    Rect content; // The Box's content box in root logical coordinates.
    // The most device pixels an image that fills the content box covers per axis, wherever the box lies between pixels:
    // ceil(content size * device_scale), computed in double, with what a border that meets it leaves by being drawn a
    // whole number of pixels wide. Zero for no area.
    TextureExtent extent;
    // Paint can show the image: the Box is visible, its cumulative opacity is nonzero and its content box has area
    // inside its recorded clip. A host may skip producing frames for invisible requests.
    bool visible = false;
    float device_scale = 1; // Of the input.
    // The device pixels such an image covers where the box is now, before the box's transform: at most `extent`, and one
    // less at some fractional places. Empty for no area.
    Rect pixels{};
    bool operator==(const ExternalTextureRequest&) const = default;
};

std::vector<Diagnostic> validate(const ExternalTextureInput&);

// One request per displayed Box with an `external_texture`, in layout preorder. Several Boxes may name the same
// slot; each gets its own request. Fails with validate() diagnostics, or `out_of_range` at /device_scale or
// /nodes/<index>/extent when an extent does not fit 32 bits.
Result<std::vector<ExternalTextureRequest>> external_texture_requests(const ExternalTextureInput&);

// Where the image is drawn at the request's device scale. Along an axis where the binding's source holds as many texels
// as the image covers device pixels, or up to one more, it is drawn at one texel for each pixel: `destination` is then
// those pixels, in root logical units, and `source` whole texels. So a producer sized from the request is neither
// stretched nor blended, and at places where its last row or column has no pixel, that one is left out. Along any other
// axis this is place_external_texture() of the content box, up to the pixels of a border that meets the image.
std::optional<ExternalTexturePlacement> place_external_texture(const ExternalTextureRequest&, const ExternalTexture&);

// The image position under a root logical point in content texels: (0, 0) is the top left of the binding's
// source region and (source.size * size) its bottom right. Empty outside the painted destination, so contain
// letterboxing maps to nothing. Hosts use it to forward pointer input to the producer, for example a camera.
std::optional<Point> external_texture_texel(const ExternalTextureRequest&, const ExternalTexture&, Point);

// Where a content texel is drawn, in the coordinates of ExternalTexture::overlay: logical units from the content box's
// top left. Follows the fit, so a host projects its scene to texels once for every fit. A texel the image does not
// show, outside the source region or cropped by cover, maps outside the drawn image, so a line to it runs the right
// way. Empty when the image is not placed.
std::optional<Point> external_texture_point(const ExternalTextureRequest&, const ExternalTexture&, Point texel);

} // namespace kumihimo
