#pragma once

#include <cstdint>
#include <optional>

namespace kumihimo {

struct CaretBlinkOptions {
    // How long the caret is shown, and then hidden, in seconds. Zero, a negative or a non-finite time keeps it shown.
    double interval = .53;
    // How long after restart() it keeps blinking, in seconds. It then stays shown, so an idle window needs no frames.
    // Infinity never stops, and zero or less keeps the caret shown.
    double timeout = 5;
};

// When a text caret is shown, on the host's clock: finite host times in seconds, taken in whole microseconds. It reads
// no clock and requests no frame. The host calls restart() when the caret appears, moves or its text changes, leaves
// TextEditingPaint::caret out while visible() is false, and paints again at changes_at().
class CaretBlink final {
public:
    explicit CaretBlink(CaretBlinkOptions = {});
    // Shows the caret from `time` on for one interval.
    void restart(double time);
    // Whether the caret is shown; always before the first restart() and the time it was given.
    bool visible(double time) const;
    // The next host time after `time` at which visible() changes, if it will.
    std::optional<double> changes_at(double time) const;

private:
    std::int64_t phase(std::int64_t time) const;
    std::int64_t interval_ = 0; // Microseconds; 0 keeps the caret shown.
    std::int64_t changes_ = 0;  // How often it changes before it stays shown.
    std::optional<std::int64_t> start_;
};

} // namespace kumihimo
