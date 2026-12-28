#pragma once

#include <kumihimo/style/gradient.hpp>
#include <optional>

namespace kumihimo {

// Outside decoration; does not participate in layout or hit testing.
struct Outline {
    float width = 1;
    float offset = 0;
    Color color;
    float dash_length = 0;
    float gap_length = 0;
    float dash_offset = 0;
    std::optional<Gradient> gradient; // Replaces color when present, over the outline's outer rectangle.
    bool operator==(const Outline&) const = default;
};

} // namespace kumihimo
