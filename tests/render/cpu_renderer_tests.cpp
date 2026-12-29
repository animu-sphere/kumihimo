#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/inspection/offscreen_runner.hpp>
#include "../../src/detail/stroke.hpp"
#include "../check.hpp"
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <tuple>
#include <vector>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;
namespace {
std::array<std::uint8_t, 4> pixel(const CapturedImage& image, unsigned x, unsigned y) {
    const auto i = (std::size_t(y) * image.extent.width + x) * 4;
    return {image.pixels[i], image.pixels[i + 1], image.pixels[i + 2], image.pixels[i + 3]};
}
CapturedImage capture(CpuFrameCapture& renderer, const UiDrawList& list, Size size = {8, 8}, float scale = 1) {
    auto extent = capture_extent(size, scale);
    auto result = renderer.capture({0, size, scale, *extent.value, &list});
    if (!result)
        for (const auto& d : result.diagnostics) std::cerr << d.code << ' ' << d.path << ' ' << d.message << '\n';
    check(bool(result), "CPU capture rejected valid fixture");
    return std::move(*result.value);
}
void pixels_and_geometry() {
    CpuFrameCapture frames;
    UiDrawList list{{DrawRect{{{0, 0}, {8, 8}}, {1, 0, 0, 1}}, DrawRect{{{2, 2}, {4, 4}}, {0, 0, 1, 0.5f}}}};
    auto image = capture(frames, list);
    check(pixel(image, 0, 0) == std::array<std::uint8_t, 4>{255, 0, 0, 255}, "Fill pixels differ");
    check(pixel(image, 3, 3) == std::array<std::uint8_t, 4>{188, 0, 188, 255},
          "Source-over must blend in linear light");
    check(capture(frames, list) == image, "Repeated CPU rendering differs");
    image = capture(frames, {{DrawRect{{{0, 0}, {8, 8}}, {1, 1, 1, 1}, 4}}});
    check(pixel(image, 0, 0)[3] == 0 && pixel(image, 4, 0)[3] == 255, "Circular rounded corner coverage differs");
    image = capture(frames, {{DrawBorder{{{0, 0}, {8, 8}}, {1, 2, 3, 1}, {0, 1, 0, 1}, 0}}});
    check(pixel(image, 0, 3)[1] == 255 && pixel(image, 5, 3)[3] == 0 && pixel(image, 6, 3)[1] == 255 &&
              pixel(image, 4, 4)[3] == 0 && pixel(image, 4, 5)[1] == 255,
          "Unequal inside border widths differ");
    image = capture(frames, {{DrawBorder{{{0, 0}, {8, 8}}, {5, 5, 5, 5}, {1, 1, 1, 1}, 4}}});
    check(pixel(image, 4, 4)[3] == 255 && pixel(image, 0, 0)[3] == 0, "Collapsed inner border or rounded edge differs");
    list = {{PushClip{{{0.6f, 0}, {2, 8}}}, PushTransform{{-1, 0, 0, 1, 8, 0}}, PushClip{{{5.4f, 0}, {2, 8}}},
             DrawRect{{{0, 0}, {8, 8}}, {1, 1, 1, 1}}, PopClip{}, PopTransform{}, PopClip{}}};
    image = capture(frames, list);
    check(pixel(image, 0, 3)[3] == 0 && pixel(image, 1, 3)[3] == 255 && pixel(image, 2, 3)[3] == 255 &&
              pixel(image, 3, 3)[3] == 0,
          "Mirrored nested fractional clips disagree with pixel centers");
    image = capture(frames, {{PushTransform{{1, 0, 0, 1, 3, 0}}, PushTransform{{2, 0, 0, 1, 0, 2}},
                              DrawRect{{{0, 0}, {1, 1}}, {1, 1, 1, 1}}, PopTransform{}, PopTransform{},
                              DrawRect{{{0, 0}, {1, 1}}, {1, 0, 0, 1}}}});
    check(pixel(image, 3, 2)[3] == 255 && pixel(image, 4, 2)[3] == 255 && pixel(image, 0, 0)[0] == 255 &&
              pixel(image, 2, 2)[3] == 0,
          "Transform composition/restoration differs");
    image = capture(frames,
                    {{PushTransform{{0, 1, -1, 0, 4, 0}}, DrawRect{{{0, 0}, {2, 1}}, {1, 1, 1, 1}}, PopTransform{}}});
    check(pixel(image, 3, 0)[3] == 255 && pixel(image, 3, 1)[3] == 255 && pixel(image, 4, 0)[3] == 0,
          "Rotated primitive coverage differs");
    image = capture(frames,
                    {{PushTransform{{0, 1, -1, 0, 4, 0}}, DrawRect{{{0, 0}, {2, 2}}, {1, 1, 1, 1}}, PopTransform{}}},
                    {8, 8}, 1.25f);
    check(pixel(image, 2, 0)[3] == 255 && pixel(image, 5, 0)[3] == 0,
          "Rotated edge at pixel center violates framebuffer top/left rule");
    image = capture(frames,
                    {{PushTransform{{-1, 0, 0, 1, 4, 0}}, DrawRect{{{0, 0}, {2, 2}}, {1, 1, 1, 1}}, PopTransform{}}},
                    {8, 8}, 1.25f);
    check(pixel(image, 2, 0)[3] == 255 && pixel(image, 5, 0)[3] == 0,
          "Mirrored edge at pixel center violates framebuffer top/left rule");
    image = capture(frames,
                    {{PushTransform{{1, 0, 0.5f, 1, 0, 0}}, DrawRect{{{0, 0}, {2, 2}}, {1, 1, 1, 1}}, PopTransform{}}});
    check(pixel(image, 0, 0)[3] == 255 && pixel(image, 0, 1)[3] == 0 && pixel(image, 2, 1)[3] == 255,
          "Skewed primitive coverage differs");
    image = capture(frames, {{DrawRect{{{0, 0}, {1, 1}}, {1, 1, 1, 1}}}}, {2.1f, 2.1f}, 1.5f);
    check(image.extent == CaptureExtent{4, 4} && pixel(image, 0, 0)[3] == 255 && pixel(image, 1, 0)[3] == 0,
          "Fractional scale/half-open edges differ");
}
void strokes() {
    CpuFrameCapture frames;
    DrawStroke thin{{{3.25f, 3.25f}, {9.5f, 7.5f}}, {1, 1, 1, 1}, .5f};
    auto image = capture(frames, {{thin}}, {16, 16});
    check(pixel(image, 7, 3)[3] == 128 && pixel(image, 7, 4)[3] == 0 && pixel(image, 2, 7)[3] == 0 &&
              pixel(image, 3, 7)[3] == 128,
          "Half-pixel strokes must retain half coverage on both axes instead of disappearing");
    thin.width = .25f;
    check(pixel(capture(frames, {{thin}}, {16, 16}), 7, 3)[3] == 64,
          "Quarter-pixel strokes must retain measurable coverage");
    thin.width = .5f;
    check(pixel(capture(frames, {{thin}}, {16, 16}, 1.5f), 11, 4)[3] == 32 &&
              pixel(capture(frames, {{thin}}, {16, 16}, 1.5f), 11, 5)[3] == 159,
          "A stroke across a pixel edge must cover its exact share of both pixels");
    DrawStroke dashed{{{2, 2}, {20, 12}}, {0, 0, 1, 1}, 1, 0, 3, 2};
    image = capture(frames, {{dashed}}, {24, 16});
    check(pixel(image, 4, 2)[3] == 255 && pixel(image, 6, 2)[3] == 0 && pixel(image, 21, 5)[3] == 255 &&
              pixel(image, 21, 6)[3] == 128 && pixel(image, 21, 7)[3] == 0,
          "Dash arclength must continue from the top edge around the corner without restarting on the right");
    dashed.dash_offset = -2;
    const auto shifted = capture(frames, {{dashed}}, {24, 16});
    dashed.dash_offset = 3;
    check(capture(frames, {{dashed}}, {24, 16}) == shifted,
          "Negative dash phases must normalize to the same periodic pattern");
    dashed.corner_radius = 5;
    dashed.width = 1.5f;
    for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
        image = capture(frames, {{dashed}}, {24, 16}, scale);
        check(capture(frames, {{dashed}}, {24, 16}, scale) == image, "Stroke captures must be deterministic");
        const auto clipped = capture(frames, {{PushClip{{{8.25f, 0}, {8, 16}}}, dashed, PopClip{}}}, {24, 16}, scale);
        const auto mirrored =
            capture(frames, {{PushTransform{{-1, 0, 0, 1, 24, 0}}, dashed, PopTransform{}}}, {24, 16}, scale);
        unsigned partial = 0, opaque = 0;
        for (unsigned y = 0; y < image.extent.height; ++y)
            for (unsigned x = 0; x < image.extent.width; ++x) {
                const auto alpha = pixel(image, x, y)[3];
                partial += alpha > 0 && alpha < 255;
                opaque += alpha == 255;
                const double lx = (x + .5) / scale;
                check(pixel(clipped, x, y) ==
                          (lx >= 8.25 && lx < 16.25 ? pixel(image, x, y) : std::array<std::uint8_t, 4>{}),
                      "Clips must trim stroke pixels without moving dash phase or changing clip-edge sampling");
                check(pixel(mirrored, x, y) == pixel(image, image.extent.width - 1 - x, y),
                      "Mirroring must carry the entire rounded dash pattern and coverage");
            }
        check(partial >= 8 && opaque >= 8, "Rounded dashes must retain smooth edge pixels and opaque dash interiors");
        auto solid = dashed;
        solid.gap_length = 0;
        const auto ring = capture(frames, {{solid}}, {24, 16}, scale);
        check(pixel(ring, unsigned(12 * scale), unsigned(8 * scale))[3] == 0,
              "Rounded strokes must leave their center transparent");
        solid.corner_radius = 100;
        const auto clamped = capture(frames, {{solid}}, {24, 16}, scale);
        solid.corner_radius = 6;
        check(capture(frames, {{solid}}, {24, 16}, scale) == clamped,
              "Stroke radii must clamp before inner subtraction");
        solid.width = 100;
        const auto collapsed = capture(frames, {{solid}}, {24, 16}, scale);
        solid.width = 6;
        check(capture(frames, {{solid}}, {24, 16}, scale) == collapsed,
              "Excessive stroke widths must saturate without inverted inner geometry");
    }
    thin.width = .5f;
    thin.color = {0, 0, 1, .5f};
    image = capture(frames, {{DrawRect{{{0, 0}, {16, 16}}, {1, 0, 0, 1}}, thin}}, {16, 16});
    check(pixel(image, 7, 3) == std::array<std::uint8_t, 4>{225, 0, 137, 255},
          "Stroke coverage must attenuate alpha before linear-light source-over blending");
    thin.width = 0;
    check(capture(frames, {{thin}}, {16, 16}) == capture(frames, {}, {16, 16}),
          "Zero-width strokes must paint nothing");
    thin.width = 1;
    thin.rect.size.width = 0;
    check(capture(frames, {{thin}}, {16, 16}) == capture(frames, {}, {16, 16}), "Zero-area strokes must paint nothing");
}

// Transforms that place, mirror, scale, turn and skew a box in a 48-pixel target.
constexpr std::array<Affine2D, 5> placements{Affine2D{1, 0, 0, 1, 3.37f, 4.21f},
                                             Affine2D{-1.3f, 0, 0, .6f, 44.3f, 3.1f},
                                             Affine2D{.8f, .6f, -.6f, .8f, 17.3f, 1.7f},
                                             Affine2D{1, 0, .7f, 1, 2.3f, 3.7f}, Affine2D{.5f, 0, 0, 1.2f, 9.1f, 2.3f}};
// The share of `grid` by `grid` samples of the device pixel (x, y) whose local position `contains` holds.
template<class Contains>
double sampled(const Affine2D& t, float scale, unsigned x, unsigned y, unsigned grid, const Contains& contains) {
    const double det = double(t.a) * t.d - double(t.b) * t.c;
    unsigned covered = 0;
    for (unsigned s = 0; s < grid * grid; ++s) {
        const double px = (x + (s % grid + .5) / grid) / scale - t.tx, py = (y + (s / grid + .5) / grid) / scale - t.ty;
        covered += contains((t.d * px - t.c * py) / det, (t.a * py - t.b * px) / det);
    }
    return double(covered) / (grid * grid);
}
// Dashes take the share of their 4x4 samples in every pixel, whatever pixels in the hole of the stroke are skipped.
void dash_samples() {
    CpuFrameCapture frames;
    constexpr unsigned size = 48;
    unsigned holes = 0;
    for (const float scale : {1.f, 1.5f})
        for (const auto& t : placements)
            for (const Size box : {Size{31.3f, 26.7f}, Size{9.1f, 5.3f}})
                for (const float radius : {0.f, 2.3f, 100.f})
                    for (const float width : {.25f, 1.f, 2.7f, 9.f}) {
                        const DrawStroke stroke{{{}, box}, {1, 1, 1, 1}, width, radius, 2.1f, 1.3f};
                        const float logical = size / scale;
                        const auto image =
                            capture(frames, {{PushTransform{t}, stroke, PopTransform{}}}, {logical, logical}, scale);
                        for (unsigned y = 0; y < size; ++y)
                            for (unsigned x = 0; x < size; ++x) {
                                const double covered = sampled(t, scale, x, y, 4, [&](double lx, double ly) {
                                    return detail::stroke_contains(lx, ly, box.width, box.height, radius, width, 2.1f,
                                                                   1.3f, 0);
                                });
                                check(std::abs(int(pixel(image, x, y)[3]) - int(std::lround(covered * 255))) <= 1,
                                      "A dashed stroke must cover the share of its samples in every pixel");
                                holes += covered == 0;
                            }
                    }
    check(holes > 0, "The strokes must leave holes");
}
// Boxes, borders, solid strokes and rounded clips take the share of each pixel they cover, close to a dense sample grid
// wherever and however they are placed, down to widths far below a pixel.
void exact_coverage() {
    CpuFrameCapture frames;
    constexpr unsigned size = 48;
    const Color white{1, 1, 1, 1};
    const Size box{29.3f, 24.7f};
    struct Shape {
        std::string name;
        DrawCommand command;
        Edges hole; // The widths around the hole.
        double radius;
        bool clip = false;
    };
    std::vector<Shape> shapes;
    for (const float radius : {0.f, .4f, 5.3f, 100.f}) {
        DrawRect fill{{{}, box}, white, radius};
        fill.antialias = true;
        shapes.push_back({"fill", fill, {}, radius});
        shapes.push_back({"clip", DrawRect{{{-1, -1}, {40, 40}}, white}, {}, radius, true});
        const Edges widths{1.3f, 4.1f, 2.2f, .6f};
        shapes.push_back({"border", DrawBorder{{{}, box}, widths, white, radius, true}, widths, radius});
        for (const float w : {.35f, 1.f, 3.1f})
            shapes.push_back(
                {"stroke", DrawStroke{{{}, box}, white, w, radius}, {w, w, w, w}, std::min(radius, box.height / 2)});
    }
    for (const auto& placed : placements)
        for (const auto& [name, command, hole, radius, clip] : shapes) {
            auto t = placed;
            if (t.b == 0 && t.c == 0 && name != "stroke") t.b = 1e-7f; // Keeps the box off whole pixels.
            UiDrawList list{{PushTransform{t}}};
            if (clip) list.commands.push_back(PushLayer{1, std::nullopt, LayerClip{{{}, box}, float(radius)}});
            list.commands.push_back(command);
            if (clip) list.commands.push_back(PopLayer{});
            list.commands.push_back(PopTransform{});
            const auto image = capture(frames, list, {size, size});
            const auto inside = [](double x, double y, double w, double h, double r) {
                r = std::min(r, std::min(w, h) / 2);
                const double qx = std::max(0.0, std::abs(x - w / 2) - (w / 2 - r)),
                             qy = std::max(0.0, std::abs(y - h / 2) - (h / 2 - r));
                return x >= 0 && y >= 0 && x < w && y < h && qx * qx + qy * qy <= r * r;
            };
            const bool ring = name == "border" || name == "stroke";
            const double most = std::max({hole.top, hole.right, hole.bottom, hole.left});
            double squares = 0, worst = 0, ink = 0, expected_ink = 0;
            unsigned edges = 0;
            for (unsigned y = 0; y < size; ++y)
                for (unsigned x = 0; x < size; ++x) {
                    const auto contains = [&](double lx, double ly) {
                        return inside(lx, ly, box.width, box.height, radius) &&
                               !(ring && inside(lx - hole.left, ly - hole.top, box.width - hole.left - hole.right,
                                                box.height - hole.top - hole.bottom, std::max(0.0, radius - most)));
                    };
                    // Most pixels lie wholly in or out, which fewer samples tell.
                    double expected = sampled(t, 1, x, y, 8, contains);
                    const double shown = pixel(image, x, y)[3] / 255.0;
                    if (expected != shown) expected = sampled(t, 1, x, y, 32, contains);
                    ink += shown;
                    expected_ink += expected;
                    if (expected == 0 && shown == 0) continue;
                    if (expected == 1) {
                        check(shown > .995, "A pixel wholly inside " + name + " must be opaque");
                        continue;
                    }
                    squares += (shown - expected) * (shown - expected);
                    worst = std::max(worst, std::abs(shown - expected));
                    ++edges;
                }
            const auto measured = name + " radius " + std::to_string(radius) + ": rms " +
                                  std::to_string(std::sqrt(squares / edges)) + ", worst " + std::to_string(worst) +
                                  ", ink " + std::to_string(ink / expected_ink);
            check(edges > 20 && std::sqrt(squares / edges) < .03 && worst < .15 &&
                      std::abs(ink / expected_ink - 1) < .03,
                  "Coverage differs from dense samples: " + measured);
        }
}
void analytic_fills() {
    CpuFrameCapture frames;
    DrawRect circle{{{1, 1}, {4, 4}}, {1, 1, 1, 1}, 0, {}, FillShape::ellipse, true};
    auto image = capture(frames, {{circle}});
    check(pixel(image, 1, 1)[3] == 96 && pixel(image, 2, 2)[3] == 255 && pixel(image, 0, 0)[3] == 0,
          "Circle must retain exact six-of-sixteen corner coverage");
    circle.corner_radius = 100;
    check(capture(frames, {{circle}}) == image, "Ellipse geometry must not depend on rectangle corner radius");
    circle.antialias = false;
    check(pixel(capture(frames, {{circle}}), 1, 1)[3] == 0,
          "Hard ellipse coverage must remain an explicit center-sampled alternative");
    DrawRect thin{{{1.25f, 1}, {.25f, 4}}, {1, 1, 1, 1}, 0, {}, FillShape::rectangle, true};
    check(pixel(capture(frames, {{thin}}), 1, 2)[3] == 64,
          "Quarter-pixel smooth fills must retain coverage instead of disappearing");
    thin.rect = {{1.5f, 1}, {3, 4}};
    check(pixel(capture(frames, {{thin}}), 1, 2)[3] == 128 && pixel(capture(frames, {{thin}}), 4, 2)[3] == 128,
          "Smooth fill bounds must include both half-pixel coverage fringes");
    DrawRect rounded{{{1, 1}, {4, 4}}, {1, 1, 1, 1}, 100, {}, FillShape::rectangle, true};
    circle.antialias = true;
    const auto dot = capture(frames, {{rounded}});
    for (std::size_t i = 3; i < dot.pixels.size(); i += 4)
        check(std::abs(int(dot.pixels[i]) - int(image.pixels[i])) <= 20,
              "A clamped rounded rectangle must match its inscribed circle within the sampling error");
    for (auto size : {Size{4, 4}, Size{6, 2}, Size{2, 6}})
        for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
            DrawRect ellipse{{{1.25f, 1.25f}, size}, {0, 0, 1, .5f}, 0, {}, FillShape::ellipse, true};
            const auto actual = capture(frames, {{ellipse}}, {10, 10}, scale);
            for (unsigned y = 0; y < actual.extent.height; ++y)
                for (unsigned x = 0; x < actual.extent.width; ++x) {
                    unsigned count = 0;
                    for (unsigned sy = 0; sy < 4; ++sy)
                        for (unsigned sx = 0; sx < 4; ++sx) {
                            const double px = ((x + (sx + .5) / 4) / scale - 1.25) / size.width;
                            const double py = ((y + (sy + .5) / 4) / scale - 1.25) / size.height;
                            count += px >= 0 && px < 1 && py >= 0 && py < 1 &&
                                     (px - .5) * (px - .5) + (py - .5) * (py - .5) <= .25;
                        }
                    check(pixel(actual, x, y)[3] == std::uint8_t(std::lround(count * .5 / 16 * 255)),
                          "Ellipse pixels must match the independent normalized quadratic oracle at four scales");
                }
            auto gradient = ellipse;
            gradient.gradient = LinearGradient{{0, 0}, {1, 0}, {0, 0, 1, .5f}, {0, 0, 1, .5f}};
            check(capture(frames, {{gradient}}, {10, 10}, scale) == actual,
                  "Premultiplied gradient coverage must attenuate RGB and alpha exactly once");
            const auto clipped = capture(frames, {{PushClip{{{3, 0}, {7, 10}}}, ellipse, PopClip{}}}, {10, 10}, scale);
            for (unsigned y = 0; y < actual.extent.height; ++y)
                for (unsigned x = 0; x < actual.extent.width; ++x)
                    check(pixel(clipped, x, y) ==
                              ((x + .5) / scale >= 3 ? pixel(actual, x, y) : std::array<std::uint8_t, 4>{}),
                          "Clips must preserve whole-pixel center trimming and unshifted ellipse coverage");
        }
    circle.rect.size.width = 0;
    check(capture(frames, {{circle}}) == capture(frames, {}), "Empty ellipse must not divide by zero or paint");
}

void procedural_fallbacks() {
    CpuFrameCapture frames;
    DrawRect plain{{{1.25f, 1}, {5.5f, 4}}, {.2f, .6f, .4f, .75f}, 100, {}, FillShape::ellipse, true};
    auto requested = plain;
    requested.procedural = ProceduralFill{"example.wave", {Color{1, 0, 0, 1}}, 2};
    check(capture(frames, {{requested}}) == capture(frames, {{plain}}),
          "The CPU reference must draw the declared fallback, not execute or approximate the shader");
    auto textured = requested;
    textured.procedural->parameters.push_back(ImageHandle{42});
    check(capture(frames, {{textured}}) == capture(frames, {{plain}}),
          "Texture fills fall back on the CPU without sampling or binding their textures");
    requested.color = {};
    check(capture(frames, {{requested}}) == capture(frames, {}), "A transparent fallback must omit the fill");
    requested.gradient = LinearGradient{{0, 0}, {1, 0}, {1, 0, 0, 1}, {0, 0, 1, 1}};
    plain.color = {};
    plain.gradient = requested.gradient;
    check(capture(frames, {{requested}}) == capture(frames, {{plain}}), "A gradient fallback must match its gradient");

    CpuRenderer renderer;
    std::vector<std::uint8_t> pixels(8 * 8 * 4);
    renderer.set_target({{8, 8}, pixels});
    check(renderer.submit({1, {8, 8}, 1}, {{requested, plain, requested}}).empty() &&
              renderer.procedural_fallbacks() == 2,
          "Every procedural request must be reported as a CPU fallback");
    requested.procedural->opacity = 2;
    check(has(renderer.submit({2, {8, 8}, 1}, {{requested}}), "out_of_range", "/commands/0/procedural/opacity") &&
              renderer.procedural_fallbacks() == 2,
          "Rejected submissions must keep the last successful fallback count");
}

void custom_shape_fallbacks() {
    CpuFrameCapture frames;
    DrawRect plain{{{1.25f, 1}, {5.5f, 4}}, {.2f, .6f, .4f, .75f}, 100, {}, FillShape::ellipse, true};
    auto requested = plain;
    requested.custom_shape = CustomShape{"example.blob", {Point{1, 2}}, 2, 1};
    requested.custom_shape->stroke = SdfStroke{2, {1, 0, 0, 1}};
    requested.custom_shape->glow = SdfGlow{3, {0, 1, 0, 1}};
    check(capture(frames, {{requested}}) == capture(frames, {{plain}}),
          "The CPU reference must draw the built-in fallback shape and omit custom effects");
    plain.shape = requested.shape = FillShape::rectangle;
    plain.corner_radius = requested.corner_radius = 1.5f;
    plain.color = requested.color = {};
    plain.gradient = requested.gradient = LinearGradient{{0, 0}, {1, 0}, {1, 0, 0, 1}, {0, 0, 1, 1}};
    check(capture(frames, {{requested}}) == capture(frames, {{plain}}),
          "A gradient custom shape must fall back to the same gradient in the built-in shape");

    CpuRenderer renderer;
    std::vector<std::uint8_t> pixels(8 * 8 * 4);
    renderer.set_target({{8, 8}, pixels});
    check(renderer.submit({1, {8, 8}, 1}, {{requested, plain, requested}}).empty() &&
              renderer.custom_shape_fallbacks() == 2 && renderer.procedural_fallbacks() == 0,
          "Every custom shape request must be reported as a CPU fallback");
    // A procedural fill inside a custom shape: both requests fall back, the declared gradient in the built-in shape.
    requested.procedural = ProceduralFill{"example.wave", {ImageHandle{7}}};
    check(capture(frames, {{requested}}) == capture(frames, {{plain}}),
          "A shaped fill must fall back to the declared paint in the built-in shape without its textures");
    check(renderer.submit({2, {8, 8}, 1}, {{requested}}).empty() && renderer.custom_shape_fallbacks() == 1 &&
              renderer.procedural_fallbacks() == 1,
          "Both requests of a shaped fill must be reported as CPU fallbacks");
    requested.custom_shape->shader = "bad id";
    check(
        has(renderer.submit({3, {8, 8}, 1}, {{requested}}), "invalid_identifier", "/commands/0/custom_shape/shader") &&
            renderer.custom_shape_fallbacks() == 1,
        "Rejected submissions must keep the last successful fallback count");
}

void linear_gradients() {
    CpuFrameCapture frames;
    DrawRect rect{{{0, 0}, {8, 8}}, {}, 3, LinearGradient{{.25f, 0}, {.75f, 0}, {1, 0, 0, 0}, {0, 0, 1, 1}}};
    const auto encode = [](double value) {
        const double srgb = value <= .0031308 ? value * 12.92 : 1.055 * std::pow(value, 1 / 2.4) - .055;
        return static_cast<std::uint8_t>(std::floor(srgb * 255 + .5));
    };
    for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
        const auto image = capture(frames, {{rect}}, {8, 8}, scale);
        check(image == capture(frames, {{rect}}, {8, 8}, scale), "Gradient capture must be deterministic");
        check(pixel(image, 0, 0)[3] == 0, "Gradient must preserve rounded coverage");
        for (unsigned x = 0; x < image.extent.width; ++x) {
            const double t = std::clamp(((x + .5) / scale - 2) / 4, 0.0, 1.0);
            const auto actual = pixel(image, x, image.extent.height / 2);
            check(actual ==
                      std::array<std::uint8_t, 4>{0, 0, encode(t), static_cast<std::uint8_t>(std::floor(t * 255 + .5))},
                  "Transparent stop RGB must not bleed; gradient sampling/clamping must use logical pixel centers");
        }
    }
    rect.corner_radius = 0;
    rect.gradient = LinearGradient{{0, 0}, {1, 0}, {1, 0, 0, 1}, {0, 0, 1, 1}};
    const auto image = capture(frames, {{rect}});
    check(pixel(image, 3, 4) == std::array<std::uint8_t, 4>{encode(.5625), 0, encode(.4375), 255},
          "Opaque stops must interpolate in linear light rather than encoded sRGB");
    const auto mirrored = capture(frames, {{PushTransform{{-1, 0, 0, 1, 8, 0}}, rect, PopTransform{}}});
    for (unsigned x = 0; x < 8; ++x)
        check(pixel(mirrored, x, 4) == pixel(image, 7 - x, 4),
              "Gradient must follow local coordinates under transforms");
    rect.rect.size = {8, 4};
    auto& gradient = std::get<LinearGradient>(*rect.gradient);
    gradient.end = {1, 1};
    const auto diagonal = capture(frames, {{rect}});
    const double t = (3.5 * 8 + 1.5 * 4) / 80;
    check(pixel(diagonal, 3, 1) == std::array<std::uint8_t, 4>{encode(1 - t), 0, encode(t), 255},
          "Diagonal gradient projection must respect the rectangle aspect ratio");
    gradient.end = gradient.start;
    const UiDrawList invalid{{rect}};
    const auto rejected = frames.capture({0, {8, 8}, 1, {8, 8}, &invalid});
    check(!rejected && has(rejected.diagnostics, "degenerate_gradient", "/commands/0/gradient/end"),
          "Invalid gradients must reject before rendering");
    gradient.end = {1, 0};
    rect.rect.size.width = 0;
    check(pixel(capture(frames, {{rect}}), 0, 0)[3] == 0, "Zero-area gradient must emit no pixels");
    rect.rect.size = {8, 8};
    const auto clipped = capture(frames, {{PushClip{{{2.25f, 0}, {3, 8}}}, rect, PopClip{}}});
    check(pixel(clipped, 1, 4)[3] == 0 && pixel(clipped, 2, 4) == pixel(image, 2, 4) && pixel(clipped, 5, 4)[3] == 0,
          "Gradient clipping must preserve the original segment rather than restart at the clip edge");
}

void multi_stop_gradients() {
    CpuFrameCapture frames;
    DrawRect rect{
        {{0, 0}, {8, 8}},
        {},
        0,
        LinearGradient{{0, 0},
                       {1, 0},
                       {},
                       {},
                       {{.25f, {1, 0, 0, 0}}, {.5f, {0, 1, 0, .5f}}, {.5f, {0, 0, 1, .75f}}, {.75f, {1, 1, 1, 1}}}}};
    const auto encode = [](double value) {
        return static_cast<std::uint8_t>(
            std::floor((value <= .0031308 ? value * 12.92 : 1.055 * std::pow(value, 1 / 2.4) - .055) * 255 + .5));
    };
    for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
        const auto image = capture(frames, {{rect}}, {8, 8}, scale);
        const auto mirrored =
            capture(frames, {{PushTransform{{-1, 0, 0, 1, 8, 0}}, rect, PopTransform{}}}, {8, 8}, scale);
        const auto clipped = capture(frames, {{PushClip{{{2.25f, 0}, {3, 8}}}, rect, PopClip{}}}, {8, 8}, scale);
        for (unsigned x = 0; x < image.extent.width; ++x) {
            const double t = (x + .5) / (8 * scale);
            const double a = t < .5 ? std::clamp((t - .25) * 4, 0.0, 1.0) : std::clamp((t - .5) * 4, 0.0, 1.0);
            const double alpha = t < .5 ? .5 * a : .75 + .25 * a;
            const std::array<std::uint8_t, 4> expected{
                t < .5 ? std::uint8_t{0} : encode(a), t < .5 ? encode(.5 * a) : encode(a),
                t < .5 ? std::uint8_t{0} : encode(alpha), static_cast<std::uint8_t>(std::floor(alpha * 255 + .5))};
            check(pixel(image, x, 4) == expected,
                  "Nonuniform stops must clamp outside their range and interpolate premultiplied linear-light colors");
            check(pixel(mirrored, image.extent.width - x - 1, 4) == expected,
                  "Explicit stops must follow local coordinates under reflection");
            if ((x + .5) / scale >= 2.25 && (x + .5) / scale < 5.25)
                check(pixel(clipped, x, 4) == expected, "Clipping must not restart multi-stop interpolation");
            else
                check(pixel(clipped, x, 4)[3] == 0, "Multi-stop fills must respect the clip");
        }
        check(image == capture(frames, {{rect}}, {8, 8}, scale), "Multi-stop capture must be deterministic");
    }
    std::get<LinearGradient>(*rect.gradient).stops = {{0, {1, 0, 0, 1}},      {0, {0, 1, 0, 1}}, {.4375f, {0, 1, 0, 1}},
                                                      {.4375f, {0, 0, 1, 1}}, {1, {0, 0, 1, 1}}, {1, {1, 1, 1, 1}}};
    auto image = capture(frames, {{rect}});
    check(pixel(image, 0, 4) == std::array<std::uint8_t, 4>{0, 255, 0, 255} &&
              pixel(image, 3, 4) == std::array<std::uint8_t, 4>{0, 0, 255, 255},
          "The last coincident stop must win at its exact offset, including endpoint duplicates");
    std::get<LinearGradient>(*rect.gradient).stops = {{.4375f, {1, 0, 0, 1}}, {.4375f, {0, 0, 1, 1}}};
    image = capture(frames, {{rect}});
    check(pixel(image, 2, 4)[0] == 255 && pixel(image, 3, 4)[2] == 255,
          "All-coincident stops must form a hard transition without division by zero");
}

// A border's gradient spans the whole box, whose fill has the same colors, and paints only where the border is.
void border_gradients() {
    CpuFrameCapture frames;
    const Color red{1, 0, 0, 1}, blue{0, 0, 1, 1}, clear{0, 1, 0, 0};
    const std::array<Gradient, 3> gradients{
        LinearGradient{{0, 0}, {1, 1}, red, blue},
        RadialGradient{.center = {.3f, .6f}, .radius = {.7f, .5f}, .stops = {{.1f, red}, {.6f, clear}, {1, blue}}},
        ConicGradient{.center = {.4f, .5f}, .start_angle = 30, .stops = {{0, blue}, {.5f, clear}, {1, red}}}};
    const Rect box{{2, 2}, {12, 10}}; // On whole pixels at every scale below.
    const Edges widths{2, 3, 1, 4};
    for (const auto& gradient : gradients)
        for (const float scale : {1.f, 1.5f, 2.f})
            for (const bool mirrored : {false, true}) {
                const auto draw = [&](DrawCommand command) {
                    return mirrored ? capture(frames, {{PushTransform{{-1, 0, 0, 1, 16, 0}}, command, PopTransform{}}},
                                              {16, 16}, scale)
                                    : capture(frames, {{command}}, {16, 16}, scale);
                };
                const auto fill = draw(DrawRect{box, {}, 0, gradient});
                DrawBorder border{box, widths, {1, 1, 1, 1}, 0};
                const auto solid = draw(border);
                border.gradient = gradient;
                const auto painted = draw(border);
                for (unsigned y = 0; y < painted.extent.height; ++y)
                    for (unsigned x = 0; x < painted.extent.width; ++x)
                        check(pixel(painted, x, y) ==
                                  (pixel(solid, x, y)[3] ? pixel(fill, x, y) : std::array<std::uint8_t, 4>{}),
                              "A border's gradient must show the fill's colors between its edges");
            }
    // A round border with a conic gradient is an arc: opaque right of the center, nothing left of it.
    DrawBorder arc{{{0, 0}, {16, 16}}, {3, 3, 3, 3}, {}, 100, true};
    arc.gradient = ConicGradient{.stops = {{0, red}, {.5f, red}, {.5f, clear}, {1, clear}}};
    auto ring = arc;
    ring.gradient.reset();
    ring.color = red;
    for (const float scale : {1.f, 1.25f, 3.f}) {
        const auto image = capture(frames, {{arc}}, {16, 16}, scale),
                   whole = capture(frames, {{ring}}, {16, 16}, scale);
        for (unsigned y = 0; y < image.extent.height; ++y)
            for (unsigned x = 0; x < image.extent.width; ++x)
                check(pixel(image, x, y) == ((x + .5) / scale > 8 ? pixel(whole, x, y) : std::array<std::uint8_t, 4>{}),
                      "A round border with a conic gradient must paint an arc with smooth sides");
    }
    // What lies beneath gives way by the border's alpha at each pixel.
    const DrawRect white{{{0, 0}, {16, 16}}, {1, 1, 1, 1}};
    const Rect card{{2.3f, 2.3f}, {11.3f, 10.7f}};
    const Edges thin{1, 1, 1, 1};
    const Color black{0, 0, 0, 1}, faint{0, 0, 0, .1f};
    const std::array<Gradient, 3> fading{LinearGradient{{0, 0}, {1, .5f}, black, faint},
                                         RadialGradient{.radius = {.7f, .7f}, .start_color = faint, .end_color = black},
                                         ConicGradient{.stops = {{0, black}, {.5f, faint}, {1, black}}}};
    for (const auto& gradient : fading)
        for (const float scale : {1.f, 1.25f, 2.f}) {
            DrawRect fill{card, black, 5, {}, FillShape::rectangle, true};
            const auto alone = capture(frames, {{white, fill}}, {16, 16}, scale);
            fill.border = BorderOver{thin, 1, gradient};
            DrawShadow inset{card, black, 5, 0, true};
            inset.spread = 100;
            inset.antialias = true;
            inset.border = fill.border;
            const DrawBorder border{card, thin, {}, 5, true, gradient};
            for (const DrawCommand& beneath : {DrawCommand{fill}, DrawCommand{inset}}) {
                const auto both = capture(frames, {{white, beneath, border}}, {16, 16}, scale);
                for (std::size_t i = 0; i < both.pixels.size(); ++i)
                    check(std::abs(int(both.pixels[i]) - int(alone.pixels[i])) <= 1,
                          "A gradient border of the fill's color must leave the shape of the fill alone");
            }
        }
    const Gradient degenerate = LinearGradient{{0, 0}, {0, 0}, red, blue};
    arc.gradient = degenerate;
    DrawRect under{card, black, 5, {}, FillShape::rectangle, true};
    under.border = BorderOver{thin, 1, degenerate};
    const UiDrawList invalid{{arc, under}};
    const auto errors = validate(invalid);
    check(has(errors, "degenerate_gradient", "/commands/0/gradient/end") &&
              has(errors, "degenerate_gradient", "/commands/1/border/gradient/end"),
          "A border's invalid gradient must be reported where it is");
}

// A stroke's gradient spans its outer rectangle, whose fill has the same colors, and paints only where the stroke is.
void stroke_gradients() {
    CpuFrameCapture frames;
    const Color red{1, 0, 0, 1}, blue{0, 0, 1, 1}, clear{0, 1, 0, 0};
    const std::array<Gradient, 3> gradients{
        LinearGradient{{0, 0}, {1, 1}, red, blue},
        RadialGradient{.center = {.3f, .6f}, .radius = {.7f, .5f}, .stops = {{.1f, red}, {.6f, clear}, {1, blue}}},
        ConicGradient{.center = {.4f, .5f}, .start_angle = 30, .stops = {{0, blue}, {.5f, clear}, {1, red}}}};
    const Rect box{{2, 2}, {12, 10}}; // With the width, on whole pixels at every scale below.
    for (const auto& gradient : gradients)
        for (const float scale : {1.f, 1.5f, 2.f})
            for (const bool mirrored : {false, true}) {
                const auto draw = [&](DrawCommand command) {
                    return mirrored ? capture(frames, {{PushTransform{{-1, 0, 0, 1, 16, 0}}, command, PopTransform{}}},
                                              {16, 16}, scale)
                                    : capture(frames, {{command}}, {16, 16}, scale);
                };
                const auto fill = draw(DrawRect{box, {}, 0, gradient});
                DrawStroke stroke{box, {1, 1, 1, 1}, 2};
                const auto solid = draw(stroke);
                stroke.gradient = gradient;
                const auto painted = draw(stroke);
                for (unsigned y = 0; y < painted.extent.height; ++y)
                    for (unsigned x = 0; x < painted.extent.width; ++x)
                        check(pixel(painted, x, y) ==
                                  (pixel(solid, x, y)[3] ? pixel(fill, x, y) : std::array<std::uint8_t, 4>{}),
                              "A stroke's gradient must show the fill's colors between its edges");
            }
    // A gradient of one color is that color, for partly covered pixels, dashes and outlines of a snapped box too.
    const Color paint{.2f, .5f, .9f, .6f};
    DrawStroke dashed{{{1.3f, 1.7f}, {13.1f, 11.3f}}, paint, 1.7f, 4, 3, 2, 1};
    auto smooth = dashed;
    smooth.gap_length = 0;
    auto around = smooth;
    around.around = StrokeAround{{{4.3f, 4.7f}, {7.1f, 5.3f}}, 2, 1.3f};
    for (auto stroke : {dashed, smooth, around})
        for (const float scale : {1.f, 1.25f, 3.f}) {
            stroke.gradient.reset();
            const auto solid = capture(frames, {{stroke}}, {16, 16}, scale);
            stroke.gradient = ConicGradient{.start_color = paint, .end_color = paint};
            const auto painted = capture(frames, {{stroke}}, {16, 16}, scale);
            for (std::size_t i = 0; i < painted.pixels.size(); ++i)
                check(std::abs(int(painted.pixels[i]) - int(solid.pixels[i])) <= 1,
                      "A gradient of one color must cover a stroke as that color does");
        }
}

void radial_gradients() {
    CpuFrameCapture frames;
    DrawRect rect{{{0, 0}, {16, 8}}, {}, 0, RadialGradient{{.25f, .5f}, {.5f, .5f}, {1, 0, 0, 0}, {0, 0, 1, 1}}};
    const auto encode = [](double value) {
        return static_cast<std::uint8_t>(
            std::floor((value <= .0031308 ? value * 12.92 : 1.055 * std::pow(value, 1 / 2.4) - .055) * 255 + .5));
    };
    for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
        const auto image = capture(frames, {{rect}}, {16, 8}, scale);
        for (unsigned y = 0; y < image.extent.height; ++y)
            for (unsigned x = 0; x < image.extent.width; ++x) {
                const double t = std::min(std::hypot(((x + .5) / scale - 4) / 8, ((y + .5) / scale - 4) / 4), 1.0);
                check(pixel(image, x, y) ==
                          std::array<std::uint8_t, 4>{0, 0, encode(t),
                                                      static_cast<std::uint8_t>(std::floor(t * 255 + .5))},
                      "Radial interpolation must use elliptical local distance, clamp and premultiplied linear colors");
            }
        check(image == capture(frames, {{rect}}, {16, 8}, scale), "Radial captures must be deterministic");
        const auto mirrored =
            capture(frames, {{PushTransform{{-1, 0, 0, 1, 16, 0}}, rect, PopTransform{}}}, {16, 8}, scale);
        for (unsigned x = 0; x < image.extent.width; ++x)
            check(pixel(mirrored, x, 3) == pixel(image, image.extent.width - 1 - x, 3),
                  "Radial centers and radii must follow the local transform");
        const auto clipped = capture(frames, {{PushClip{{{4, 0}, {8, 8}}}, rect, PopClip{}}}, {16, 8}, scale);
        const auto cx = static_cast<unsigned>(6 * scale), cy = static_cast<unsigned>(4 * scale);
        check(pixel(clipped, cx, cy) == pixel(image, cx, cy) && pixel(clipped, 0, cy)[3] == 0,
              "Clipping must not recenter a radial fill");
    }
    rect.rect.size = {8, 8};
    rect.gradient =
        RadialGradient{.center = {.0625f, .0625f},
                       .radius = {.5f, .25f},
                       .stops = {{.25f, {1, 0, 0, 1}}, {.5f, {0, 1, 0, 1}}, {.5f, {0, 0, 1, 1}}, {.75f, {1, 1, 1, 1}}}};
    auto image = capture(frames, {{rect}});
    check(pixel(image, 0, 0) == std::array<std::uint8_t, 4>{255, 0, 0, 255} &&
              pixel(image, 2, 0) == std::array<std::uint8_t, 4>{0, 0, 255, 255} &&
              pixel(image, 0, 1) == pixel(image, 2, 0) &&
              pixel(image, 7, 7) == std::array<std::uint8_t, 4>{255, 255, 255, 255},
          "Radial stops must clamp and the last coincident color must win at an exact elliptical radius");
    auto& radial = std::get<RadialGradient>(*rect.gradient);
    radial.stops = {{.5f, {1, 0, 0, 1}}, {.5f, {0, 0, 1, 1}}};
    image = capture(frames, {{rect}});
    check(pixel(image, 1, 0)[0] == 255 && pixel(image, 2, 0)[2] == 255,
          "All-coincident radial stops must form a hard transition");
    radial = RadialGradient{{.5f, .5f}, {.5f, .5f}, {1, 0, 0, 1}, {0, 0, 1, 1}};
    rect.corner_radius = 3;
    image = capture(frames, {{rect, DrawBorder{rect.rect, {1, 1, 1, 1}, {0, 1, 0, 1}, 3}}});
    check(pixel(image, 0, 0)[3] == 0 && pixel(image, 4, 0)[1] == 255 && pixel(image, 4, 4)[1] == 0,
          "Radial fills must retain rounded coverage and inside border order");
    radial.radius.width = 0;
    const UiDrawList invalid{{rect}};
    const auto rejected = frames.capture({0, {8, 8}, 1, {8, 8}, &invalid});
    check(!rejected && has(rejected.diagnostics, "out_of_range", "/commands/0/gradient/radius/width"),
          "Degenerate radial geometry must reject before rendering");
    radial.radius.width = .5f;
    rect.rect.size.width = 0;
    check(pixel(capture(frames, {{rect}}), 0, 0)[3] == 0, "Zero-area radial fills must paint nothing");
}

void conic_gradients() {
    CpuFrameCapture frames;
    // Starts pointing right; angles are logical, so the 2:1 box does not skew them.
    DrawRect rect{{{0, 0}, {16, 8}}, {}, 0, ConicGradient{{.25f, .5f}, 90, {1, 0, 0, 0}, {0, 0, 1, 1}}};
    const auto encode = [](double value) {
        return static_cast<std::uint8_t>(
            std::floor((value <= .0031308 ? value * 12.92 : 1.055 * std::pow(value, 1 / 2.4) - .055) * 255 + .5));
    };
    for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
        const auto image = capture(frames, {{rect}}, {16, 8}, scale);
        for (unsigned y = 0; y < image.extent.height; ++y)
            for (unsigned x = 0; x < image.extent.width; ++x) {
                const double turns =
                    std::atan2((x + .5) / scale - 4, -((y + .5) / scale - 4)) / (2 * std::numbers::pi) - .25;
                const double t = turns - std::floor(turns);
                check(pixel(image, x, y) ==
                          std::array<std::uint8_t, 4>{0, 0, encode(t),
                                                      static_cast<std::uint8_t>(std::floor(t * 255 + .5))},
                      "Conic interpolation must sweep clockwise in logical angles from the start angle");
            }
        check(image == capture(frames, {{rect}}, {16, 8}, scale), "Conic captures must be deterministic");
        const auto mirrored =
            capture(frames, {{PushTransform{{-1, 0, 0, 1, 16, 0}}, rect, PopTransform{}}}, {16, 8}, scale);
        for (unsigned x = 0; x < image.extent.width; ++x)
            check(pixel(mirrored, x, 2) == pixel(image, image.extent.width - 1 - x, 2),
                  "Conic centers and angles must follow the local transform");
        const auto clipped = capture(frames, {{PushClip{{{4, 0}, {8, 8}}}, rect, PopClip{}}}, {16, 8}, scale);
        const auto cx = static_cast<unsigned>(6 * scale), cy = static_cast<unsigned>(2 * scale);
        check(pixel(clipped, cx, cy) == pixel(image, cx, cy) && pixel(clipped, 0, cy)[3] == 0,
              "Clipping must not recenter a conic fill");
        auto& conic = std::get<ConicGradient>(*rect.gradient);
        for (float angle : {450.f, -270.f}) {
            conic.start_angle = angle;
            check(capture(frames, {{rect}}, {16, 8}, scale) == image, "Conic start angles must wrap by whole turns");
        }
        conic.start_angle = 90;
    }
    // Pixel (4, 4) has its center on the gradient center; its neighbours lie at whole quarter turns.
    rect.rect.size = {8, 8};
    rect.gradient = ConicGradient{.center = {.5625f, .5625f}, .start_color = {1, 0, 0, 1}, .end_color = {0, 0, 1, 1}};
    auto image = capture(frames, {{rect}});
    const std::array<std::uint8_t, 4> both{encode(.5), 0, encode(.5), 255};
    check(pixel(image, 4, 4) == std::array<std::uint8_t, 4>{255, 0, 0, 255}, "The center must have progress 0");
    check(pixel(image, 4, 3) == both && pixel(image, 4, 0) == both && pixel(image, 3, 0)[0] < 128 &&
              pixel(image, 5, 0)[2] < 128,
          "A sweep must mix its last and first colors on the pixels that its start divides, and only there");
    check(pixel(image, 4, 5) == std::array<std::uint8_t, 4>{encode(.5), 0, encode(.5), 255},
          "The direction opposite the start must have progress one half");
    auto& conic = std::get<ConicGradient>(*rect.gradient);
    conic.stops = {{.25f, {1, 0, 0, 1}}, {.25f, {0, 0, 1, 1}}};
    image = capture(frames, {{rect}});
    check(pixel(image, 7, 4) == both && pixel(image, 4, 0) == both && pixel(image, 3, 4)[2] == 255 &&
              pixel(image, 7, 0)[0] == 255,
          "Conic stops must clamp, and a pixel that a hard stop or the start halves must take both colors");
    conic = ConicGradient{{.5f, .5f}, 0, {1, 0, 0, 1}, {0, 0, 1, 1}};
    rect.corner_radius = 3;
    image = capture(frames, {{rect, DrawBorder{rect.rect, {1, 1, 1, 1}, {0, 1, 0, 1}, 3}}});
    check(pixel(image, 0, 0)[3] == 0 && pixel(image, 4, 0)[1] == 255 && pixel(image, 4, 4)[1] == 0,
          "Conic fills must retain rounded coverage and inside border order");
    conic.start_angle = std::numeric_limits<float>::quiet_NaN();
    conic.center.x = 2;
    const UiDrawList invalid{{rect}};
    const auto rejected = frames.capture({0, {8, 8}, 1, {8, 8}, &invalid});
    check(!rejected && has(rejected.diagnostics, "invalid_number", "/commands/0/gradient/start_angle") &&
              has(rejected.diagnostics, "out_of_range", "/commands/0/gradient/center/x"),
          "Invalid conic geometry must reject before rendering");
    conic = ConicGradient{{.5f, .5f}, 0, {1, 0, 0, 1}, {0, 0, 1, 1}};
    rect.rect.size.width = 0;
    check(pixel(capture(frames, {{rect}}), 0, 0)[3] == 0, "Zero-area conic fills must paint nothing");
}

// Hard stops of a sweep, against the share of 32x32 points of each pixel.
void conic_edges() {
    CpuFrameCapture frames;
    const Color red{1, 0, 0, 1}, clear{0, 0, 1, 0};
    constexpr double side = 20, cx = .47 * side, cy = .55 * side;
    const auto draw = [&](double from, double to, Affine2D t, float scale, bool ring) {
        const float a = float(from), b = float(to);
        const ConicGradient sweep{.center = {.47f, .55f},
                                  .start_angle = 17,
                                  .stops = {{0, clear}, {a, clear}, {a, red}, {b, red}, {b, clear}}};
        const Rect box{{0, 0}, {float(side), float(side)}};
        const DrawCommand command = ring ? DrawCommand{DrawBorder{box, {10, 10, 10, 10}, {}, 0, true, sweep}}
                                         : DrawCommand{DrawRect{box, {}, 0, sweep, FillShape::rectangle, true}};
        return capture(frames, {{PushTransform{t}, command, PopTransform{}}}, {32, 32}, scale);
    };
    const auto turned = [](double degrees) {
        const float c = float(std::cos(degrees * std::numbers::pi / 180)),
                    s = float(std::sin(degrees * std::numbers::pi / 180));
        return Affine2D{c, s, -s, c, 16 - 10 * c + 10 * s, 16 - 10 * s - 10 * c};
    };
    const std::array transforms{Affine2D{1, 0, 0, 1, 6, 6}, Affine2D{-1, 0, 0, 1, 26, 6}, turned(33),
                                Affine2D{1, .2f, .3f, .8f, 3, 6}};
    // An arc of less than half a turn, one of more, one that ends where the sweep starts, and one thinner than a pixel.
    for (const auto& [from, to] : {std::pair{.1, .35}, {.2, .85}, {0., .4}, {.6, .602}})
        for (const auto& t : transforms)
            for (const float scale : {1.f, 1.25f, 2.f}) {
                const auto fill = draw(from, to, t, scale, false);
                check(fill == draw(from, to, t, scale, false), "Smooth arc ends must be deterministic");
                const double det = double(t.a) * t.d - double(t.b) * t.c;
                double worst = 0, worst_center = 0;
                for (unsigned y = 0; y < fill.extent.height; ++y)
                    for (unsigned x = 0; x < fill.extent.width; ++x) {
                        const auto local = [&](double px, double py) {
                            const double ox = px / scale - t.tx, oy = py / scale - t.ty;
                            return std::array{(t.d * ox - t.c * oy) / det, (t.a * oy - t.b * ox) / det};
                        };
                        // Pixels wholly inside the box.
                        bool inside = true;
                        for (const double px : {0., 1.})
                            for (const double py : {0., 1.}) {
                                const auto p = local(x + px, y + py);
                                inside = inside && p[0] >= 0 && p[1] >= 0 && p[0] < side && p[1] < side;
                            }
                        if (!inside) continue;
                        int covered = 0;
                        for (int j = 0; j < 32; ++j)
                            for (int i = 0; i < 32; ++i) {
                                const auto p = local(x + (i + .5) / 32, y + (j + .5) / 32);
                                double turn = std::atan2(p[0] - cx, cy - p[1]) / (2 * std::numbers::pi) - 17. / 360;
                                turn -= std::floor(turn);
                                covered += turn >= from && turn < to;
                            }
                        const auto middle = local(x + .5, y + .5);
                        auto& error = std::hypot(middle[0] - cx, middle[1] - cy) * scale < 1.5 ? worst_center : worst;
                        error = std::max(error, std::abs(covered / 1024. - pixel(fill, x, y)[3] / 255.));
                    }
                check(worst < .02, "A hard stop of a sweep must share each pixel it crosses by area");
                check(worst_center < .3, "Pixels at a sweep's center must stay near the shares of its sectors");
            }
    const auto fill = draw(.2, .85, transforms[0], 1, false), ring = draw(.2, .85, transforms[0], 1, true);
    for (std::size_t i = 0; i < fill.pixels.size(); ++i)
        check(std::abs(int(fill.pixels[i]) - int(ring.pixels[i])) <= 1,
              "Fills and borders must smooth a sweep's hard stops alike");
    // Two jumps on one ray, back to the same color, leave no line.
    const ConicGradient full{.start_angle = 40, .stops = {{0, clear}, {0, red}, {1, red}, {1, clear}}};
    const auto whole = capture(frames, {{DrawRect{{{0, 0}, {16, 16}}, {}, 0, full}}}, {16, 16}, 1.25f);
    for (std::size_t i = 3; i < whole.pixels.size(); i += 4)
        check(whole.pixels[i] == 255, "A full gauge must have no seam");
}

void box_shadows() {
    CpuFrameCapture frames;
    const DrawShadow shadow{{{6, 6}, {8, 8}}, {0, 0, 0, .5f}, 0, 4};
    for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
        const auto image = capture(frames, {{shadow}}, {20, 20}, scale);
        check(image == capture(frames, {{shadow}}, {20, 20}, scale), "Soft shadow captures must be deterministic");
        const auto y = image.extent.height / 2;
        for (unsigned x = 0; x < image.extent.width; ++x) {
            const double lx = (x + .5) / scale;
            const double distance = std::max({6 - lx, lx - 14, 0.0});
            const double t = std::clamp(distance / 4, 0.0, 1.0);
            const auto alpha = static_cast<std::uint8_t>(std::floor(.5 * (1 - t * t * (3 - 2 * t)) * 255 + .5));
            check(pixel(image, x, y) == std::array<std::uint8_t, 4>{0, 0, 0, alpha},
                  "Shadow alpha must use exact logical distance and finite smoothstep falloff");
        }
        const auto clipped = capture(frames, {{PushClip{{{4, 0}, {12, 20}}}, shadow, PopClip{}}}, {20, 20}, scale);
        for (unsigned x = 0; x < image.extent.width; ++x) {
            const double lx = (x + .5) / scale;
            check(pixel(clipped, x, y) == (lx >= 4 && lx < 16 ? pixel(image, x, y) : std::array<std::uint8_t, 4>{}),
                  "Clipping must not restart or rescale shadow falloff");
        }
        auto rounded = shadow;
        rounded.corner_radius = 4;
        const auto rounded_image = capture(frames, {{rounded}}, {20, 20}, scale);
        rounded.corner_radius = 100;
        check(rounded_image == capture(frames, {{rounded}}, {20, 20}, scale),
              "Shadow caster radius must clamp to half the smaller dimension");
        rounded.softness = 0;
        check(capture(frames, {{rounded}}, {20, 20}, scale) ==
                  capture(frames, {{DrawRect{rounded.rect, rounded.color, rounded.corner_radius}}}, {20, 20}, scale),
              "Zero softness must retain existing hard rounded coverage");
    }
    auto offset = shadow;
    offset.rect.origin.x = 5;
    const auto image = capture(frames, {{offset}}, {20, 20});
    const auto mirrored = capture(frames, {{PushTransform{{-1, 0, 0, 1, 20, 0}}, offset, PopTransform{}}}, {20, 20});
    for (unsigned y = 0; y < 20; ++y)
        for (unsigned x = 0; x < 20; ++x)
            check(pixel(image, x, y) == pixel(mirrored, 19 - x, y),
                  "Transforms must carry the shadow caster and its outer bounds together");
    auto blue = shadow;
    blue.color = {0, 0, 1, .5f};
    const auto blended = capture(frames, {{DrawRect{{{0, 0}, {20, 20}}, {1, 0, 0, 1}}, blue}}, {20, 20});
    check(pixel(blended, 10, 10) == std::array<std::uint8_t, 4>{188, 0, 188, 255},
          "Shadow source-over must blend straight alpha in linear light");
    const auto covered = capture(frames, {{blue, DrawRect{blue.rect, {1, 1, 1, 1}}}}, {20, 20});
    check(pixel(covered, 10, 10) == std::array<std::uint8_t, 4>{255, 255, 255, 255},
          "Later caster fills must cover their shadow");
    auto empty = shadow;
    empty.rect.size.width = 0;
    check(capture(frames, {{empty}}, {20, 20}) == capture(frames, {}, {20, 20}),
          "Zero-area casters must paint no halo");
    auto invalid = shadow;
    invalid.softness = std::numeric_limits<float>::max();
    const UiDrawList invalid_list{{invalid}};
    const auto rejected = frames.capture({0, {20, 20}, 1, {20, 20}, &invalid_list});
    check(!rejected && has(rejected.diagnostics, "geometry_overflow", "/commands/0/rect"),
          "Invalid expanded shadow geometry must reject before capture");
    check(capture(frames, {{offset}}, {20, 20}) == image, "Rejected shadow capture must permit a deterministic retry");
}

void inset_shadows() {
    CpuFrameCapture frames;
    DrawShadow shadow{{{6, 6}, {8, 8}}, {0, 0, 0, .5f}, 0, 2, true, {1, 0}};
    for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
        const auto image = capture(frames, {{shadow}}, {20, 20}, scale);
        check(image == capture(frames, {{shadow}}, {20, 20}, scale), "Inset captures must be deterministic");
        const auto clipped = capture(frames, {{PushClip{{{8, 0}, {4, 20}}}, shadow, PopClip{}}}, {20, 20}, scale);
        const auto y = image.extent.height / 2;
        for (unsigned x = 0; x < image.extent.width; ++x) {
            const double lx = (x + .5) / scale;
            const double distance = std::min(lx - 7, 15 - lx);
            const double t = std::clamp(distance / 2, 0.0, 1.0);
            const auto alpha = static_cast<std::uint8_t>(
                lx >= 6 && lx < 14 ? std::floor(.5 * (1 - t * t * (3 - 2 * t)) * 255 + .5) : 0);
            check(pixel(image, x, y) == std::array<std::uint8_t, 4>{0, 0, 0, alpha},
                  "Inset falloff must use negative cutout distance and never paint outside the box");
            check(pixel(clipped, x, y) == (lx >= 8 && lx < 12 ? pixel(image, x, y) : std::array<std::uint8_t, 4>{}),
                  "Ancestor clips must trim inset coverage without moving the cutout");
        }
        auto hard = shadow;
        hard.softness = 0;
        check(capture(frames, {{hard}}, {20, 20}, scale) ==
                  capture(frames, {{DrawRect{{{6, 6}, {1, 8}}, hard.color}}}, {20, 20}, scale),
              "Hard inset shadows must paint only outside the translated cutout");
        hard.offset = {};
        check(capture(frames, {{hard}}, {20, 20}, scale) == capture(frames, {}, {20, 20}, scale),
              "Unshifted zero-softness inset shadows must paint nothing");
        auto rounded = shadow;
        rounded.corner_radius = 4;
        const auto round_image = capture(frames, {{rounded}}, {20, 20}, scale);
        rounded.corner_radius = 100;
        check(round_image == capture(frames, {{rounded}}, {20, 20}, scale),
              "Both inset clipping and cutout radii must clamp");
        rounded.offset = {100, -100};
        check(capture(frames, {{rounded}}, {20, 20}, scale) ==
                  capture(frames, {{DrawRect{rounded.rect, rounded.color, 4}}}, {20, 20}, scale),
              "Distant cutouts must saturate to the rounded box, not leak outside it");
        rounded.rect.size.width = 0;
        check(capture(frames, {{rounded}}, {20, 20}, scale) == capture(frames, {}, {20, 20}, scale),
              "Empty inset clipping boxes must paint nothing");
    }
    const auto image = capture(frames, {{shadow}}, {20, 20});
    const auto mirrored = capture(frames, {{PushTransform{{-1, 0, 0, 1, 20, 0}}, shadow, PopTransform{}}}, {20, 20});
    for (unsigned y = 0; y < 20; ++y)
        for (unsigned x = 0; x < 20; ++x)
            check(pixel(image, x, y) == pixel(mirrored, 19 - x, y),
                  "Mirrors must transform inset bounds and cutout direction together");
    shadow.color = {0, 0, 1, .5f};
    const auto blended = capture(frames, {{DrawRect{shadow.rect, {1, 0, 0, 1}}, shadow}}, {20, 20});
    check(pixel(blended, 6, 10) == std::array<std::uint8_t, 4>{188, 0, 188, 255} &&
              pixel(blended, 10, 10) == std::array<std::uint8_t, 4>{255, 0, 0, 255},
          "Inset shadows must blend over the fill in linear light while preserving its unaffected center");
}

int difference(const CapturedImage& a, const CapturedImage& b) {
    int worst = a.pixels.size() == b.pixels.size() ? 0 : 255;
    for (std::size_t i = 0; i < a.pixels.size() && i < b.pixels.size(); ++i)
        worst = std::max(worst, std::abs(int(a.pixels[i]) - int(b.pixels[i])));
    return worst;
}

DrawShadow blurred(Rect rect, float blur, float spread = 0, bool inset = false, float radius = 0) {
    DrawShadow shadow{rect, {0, 0, 0, .5f}, radius, 0, inset};
    shadow.blur = blur;
    shadow.spread = spread;
    return shadow;
}

void blurred_shadows() {
    CpuFrameCapture frames;
    // A caster taller than the frame leaves only the exact erf profile across x.
    const auto shadow = blurred({{6, -50}, {8, 120}}, 4);
    const double sigma = 2;
    for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
        const auto image = capture(frames, {{shadow}}, {20, 20}, scale);
        check(image == capture(frames, {{shadow}}, {20, 20}, scale), "Gaussian shadow captures must be deterministic");
        const auto y = image.extent.height / 2;
        for (unsigned x = 0; x < image.extent.width; ++x) {
            const double lx = (x + .5) / scale;
            // The frame lies within the caster's reach of 1.5 blur on either side.
            const double expected =
                .5 * (std::erf((lx - 6) / (sigma * std::sqrt(2.0))) - std::erf((lx - 14) / (sigma * std::sqrt(2.0))));
            const int alpha = pixel(image, x, y)[3];
            check(std::abs(alpha - .5 * expected * 255) <= 1,
                  "Outer Gaussian shadows must follow the box convolved with a deviation of half the blur");
        }
        auto opaque = blurred({{-50, -50}, {120, 120}}, 4);
        opaque.color.a = 1;
        check(capture(frames, {{opaque}}, {20, 20}, scale) ==
                  capture(frames, {{DrawRect{{{0, 0}, {20, 20}}, {0, 0, 0, 1}}}}, {20, 20}, scale),
              "The truncated kernel must renormalize so a covered interior stays opaque");
        const auto grown = capture(frames, {{blurred({{6, 6}, {8, 8}}, 3, 2, false, 1)}}, {20, 20}, scale);
        check(difference(grown, capture(frames, {{blurred({{4, 4}, {12, 12}}, 3, 0, false, 3)}}, {20, 20}, scale)) <= 1,
              "Outer spread must grow the caster and its radius before blurring");
        check(capture(frames, {{blurred({{6, 6}, {8, 8}}, 3, -4)}}, {20, 20}, scale) ==
                  capture(frames, {}, {20, 20}, scale),
              "Spread that empties the caster must paint nothing");
        // Inset: the cutout [2 + spread, 18 - spread) is blurred with a deviation of one and inverted inside the box.
        for (float spread : {0.f, 3.f}) {
            const auto inset = capture(frames, {{blurred({{2, -50}, {16, 120}}, 2, spread, true)}}, {20, 20}, scale);
            for (unsigned x = 0; x < inset.extent.width; ++x) {
                const double lx = (x + .5) / scale;
                const double low = 2 + spread, high = 18 - spread;
                const double covered =
                    lx < low - 3 || lx >= high + 3
                        ? 0
                        : .5 * (std::erf((lx - low) / std::sqrt(2.0)) - std::erf((lx - high) / std::sqrt(2.0)));
                const int alpha = pixel(inset, x, y)[3];
                check(lx < 2 || lx >= 18 ? alpha == 0 : std::abs(alpha - .5 * (1 - covered) * 255) <= 1,
                      "Inset Gaussian shadows must darken inward from the spread cutout and stay inside the box");
            }
        }
        check(capture(frames, {{blurred({{2, 2}, {16, 16}}, 2, 9, true)}}, {20, 20}, scale) ==
                  capture(frames, {{DrawRect{{{2, 2}, {16, 16}}, {0, 0, 0, .5f}}}}, {20, 20}, scale),
              "Inset spread that empties the cutout must fill the box");
    }
    const auto offset = blurred({{5, 6}, {7, 8}}, 3, 1, false, 2);
    const auto image = capture(frames, {{offset}}, {20, 20});
    const auto mirrored = capture(frames, {{PushTransform{{-1, 0, 0, 1, 20, 0}}, offset, PopTransform{}}}, {20, 20});
    for (unsigned y = 0; y < 20; ++y)
        for (unsigned x = 0; x < 20; ++x)
            check(pixel(image, x, y) == pixel(mirrored, 19 - x, y),
                  "Transforms must carry the Gaussian caster and its reach together");
    auto combined = offset;
    combined.softness = 2;
    const UiDrawList combined_list{{combined}};
    const auto rejected = frames.capture({0, {20, 20}, 1, {20, 20}, &combined_list});
    check(!rejected && has(rejected.diagnostics, "unsupported_combination", "/commands/0/blur"),
          "Softness and blur together must reject before capture");
}

void layers() {
    CpuFrameCapture frames;
    using Bytes = std::array<std::uint8_t, 4>;
    const DrawRect white{{{0, 0}, {8, 8}}, {1, 1, 1, 1}};
    const DrawRect red{{{0, 0}, {6, 8}}, {1, 0, 0, 1}}, blue{{{2, 0}, {6, 8}}, {0, 0, 1, 1}};
    auto group = capture(frames, {{white, PushLayer{.5f}, red, blue, PopLayer{}}});
    check(pixel(group, 3, 3) == Bytes{188, 188, 255, 255} && pixel(group, 0, 3) == Bytes{255, 188, 188, 255} &&
              pixel(group, 7, 3) == Bytes{188, 188, 255, 255},
          "Overlapping layer content must fade as one group in linear light");
    auto faded_red = red, faded_blue = blue;
    faded_red.color.a = faded_blue.color.a = .5f;
    const auto direct = capture(frames, {{white, faded_red, faded_blue}});
    check(pixel(direct, 3, 3) != pixel(group, 3, 3) && pixel(direct, 0, 3) == pixel(group, 0, 3),
          "Per-command alpha shows the overlap a layer hides");
    // A one-command layer composes exactly like that command at the layer's opacity.
    for (const auto& base : {UiDrawList{}, UiDrawList{{white}}}) {
        auto layered = base, flat = base;
        layered.commands.insert(layered.commands.end(), {PushLayer{.5f}, blue, PopLayer{}});
        flat.commands.push_back(faded_blue);
        check(capture(frames, layered) == capture(frames, flat), "A single-command layer differs from direct alpha");
    }
    // Content may leave the layer only through the clip in effect at PushLayer.
    const auto clipped =
        capture(frames, {{PushClip{{{0, 0}, {4.4f, 8}}}, PushLayer{}, DrawRect{{{0, 0}, {8, 8}}, {1, 0, 0, 1}},
                          PopLayer{}, PopClip{}, DrawRect{{{6, 0}, {2, 8}}, {0, 1, 0, 1}}}});
    check(pixel(clipped, 3, 0) == Bytes{255, 0, 0, 255} && pixel(clipped, 4, 0)[3] == 0 &&
              pixel(clipped, 6, 0) == Bytes{0, 255, 0, 255},
          "A layer surface covers only its clip and restores later drawing");
    // Nested layers compose inner into outer, each once.
    const auto nested = capture(frames, {{PushLayer{.5f}, PushLayer{.5f}, blue, PopLayer{}, PopLayer{}}});
    auto quarter = blue;
    quarter.color.a = .25f;
    const auto expected = capture(frames, {{quarter}});
    for (unsigned c = 0; c < 4; ++c)
        check(std::abs(int(pixel(nested, 4, 4)[c]) - int(pixel(expected, 4, 4)[c])) <= 1,
              "Nested layer opacities must multiply within one quantization step");
    // Layer content keeps its own transforms, rotation and fractional-scale coverage.
    const UiDrawList rotated{{white, PushLayer{.75f}, PushTransform{{0.8f, 0.6f, -0.6f, 0.8f, 4, 1}},
                              DrawRect{{{0, 0}, {3, 3}}, {0, 0, 1, 1}, 0, {}, FillShape::rectangle, true},
                              PopTransform{}, PopLayer{}}};
    UiDrawList flat_rotated = rotated;
    flat_rotated.commands.erase(flat_rotated.commands.begin() + 1);
    flat_rotated.commands.pop_back();
    std::get<DrawRect>(flat_rotated.commands[2]).color.a = .75f;
    const auto a = capture(frames, rotated, {8, 8}, 1.25f), b = capture(frames, flat_rotated, {8, 8}, 1.25f);
    int worst = 0;
    for (std::size_t i = 0; i < a.pixels.size(); ++i) worst = std::max(worst, std::abs(int(a.pixels[i]) - b.pixels[i]));
    check(worst <= 1 && a != capture(frames, {{white}}, {8, 8}, 1.25f),
          "A transformed smooth fill in a layer must match direct alpha within one step");
    CpuRenderer renderer;
    std::vector<std::uint8_t> bytes(8 * 8 * 4);
    renderer.set_target({{8, 8}, bytes});
    check(renderer.submit({1, {8, 8}, 1}, {{PushLayer{}, PushLayer{}, PopLayer{}, PopLayer{}, PushLayer{}, PopLayer{}}})
                  .empty() &&
              renderer.layers() == 3,
          "The CPU renderer counts composed layers");
    check(has(renderer.submit({2, {8, 8}, 1}, {{PushLayer{2}, PopLayer{}}}), "out_of_range", "/commands/0/opacity") &&
              renderer.layers() == 3,
          "Rejected layer lists change nothing");
}

void backdrop_blur() {
    CpuFrameCapture frames;
    using Bytes = std::array<std::uint8_t, 4>;
    const DrawRect white{{{0, 0}, {4, 8}}, {1, 1, 1, 1}};
    const PushLayer blur{1, LayerBackdropBlur{{{4, 0}, {4, 8}}, 1}};
    const auto clipped = capture(frames, {{white, PushClip{{{4, 0}, {1, 8}}}, blur, PopLayer{}, PopClip{}}});
    check(pixel(clipped, 3, 0) == Bytes{255, 255, 255, 255} && pixel(clipped, 4, 0) == Bytes{156, 156, 156, 85} &&
              pixel(clipped, 5, 0) == Bytes{},
          "The blur samples premultiplied linear pixels beyond the write clip and leaves the outside unchanged");

    const DrawRect dot{{{3, 3}, {1, 1}}, {1, 1, 1, 1}};
    const auto diagonal = capture(frames, {{dot, blur, PopLayer{}}});
    check(pixel(diagonal, 4, 4) == Bytes{94, 94, 94, 28}, "Both axes must contribute to the normalized box filter");

    auto partial = blur;
    partial.backdrop_blur->rect.origin.x = 4.25f;
    const auto smooth = capture(frames, {{white, partial, PopLayer{}}});
    check(pixel(smooth, 4, 1) == pixel(clipped, 4, 1), "A quarter-pixel mask edge covers its whole pixel");
    auto rounded = blur;
    rounded.backdrop_blur->corner_radius = 2;
    const auto corners = capture(frames, {{white, rounded, PopLayer{}}});
    check(pixel(corners, 4, 0)[3] < 85 && pixel(corners, 4, 3)[3] == 85,
          "The mask rounds the corners while retaining coverage along a straight edge");

    const DrawRect blue{{{4, 0}, {1, 2}}, {0, 0, 1, 1}}, red{{{4, 4}, {1, 1}}, {1, 0, 0, 1}};
    auto faded = blur;
    faded.opacity = .5f;
    const auto front = capture(frames, {{white, faded, blue, PopLayer{}, red}});
    check(pixel(front, 4, 0) == Bytes{0, 0, 188, 128} && pixel(front, 4, 3) == Bytes{113, 113, 113, 43} &&
              pixel(front, 4, 4) == Bytes{255, 0, 0, 255},
          "The foreground covers the filtered backdrop, group opacity applies once, and later drawing stays sharp");

    const DrawRect green{{{0, 0}, {8, 8}}, {0, 1, 0, 1}};
    const auto nested = capture(
        frames, {{green, PushClip{{{4, 0}, {4, 8}}}, PushLayer{}, white, blur, PopLayer{}, PopLayer{}, PopClip{}}});
    check(pixel(nested, 4, 3) == Bytes{0, 255, 0, 255},
          "An inner blur cannot sample the root or pixels beyond its isolated parent surface");
    const auto inner = capture(frames, {{PushLayer{}, white, blur, PopLayer{}, PopLayer{}}});
    check(pixel(inner, 4, 3) == Bytes{156, 156, 156, 85}, "An inner blur sees earlier pixels in its own parent");

    for (const float scale : {1.f, 1.25f, 1.5f, 2.f}) {
        const auto plain = capture(frames, {{white, rounded, PopLayer{}}}, {8, 8}, scale);
        const auto mirror = capture(
            frames, {{PushTransform{{-1, 0, 0, 1, 8, 0}}, white, rounded, PopLayer{}, PopTransform{}}}, {8, 8}, scale);
        for (unsigned y = 0; y < plain.extent.height; ++y)
            for (unsigned x = 0; x < plain.extent.width; ++x)
                check(pixel(plain, x, y) == pixel(mirror, plain.extent.width - 1 - x, y),
                      "The blur mask and its pixels follow a mirrored scene at each device scale");
    }
    auto disabled = blur;
    disabled.backdrop_blur->radius = 0;
    check(capture(frames, {{white, disabled, PopLayer{}}}) == capture(frames, {{white}}),
          "A zero radius preserves the original target");

    // Each 4096x2049 float surface fits by itself; the layer and scratch exceed 256 MiB together.
    CpuRenderer renderer;
    constexpr CaptureExtent extent{4096, 2049};
    std::vector<std::uint8_t> target(std::size_t(extent.width) * extent.height * 4);
    renderer.set_target({extent, target});
    const FrameInfo frame{1, {4096, 2049}, 1};
    const PushLayer too_large{1, LayerBackdropBlur{{{}, frame.logical_size}, 1}};
    check(has(renderer.submit(frame, {{white, too_large, PopLayer{}}}), "layer_limit", "/commands/1/backdrop_blur") &&
              target.front() == 0 && renderer.layers() == 0,
          "Blur scratch must count toward preflight without changing the target or frame state");
    check(renderer.submit(frame, {{white}}).empty() && target.front() == 255,
          "A host can retry the frame after a blur budget rejection");
}

void layer_clips() {
    CpuFrameCapture frames;
    using Bytes = std::array<std::uint8_t, 4>;
    const auto difference = [](const CapturedImage& a, const CapturedImage& b) {
        check(a.extent == b.extent, "Compared captures differ in size");
        int worst = 0;
        for (std::size_t i = 0; i < a.pixels.size(); ++i)
            worst = std::max(worst, std::abs(int(a.pixels[i]) - int(b.pixels[i])));
        return worst;
    };
    const DrawRect white{{{0, 0}, {16, 16}}, {1, 1, 1, 1}};
    const DrawRect red{{{0, 0}, {16, 16}}, {1, 0, 0, 1}}, blue{{{8, 0}, {8, 16}}, {0, 0, 1, 1}};
    // Content clipped to a shape matches the same shape filled directly.
    for (const float scale : {1.f, 1.25f, 1.5f, 2.f})
        for (const auto shape : {FillShape::rectangle, FillShape::ellipse}) {
            // Edges off an ellipse's 4x4 samples keep the mirrored comparison free of half-open edge ties.
            const LayerClip clip{{{1.33f, 2.2f}, {12.51f, 10.73f}}, 4, shape};
            auto filled = DrawRect{clip.rect, {1, 0, 0, 1}, clip.corner_radius, {}, shape, true};
            const auto masked =
                capture(frames, {{white, PushLayer{1, std::nullopt, clip}, red, PopLayer{}}}, {16, 16}, scale);
            check(difference(masked, capture(frames, {{white, filled}}, {16, 16}, scale)) <= 1,
                  "A clipped layer composes like its shape filled directly");
            // Opacity and the mask apply once, after the layer's own drawing: blue hides red inside the group.
            const auto grouped =
                capture(frames, {{white, PushLayer{.5f, std::nullopt, clip}, red, blue, PopLayer{}}}, {16, 16}, scale);
            filled.color.a = .5f;
            const auto at = [&](float x, float y) { return std::array{unsigned(x * scale), unsigned(y * scale)}; };
            const auto left = at(4, 8), right = at(12, 8);
            check(pixel(grouped, left[0], left[1]) ==
                          pixel(capture(frames, {{white, filled}}, {16, 16}, scale), left[0], left[1]) &&
                      pixel(grouped, right[0], right[1]) == Bytes{188, 188, 255, 255},
                  "Group opacity and the clip apply once to the layer's overlapping content");
            // The mask follows a mirroring transform and its own presentation transform.
            const auto mirrored = capture(frames,
                                          {{white, PushTransform{{-1, 0, 0, 1, 16, 0}},
                                            PushLayer{1, std::nullopt, clip}, red, PopLayer{}, PopTransform{}}},
                                          {16, 16}, scale);
            for (unsigned y = 0; y < masked.extent.height; ++y)
                for (unsigned x = 0; x < masked.extent.width; ++x)
                    check(pixel(mirrored, x, y) ==
                              pixel(capture(frames,
                                            {{white,
                                              PushLayer{
                                                  1, std::nullopt,
                                                  LayerClip{{{16 - 1.33f - 12.51f, 2.2f}, {12.51f, 10.73f}}, 4, shape}},
                                              red, PopLayer{}}},
                                            {16, 16}, scale),
                                    x, y),
                          "A clip follows a mirrored scene");
        }
    const LayerClip round{{{0, 0}, {16, 16}}, 6};
    const auto clipped = capture(frames, {{PushLayer{1, std::nullopt, round}, red, PopLayer{}}}, {16, 16});
    check(pixel(clipped, 0, 0)[3] == 0 && pixel(clipped, 8, 8) == Bytes{255, 0, 0, 255} &&
              pixel(clipped, 0, 8) == Bytes{255, 0, 0, 255} && pixel(clipped, 1, 1)[3] > 0 &&
              pixel(clipped, 1, 1)[3] < 255,
          "A rounded clip removes the corners, keeps straight edges and antialiases the curve");
    auto scaled = round;
    scaled.transform = {{4, 4}, {.5f, .5f}};
    const auto small = capture(frames, {{PushLayer{1, std::nullopt, scaled}, red, PopLayer{}}}, {16, 16});
    check(pixel(small, 3, 8)[3] == 0 && pixel(small, 8, 8) == Bytes{255, 0, 0, 255} && pixel(small, 12, 8)[3] == 0,
          "A clip's own transform maps its rectangle");
    check(capture(frames, {{white, PushLayer{1, std::nullopt, LayerClip{{{4, 4}, {0, 8}}}}, red, PopLayer{}}},
                  {16, 16}) == capture(frames, {{white}}, {16, 16}),
          "An empty clip composes nothing");
    CpuRenderer renderer;
    std::vector<std::uint8_t> bytes(8 * 8 * 4);
    renderer.set_target({{8, 8}, bytes});
    LayerClip huge{{{0, 0}, {1e10f, 1e10f}}};
    huge.transform.scale = {1e30f, 1e30f};
    check(has(renderer.submit({1, {8, 8}, 1}, {{PushLayer{1, std::nullopt, huge}, PopLayer{}}}), "geometry_overflow",
              "/commands/0/clip/rect"),
          "A clip beyond safe numeric bounds is rejected before drawing");
}

// A mask multiplies a layer by the alpha of its gradient: content masked by a gradient is that gradient with the content's
// color, whatever the RGB of its stops.
void layer_masks() {
    CpuFrameCapture frames;
    const auto difference = [](const CapturedImage& a, const CapturedImage& b) {
        check(a.extent == b.extent, "Compared captures differ in size");
        int worst = 0;
        for (std::size_t i = 0; i < a.pixels.size(); ++i)
            worst = std::max(worst, std::abs(int(a.pixels[i]) - int(b.pixels[i])));
        return worst;
    };
    const Rect all{{0, 0}, {16, 16}}, box{{2, 1}, {12, 14}};
    const DrawRect white{all, {1, 1, 1, 1}}, red{box, {1, 0, 0, 1}}, blue{box, {0, 0, 1, 1}};
    // Each gradient twice: green, as a mask, and red, as the fill it must match.
    const auto kinds = [](Color opaque) {
        auto clear = opaque;
        clear.a = 0;
        return std::vector<Gradient>{
            LinearGradient{{0, 0}, {1, 1}, opaque, clear},
            RadialGradient{.center = {.4f, .6f}, .radius = {.5f, .4f}, .start_color = opaque, .end_color = clear},
            ConicGradient{.start_angle = 25, .stops = {{0, opaque}, {.6f, opaque}, {.6f, clear}, {1, clear}}}};
    };
    const auto masks = kinds({0, 1, 0, 1}), fills = kinds({1, 0, 0, 1});
    const Affine2D turned{.8f, .6f, -.6f, .8f, 7.3f, -3.1f};
    for (const float scale : {1.f, 1.25f, 1.5f, 2.f})
        for (std::size_t kind = 0; kind < masks.size(); ++kind) {
            const PushLayer masked{1, std::nullopt, std::nullopt, LayerMask{box, masks[kind]}};
            const DrawRect filled{box, {}, 0, fills[kind]};
            const auto expected = capture(frames, {{white, filled}}, {16, 16}, scale);
            check(difference(capture(frames, {{white, masked, blue, red, PopLayer{}}}, {16, 16}, scale), expected) <= 1,
                  "A mask fades a group once, by the alpha of its gradient alone");
            const auto scene = capture(
                frames, {{white, PushTransform{turned}, masked, red, PopLayer{}, PopTransform{}}}, {16, 16}, scale);
            check(difference(scene, capture(frames, {{white, PushTransform{turned}, filled, PopTransform{}}}, {16, 16},
                                            scale)) <= 1,
                  "A mask turns with the scene");
            auto own = masked;
            own.mask->transform = turned;
            check(difference(capture(frames, {{white, own, PushTransform{turned}, red, PopTransform{}, PopLayer{}}},
                                     {16, 16}, scale),
                             scene) <= 1,
                  "A mask's own transform maps its gradient");
        }
    // Past its rectangle the gradient goes on: the mask cuts nothing off.
    const LayerMask half{{{4, 0}, {8, 16}}, LinearGradient{{0, 0}, {1, 0}, {0, 0, 0, 1}, {0, 0, 0, .5f}}};
    const auto beyond = capture(
        frames, {{PushLayer{1, std::nullopt, std::nullopt, half}, DrawRect{all, {1, 0, 0, 1}}, PopLayer{}}}, {16, 16});
    check(pixel(beyond, 0, 8)[3] == 255 && pixel(beyond, 15, 8)[3] == 128, "A mask has no edge of its own");
    // With opacity and a clip, each multiplies.
    const LayerClip clip{{{0, 0}, {8, 16}}};
    const auto together = capture(
        frames, {{PushLayer{.5f, std::nullopt, clip, half}, DrawRect{all, {1, 0, 0, 1}}, PopLayer{}}}, {16, 16});
    check(pixel(together, 0, 8)[3] == 128 && pixel(together, 12, 8)[3] == 0, "A clip, a mask and opacity multiply");
    // Where the mask is clear a blurred backdrop is the original one, and where it is opaque the blur is whole.
    const DrawRect dot{{{4, 4}, {2, 8}}, {0, 0, 0, 1}};
    const LayerBackdropBlur blur{all, 2};
    const LayerMask sides{all, LinearGradient{.start = {0, 0},
                                              .end = {1, 0},
                                              .stops = {{0, {0, 0, 0, 1}}, {.5f, {0, 0, 0, 1}}, {.5f, {}}, {1, {}}}}};
    const DrawRect right{{{10, 4}, {2, 8}}, {0, 0, 0, 1}};
    const auto sharp = capture(frames, {{white, dot, right}}, {16, 16}),
               blurred = capture(frames, {{white, dot, right, PushLayer{1, blur}, PopLayer{}}}, {16, 16}),
               faded = capture(frames, {{white, dot, right, PushLayer{1, blur, std::nullopt, sides}, PopLayer{}}},
                               {16, 16});
    for (unsigned y = 0; y < 16; ++y)
        for (unsigned x = 0; x < 16; ++x)
            check(pixel(faded, x, y) == pixel(x < 8 ? blurred : sharp, x, y), "A mask fades a blurred backdrop too");
    auto empty = half;
    empty.rect.size.width = 0;
    check(capture(frames, {{white, dot, PushLayer{1, blur, std::nullopt, empty}, red, PopLayer{}}}, {16, 16}) ==
              capture(frames, {{white, dot}}, {16, 16}),
          "An empty mask composes nothing");
    CpuRenderer renderer;
    std::vector<std::uint8_t> bytes(8 * 8 * 4);
    renderer.set_target({{8, 8}, bytes});
    auto huge = half;
    huge.rect.size = {1e10f, 1e10f};
    huge.transform = {1e30f, 0, 0, 1e30f, 0, 0};
    check(has(renderer.submit({1, {8, 8}, 1}, {{PushLayer{1, std::nullopt, std::nullopt, huge}, PopLayer{}}}),
              "geometry_overflow", "/commands/0/mask/rect"),
          "A mask beyond safe numeric bounds is rejected before drawing");
}

// A color matrix recolors what a layer painted: the result is the content painted in the recolored color.
void layer_color_matrices() {
    CpuFrameCapture frames;
    const auto same = [&](const UiDrawList& a, const UiDrawList& b, float scale = 1) {
        const auto x = capture(frames, a, {16, 16}, scale), y = capture(frames, b, {16, 16}, scale);
        for (std::size_t i = 0; i < x.pixels.size(); ++i)
            if (std::abs(int(x.pixels[i]) - int(y.pixels[i])) > 1) return false;
        return x.pixels.size() == y.pixels.size();
    };
    const auto light = [](double r, double g, double b, float a) {
        return Color{float(linear_to_srgb(r)), float(linear_to_srgb(g)), float(linear_to_srgb(b)), a};
    };
    const auto recolored = [](const ColorMatrix& matrix) {
        return PushLayer{1, std::nullopt, std::nullopt, std::nullopt, matrix};
    };
    const DrawRect white{{{0, 0}, {16, 16}}, {1, 1, 1, 1}};
    const auto shape = [](Color color) {
        return DrawRect{{{2.3f, 1.6f}, {11, 12}}, color, 4, {}, FillShape::rectangle, true};
    };
    const auto gray = ColorMatrix::saturation(0);
    const ColorMatrix invert{{-1, 0, 0, 1, 0, -1, 0, 1, 0, 0, -1, 1}};
    for (const float scale : {1.f, 1.25f, 1.5f, 2.f})
        for (const float alpha : {1.f, .5f}) {
            const Color red{1, 0, 0, alpha}, blue{0, 0, 1, alpha};
            check(same({{white, recolored(gray), shape(red), PopLayer{}}},
                       {{white, shape(light(.2126, .2126, .2126, alpha))}}, scale),
                  "No saturation leaves a gray of the same luminance, also at smooth edges");
            check(same({{white, recolored(ColorMatrix::saturation(.5f)), shape(blue), PopLayer{}}},
                       {{white, shape(light(.0361, .0361, .5361, alpha))}}, scale),
                  "Half the saturation lies halfway to that gray");
            check(same({{white, recolored(ColorMatrix::brightness(.25f)), shape(red), PopLayer{}}},
                       {{white, shape(light(.25, 0, 0, alpha))}}, scale),
                  "Brightness multiplies the light");
            check(same({{white, recolored(invert), shape(red), PopLayer{}}}, {{white, shape({0, 1, 1, alpha})}}, scale),
                  "An offset reaches only as far as the content's alpha");
            check(same({{white, recolored(ColorMatrix::brightness(16)), shape({.5f, .5f, .5f, alpha}), PopLayer{}}},
                       {{white, shape({1, 1, 1, alpha})}}, scale),
                  "Too much light clamps to white within the content's alpha");
        }
    const DrawRect red{{{0, 0}, {12, 16}}, {1, 0, 0, 1}}, green{{{6, 0}, {10, 16}}, {0, 1, 0, .5f}};
    check(capture(frames, {{white, recolored({}), red, green, PopLayer{}}}, {16, 16}) ==
              capture(frames, {{white, PushLayer{}, red, green, PopLayer{}}}, {16, 16}),
          "The default matrix changes nothing");
    // The matrix comes before the opacity, the clip and the mask.
    const auto level = light(.2126, .2126, .2126, 1);
    PushLayer all{.7f, std::nullopt, LayerClip{{{1, 1}, {13, 14}}, 5},
                  LayerMask{white.rect, LinearGradient{{0, 0}, {1, 1}, {0, 0, 0, 1}, {}}}};
    auto matched = all;
    all.color_matrix = gray;
    check(same({{white, all, red, PopLayer{}}}, {{white, matched, DrawRect{red.rect, level}, PopLayer{}}}),
          "A layer recolors before it clips, masks and fades");
    // A blurred backdrop keeps its colors.
    PushLayer frosted{1, LayerBackdropBlur{{{2, 2}, {12, 12}}, 3}};
    matched = frosted;
    frosted.color_matrix = gray;
    const DrawRect chip{{{5, 5}, {4, 4}}, {1, 0, 0, .5f}};
    check(same({{white, green, frosted, chip, PopLayer{}}},
               {{white, green, matched, DrawRect{chip.rect, {level.r, level.g, level.b, .5f}}, PopLayer{}}}),
          "A color matrix leaves the blurred backdrop alone");
}

// A layer's own blur averages what it painted over a square of its radius around each pixel. For one opaque rectangle on
// whole pixels, a pixel's alpha is the share of that square the rectangle covers, axis by axis.
void layer_blurs() {
    CpuFrameCapture frames;
    const auto blurred = [](float radius, float opacity = 1) {
        return PushLayer{opacity, std::nullopt, std::nullopt, std::nullopt, std::nullopt, radius};
    };
    const DrawRect chip{{{8, 6}, {10, 12}}, {1, 1, 1, 1}};
    // Device pixels [first, last) hold paint; past [low, high) the edge pixel repeats.
    const auto share = [](int pixel, double radius, double first, double last, int low, int high) {
        double sum = 0;
        for (int i = -130; i <= 130; ++i) {
            const double weight = std::clamp(radius + 1 - std::abs(i), 0., 1.);
            const int at = std::clamp(pixel + i, low, high - 1);
            sum += at >= first && at < last ? weight : 0;
        }
        return sum / (2 * radius + 1);
    };
    const auto matches = [&](const UiDrawList& list, float scale, double radius, Rect painted, Rect clip,
                             double opacity) {
        const auto image = capture(frames, list, {32, 32}, scale);
        const auto low = [&](float v) { return int(v * scale); };
        for (unsigned y = 0; y < image.extent.height; ++y)
            for (unsigned x = 0; x < image.extent.width; ++x) {
                const int x0 = low(clip.origin.x), x1 = low(clip.origin.x + clip.size.width), y0 = low(clip.origin.y),
                          y1 = low(clip.origin.y + clip.size.height);
                const bool inside = int(x) >= x0 && int(x) < x1 && int(y) >= y0 && int(y) < y1;
                const double expected = !inside ? 0
                                                : opacity *
                                                      share(int(x), radius, painted.origin.x * scale,
                                                            (painted.origin.x + painted.size.width) * scale, x0, x1) *
                                                      share(int(y), radius, painted.origin.y * scale,
                                                            (painted.origin.y + painted.size.height) * scale, y0, y1);
                const auto alpha = image.pixels[(std::size_t(y) * image.extent.width + x) * 4 + 3];
                if (std::abs(alpha - expected * 255) > .51) return false;
            }
        return true;
    };
    const Rect whole{{0, 0}, {32, 32}};
    for (const float scale : {1.f, 1.5f, 2.f})
        for (const float radius : {.25f, 1.f, 2.6f, 5.f})
            check(matches({{blurred(radius, .8f), chip, PopLayer{}}}, scale, double(radius) * scale, chip.rect, whole,
                          .8f),
                  "A blurred layer spreads its content by a radius that need not be whole");
    check(matches({{blurred(64), chip, PopLayer{}}}, 4, 128, chip.rect, whole, 1),
          "A radius ends at 128 device pixels");
    // The clip around the layer bounds what blurs and where, and its edge pixels go on past it.
    const Rect clip{{8, 4}, {14, 10}};
    check(matches({{PushClip{clip}, blurred(3), chip, PopLayer{}, PopClip{}}}, 1, 3, chip.rect, clip, 1),
          "A clip keeps a blurred layer inside, without fading what crosses its edge");
    const DrawRect full{whole, {.2f, .5f, .7f, 1}};
    check(capture(frames, {{blurred(9), full, PopLayer{}}}, {32, 32}) == capture(frames, {{full}}, {32, 32}),
          "Content that fills the target blurs without fading at its edges");
    check(capture(frames, {{full, blurred(0), chip, PopLayer{}}}, {32, 32}) ==
                  capture(frames, {{full, chip}}, {32, 32}) &&
              capture(frames, {{full, blurred(4), PopLayer{}}}, {32, 32}) == capture(frames, {{full}}, {32, 32}),
          "A zero radius and an empty layer change nothing");
    // The transform scales what is painted and not the radius.
    check(matches({{PushTransform{{2, 0, 0, 2, 0, 0}}, blurred(3), DrawRect{{{4, 3}, {5, 6}}, {1, 1, 1, 1}}, PopLayer{},
                    PopTransform{}}},
                  1, 3, chip.rect, whole, 1),
          "A blur's radius does not scale with the transform");

    // The blur comes before the matrix, the clip and the mask: they apply to the blurred layer as to any other.
    const auto alpha_at = [](const CapturedImage& image, unsigned x, unsigned y) {
        return int(image.pixels[(std::size_t(y) * image.extent.width + x) * 4 + 3]);
    };
    const auto plain = capture(frames, {{blurred(4), chip, PopLayer{}}}, {32, 32});
    auto cut = blurred(4);
    cut.clip = LayerClip{chip.rect};
    const auto kept = capture(frames, {{cut, chip, PopLayer{}}}, {32, 32});
    bool sharp = true;
    for (unsigned y = 0; y < 32; ++y)
        for (unsigned x = 0; x < 32; ++x)
            sharp = sharp && alpha_at(kept, x, y) == (x >= 8 && x < 18 && y >= 6 && y < 18 ? alpha_at(plain, x, y) : 0);
    check(sharp, "A layer's clip stays sharp and cuts the blur");
    const DrawRect red{chip.rect, {1, 0, 0, 1}};
    const auto dim = float(linear_to_srgb(.2126));
    auto grayed = blurred(4);
    grayed.color_matrix = ColorMatrix::saturation(0);
    const auto gray = capture(frames, {{full, grayed, red, PopLayer{}}}, {32, 32}),
               same =
                   capture(frames, {{full, blurred(4), DrawRect{chip.rect, {dim, dim, dim, 1}}, PopLayer{}}}, {32, 32});
    check(std::ranges::equal(gray.pixels, same.pixels, [](int a, int b) { return std::abs(a - b) <= 1; }),
          "A blurred layer recolors like its content");
    // The backdrop's blur and the layer's own are independent.
    PushLayer frosted{1, LayerBackdropBlur{{{4, 4}, {20, 20}}, 3}};
    auto both = frosted;
    both.blur = 4;
    check(capture(frames, {{full, chip, both, PopLayer{}}}, {32, 32}) ==
              capture(frames, {{full, chip, frosted, PopLayer{}}}, {32, 32}),
          "A layer's own blur leaves its backdrop alone");

    CpuRenderer renderer;
    constexpr CaptureExtent extent{4096, 2049};
    std::vector<std::uint8_t> target(std::size_t(extent.width) * extent.height * 4);
    renderer.set_target({extent, target});
    check(has(renderer.submit({1, {4096, 2049}, 1}, {{full, blurred(1), chip, PopLayer{}}}), "layer_limit",
              "/commands/1/blur") &&
              target.front() == 0 && renderer.layers() == 0,
          "A layer blur's scratch counts toward the surface budget before drawing");
}

// No shader runs here: a layer effect's fallback is the layer as it was painted.
void layer_effect_fallbacks() {
    CpuFrameCapture frames;
    const DrawRect chip{{{8, 6}, {10, 12}}, {1, .5f, 0, 1}};
    PushLayer plain{.6f};
    plain.color_matrix = ColorMatrix::saturation(.3f);
    auto shaken = plain;
    shaken.effect = LayerEffectPass{{"test.shake", {4.f}}, {{10, 8}, {2, 2}}, {}};
    check(capture(frames, {{shaken, chip, PopLayer{}}}, {32, 32}) ==
              capture(frames, {{plain, chip, PopLayer{}}}, {32, 32}),
          "An effect without its shader must compose the whole layer");
    CpuRenderer renderer;
    std::vector<std::uint8_t> target(32 * 32 * 4);
    renderer.set_target({{32, 32}, target});
    auto invisible = shaken;
    invisible.opacity = 0;
    check(renderer.submit({1, {32, 32}, 1}, {{shaken, chip, PopLayer{}, invisible, chip, PopLayer{}}}).empty() &&
              renderer.layer_effect_fallbacks() == 1,
          "Visible effects must be reported as fallbacks");
    check(renderer.submit({2, {32, 32}, 1}, {{plain, chip, PopLayer{}}}).empty() &&
              renderer.layer_effect_fallbacks() == 0,
          "The count belongs to the last submission");
}

// Alpha along a row or column of a frame.
std::vector<int> alphas(const CapturedImage& image, unsigned line, bool column = false) {
    std::vector<int> result;
    for (unsigned i = 0; i < (column ? image.extent.height : image.extent.width); ++i)
        result.push_back(column ? pixel(image, line, i)[3] : pixel(image, i, line)[3]);
    return result;
}
void snapped_borders() {
    CpuFrameCapture frames;
    // Every side of a border has the same whole number of pixels: its width rounded down, but at least one.
    for (const bool antialias : {false, true})
        for (const float radius : {0.f, 3.f})
            for (const auto& [scale, width, expected] : {std::tuple{1.f, .4f, 1},
                                                         {1.f, 1.f, 1},
                                                         {1.25f, 1.f, 1},
                                                         {1.5f, 1.f, 1},
                                                         {1.75f, 1.f, 1},
                                                         {2.f, 1.f, 2},
                                                         {2.5f, 1.2f, 3},
                                                         {1.5f, 2.f, 3},
                                                         {1.25f, 2.f, 2}})
                for (int step = 0; step < 8; ++step) {
                    const float at = 2 + step * .125f;
                    const DrawBorder border{
                        {{at, at}, {11.3f, 12.7f}}, {width, width, width, width}, {1, 1, 1, 1}, radius, antialias};
                    const auto image = capture(frames, {{border}}, {18, 18}, scale);
                    for (const bool column : {false, true}) {
                        const auto line = alphas(image, unsigned(9 * scale), column);
                        const auto low = unsigned(std::ceil(at * double(scale) - .5));
                        const double end = double(at) + (column ? border.rect.size.height : border.rect.size.width);
                        const auto high = unsigned(std::ceil(end * scale - .5));
                        for (unsigned i = 0; i < line.size(); ++i)
                            check(
                                line[i] ==
                                    ((i >= low && i < low + expected) || (i < high && i + expected >= high) ? 255 : 0),
                                "A border's sides must be equally wide on whole pixels at the box's hard edges");
                    }
                }
    // A mirrored box snaps to the same pixels, and a turned one stays continuous.
    const DrawBorder border{{{2.3f, 2.3f}, {8.3f, 8.3f}}, {1, 1, 1, 1}, {1, 1, 1, 1}, 0, true};
    auto mirrored = border;
    mirrored.rect.origin.x = 16 - 2.3f - 8.3f;
    check(capture(frames, {{border}}, {16, 16}, 1.25f) ==
              capture(frames, {{PushTransform{{-1, 0, 0, 1, 16, 0}}, mirrored, PopTransform{}}}, {16, 16}, 1.25f),
          "A mirrored border must snap to the pixels of the border it mirrors");
    const auto turned =
        capture(frames, {{PushTransform{{.8f, .6f, -.6f, .8f, 6, 0}}, border, PopTransform{}}}, {16, 16}, 1.25f);
    unsigned partial = 0;
    for (std::size_t i = 3; i < turned.pixels.size(); i += 4) partial += turned.pixels[i] > 0 && turned.pixels[i] < 255;
    check(partial > 20, "A turned antialiased border must cover pixels in part");
}
// An outline keeps one whole distance and width to the box it surrounds, wherever that box lies.
void snapped_outlines() {
    CpuFrameCapture frames;
    const auto outlined = [](Rect box, float radius, float offset, float width) {
        const float grow = offset + width;
        DrawStroke stroke{
            {{box.origin.x - grow, box.origin.y - grow}, {box.size.width + 2 * grow, box.size.height + 2 * grow}},
            {1, 1, 1, 1},
            width,
            radius > 0 ? radius + grow : 0};
        stroke.around = StrokeAround{box, radius, offset};
        return stroke;
    };
    for (const float radius : {0.f, 3.f})
        for (const auto& [scale, offset, width, distance, thickness] : {std::tuple{1.f, 1.f, 2.f, 1u, 2u},
                                                                        {1.25f, 1.f, 2.f, 1u, 2u},
                                                                        {1.5f, 1.f, 2.f, 2u, 3u},
                                                                        {1.75f, 2.f, 1.5f, 4u, 2u},
                                                                        {2.f, 1.f, 1.5f, 2u, 3u},
                                                                        {1.25f, 0.f, .3f, 0u, 1u}})
            for (int step = 0; step < 8; ++step) {
                const float at = 6 + step * .125f;
                const Rect box{{at, at}, {11.3f, 12.7f}};
                const auto stroke = outlined(box, radius, offset, width);
                const auto image = capture(frames, {{stroke}}, {26, 26}, scale);
                // The hard square with the box's edges shows which pixels the box covers.
                const auto filled = capture(frames, {{DrawRect{box, {1, 1, 1, 1}}}}, {26, 26}, scale);
                for (const bool column : {false, true}) {
                    const auto line = alphas(image, unsigned(12 * scale), column);
                    const auto inside = alphas(filled, unsigned(12 * scale), column);
                    const auto first = unsigned(std::find(inside.begin(), inside.end(), 255) - inside.begin());
                    const auto end = unsigned(inside.rend() - std::find(inside.rbegin(), inside.rend(), 255));
                    for (unsigned i = 0; i < line.size(); ++i) {
                        const bool before = i + distance + thickness >= first && i + distance < first;
                        const bool after = i >= end + distance && i < end + distance + thickness;
                        check(line[i] == (before || after ? 255 : 0),
                              "An outline must keep one whole distance and width to its snapped box");
                    }
                }
            }
    // The dashes at a square outline's corners do not depend on how its place rounds: every box a whole number of
    // pixels away shows the same pattern.
    for (const float scale : {1.25f, 1.5f, 1.75f}) {
        std::vector<std::uint8_t> first;
        for (unsigned moved = 0; moved < 12; ++moved) {
            const unsigned at = 6 + moved;
            auto dashed = outlined({{float(at / double(scale)), float(at / double(scale))},
                                    {float(17 / double(scale)), float(13 / double(scale))}},
                                   0, 1, 1);
            dashed.dash_length = 2.674f;
            dashed.gap_length = 1.325f;
            const auto image = capture(frames, {{dashed}}, {32, 32}, scale);
            std::vector<std::uint8_t> shown;
            for (unsigned y = at - 4; y < at + 17; ++y)
                for (unsigned x = at - 4; x < at + 21; ++x) shown.push_back(pixel(image, x, y)[3]);
            if (moved == 0) first = shown;
            check(shown == first, "A dashed outline must show one pattern wherever its box lies on whole pixels");
        }
    }
    // Mirrored it covers the same pixels; without its box, turned or stretched along one axis it stays continuous.
    const Rect box{{6.3f, 6.3f}, {11.3f, 11.3f}};
    const auto stroke = outlined(box, 0, 1, 1);
    auto mirrored_box = box;
    mirrored_box.origin.x = 26 - box.origin.x - box.size.width;
    check(capture(frames, {{stroke}}, {26, 26}, 1.5f) ==
              capture(frames, {{PushTransform{{-1, 0, 0, 1, 26, 0}}, outlined(mirrored_box, 0, 1, 1), PopTransform{}}},
                      {26, 26}, 1.5f),
          "A mirrored outline must snap to the pixels of the outline it mirrors");
    auto plain = stroke;
    plain.around.reset();
    for (const Affine2D transform : {Affine2D{.8f, .6f, -.6f, .8f, 9, -3}, Affine2D{1, 0, 0, .9f, 0, 0}})
        check(capture(frames, {{PushTransform{transform}, stroke, PopTransform{}}}, {26, 26}, 1.25f) ==
                  capture(frames, {{PushTransform{transform}, plain, PopTransform{}}}, {26, 26}, 1.25f),
              "A turned or unevenly scaled outline must stay continuous");
    check(capture(frames, {{stroke}}, {26, 26}, 1.25f) != capture(frames, {{plain}}, {26, 26}, 1.25f),
          "A stroke that surrounds no box must stay continuous");
}
// What fills a bordered box starts where its border ends: no backdrop between them and no border covered, also through
// nested borders.
void content_inside_borders() {
    CpuFrameCapture frames;
    const Color white{1, 1, 1, 1}, green{0, 1, 0, 1}, red{1, 0, 0, 1};
    const auto inset = [](const Rect& r, float by) {
        return Rect{{r.origin.x + by, r.origin.y + by}, {r.size.width - 2 * by, r.size.height - 2 * by}};
    };
    enum class Content { hard, smooth, clip, mask, image };
    const std::array<std::uint8_t, 4> red_texel{255, 0, 0, 255};
    check(frames.bind_image({1}, {{1, 1}, red_texel}).empty(), "Bind failed");
    bool moved = false;
    for (const float scale : {.5f, 1.f, 1.25f, 1.5f, 1.75f, 2.f, 2.5f})
        for (const float width : {1.f, 1.5f})
            for (const auto content : {Content::hard, Content::smooth, Content::clip, Content::mask, Content::image})
                for (int step = 0; step < 8; ++step) {
                    const float at = 2 + step * .125f;
                    const Rect outer{{at, at}, {25.3f, 24.7f}}, inner = inset(outer, width);
                    const Rect filled = inset(inner, 1);
                    const auto list = [&](bool boxes) {
                        const Edges widths{width, width, width, width}, thin{1, 1, 1, 1};
                        UiDrawList list;
                        auto& out = list.commands;
                        out.push_back(DrawBorder{outer, widths, white});
                        if (boxes) out.push_back(PushBorderBox{outer, widths});
                        out.push_back(DrawBorder{inner, thin, green, 3, true});
                        if (boxes) out.push_back(PushBorderBox{inner, thin});
                        const DrawRect fill{filled, red}, over{{{0, 0}, {30, 30}}, red};
                        if (content == Content::hard) out.push_back(fill);
                        if (content == Content::smooth)
                            out.push_back(DrawRect{filled, red, 2, {}, FillShape::rectangle, true});
                        if (content == Content::clip) out.insert(out.end(), {PushClip{filled}, over, PopClip{}});
                        if (content == Content::mask)
                            out.insert(out.end(), {PushLayer{1, std::nullopt, LayerClip{filled, 2}}, over, PopLayer{}});
                        if (content == Content::image)
                            out.push_back(DrawImage{filled, {1}, {{0, 0}, {1, 1}}, white, true});
                        if (boxes) out.insert(out.end(), {PopBorderBox{}, PopBorderBox{}});
                        return list;
                    };
                    const auto image = capture(frames, list(true), {30, 30}, scale);
                    moved |= image != capture(frames, list(false), {30, 30}, scale);
                    const auto first = unsigned(std::max(1.f, std::floor(width * scale)));
                    const auto second = unsigned(std::max(1.f, std::floor(scale)));
                    for (const bool column : {false, true}) {
                        const double end = double(at) + (column ? outer.size.height : outer.size.width);
                        const auto low = unsigned(std::ceil(at * double(scale) - .5)),
                                   high = unsigned(std::ceil(end * scale - .5));
                        const auto middle = unsigned(14 * scale);
                        for (unsigned i = 0; i < unsigned(30 * scale); ++i) {
                            const auto shown = column ? pixel(image, middle, i) : pixel(image, i, middle);
                            using Pixel = std::array<std::uint8_t, 4>;
                            const auto from_edge = i < low || i >= high ? 0 : std::min(i - low, high - 1 - i);
                            const auto expected = i < low || i >= high         ? Pixel{0, 0, 0, 0}
                                                  : from_edge < first          ? Pixel{255, 255, 255, 255}
                                                  : from_edge < first + second ? Pixel{0, 255, 0, 255}
                                                                               : Pixel{255, 0, 0, 255};
                            check(shown == expected,
                                  "Content must start at the pixel where each border around it ends");
                        }
                    }
                }
    check(moved, "The border boxes must be what closes the gap");

    // Mirrored it covers the same pixels. A turned box joins nothing, and content that meets no border stays.
    const Rect outer{{2.3f, 2.3f}, {11.3f, 11.3f}};
    const Edges widths{1, 1, 1, 1};
    const auto framed = [&](Rect box, Rect content) {
        return UiDrawList{
            {DrawBorder{box, widths, white}, PushBorderBox{box, widths}, DrawRect{content, red}, PopBorderBox{}}};
    };
    const auto under = [](const Affine2D& transform, UiDrawList list) {
        list.commands.insert(list.commands.begin(), PushTransform{transform});
        list.commands.push_back(PopTransform{});
        return list;
    };
    const auto without = [](UiDrawList list) {
        std::erase_if(list.commands, [](const DrawCommand& command) {
            return std::holds_alternative<PushBorderBox>(command) || std::holds_alternative<PopBorderBox>(command);
        });
        return list;
    };
    auto mirrored = outer;
    mirrored.origin.x = 16 - outer.origin.x - outer.size.width;
    check(capture(frames, framed(outer, inset(outer, 1)), {16, 16}, 1.25f) ==
              capture(frames, under({-1, 0, 0, 1, 16, 0}, framed(mirrored, inset(mirrored, 1))), {16, 16}, 1.25f),
          "Mirrored content must meet its border at the pixels it mirrors");
    const auto turned = under({.8f, .6f, -.6f, .8f, 6, 0}, framed(outer, inset(outer, 1)));
    check(capture(frames, turned, {16, 16}, 1.25f) == capture(frames, without(turned), {16, 16}, 1.25f),
          "Content of a turned border must stay continuous");
    const auto apart = framed(outer, inset(outer, 1.4f));
    check(capture(frames, apart, {16, 16}, 1.25f) == capture(frames, without(apart), {16, 16}, 1.25f),
          "Content apart from the border must keep its own pixels");
    const Rect shifted{{2.72f, 2.72f}, {10.3f, 10.3f}}; // Its inner edge and its border round apart.
    const auto pictured = [&](bool joins) {
        return UiDrawList{{DrawBorder{shifted, widths, white}, PushBorderBox{shifted, widths},
                           DrawImage{inset(shifted, 1), {1}, {{0, 0}, {1, 1}}, white, joins}, PopBorderBox{}}};
    };
    check(capture(frames, pictured(false), {16, 16}, 1.25f) ==
                  capture(frames, without(pictured(false)), {16, 16}, 1.25f) &&
              capture(frames, pictured(true), {16, 16}, 1.25f) != capture(frames, pictured(false), {16, 16}, 1.25f),
          "Only an image that asks for it may move to its border");
}
// The fill, inset shadow and border of a box share its edge: behind them, the backdrop keeps the uncovered share.
void shared_edges() {
    CpuFrameCapture frames;
    const DrawRect white{{{0, 0}, {16, 16}}, {1, 1, 1, 1}};
    const Rect box{{2.3f, 2.3f}, {11.3f, 11.3f}};
    const Edges widths{1, 1, 1, 1};
    const auto difference = [](const CapturedImage& a, const CapturedImage& b) {
        int worst = 0;
        for (std::size_t i = 0; i < a.pixels.size(); ++i)
            worst = std::max(worst, std::abs(int(a.pixels[i]) - int(b.pixels[i])));
        return worst;
    };
    for (const float scale : {1.f, 1.25f, 1.5f, 2.f, 3.f})
        for (const float radius : {2.f, 5.f, 100.f})
            for (const float alpha : {1.f, .5f, .1f}) {
                const Color black{0, 0, 0, 1}, line{0, 0, 0, alpha};
                DrawRect fill{box, black, radius, {}, FillShape::rectangle, true};
                const auto alone = capture(frames, {{white, fill}}, {16, 16}, scale);
                fill.border = BorderOver{widths, alpha};
                const DrawBorder border{box, widths, line, radius, true};
                check(difference(capture(frames, {{white, fill, border}}, {16, 16}, scale), alone) <= 1,
                      "A border of the fill's color must leave the shape of the fill alone");
                DrawShadow inset{box, black, radius, 0, true};
                inset.spread = 100;
                inset.antialias = true;
                check(difference(capture(frames, {{white, inset}}, {16, 16}, scale), alone) <= 1,
                      "An inset shadow that fills its box must have the edge of a fill");
                inset.border = fill.border;
                check(difference(capture(frames, {{white, inset, border}}, {16, 16}, scale), alone) <= 1,
                      "An inset shadow must leave the edge to the border above it");
                DrawShadow outer{box, black, radius};
                outer.antialias = true;
                check(difference(capture(frames, {{white, outer}}, {16, 16}, scale), alone) <= 1,
                      "A hard outer shadow must have the edge of a fill");
            }
    // White on black: an opaque dark border must hide the bright fill beneath the box's edge.
    const DrawRect dark{{{0, 0}, {16, 16}}, {0, 0, 0, 1}};
    DrawRect fill{box, {1, 1, 1, 1}, 5, {}, FillShape::rectangle, true};
    fill.border = BorderOver{{2, 2, 2, 2}, 1};
    const auto image =
        capture(frames, {{dark, fill, DrawBorder{box, {2, 2, 2, 2}, {0, 0, 0, 1}, 5, true}}}, {16, 16}, 2);
    check(pixel(image, 6, 6)[0] == 0 && pixel(image, 16, 16)[0] == 255, "A fill must not show outside its border");
}

void images_and_lifetime() {
    CpuFrameCapture frames;
    std::vector<std::uint8_t> texels{0, 0, 0, 255, 255, 255, 255, 255};
    check(frames.bind_image({7}, {{2, 1}, texels}).empty(), "Bind failed");
    texels.assign(8, 0); // Binding owns its copy.
    auto image = capture(frames, {{DrawImage{{{0, 0}, {1, 1}}, {7}}}});
    check(pixel(image, 0, 0) == std::array<std::uint8_t, 4>{188, 188, 188, 255},
          "sRGB decode must precede bilinear sampling");
    image = capture(frames, {{DrawImage{{{0, 0}, {1, 1}}, {7}, {{0.5f, 0}, {0.5f, 1}}, {1, 0, 0, 0.5f}}}});
    check(pixel(image, 0, 0) == std::array<std::uint8_t, 4>{188, 0, 0, 128}, "Crop/tint/alpha differs");
    texels = {128, 128, 128, 255};
    check(frames.bind_image({8}, {{1, 1}, texels, CpuImageEncoding::rgba8_unorm}).empty(), "UNORM bind failed");
    image = capture(frames, {{DrawImage{{{0, 0}, {1, 1}}, {8}}}});
    check(pixel(image, 0, 0)[0] == 188, "Linear image data was decoded as sRGB");
    const std::vector<std::uint8_t> premultiplied{64, 32, 0, 128};
    check(frames.bind_image({9}, {{1, 1}, premultiplied, CpuImageEncoding::rgba8_unorm, ImageAlpha::premultiplied})
              .empty(),
          "Premultiplied bind failed");
    image = capture(frames, {{DrawRect{{{0, 0}, {1, 1}}, {1, 1, 1, 1}}, DrawImage{{{0, 0}, {1, 1}}, {9}}}});
    check(pixel(image, 0, 0) == std::array<std::uint8_t, 4>{224, 207, 187, 255},
          "Premultiplied RGB was weighted by alpha again");
    image = capture(frames, {{DrawImage{{{0, 0}, {1, 1}}, {9}, {{0, 0}, {1, 1}}, {1, 1, 1, 0.5f}}}});
    check(pixel(image, 0, 0) == std::array<std::uint8_t, 4>{99, 71, 0, 64},
          "Tint alpha did not scale premultiplied RGB");
    CpuRenderer renderer;
    std::vector<std::uint8_t> target(8 * 8 * 4, 0);
    renderer.set_target({{8, 8}, target});
    check(renderer.bind_image({1}, {{1, 1}, texels}).empty(), "Renderer bind failed");
    UiDrawList clipped{{PushClip{{{0, 0}, {0, 0}}}, DrawImage{{{0, 0}, {8, 8}}, {1}}, PopClip{}}};
    renderer.retire(100); // Cannot retire a future referencing frame.
    check(renderer.submit({1, {8, 8}, 1}, clipped).empty(), "Clipped image rejected");
    check(has(renderer.unbind_image({1}), "resource_in_use", "/image") &&
              has(renderer.bind_image({1}, {{1, 1}, texels}), "resource_in_use", "/image"),
          "Clipped resource did not pin through retirement");
    renderer.retire(1);
    check(renderer.unbind_image({1}).empty(), "Completed image remained pinned");
    for (std::uint64_t i = 1; i <= 64; ++i)
        check(renderer.bind_image({i}, {{1, 1}, texels}).empty(), "Image capacity too small");
    check(has(renderer.bind_image({65}, {{1, 1}, texels}), "image_limit", "/image"), "Image limit ignored");
}
void rejection_is_atomic() {
    CpuRenderer renderer;
    std::vector<std::uint8_t> target(8 * 8 * 4, 17), texture(4, 255);
    renderer.set_target({{8, 8}, target});
    renderer.bind_image({1}, {{1, 1}, texture});
    const auto original = target;
    const DrawRect fill{{{0, 0}, {8, 8}}, {1, 1, 1, 1}};
    check(has(renderer.submit({1, {8, 8}, 1}, {{fill, DrawImage{{{0, 0}, {1, 1}}, {2}}}}), "invalid_handle",
              "/commands/1/image"),
          "Missing image accepted");
    check(target == original && renderer.unbind_image({1}).empty(), "Rejected frame changed pixels or resource use");
    check(has(renderer.submit({1, {8, 8}, 1}, {{fill, PopClip{}}}), "unbalanced_stack", "/commands/1"),
          "Unbalanced stack accepted");
    check(has(renderer.submit({1, {8, 8}, 1},
                              {{fill, PushTransform{{1e30f, 0, 0, 1e30f, 0, 0}},
                                PushTransform{{1e30f, 0, 0, 1e30f, 0, 0}}, PopTransform{}, PopTransform{}}}),
              "geometry_overflow", "/commands/2/transform"),
          "Composed overflow accepted");
    check(has(renderer.submit({1, {8, 8}, 1}, {{fill, PushTransform{{1, 0.5f, 0, 1, 0, 0}}, PushClip{{{0, 0}, {1, 1}}},
                                                PopClip{}, PopTransform{}}}),
              "unsupported_clip", "/commands/2"),
          "Skewed clip accepted");
    check(target == original, "Late rejection modified target");
    check(renderer.submit({1, {8, 8}, 1}, {{fill}}).empty(), "Rejection consumed frame number");
    check(has(renderer.submit({1, {8, 8}, 1}, {}), "stale_frame", "/frame"), "Stale submission accepted");
    check(has(renderer.submit({2, {9, 8}, 1}, {}), "extent_mismatch", "/target/extent"), "Extent mismatch accepted");
    check(has(renderer.bind_image({0}, {{1, 1}, texture}), "invalid_handle", "/image"), "Zero image handle accepted");
    check(has(renderer.bind_image({1}, {{2, 2}, texture}), "invalid_image", "/image/pixels"),
          "Wrong image byte count accepted");
    check(has(renderer.bind_image({1}, {{1, 1}, texture, static_cast<CpuImageEncoding>(9)}), "unknown_value",
              "/image/encoding"),
          "Unknown encoding accepted");
    check(has(renderer.bind_image({1}, {{1, 1}, texture, CpuImageEncoding::rgba8_srgb, static_cast<ImageAlpha>(9)}),
              "unknown_value", "/image/alpha"),
          "Unknown image alpha accepted");
    renderer.bind_image({1}, {{1, 1}, texture});
    check(has(renderer.submit({2, {8, 8}, 1}, {{fill, DrawImage{{{0, 0}, {0, 0}}, {1}, {{0.75f, 0}, {0.5f, 1}}}}}),
              "out_of_range", "/commands/1/source"),
          "Clipped or zero-area source crop bypassed validation");
    renderer.retire(1);
    check(renderer.unbind_image({1}).empty(), "Rejected image crop pinned a resource");
    CpuFrameCapture frames;
    UiDrawList empty;
    check(has(frames.capture({0, {1, 1}, 1, {1, 1}, nullptr}).diagnostics, "missing_input", "/paint"),
          "Null paint accepted");
    check(has(frames.capture({0, {1, 1}, 1, {2, 2}, &empty}).diagnostics, "extent_mismatch", "/extent"),
          "Capture extent mismatch accepted");
    check(
        has(frames.capture({0, {100000, 100000}, 1, {100000, 100000}, &empty}).diagnostics, "capture_limit", "/extent"),
        "Capture allocation unbounded");
}
struct Rasterizer : GlyphRasterizer {
    std::uint64_t face_revision(FontId) const override { return 1; }
    Result<GlyphBitmap> rasterize(const GlyphRasterRequest& r) override {
        if (r.glyph == 99) return {{}, {{"fixture_failure", Severity::error, "/glyph", "Injected failure.", {}}}};
        return {GlyphBitmap{2, 2, 0, 2, {255, 128, 64, 0}}, {}};
    }
};
void glyphs_and_runner() {
    Rasterizer rasterizer;
    GlyphCache cache(rasterizer);
    CpuFrameCapture frames(&cache);
    GlyphRun run{{0}, 16, {{1, 0, {1, 3}, {0}}}, {}};
    UiDrawList list{{DrawGlyphRun{{0, 0}, run, {1, 1, 1, 1}}}};
    auto image = capture(frames, list);
    check(pixel(image, 1, 1) == std::array<std::uint8_t, 4>{255, 255, 255, 255} && pixel(image, 2, 1)[3] == 128 &&
              pixel(image, 1, 2)[3] == 64 && pixel(image, 2, 2)[3] == 0,
          "Glyph baseline or linear coverage differs");
    check(capture(frames, list) == image, "Repeated glyph capture differs");
    auto named_texture = list;
    DrawRect textured{};
    textured.procedural = ProceduralFill{.shader = "example.texture",
                                         .named_parameters = NamedShaderParameters{{"tiles", ImageHandle{1}}}};
    named_texture.commands.push_back(textured);
    check(capture(frames, named_texture) == image, "Glyph atlas must avoid named procedural texture handles");
    CpuFrameCapture no_cache;
    check(has(no_cache.capture({0, {8, 8}, 1, {8, 8}, &list}).diagnostics, "unsupported_command", "/commands/0"),
          "Glyph without cache silently substituted");
    // Explicit host image handles collide with the first atlas range; preserve them.
    std::array<std::uint8_t, 4> red{255, 0, 0, 255};
    frames.bind_image({1}, {{1, 1}, red});
    list.commands.push_back(DrawImage{{{5, 5}, {1, 1}}, {1}});
    check(pixel(capture(frames, list), 5, 5)[0] == 255, "Atlas overwrote host image");
    std::get<DrawGlyphRun>(list.commands[0]).run.glyphs[0].id = 99;
    auto failed = frames.capture({0, {8, 8}, 1, {8, 8}, &list});
    check(!failed && has(failed.diagnostics, "fixture_failure", "/commands/0/run/glyphs/0/glyph"),
          "Glyph failure location lost");
    check(frames.unbind_image({1}).empty(), "Capture did not retire host images");
    ReplayRecording recording;
    recording.viewport = {12, 12};
    recording.styles.resize(1);
    recording.styles[0].background = {1, 0, 0, 1};
    recording.steps = {ReplayResize{{16, 10}}, ReplayScale{1.25f}};
    PlaceholderTextShaper text;
    auto result = run_offscreen({&recording, &text, frames.backend(), &frames});
    check(result && result.value->frames.size() == 3 && result.value->frames[2].extent == CaptureExtent{20, 13},
          "CPU offscreen runner failed");
    check(result.value == run_offscreen({&recording, &text, frames.backend(), &frames}).value,
          "CPU runner nondeterministic");
    struct Reentrant : Rasterizer {
        CpuFrameCapture* frames = nullptr;
        Result<GlyphBitmap> rasterize(const GlyphRasterRequest& r) override {
            UiDrawList empty;
            check(has(frames->capture({0, {1, 1}, 1, {1, 1}, &empty}).diagnostics, "reentrant_capture", "/capture"),
                  "Reentrant capture accepted");
            std::array<std::uint8_t, 4> bytes{};
            check(has(frames->bind_image({1}, {{1, 1}, bytes}), "reentrant_capture", "/capture"),
                  "Binding mutated during raster callback");
            return Rasterizer::rasterize(r);
        }
    } reentrant;
    GlyphCache reentrant_cache(reentrant);
    CpuFrameCapture guarded(&reentrant_cache);
    reentrant.frames = &guarded;
    list.commands.resize(1);
    std::get<DrawGlyphRun>(list.commands[0]).run.glyphs[0].id = 1;
    check(capture(guarded, list) == image, "Rejected reentry damaged outer capture");
    struct Large : Rasterizer {
        Result<GlyphBitmap> rasterize(const GlyphRasterRequest&) override {
            return {GlyphBitmap{254, 254, 0, 0, std::vector<std::uint8_t>(254 * 254, 255)}, {}};
        }
    } large;
    GlyphCache large_cache(large);
    CpuFrameCapture bounded(&large_cache);
    for (unsigned i = 1; i <= 63; ++i) check(bounded.bind_image({i}, {{1, 1}, red}).empty(), "Capacity setup failed");
    run.glyphs.push_back({2, 1, {1, 3}, {0}});
    UiDrawList pages{{DrawGlyphRun{{0, 0}, run, {1, 1, 1, 1}}}};
    auto rejected = bounded.capture({0, {8, 8}, 1, {8, 8}, &pages});
    check(!rejected && has(rejected.diagnostics, "image_limit", "/image"), "Atlas pages bypassed shared image limit");
    check(bounded.unbind_image({63}).empty(), "Failure pinned host resources");
    check(!capture(bounded, pages).pixels.empty(), "Rejected partial atlas leaked a temporary binding");
}
}
// A profiler times every submission and records only successful ones, without changing a pixel.
void profiling() {
    class Ticking final : public ProfileClock {
    public:
        std::uint64_t now() noexcept override { return ++time; }
        std::uint64_t time = 0;
    } clock;
    auto profiler = std::move(*FrameProfiler::create({.enabled = true, .clock = &clock}).value);
    const UiDrawList list{{DrawRect{{{0, 0}, {6, 4}}, {1, 0, 0, 1}}, PushLayer{.5f},
                           DrawRect{{{2, 2}, {4, 4}}, {0, 0, 1, 1}}, PopLayer{}}};
    std::vector<std::uint8_t> profiled(8 * 4 * 4), plain(8 * 4 * 4);
    CpuRenderer renderer, reference;
    renderer.set_target({{8, 4}, profiled});
    reference.set_target({{8, 4}, plain});
    renderer.set_profiler(&profiler);
    profiler.begin(1);
    check(renderer.submit({5, {8, 4}, 1}, list).empty() && reference.submit({5, {8, 4}, 1}, list).empty(),
          "Both renderers accept the list");
    profiler.end(FrameOutcome::unchanged);
    check(profiled == plain, "Profiling changes no pixel");
    profiler.begin(2);
    check(has(renderer.submit({5, {8, 4}, 1}, list), "stale_frame", "/frame"), "A stale frame is rejected");
    profiler.end(FrameOutcome::unchanged);
    const auto readings = clock.time;
    check(renderer.submit({6, {8, 4}, 1}, list).empty() && clock.time == readings,
          "A submission outside a frame reads no clock");
    const auto snapshot = profiler.snapshot();
    const auto& accepted = snapshot.frames.at(0);
    check(accepted.submission == 5u && accepted.counter(WorkCounter::submissions) == 1u &&
              accepted.counter(WorkCounter::raster_pixels) == 32u && accepted.counter(WorkCounter::layers) == 1u &&
              accepted.stage(CpuStage::scalar_raster).calls == 1 &&
              accepted.stage(CpuStage::scalar_raster).exclusive.status == SampleStatus::available,
          "A successful submission records its frame, pixels, layers and raster time");
    const auto& rejected = snapshot.frames.at(1);
    check(!rejected.submission && !rejected.counter(WorkCounter::submissions) &&
              !rejected.counter(WorkCounter::raster_pixels) && rejected.stage(CpuStage::scalar_raster).calls == 1,
          "A rejected submission records its time and nothing else");
}

int main() {
    try {
        layers();
        backdrop_blur();
        layer_clips();
        layer_masks();
        layer_color_matrices();
        layer_blurs();
        layer_effect_fallbacks();
        pixels_and_geometry();
        strokes();
        dash_samples();
        exact_coverage();
        analytic_fills();
        procedural_fallbacks();
        custom_shape_fallbacks();
        linear_gradients();
        multi_stop_gradients();
        border_gradients();
        stroke_gradients();
        radial_gradients();
        conic_gradients();
        conic_edges();
        box_shadows();
        inset_shadows();
        blurred_shadows();
        snapped_borders();
        snapped_outlines();
        content_inside_borders();
        shared_edges();
        images_and_lifetime();
        rejection_is_atomic();
        glyphs_and_runner();
        profiling();
        std::cout << "CPU scalar pixels, resources, rejection, glyph capture, replay and profiling checks passed.\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
