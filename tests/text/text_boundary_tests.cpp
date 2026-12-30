#include <kumihimo/text/text_boundary.hpp>
#include "../check.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace kumihimo;
using kumihimo::test::check;

namespace {
void append(std::string& text, std::uint32_t scalar) {
    const auto put = [&](std::uint32_t byte) { text += static_cast<char>(byte); };
    if (scalar < 0x80) {
        put(scalar);
    } else if (scalar < 0x800) {
        put(0xc0 | scalar >> 6);
        put(0x80 | (scalar & 0x3f));
    } else if (scalar < 0x10000) {
        put(0xe0 | scalar >> 12);
        put(0x80 | (scalar >> 6 & 0x3f));
        put(0x80 | (scalar & 0x3f));
    } else {
        put(0xf0 | scalar >> 18);
        put(0x80 | (scalar >> 12 & 0x3f));
        put(0x80 | (scalar >> 6 & 0x3f));
        put(0x80 | (scalar & 0x3f));
    }
}

// Every offset of `text` agrees with the expected boundaries, through each function.
void agrees(const std::string& text, const std::vector<std::size_t>& boundaries, const std::string& what) {
    for (std::size_t offset = 0; offset <= text.size(); ++offset) {
        const auto at = std::lower_bound(boundaries.begin(), boundaries.end(), offset);
        const auto after = std::upper_bound(boundaries.begin(), boundaries.end(), offset);
        const bool boundary = at != boundaries.end() && *at == offset;
        check(text_grapheme_boundary(text, offset) == boundary, what + ": boundary");
        check(text_grapheme_left(text, offset) == (at == boundaries.begin() ? 0 : *std::prev(at)), what + ": left");
        check(text_grapheme_right(text, offset) == (after == boundaries.end() ? text.size() : *after),
              what + ": right");
    }
}

// The published conformance test, whose lines read "÷ 0020 × 0308 ÷ # comment".
void conformance() {
    std::ifstream file(KUMIHIMO_UNICODE_DIR "/GraphemeBreakTest.txt", std::ios::binary);
    std::string line;
    check(std::getline(file, line) &&
              line.starts_with("# GraphemeBreakTest-" + std::string(text_unicode_version) + ".txt"),
          "The conformance test names the version of the tables");
    std::size_t cases = 0;
    while (std::getline(file, line)) {
        std::istringstream tokens(line.substr(0, line.find('#')));
        std::string token, text;
        std::vector<std::size_t> boundaries;
        while (tokens >> token) {
            if (token == "\xc3\xb7") // ÷
                boundaries.push_back(text.size());
            else if (token != "\xc3\x97") // ×
                append(text, static_cast<std::uint32_t>(std::stoul(token, nullptr, 16)));
        }
        if (boundaries.empty()) continue;
        agrees(text, boundaries, line);
        ++cases;
    }
    check(cases == 853, "Every published case ran");
}

void bounds() {
    agrees("", {0}, "Empty text");
    check(!text_grapheme_boundary("a", 2) && text_grapheme_left("ab", 9) == 1 && text_grapheme_right("ab", 9) == 2,
          "Offsets clamp to the text");
    // Rules that look far back: many flags, and an emoji sequence behind many marks.
    std::string flags, marks = "\xf0\x9f\x91\xa9";
    std::vector<std::size_t> pairs{0};
    for (int i = 0; i < 101; ++i) {
        append(flags, 0x1f1e6 + i % 26);
        if (i % 2 || i == 100) pairs.push_back(flags.size());
        append(marks, 0x0301);
    }
    agrees(flags, pairs, "Flags pair from the start of their run");
    append(marks, 0x200d);
    append(marks, 0x1f467);
    agrees(marks, {0, marks.size()}, "A sequence joins across its marks");
    // Malformed bytes end every search too.
    const std::string malformed = "a\xff\x80\xe3\x81";
    std::size_t at = 0;
    for (int i = 0; i < 5; ++i) at = text_grapheme_right(malformed, at);
    check(at == malformed.size(), "Malformed text stays in bounds");
    for (int i = 0; i < 5; ++i) at = text_grapheme_left(malformed, at);
    check(at == 0, "Malformed text stays in bounds backward");
}
} // namespace

int main() {
    try {
        conformance();
        bounds();
        std::cout << "Grapheme cluster conformance and bounds checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
