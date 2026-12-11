#pragma once

#include <kumihimo/layout/geometry.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

namespace kumihimo::detail {

// How far a Gaussian shadow reaches beyond its caster: three standard deviations, 1.5 * blur.
inline constexpr double shadow_blur_reach = 1.5;

// The pixels a shadow can touch: an outer caster grown by its spread and falloff, or an inset clipping box.
inline std::optional<Rect> shadow_bounds(Rect rect, float softness, bool inset = false, float blur = 0,
                                         float spread = 0) {
    const double grow = inset ? 0 : std::max(0.0, double(spread) + double(softness) + shadow_blur_reach * double(blur));
    const double x = double(rect.origin.x) - grow, y = double(rect.origin.y) - grow;
    const double w = double(rect.size.width) + 2 * grow, h = double(rect.size.height) + 2 * grow;
    const auto safe = [](double value) {
        return std::isfinite(value) && std::abs(value) <= std::numeric_limits<float>::max();
    };
    if (!safe(x) || !safe(y) || !safe(w) || !safe(h) || !safe(x + w) || !safe(y + h)) return {};
    return Rect{{float(x), float(y)}, {float(w), float(h)}};
}

} // namespace kumihimo::detail
