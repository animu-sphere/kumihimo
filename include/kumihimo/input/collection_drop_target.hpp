#pragma once

#include <cstdint>
#include <string>

namespace kumihimo {

// Where a dragged item would land relative to the row `key`.
enum class DropPlacement : std::uint8_t { before, after };
struct CollectionDropTarget {
    std::string key;
    DropPlacement placement = DropPlacement::before;
    bool operator==(const CollectionDropTarget&) const = default;
};

} // namespace kumihimo
