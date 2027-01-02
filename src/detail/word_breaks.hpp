#pragma once

// Word boundaries of Unicode Standard Annex #29, over the tables that
// scripts/generate-unicode-tables.py writes, with an optional tailoring for Japanese.

#include "../text/generated/word_properties.hpp"
#include "grapheme_breaks.hpp"
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace kumihimo::detail {

// Bits 0 to 4 of a property byte: Word_Break. The last two come from the tailoring.
enum class WordBreak : std::uint8_t {
    other,
    cr,
    lf,
    newline,
    extend,
    zwj,
    format,
    regional_indicator,
    katakana,
    hebrew_letter,
    a_letter,
    single_quote,
    double_quote,
    mid_num_let,
    mid_letter,
    mid_num,
    numeric,
    extend_num_let,
    w_seg_space,
    han,
    hiragana
};
// Bits 5 and 6: the scripts that the tailoring tells apart.
enum class WordScript : std::uint8_t { other, han, hiragana, katakana };

struct WordProperties {
    WordBreak word = WordBreak::other;
    WordScript script = WordScript::other;
    bool pictographic = false; // Bit 7: Extended_Pictographic.
};

inline WordProperties word_properties_of(char32_t scalar) {
    if (scalar >= 0x110000) return {};
    const std::size_t block = word_blocks[scalar / word_block_size];
    const auto bits = word_properties[block * word_block_size + scalar % word_block_size];
    return {static_cast<WordBreak>(bits & 0x1f), static_cast<WordScript>((bits >> 5) & 3), (bits & 0x80) != 0};
}

// One scalar of a text, and whether a word boundary lies before it.
struct WordScalar {
    std::size_t offset = 0;
    WordProperties properties;
    bool boundary = true;
};

// The default rules break between all kanji and all hiragana. `japanese` keeps a run of either together, as the
// default does for katakana, and lets marks that hiragana shares with katakana, such as U+30FC, continue hiragana.
enum class WordTailoring : std::uint8_t { none, japanese };

inline std::vector<WordScalar> word_breaks(std::string_view text, WordTailoring tailoring) {
    using enum WordBreak;
    std::vector<WordScalar> scalars;
    scalars.reserve(text.size());
    // WB4 ignores these after any other scalar of the line.
    const auto ignored = [](WordBreak c) { return c == extend || c == format || c == zwj; };
    const auto ends_line = [](WordBreak c) { return c == cr || c == lf || c == newline; };
    WordBreak before = other; // The last scalar that is not ignored.
    for (std::size_t at = 0; at < text.size();) {
        const auto offset = at;
        auto found = word_properties_of(decode_scalar(text, at));
        auto& c = found.word;
        if (tailoring == WordTailoring::japanese) {
            if (found.script == WordScript::han && !ignored(c)) c = han; // The iteration mark U+3005 is a letter too.
            if (found.script == WordScript::hiragana) c = hiragana;
            if (c == katakana && found.script != WordScript::katakana && before == hiragana) c = hiragana;
        }
        if (!ignored(c)) before = c;
        scalars.push_back({offset, found, true});
    }

    const auto letter = [](WordBreak c) { return c == a_letter || c == hebrew_letter; };
    const auto in_word = [](WordBreak c) { return c == mid_letter || c == mid_num_let || c == single_quote; };
    const auto in_number = [](WordBreak c) { return c == mid_num || c == mid_num_let || c == single_quote; };
    // The scalar after `i` that WB4 does not ignore.
    const auto following = [&](std::size_t i) {
        do ++i;
        while (i < scalars.size() && ignored(scalars[i].properties.word));
        return i < scalars.size() ? scalars[i].properties.word : other;
    };
    WordBreak a = other, earlier = other; // The last scalar that is not ignored, and the one before it.
    bool odd_indicator = false;           // An odd number of regional indicators up to `a`.
    const auto joins = [&](std::size_t i) {
        const auto c = scalars[i].properties.word, previous = scalars[i - 1].properties.word;
        if (previous == cr && c == lf) return true;                                                // WB3
        if (ends_line(previous) || ends_line(c)) return false;                                     // WB3a, WB3b
        if (previous == zwj && scalars[i].properties.pictographic) return true;                    // WB3c
        if (previous == w_seg_space && c == w_seg_space) return true;                              // WB3d
        if (ignored(c)) return true;                                                               // WB4
        if (letter(a) && letter(c)) return true;                                                   // WB5
        if (letter(a) && in_word(c) && letter(following(i))) return true;                          // WB6
        if (letter(earlier) && in_word(a) && letter(c)) return true;                               // WB7
        if (a == hebrew_letter && c == single_quote) return true;                                  // WB7a
        if (a == hebrew_letter && c == double_quote && following(i) == hebrew_letter) return true; // WB7b
        if (earlier == hebrew_letter && a == double_quote && c == hebrew_letter) return true;      // WB7c
        if ((letter(a) || a == numeric) && (letter(c) || c == numeric)) return true;               // WB8, WB9, WB10
        if (earlier == numeric && in_number(a) && c == numeric) return true;                       // WB11
        if (a == numeric && in_number(c) && following(i) == numeric) return true;                  // WB12
        if (a == c && (c == katakana || c == han || c == hiragana)) return true;                   // WB13, tailored
        if (c == extend_num_let) return letter(a) || a == numeric || a == katakana || a == extend_num_let; // WB13a
        if (a == extend_num_let) return letter(c) || c == numeric || c == katakana;                        // WB13b
        return c == regional_indicator && odd_indicator;                                                   // WB15, WB16
    };
    for (std::size_t i = 0; i < scalars.size(); ++i) {
        const auto c = scalars[i].properties.word;
        if (i) scalars[i].boundary = !joins(i);
        // At the start of a line an ignored scalar stands for itself.
        if (i && ignored(c) && !ends_line(scalars[i - 1].properties.word)) continue;
        odd_indicator = c == regional_indicator && !odd_indicator;
        earlier = a;
        a = c;
    }
    return scalars;
}

} // namespace kumihimo::detail
