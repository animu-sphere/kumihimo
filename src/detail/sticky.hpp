#pragma once

#include <algorithm>
#include <optional>

namespace kumihimo::detail {

// One axis of a sticky box, in the coordinates of its scroll ancestor's padding box.
struct StickyAxis {
    std::optional<float> lead, trail; // The declared offsets from the port's edges.
    float start = 0, end = 0;         // The border box where flow and scrolling put it.
    float port_start = 0, port_end = 0;
    float room_start = 0, room_end = 0; // Where the border box may go: the parent's content box less the margins.
};

// How far a sticky box moves from its flow position to keep its offsets. A leading offset wins over a trailing one.
// The move never leaves the room nor goes against the flow position's side.
inline float sticky_shift(const StickyAxis& axis) {
    float shift = 0;
    if (axis.trail) shift = std::min(0.f, axis.port_end - *axis.trail - axis.end);
    if (axis.lead && axis.start + shift < axis.port_start + *axis.lead)
        shift = axis.port_start + *axis.lead - axis.start;
    if (shift > 0) shift = std::min(shift, std::max(0.f, axis.room_end - axis.end));
    if (shift < 0) shift = std::max(shift, std::min(0.f, axis.room_start - axis.start));
    return shift;
}

} // namespace kumihimo::detail
