#pragma once

#include <kumihimo/layout/geometry.hpp>
#include <kumihimo/style/color.hpp>

namespace kumihimo {

// Finite distance-based shadow, not a Gaussian blur.
struct BoxShadow {
    Point offset;
    float softness = 0;
    Color color;
    bool inset = false;
    bool operator==(const BoxShadow&) const = default;
};

} // namespace kumihimo
