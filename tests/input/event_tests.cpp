#include <kumihimo/input/event.hpp>
#include "../check.hpp"
#include <cmath>
#include <iostream>

using kumihimo::test::check;
using kumihimo::test::has;
using namespace std::chrono_literals;

namespace {

void normalized_events() {
    const kumihimo::InputEvent valid[] = {
        {10us, kumihimo::PointerDown{{1}, {12.5f, 4}, kumihimo::PointerButton::primary, {.shift = true}}},
        {11us, kumihimo::PointerCancel{{1}}},
        {12us, kumihimo::Scroll{{0, 0}, {0, -40}, {}}},
        {13us, kumihimo::KeyDown{kumihimo::Key::f12, {.control = true}, true}},
        {14us, kumihimo::TextInput{"日本"}},
        {15us, kumihimo::Navigate{kumihimo::Direction::left, false}},
        {16us, kumihimo::Activate{}},
    };
    for (auto key = kumihimo::Key::tab; key <= kumihimo::Key::right_bracket; key = kumihimo::Key(int(key) + 1))
        check(kumihimo::validate({0us, kumihimo::KeyDown{key}}).empty(), "Declared key rejected");
    check(has(kumihimo::validate({0us, kumihimo::KeyDown{kumihimo::Key(int(kumihimo::Key::right_bracket) + 1)}}),
              "unknown_value", "/key"),
          "The value after the last key accepted");
    for (const auto& event : valid) check(kumihimo::validate(event).empty(), "Valid event rejected");

    check(has(kumihimo::validate({-1us, kumihimo::Cancel{}}), "out_of_range", "/timestamp"),
          "Negative timestamp accepted");
    check(has(kumihimo::validate({0us, kumihimo::PointerMove{{}, {std::nanf(""), 0}, {}}}), "invalid_number",
              "/position/x"),
          "Non-finite pointer position accepted");
    check(has(kumihimo::validate({0us, kumihimo::Scroll{{}, {0, INFINITY}, {}}}), "invalid_number", "/delta/y"),
          "Non-finite scroll delta accepted");
    check(has(kumihimo::validate({0us, kumihimo::KeyUp{static_cast<kumihimo::Key>(200), {}}}), "unknown_value", "/key"),
          "Unknown key accepted");
    check(has(kumihimo::validate({0us, kumihimo::PointerUp{{}, {}, static_cast<kumihimo::PointerButton>(9), {}}}),
              "unknown_value", "/button"),
          "Unknown button accepted");
    check(has(kumihimo::validate({0us, kumihimo::TextInput{""}}), "empty_text", "/text"), "Empty text input accepted");
    check(has(kumihimo::validate({0us, kumihimo::TextInput{"\xc0\xaf"}}), "invalid_utf8", "/text"),
          "Invalid UTF-8 accepted");
}

} // namespace

int main() {
    try {
        normalized_events();
        std::cout << "Normalized input event checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
