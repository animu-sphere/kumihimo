#pragma once

#include <kumihimo/layout/geometry.hpp>
#include <kumihimo/style/color.hpp>
#include <kumihimo/style/color_matrix.hpp>
#include <kumihimo/style/custom_shape.hpp>
#include <kumihimo/style/fill_shape.hpp>
#include <kumihimo/style/gradient.hpp>
#include <kumihimo/style/image_handle.hpp>
#include <kumihimo/style/layer_effect.hpp>
#include <kumihimo/style/procedural_fill.hpp>
#include <kumihimo/style/vector_path.hpp>
#include <kumihimo/text/text.hpp>
#include <kumihimo/ui/document.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

namespace kumihimo {

// How a bound image's sampled color relates to its alpha; fixed per binding.
// Premultiplied images are blended as premultiplied, without unpremultiplication.
enum class ImageAlpha : std::uint8_t { straight, premultiplied };

// Geometry is in the current transform's logical coordinates. Under an upright transform, renderers paint the
// straight edges of antialiased rounded rectangles, borders, inset and hard shadows, and layer clips on whole device
// pixels; the geometry here, like layout and hit testing, stays continuous.

// The border a later DrawBorder paints over the same rect and corner radius: an antialiased command beneath it leaves
// it the pixels they share, so that they cover the box's edge once.
struct BorderOver {
    Edges widths;
    float alpha = 1;                  // The border color's.
    std::optional<Gradient> gradient; // Its alpha replaces `alpha` when present.
    bool operator==(const BorderOver&) const = default;
};
struct DrawRect {
    Rect rect;
    Color color;
    float corner_radius = 0;
    std::optional<Gradient> gradient; // Replaces color when present.
    FillShape shape = FillShape::rectangle;
    bool antialias = false; // Smooth edges; otherwise the pixel center decides.
    // Runs a backend-registered shader inside the same shape instead of color/gradient. When the
    // backend lacks that shader, color/gradient is the declared fallback (alpha 0 omits the fill).
    std::optional<ProceduralFill> procedural;
    // Replaces the built-in shape's coverage with a backend-registered signed-distance shader; when
    // the backend lacks it, `shape`/`corner_radius` is the declared fallback. It paints color or
    // gradient, or with `procedural` that fill, each part falling back on its own. Optional effects
    // extend past the box on backends that execute the shape.
    std::optional<CustomShape> custom_shape;
    bool parameter_animation_active = false; // Paint requests further frames for sampled parameters.
    std::optional<BorderOver> border;        // Applies to an antialiased rectangle without a custom shape.
    bool operator==(const DrawRect&) const = default;
};
// Border painted inside rect. On device pixels a side is its width rounded down, but at least one pixel.
struct DrawBorder {
    Rect rect;
    Edges widths;
    Color color;
    float corner_radius = 0;
    bool antialias = false;           // Smooth edges; otherwise the pixel center decides.
    std::optional<Gradient> gradient; // Replaces color when present, over the whole rect as in DrawRect.
    bool operator==(const DrawBorder&) const = default;
};
struct DrawImage {
    Rect rect;
    ImageHandle image;
    Rect source{{0, 0}, {1, 1}}; // Normalized image coordinates.
    Color tint{1, 1, 1, 1};
    // Edges that meet a border around the image start at its pixel (PushBorderBox), which stretches the image by up to a
    // pixel. Otherwise it stays in place, as a glyph's does.
    bool joins_border = false;
    // The size of the whole image in texels, or zero. Along an axis where `source` holds as many texels as the image
    // covers device pixels, or up to one more, given it, the image is drawn at one texel for each pixel instead of
    // stretched by the fraction of a pixel that its place leaves.
    Size texels{};
    bool operator==(const DrawImage&) const = default;
};
struct DrawGlyphRun {
    Point origin; // Text box top left; glyph positions are relative to it.
    GlyphRun run;
    Color color;
    bool operator==(const DrawGlyphRun&) const = default;
};
// Intersects the current clip with an axis-aligned rectangle.
struct PushClip {
    Rect rect;
    bool operator==(const PushClip&) const = default;
};
struct PopClip {
    bool operator==(const PopClip&) const = default;
};
// Composes with the current transform: current * transform.
struct PushTransform {
    Affine2D transform;
    bool operator==(const PushTransform&) const = default;
};
struct PopTransform {
    bool operator==(const PopTransform&) const = default;
};
struct DrawShadow {
    Rect rect; // Outer: offset caster. Inset: unshifted rounded clipping box.
    Color color;
    float corner_radius = 0;
    float softness = 0;
    bool inset = false;
    Point offset{};                   // Inset cutout translation; must be zero for outer shadows.
    float blur = 0;                   // Gaussian standard deviation blur / 2; zero, or softness zero.
    float spread = 0;                 // Grows the outer caster or shrinks the inset cutout, with its corner radius.
    bool antialias = false;           // Smooths an inset shadow's box and edges without softness and blur.
    std::optional<BorderOver> border; // Applies to an antialiased inset shadow.
    bool operator==(const DrawShadow&) const = default;
};
// The box a stroke surrounds: the stroke's rect is `box` grown by `offset` plus its width.
struct StrokeAround {
    Rect box;
    float corner_radius = 0; // The box's own radius, clamped to half its smaller side; zero keeps the stroke square.
    float offset = 0;        // From the box to the stroke's inner edge.
    bool operator==(const StrokeAround&) const = default;
};
// Uniform inside stroke with smooth edges. Its edges stay continuous, unless it surrounds a box: on device
// pixels it then keeps one whole width and distance to that box on every side.
struct DrawStroke {
    Rect rect;
    Color color;
    float width = 1;
    float corner_radius = 0;
    float dash_length = 0;
    float gap_length = 0;
    float dash_offset = 0;
    std::optional<StrokeAround> around;
    std::optional<Gradient> gradient; // Replaces color when present, over the whole rect as in DrawRect.
    bool operator==(const DrawStroke&) const = default;
};

// Vector outline in the current transform's logical coordinates. The fill paints first, then the stroke over
// it, each with its own color and 4x4 pixel coverage. Strokes are built in path coordinates, so the current
// transform scales and skews them; curves and round joins are flattened within 1/32 of a device pixel. A path
// without fill or stroke, or whose stroke width is zero, draws nothing.
struct DrawPath {
    VectorPath path;
    std::optional<PathFill> fill;
    std::optional<PathStroke> stroke;
    bool operator==(const DrawPath&) const = default;
};

struct LayerBackdropBlur {
    Rect rect;
    float radius = 0; // Logical units; zero disables the effect.
    float corner_radius = 0;
    BoxTransform transform; // Local mapping of the mask before the current draw-list transform.
    bool operator==(const LayerBackdropBlur&) const = default;
};

// A shape that masks a layer when it composes: rect in the mask's local coordinates, mapped by `transform` and
// then the current draw-list transform. A rectangle rounds its corners by corner_radius (clamped to half the
// smaller side); an ellipse fills the rect and ignores the radius.
struct LayerClip {
    Rect rect;
    float corner_radius = 0;
    FillShape shape = FillShape::rectangle;
    BoxTransform transform;
    bool operator==(const LayerClip&) const = default;
};

// A gradient whose alpha multiplies a layer when it composes; the RGB of its stops counts for nothing. It spans rect,
// in the mask's local coordinates, mapped by `transform` and then the current draw-list transform. The mask has no edge
// of its own: past rect the gradient goes on as its kind defines, so a layer's content there keeps an alpha too. An
// empty rect composes nothing.
struct LayerMask {
    Rect rect;
    Gradient gradient;
    Affine2D transform;
    bool operator==(const LayerMask&) const = default;
};

// Redraws what a layer painted through a registered effect-v1 shader. `rect`, under its own transform and the current
// one, gives the shader its coordinates and, widened by the effect's reach, the region it reads and draws. The request
// carries sampled values: `time` is the shader's, `time_rate` only marks it as moving, and no track remains.
struct LayerEffectPass {
    LayerEffect request;
    Rect rect;
    Affine2D transform;
    bool parameter_animation_active = false; // Whether a track asks for further frames.
    bool operator==(const LayerEffectPass&) const = default;
};

// Starts an isolated offscreen layer. Commands up to the matching PopLayer paint into a transparent surface
// covering the current clip, under the current clip and transform; PopLayer then composes that surface over the
// earlier drawing once, source-over in linear light with every pixel's coverage multiplied by `opacity`. Overlapping
// commands inside a layer therefore blend with each other before the group fades, unlike per-command alpha. The
// layer itself has no geometry: clips and transforms pushed inside it apply to its commands only, and the clip in
// effect at PushLayer limits the surface and its composition. Nested layers compose into their parent layer.
// A backdrop effect filters earlier pixels of the immediate parent surface within its rounded mask. The
// layer's foreground paints over the filtered backdrop, and opacity interpolates the whole result with the parent.
// A clip multiplies every composed pixel by its shape's smooth coverage; a layer takes a clip or a backdrop blur.
// A mask goes with either and multiplies `opacity` at each pixel, so it fades a blurred backdrop with the foreground.
// `blur` softens what the layer painted before all of these, a clip and a mask included, by a radius in logical units of
// the root, whatever the transform. It spreads past what was painted by that radius, inside the clip in effect at
// PushLayer, and samples beyond that clip or the target repeat the nearest pixel inside.
// An effect then redraws the result within its region, and a color matrix recolors that. None of them changes a blurred
// backdrop.
struct PushLayer {
    float opacity = 1; // In [0, 1].
    std::optional<LayerBackdropBlur> backdrop_blur;
    std::optional<LayerClip> clip;
    std::optional<LayerMask> mask;
    std::optional<ColorMatrix> color_matrix;
    float blur = 0; // In [0, 64].
    std::optional<LayerEffectPass> effect;
    bool operator==(const PushLayer&) const = default;
};
struct PopLayer {
    bool operator==(const PopLayer&) const = default;
};

// The box whose border surrounds the commands up to the matching PopBorderBox, in the transform at the push. On device
// pixels a border is a whole number of pixels wide, so its inner edge can lie up to a pixel from where the widths put
// it. Edges of rectangles, borders, shadows, outlined boxes, images that ask for it, clips and layer clips inside that
// lie on that inner edge then start at the same pixel, which leaves neither a gap nor an overlap. It draws nothing by itself.
struct PushBorderBox {
    Rect rect;
    Edges widths;
    bool operator==(const PushBorderBox&) const = default;
};
struct PopBorderBox {
    bool operator==(const PopBorderBox&) const = default;
};

using DrawCommand =
    std::variant<DrawRect, DrawBorder, DrawImage, DrawGlyphRun, PushClip, PopClip, PushTransform, PopTransform,
                 DrawShadow, DrawStroke, PushLayer, PopLayer, DrawPath, PushBorderBox, PopBorderBox>;

// Commands paint in order; later commands appear above earlier ones.
// Clips, transforms and layers share one LIFO stack that must be balanced. Border boxes have a stack of their own,
// balanced within each layer, and may otherwise overlap clips and transforms.
struct UiDrawList {
    std::vector<DrawCommand> commands;
    bool operator==(const UiDrawList&) const = default;
};

inline constexpr std::size_t max_draw_stack_depth = 64;
// Layers open at once; each needs its own surface until it composes.
inline constexpr std::size_t max_draw_layer_depth = 8;

std::vector<Diagnostic> validate(const UiDrawList&);

// True when a procedural fill, custom shape or layer effect in the list requests further frames for shader time
// or parameter animation. A static list needs a frame only after it changes.
// This reports the request, not execution: a backend drawing the static fallback needs no motion frames.
bool time_dependent(const UiDrawList&);
// Like time_dependent(list), but only for motion that can reach `visible`, a rectangle in root logical coordinates,
// normally the viewport. A moving command counts when its bounds meet `visible` after the clips and transforms
// in effect. Its bounds include custom-shape stroke and glow and one logical unit of antialiasing. A moving command
// inside a layer whose accumulated opacity is zero does not count. A clipped, scrolled-out or offscreen command
// requests no frames, so a host can stop presenting while only such commands move. A backdrop blur can sample a
// moving command that lies outside `visible`. When the blur's mask meets `visible`, the list counts as
// time-dependent. Clips and masks are compared as axis-aligned bounds of their transformed rectangles.
// An empty `visible` sees nothing.
bool time_dependent(const UiDrawList&, Rect visible);

} // namespace kumihimo
