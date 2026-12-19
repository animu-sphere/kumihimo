#pragma once

#include <string>

namespace kumihimo {

// sRGB-encoded components in [0, 1] with straight (non-premultiplied) alpha.
// Backends convert to their target format and blending convention.
struct Color {
    float r = 0;
    float g = 0;
    float b = 0;
    float a = 0;
    bool operator==(const Color&) const = default;
};

// Hue in degrees [0, 360] (360 names the same color as 0) and saturation/value in [0, 1]
// of the sRGB-encoded components, so the model matches hexadecimal sRGB colors. Keeping hue
// separate from the color retains it while saturation or value is zero.
struct HsvColor {
    double hue = 0;
    double saturation = 0;
    double value = 0;
    bool operator==(const HsvColor&) const = default;
};

// True for finite components within the ranges above.
bool valid(const HsvColor&) noexcept;
// The opaque sRGB color of a valid HSV value; an invalid one yields opaque black.
Color to_color(const HsvColor&) noexcept;
// The HSV value of a color's sRGB components, each clamped to [0, 1] with nonfinite ones read as zero; alpha is
// ignored. A gray, whose saturation is zero, has no hue of its own and takes `hue`, so a host that keeps the
// picker's last hue passes it to keep that hue through grays; an invalid `hue` reads as 0. to_color inverts it.
HsvColor to_hsv(const Color&, double hue = 0) noexcept;
// "#RRGGBB" from each sRGB component clamped to [0, 1], rounded to the nearest byte with
// halves upward; alpha is ignored and nonfinite components read as zero.
std::string format_hex_color(const Color&);

// The sRGB transfer function, which the renderers use to blend and interpolate gradients in linear light: one
// encoded component in [0, 1] to linear light, and back. A host whose colors are linear, such as a render
// setting, converts them to the sRGB components Color and HsvColor hold, and back.
double srgb_to_linear(double encoded) noexcept;
double linear_to_srgb(double linear) noexcept;

} // namespace kumihimo
