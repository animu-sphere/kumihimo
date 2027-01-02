#include <kumihimo/text/text_caret.hpp>
#include "../check.hpp"
#include <iostream>
#include <string>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;

namespace {
template<class T> T take(Result<T> result) {
    check(static_cast<bool>(result), "Caret layout rejected valid text");
    return std::move(*result.value);
}
using Stops = std::vector<TextCaretStop>;
TextStyle style20() {
    TextStyle style;
    style.size = 20; // Placeholder advance 10, line height 25.
    return style;
}

void hard_lines() {
    PlaceholderTextShaper shaper;
    const auto layout = take(layout_text_carets(shaper, "ab\n\n日本", style20()));
    check(layout.line_height == 25 && layout.lines.size() == 3, "LF lines differ");
    check(layout.lines[0] == TextCaretLine{0, 2, true, 0, Stops{{0, 0}, {1, 10}, {2, 20}}, 20},
          "First line stops differ");
    check(layout.lines[1] == TextCaretLine{3, 3, true, 25, Stops{{3, 0}}}, "An empty line keeps one stop");
    check(layout.lines[2] == TextCaretLine{4, 10, true, 50, Stops{{4, 0}, {7, 10}, {10, 20}}, 20},
          "UTF-8 stops follow cluster offsets");
    check(layout.line_of(2) == 0 && layout.line_of(3) == 1 && layout.line_of(4) == 2 && layout.line_of(99) == 2,
          "The LF offset ends its own line");
    check(layout.caret(2) == Rect{{20, 0}, {1, 25}} && layout.caret(3) == Rect{{0, 25}, {1, 25}} &&
              layout.caret(10) == Rect{{20, 50}, {1, 25}},
          "Caret rectangles follow lines and stops");
    check(layout.caret(5) == layout.caret(4), "An offset inside a scalar presents at its start");
    check(layout.offset_at({14, 1}) == 1 && layout.offset_at({16, 1}) == 2 && layout.offset_at({15, 1}) == 1 &&
              layout.offset_at({99, 30}) == 3 && layout.offset_at({-5, 60}) == 4 && layout.offset_at({99, -10}) == 2 &&
              layout.offset_at({99, 1000}) == 10,
          "Point lookup clamps lines and takes the nearest, earlier stop");
    check(layout.character_at({1, 1}) == 0 && layout.character_at({9, 1}) == 0 && layout.character_at({10, 1}) == 1 &&
              layout.character_at({99, 1}) == 2 && layout.character_at({-5, 60}) == 4 &&
              layout.character_at({19, 60}) == 7 && layout.character_at({5, 30}) == 3 &&
              layout.character_at({5, -10}) == 0 && layout.character_at({99, 1000}) == 10 &&
              TextCaretLayout{}.character_at({5, 5}) == 0,
          "Character lookup takes the character on either half of it, or the line's end past its text");
    check(layout.line_end(0) == 2 && layout.line_end(1) == 3, "Hard lines end at their LF");
    using Rects = std::vector<Rect>;
    check(layout.range(1, 2) == Rects{{{10, 0}, {10, 25}}} && layout.range(2, 1) == layout.range(1, 2) &&
              layout.range(1, 1).empty() && layout.range(7, 4).front() == Rect{{0, 50}, {10, 25}},
          "A range within one line spans its stops in either order");
    check(layout.range(1, 7) == Rects{{{10, 0}, {22.5f, 25}}, {{0, 25}, {12.5f, 25}}, {{0, 50}, {10, 25}}},
          "Selected breaks and empty lines extend by half a line height");
    check(layout.range(2, 3) == Rects{{{20, 0}, {12.5f, 25}}} && layout.range(4, 99) == Rects{{{0, 50}, {20, 25}}} &&
              layout.range(10, 99).empty(),
          "A lone break is visible and the last line has no break to select");

    const auto empty = take(layout_text_carets(shaper, "", style20()));
    check(empty.lines == std::vector<TextCaretLine>{{0, 0, true, 0, Stops{{0, 0}}}} &&
              empty.caret(0) == Rect{{0, 0}, {1, 25}},
          "Empty text keeps one caret line");
    const auto trailing = take(layout_text_carets(shaper, "a\n", style20()));
    check(trailing.lines.size() == 2 && trailing.lines[1] == TextCaretLine{2, 2, true, 25, Stops{{2, 0}}} &&
              trailing.caret(2).origin == Point{0, 25},
          "A trailing LF opens an empty last line");
}

void wrapped_lines() {
    PlaceholderTextShaper shaper;
    const auto layout = take(layout_text_carets(shaper, "abcd\nef", style20(), {20.f}));
    check(layout.lines.size() == 3, "Wrapped rows differ");
    check(layout.lines[0] == TextCaretLine{0, 2, false, 0, Stops{{0, 0}, {1, 10}}, 20} &&
              layout.lines[1] == TextCaretLine{2, 4, true, 25, Stops{{2, 0}, {3, 10}, {4, 20}}, 20} &&
              layout.lines[2] == TextCaretLine{5, 7, true, 50, Stops{{5, 0}, {6, 10}, {7, 20}}, 20},
          "A soft line ends at the next row's first stop");
    check(layout.line_of(1) == 0 && layout.line_of(2) == 1 && layout.caret(2).origin == Point{0, 25},
          "A wrap boundary presents at the start of the following line");
    check(layout.line_end(0) == 1 && layout.line_end(1) == 4, "A soft line ends before its wrap boundary");
    check(layout.offset_at(0, 99) == 1 && layout.offset_at(1, 99) == 4 && layout.offset_at(7, 0) == 5,
          "Line lookup excludes a soft end and clamps the line index");
    check(layout.range(1, 3) == std::vector<Rect>{{{10, 0}, {10, 25}}, {{0, 25}, {10, 25}}} &&
              layout.range(0, 2) == std::vector<Rect>{{{0, 0}, {20, 25}}},
          "A range through a wrap covers the soft line's last cluster and nothing on the next line");
}

// A shaper with one two-scalar cluster, standing in for a ligature.
class LigatureShaper final : public TextShaper {
public:
    Result<TextMetrics> measure(std::string_view text, const TextStyle&, const TextConstraints&) override {
        ++measures;
        return {TextMetrics{{static_cast<float>(text.size()) * 7, 10}, 8, 10, 1}, {}};
    }
    Result<GlyphRun> shape(std::string_view text, const TextStyle& style, const TextConstraints&) override {
        if (text != "fix") return {std::nullopt, {{"unexpected", Severity::error, "/text", "Unexpected text"}}};
        return {GlyphRun{style.font, style.size, {{1, 0, {0, 8}, {}}, {2, 2, {12, 8}, {}}}, {{19, 10}, 8, 10, 1}}, {}};
    }
    int measures = 0;
};

// A shaper that draws "ab" with a mark over each letter, above and to the left of it.
class MarkShaper final : public TextShaper {
public:
    Result<TextMetrics> measure(std::string_view, const TextStyle&, const TextConstraints&) override {
        return {TextMetrics{{20, 10}, 8, 10, 1}, {}};
    }
    Result<GlyphRun> shape(std::string_view, const TextStyle& style, const TextConstraints&) override {
        return {GlyphRun{style.font,
                         style.size,
                         {{1, 0, {0, 8}, {}}, {9, 0, {-2, 1}, {}}, {2, 3, {10, 8}, {}}, {9, 3, {7, 14}, {}}},
                         {{20, 10}, 8, 10, 1}},
                {}};
    }
};
void offset_marks() {
    MarkShaper shaper;
    const auto layout = take(layout_text_carets(shaper,
                                                "a\xcc\x81"
                                                "b\xcc\x81",
                                                {}));
    check(layout.lines == std::vector<TextCaretLine>{{0, 6, true, 0, Stops{{0, 0}, {3, 10}, {6, 20}}, 20}},
          "A mark moved the caret or started a row");
}

// The placeholder gives each scalar its own cluster, as a font without the needed glyph does.
void grapheme_clusters() {
    PlaceholderTextShaper shaper;
    // a, e with U+0301, woman ZWJ girl, b.
    const auto layout = take(
        layout_text_carets(shaper, "ae\xcc\x81\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa7\x62\ne\xcc\x81", style20()));
    check(layout.lines.size() == 2 && layout.lines[0].stops == Stops{{0, 0}, {1, 10}, {4, 30}, {15, 60}, {16, 70}} &&
              layout.lines[1].stops == Stops{{17, 0}, {20, 20}},
          "No stop lies inside a grapheme cluster");
    check(layout.offset_at(0, 52) == 15 && layout.offset_at(0, 41) == 4 && layout.caret(8).origin.x == 30,
          "Lookup skips the scalars inside a cluster");
}

void preedit_clauses() {
    using Rects = std::vector<Rect>;
    using Clauses = std::vector<PreeditClause>;
    PlaceholderTextShaper shaper;
    TextStyle style;
    style.size = 20;
    const auto layout = take(layout_text_carets(shaper, "abcdef", style)); // 10 by 25 units each.
    check(preedit_underlines(layout, 1, 5) == text_underlines(layout.range(1, 5)), "No clauses are one underline");
    check(preedit_underlines(layout, 1, 5, Clauses{{1, 3}, {3, 5}}) == Rects{{{10, 23}, {18, 2}}, {{30, 23}, {20, 2}}},
          "Clauses without a target are equally strong, with a gap between them");
    check(preedit_underlines(layout, 0, 6, Clauses{{0, 2}, {2, 4, true}, {4, 6}}) ==
              Rects{{{0, 24}, {18, 1}}, {{20, 23}, {18, 2}}, {{40, 24}, {20, 1}}},
          "The target is stronger than the clauses beside it");
    const auto wrapped = take(layout_text_carets(shaper, "abcd", style, {20.f}));
    check(preedit_underlines(wrapped, 0, 4, Clauses{{0, 3, true}, {3, 4}}) ==
              Rects{{{0, 23}, {20, 2}}, {{0, 48}, {8, 2}}, {{10, 49}, {10, 1}}},
          "A wrapped clause keeps its strength on each row and its gap at its end");

    check(divides_preedit({}, 1, 5) && divides_preedit(Clauses{{1, 2, true}, {2, 5}}, 1, 5), "Valid divisions");
    for (const auto& wrong : {Clauses{{0, 5}}, Clauses{{1, 4}}, Clauses{{1, 6}}, Clauses{{1, 2}, {3, 5}},
                              Clauses{{1, 3}, {2, 5}}, Clauses{{1, 1}, {1, 5}}, Clauses{{1, 2, true}, {2, 5, true}}})
        check(!divides_preedit(wrong, 1, 5), "Gaps, overlaps, empty clauses and a second target do not divide it");
}

void clusters_and_failures() {
    LigatureShaper ligature;
    const auto layout = take(layout_text_carets(ligature, "fix", {}));
    check(layout.lines == std::vector<TextCaretLine>{{0, 3, true, 0, Stops{{0, 0}, {1, 6}, {2, 12}, {3, 21}}, 21}} &&
              ligature.measures == 1,
          "Stops use cluster starts, divided ligatures and one measured line end");
    check(layout.caret(1).origin.x == 6 && layout.offset_at(0, 5) == 1, "The caret stops inside a ligature");
    check(has(layout_text_carets(ligature, "other", {}).diagnostics, "unexpected", "/text"),
          "Shaping diagnostics pass through");
    PlaceholderTextShaper shaper;
    check(has(layout_text_carets(shaper, "\xff", {}).diagnostics, "invalid_utf8", "/text") &&
              has(layout_text_carets(shaper, "a", {}, {-1.f}).diagnostics, "out_of_range", "/constraints/max_width"),
          "Shaper input validation applies");
}
} // namespace

int main() {
    try {
        hard_lines();
        wrapped_lines();
        grapheme_clusters();
        preedit_clauses();
        clusters_and_failures();
        offset_marks();
        std::cout << "Text caret line, stop, wrap and lookup checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
