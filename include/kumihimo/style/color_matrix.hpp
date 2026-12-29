#pragma once

#include <array>
#include <cstddef>

namespace kumihimo {

// The largest magnitude of a ColorMatrix value.
inline constexpr float max_color_matrix_value = 16;

// Recolors what a layer painted, in linear light and without its alpha, which stays as it is. Each row makes one
// channel, red, green, then blue: it weighs the red, green and blue painted there and adds its fourth value, so 1 there
// is full light. Results clamp to [0, 1]. The default changes nothing.
struct ColorMatrix {
    std::array<float, 12> values{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};

    // 0 leaves the gray of equal luminance (the weights of Rec. 709), 1 changes nothing and more saturates.
    static constexpr ColorMatrix saturation(float amount) noexcept {
        const float r = .2126f * (1 - amount), g = .7152f * (1 - amount), b = .0722f * (1 - amount);
        return {{r + amount, g, b, 0, r, g + amount, b, 0, r, g, b + amount, 0}};
    }
    // Multiplies the light: 0 is black, 1 changes nothing and more brightens.
    static constexpr ColorMatrix brightness(float amount) noexcept {
        return {{amount, 0, 0, 0, 0, amount, 0, 0, 0, 0, amount, 0}};
    }
    // This matrix and then `next` as one, which clamps once, at the end.
    constexpr ColorMatrix then(const ColorMatrix& next) const noexcept {
        ColorMatrix result;
        for (std::size_t row = 0; row < 3; ++row)
            for (std::size_t column = 0; column < 4; ++column) {
                double sum = column == 3 ? next.values[row * 4 + 3] : 0;
                for (std::size_t k = 0; k < 3; ++k) sum += double(next.values[row * 4 + k]) * values[k * 4 + column];
                result.values[row * 4 + column] = float(sum);
            }
        return result;
    }
    bool operator==(const ColorMatrix&) const = default;
};

} // namespace kumihimo
