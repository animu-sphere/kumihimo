#include <kumihimo/input/caret_blink.hpp>
#include <algorithm>
#include <cmath>

namespace kumihimo {
namespace {
std::int64_t microseconds(double seconds) { return std::llround(seconds * 1e6); }
// Longer than any session, and far from overflow when added to a host time.
constexpr double longest = 1e11;
} // namespace

CaretBlink::CaretBlink(CaretBlinkOptions options) {
    if (!std::isfinite(options.interval) || options.interval <= 0 || !(options.timeout > 0)) return;
    interval_ = std::max<std::int64_t>(1, microseconds(std::min(options.interval, longest)));
    // It ends on a change that shows the caret: every second one.
    const auto cycle = 2 * interval_;
    changes_ = 2 * ((microseconds(std::min(options.timeout, longest)) + cycle - 1) / cycle);
}

void CaretBlink::restart(double time) { start_ = microseconds(time); }

std::int64_t CaretBlink::phase(std::int64_t time) const {
    if (!start_ || !interval_ || time < *start_) return 0;
    return std::min((time - *start_) / interval_, changes_);
}

bool CaretBlink::visible(double time) const { return phase(microseconds(time)) % 2 == 0; }

std::optional<double> CaretBlink::changes_at(double time) const {
    const auto at = phase(microseconds(time));
    if (!start_ || at >= changes_) return std::nullopt;
    return static_cast<double>(*start_ + (at + 1) * interval_) / 1e6;
}

} // namespace kumihimo
