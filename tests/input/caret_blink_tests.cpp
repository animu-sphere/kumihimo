#include <kumihimo/input/caret_blink.hpp>
#include "../check.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace kumihimo;
using kumihimo::test::check;

namespace {
void blinks() {
    CaretBlink blink({.interval = .5, .timeout = 2});
    check(blink.visible(0) && blink.visible(99) && !blink.changes_at(0),
          "A caret stays shown before its first restart");
    blink.restart(10);
    check(blink.visible(10) && blink.visible(10.499) && !blink.visible(10.5) && !blink.visible(10.999) &&
              blink.visible(11),
          "The caret must be shown and hidden for one interval each");
    check(blink.changes_at(10) == 10.5 && blink.changes_at(10.5) == 11. && blink.changes_at(10.7) == 11.,
          "The next change must be the next interval's start");
    check(blink.visible(9) && blink.changes_at(9) == 10.5, "A time before the restart shows the caret");
    blink.restart(10.6);
    check(blink.visible(10.6) && blink.visible(11.05) && blink.changes_at(10.6) == 11.1,
          "A restart must show a hidden caret for a whole interval");
}

void stops() {
    // A timeout inside a cycle ends with that cycle, when the caret is shown again.
    for (const double timeout : {1.5, 2.}) {
        CaretBlink blink({.interval = .5, .timeout = timeout});
        blink.restart(0);
        check(!blink.visible(1.5) && blink.changes_at(1.5) == 2. && blink.visible(2) && blink.visible(2.5) &&
                  blink.visible(1e9) && !blink.changes_at(2),
              "Blinking must end with the caret shown");
    }
    CaretBlink endless({.interval = .5, .timeout = INFINITY});
    endless.restart(0);
    check(!endless.visible(1e6 + .5) && endless.changes_at(1e6) == 1e6 + .5, "An infinite timeout must never stop");
    for (const CaretBlinkOptions steady :
         {CaretBlinkOptions{.interval = 0}, CaretBlinkOptions{.interval = -1}, CaretBlinkOptions{.interval = INFINITY},
          CaretBlinkOptions{.timeout = 0}, CaretBlinkOptions{.timeout = NAN}}) {
        CaretBlink blink(steady);
        blink.restart(0);
        check(blink.visible(.6) && !blink.changes_at(0), "Without blinking the caret must stay shown");
    }
}

// A host that paints only at changes_at() must see every change, whatever the interval rounds to.
void every_change() {
    CaretBlink blink({.interval = 1. / 3, .timeout = 60});
    double time = 1234.567891;
    blink.restart(time);
    bool shown = blink.visible(time);
    int changes = 0;
    while (const auto next = blink.changes_at(time)) {
        check(*next > time && blink.visible(*next) != shown, "Each reported change must change the caret");
        time = *next;
        shown = !shown;
        ++changes;
    }
    check(shown && changes == 182, "The changes until the timeout differ"); // 91 cycles of 2 * 333333 us pass 60 s.
}
} // namespace

int main() {
    try {
        blinks();
        stops();
        every_change();
        std::cout << "Caret blink interval, restart, timeout and change time checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
