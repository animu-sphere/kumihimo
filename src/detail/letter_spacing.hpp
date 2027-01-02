#pragma once

// Letter spacing over shaped glyphs, for the shapers whose clusters a font decides.

#include "decode_scalar.hpp"
#include "grapheme_breaks.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace kumihimo::detail {

// Control characters, among them tabs, zero width spaces and soft hyphens, take no spacing.
inline bool takes_letter_spacing(char32_t first) {
    const auto cluster = grapheme_properties_of(first).cluster;
    return cluster != ClusterBreak::control && cluster != ClusterBreak::cr && cluster != ClusterBreak::lf;
}

// Sets `extra`, in logical units, on the last glyph of each shaped cluster of `line`: `spacing` for every grapheme
// cluster that ends in it, but never less than takes back `width(glyph)` of its glyphs. Glyphs of one cluster are
// adjacent, and clusters run up or down.
template<class Glyph, class Width>
void space_letters(std::vector<Glyph>& glyphs, std::string_view line, double spacing, const Width& width) {
    if (spacing == 0 || glyphs.empty()) return;
    std::vector<std::size_t> ends; // Of the grapheme clusters that take spacing.
    GraphemeBreaks breaks;
    bool spaced = false;
    for (std::size_t at = 0; at < line.size();) {
        const auto begin = at;
        const auto scalar = decode_scalar(line, at);
        if (!breaks.begins(grapheme_properties_of(scalar))) continue;
        if (spaced) ends.push_back(begin);
        spaced = takes_letter_spacing(scalar);
    }
    if (spaced) ends.push_back(line.size());
    const auto ended = [&ends](std::size_t offset) {
        return std::upper_bound(ends.begin(), ends.end(), offset) - ends.begin();
    };
    const bool descending = glyphs.front().cluster > glyphs.back().cluster;
    std::size_t before = line.size(); // The start of the cluster to the left, which follows in descending text.
    for (std::size_t i = 0; i < glyphs.size();) {
        const std::size_t cluster = glyphs[i].cluster;
        double own = 0;
        auto next = i;
        for (; next < glyphs.size() && glyphs[next].cluster == cluster; ++next) own += width(glyphs[next]);
        const auto end = descending ? before : next < glyphs.size() ? glyphs[next].cluster : line.size();
        glyphs[next - 1].extra =
            std::max(static_cast<double>(ended(end) - ended(cluster)) * spacing, -std::max(own, 0.0));
        before = cluster;
        i = next;
    }
}

} // namespace kumihimo::detail
