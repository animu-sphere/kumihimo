#pragma once

#include <kumihimo/layout/geometry.hpp>
#include <cmath>
#include <limits>

namespace kumihimo::detail {

inline bool safe_scale(float scale) {
    return scale > 0 && std::isfinite(scale) && 1.0 / scale <= std::numeric_limits<float>::max();
}

// Compose the border-origin transform with the mapping from the parent's allocation coordinates.
inline BoxTransform compose_box_transform(BoxTransform parent, BoxTransform local, Point origin) {
    if (local == BoxTransform{}) return parent;
    const auto offset = [](float base, float parent_scale, float local_offset, float local_scale, float pivot) {
        return float(base + double(parent_scale) * (local_offset + (1.0 - local_scale) * pivot));
    };
    return {{offset(parent.translation.x, parent.scale.x, local.translation.x, local.scale.x, origin.x),
             offset(parent.translation.y, parent.scale.y, local.translation.y, local.scale.y, origin.y)},
            {float(double(parent.scale.x) * local.scale.x), float(double(parent.scale.y) * local.scale.y)}};
}

inline bool safe_box_transform(BoxTransform transform, Rect rect) {
    const auto axis = [](float scale, float offset, float start, float size) {
        constexpr double limit = std::numeric_limits<float>::max();
        const double first = double(scale) * start + offset;
        const double length = double(scale) * size;
        return safe_scale(scale) && std::abs(first) <= limit && length <= limit && std::abs(first + length) <= limit;
    };
    return axis(transform.scale.x, transform.translation.x, rect.origin.x, rect.size.width) &&
           axis(transform.scale.y, transform.translation.y, rect.origin.y, rect.size.height);
}

} // namespace kumihimo::detail
