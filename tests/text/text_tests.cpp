#include <kumihimo/text/text.hpp>
#include "../check.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <string>

using kumihimo::test::check;
using kumihimo::test::has;

namespace {

void placeholder_metrics() {
    kumihimo::PlaceholderTextShaper shaper;
    kumihimo::TextStyle style;
    style.size = 20; // Advance 10, line height 25, baseline 2.5 + 16.
    const std::string text = "Ab\nメニュー";
    const auto run = shaper.shape(text, style);
    check(static_cast<bool>(run), "Valid text rejected");
    const kumihimo::TextMetrics expected{{40, 50}, 18.5f, 25, 2};
    check(run.value->metrics == expected, "Placeholder metrics differ");
    check(shaper.measure(text, style).value == expected, "Measurement and shaping disagree");
    check(run.value->glyphs.size() == 6, "Line feed must not produce a glyph");
    const auto& me = run.value->glyphs[2];
    check(me.id == 0x30e1 && me.cluster == 3 && me.position == kumihimo::Point{0, 43.5f}, "Second-line glyph differs");
    check(run.value->glyphs[3].cluster == 6 && run.value->glyphs[3].position.x == 10, "UTF-8 cluster offsets differ");

    const auto empty = shaper.measure("", style);
    check(empty.value == kumihimo::TextMetrics{{0, 25}, 18.5f, 25, 1}, "Empty text should be one empty line");
    style.line_height = 30.0f;
    check(shaper.measure("x", style).value->baseline == 21, "Explicit line height must center the ascent");
}

void failures() {
    kumihimo::PlaceholderTextShaper shaper;
    const auto invalid = shaper.shape("\xff", {});
    check(!invalid && has(invalid.diagnostics, "invalid_utf8", "/text"), "Invalid UTF-8 accepted");
    kumihimo::TextStyle style;
    style.size = 0;
    style.weight = 0;
    style.line_height = -1.0f;
    const auto errors = shaper.measure("x", style);
    check(!errors && has(errors.diagnostics, "out_of_range", "/style/size") &&
              has(errors.diagnostics, "out_of_range", "/style/weight") &&
              has(errors.diagnostics, "out_of_range", "/style/line_height"),
          "Invalid text style accepted");
}

void wrapping() {
    kumihimo::PlaceholderTextShaper shaper;
    kumihimo::TextStyle style;
    style.size = 20;
    const auto run = shaper.shape("Aメニュー\n\nB\n", style, {20.0f});
    check(run && run.value->metrics == kumihimo::TextMetrics{{20, 150}, 18.5f, 25, 6},
          "Wrapping and explicit empty lines differ");
    check(run.value->glyphs[2].cluster == 4 && run.value->glyphs[2].position == kumihimo::Point{0, 43.5f},
          "Wrapped scalar lost its source offset or baseline");
    check(shaper.measure("Aメニュー\n\nB\n", style, {20.0f}).value == run.value->metrics,
          "Constrained measure/shape disagree");
    const auto zero = shaper.shape("AB", style, {0.0f});
    check(zero && zero.value->metrics.lines == 2 && zero.value->metrics.size.width == 10,
          "Zero width must allow one overflowing scalar per line");
    check(shaper.measure("", style, {0.0f}).value->lines == 1, "Empty constrained text must keep one line");
    check(has(shaper.shape("x", style, {-1.0f}).diagnostics, "out_of_range", "/constraints/max_width"),
          "Negative width accepted");
    check(has(shaper.shape("x", style, {std::numeric_limits<float>::infinity()}).diagnostics, "invalid_number",
              "/constraints/max_width"),
          "Infinite width accepted");
    check(has(shaper.measure("x", style, {std::numeric_limits<float>::quiet_NaN()}).diagnostics, "invalid_number",
              "/constraints/max_width"),
          "NaN width accepted");
    style.size = 13.1f;
    const auto natural = shaper.shape("ABCDE", style);
    check(natural && shaper.shape("ABCDE", style, {natural.value->metrics.size.width}).value == natural.value,
          "Exact natural float width must not introduce a placeholder wrap");
    const float width = natural.value->metrics.size.width;
    check(shaper.shape("ABCDE", style, {std::nextafter(width, 0.0f)}).value == natural.value,
          "A width short by rounding alone must not wrap");
    check(shaper.shape("ABCDE", style, {width - .1f}).value->metrics.lines == 2, "A narrower width must wrap");
}

// Every character takes the spacing, the last of a line too, and a mark stays with its letter.
void letter_spacing() {
    kumihimo::PlaceholderTextShaper shaper;
    kumihimo::TextStyle style;
    style.size = 20; // Advance 10.
    style.letter_spacing = 4;
    const auto x = [&](std::string_view text, std::size_t glyph) {
        return shaper.shape(text, style).value->glyphs.at(glyph).position.x;
    };
    const auto width = [&](std::string_view text) { return shaper.measure(text, style).value->size.width; };
    check(width("ABC") == 42 && x("ABC", 2) == 28 && width("AB\nC") == 28 && width("") == 0,
          "Spacing must follow every character");
    check(x("e\xcc\x81x", 1) == 10 && x("e\xcc\x81x", 2) == 24 && width("e\xcc\x81x") == 38,
          "Spacing must not divide a letter from its mark");
    check(width("A\xe2\x80\x8b"
                "B") == 38 &&
              width("\t") == 10,
          "Control characters must take no spacing");
    // Wrapping counts it: two characters fit 28 and not 27.
    check(shaper.shape("ABCD", style, {28.f}).value->metrics.lines == 2 &&
              shaper.shape("ABCD", style, {27.f}).value->metrics.lines == 4 &&
              shaper.shape("ABCD", style, {28.f}).value->glyphs[3].position.x == 14,
          "Wrapping must count letter spacing");
    style.letter_spacing = -3;
    check(width("ABC") == 21 && x("ABC", 2) == 14, "Negative spacing must close letters up");
    style.letter_spacing = -50;
    check(width("ABC") == 0 && x("ABC", 2) == 0, "Negative spacing must not run the pen backwards");
    for (const float wrong : {std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        style.letter_spacing = wrong;
        check(has(shaper.measure("x", style).diagnostics, "invalid_number", "/style/letter_spacing"),
              "Nonfinite spacing accepted");
    }
}

} // namespace

int main() {
    try {
        placeholder_metrics();
        failures();
        wrapping();
        letter_spacing();
        std::cout << "Placeholder text measurement/shaping agreement and failure checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
