#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <kumihimo/ui/authoring.hpp>
#include <limits>

namespace kumihimo::authoring::detail {

// The stop nearest `units` along a track `length` steps long whose stops are 0, 1, ... and, last, its end, which
// need not be a whole number of steps from the start. Ties go toward the end.
inline int nearest_stop(double units, double length, int last) {
    if (units >= (last - 1 + length) / 2) return last;
    return static_cast<int>(std::clamp(std::floor(units + 0.5), 0., last - 1.));
}

// Where a decimal value lies among the stops of `range`: on `stop`, up to float precision, or between stops with
// `stop` the nearest.
struct StopPosition {
    double units = 0;
    int stop = 0;
    bool on = false;
};
inline double stop_slack(NumberRange range, double value) {
    return std::max(range.step * 1e-3, std::abs(value) * std::numeric_limits<float>::epsilon());
}
inline StopPosition stop_position(NumberRange range, int last, double value) {
    const auto units = (value - range.minimum) / range.step;
    const auto stop = nearest_stop(units, (range.maximum - range.minimum) / range.step, last);
    const auto at = stop == last ? range.maximum : range.minimum + stop * range.step;
    return {units, stop, std::abs(value - at) <= stop_slack(range, value)};
}
// The first stop above a value, at most the last.
inline int stop_above(const StopPosition& position, int last) {
    return std::min(last, position.on ? position.stop + 1 : static_cast<int>(std::floor(position.units)) + 1);
}

// The double with the fewest digits that reads back as `value`, such as 0.3 for 0.3f.
inline double shortest_decimal(float value) {
    std::array<char, 64> buffer{};
    const auto written = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
    double read = value;
    if (written.ec == std::errc{}) (void)std::from_chars(buffer.data(), written.ptr, read);
    return read;
}

} // namespace kumihimo::authoring::detail
