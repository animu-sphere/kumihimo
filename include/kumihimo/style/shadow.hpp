#pragma once

#include <kumihimo/layout/geometry.hpp>
#include <kumihimo/style/color.hpp>

namespace kumihimo {

// A box shadow. softness fades the caster's coverage linearly in distance over that width (smoothstep); blur
// instead convolves it with a Gaussian whose standard deviation is blur / 2, reaching about 1.5 * blur. At most
// one of them is positive. spread grows an outer caster or shrinks an inset cutout, corner radius included.
struct BoxShadow {
    Point offset;
    float softness = 0;
    Color color;
    bool inset = false;
    float blur = 0;
    float spread = 0;
    bool operator==(const BoxShadow&) const = default;
};

} // namespace kumihimo
