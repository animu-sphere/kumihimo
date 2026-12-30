#pragma once

// Extended grapheme clusters of Unicode Standard Annex #29, over the tables that
// scripts/generate-unicode-tables.py writes.

#include "../text/generated/grapheme_properties.hpp"
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace kumihimo::detail {

// Bits 0 to 3 of a property byte: Grapheme_Cluster_Break.
enum class ClusterBreak : std::uint8_t {
    other,
    cr,
    lf,
    control,
    extend,
    zwj,
    regional_indicator,
    prepend,
    spacing_mark,
    l,
    v,
    t,
    lv,
    lvt
};
// Bits 4 and 5: Indic_Conjunct_Break.
enum class ConjunctBreak : std::uint8_t { none, consonant, linker, extend };

struct GraphemeProperties {
    ClusterBreak cluster = ClusterBreak::other;
    ConjunctBreak conjunct = ConjunctBreak::none;
    bool pictographic = false; // Bit 6: Extended_Pictographic.
};

inline GraphemeProperties grapheme_properties_of(char32_t scalar) {
    if (scalar >= 0x110000) return {};
    const std::size_t block = grapheme_blocks[scalar / grapheme_block_size];
    const auto bits = grapheme_properties[block * grapheme_block_size + scalar % grapheme_block_size];
    return {static_cast<ClusterBreak>(bits & 0xf), static_cast<ConjunctBreak>((bits >> 4) & 3), (bits & 0x40) != 0};
}

// Reads the scalars of a text in order and tells where its clusters begin.
class GraphemeBreaks {
public:
    // Whether a cluster begins at `next`, the scalar after those already read.
    bool begins(const GraphemeProperties& next) {
        const bool result = !joins(next);
        const auto cluster = next.cluster;
        pictographic_ = next.pictographic                                                        ? Pictographic::base
                        : pictographic_ == Pictographic::base && cluster == ClusterBreak::extend ? Pictographic::base
                        : pictographic_ == Pictographic::base && cluster == ClusterBreak::zwj    ? Pictographic::joined
                                                                                                 : Pictographic::none;
        linked_ = next.conjunct == ConjunctBreak::linker || (linked_ && next.conjunct == ConjunctBreak::extend);
        odd_indicator_ = cluster == ClusterBreak::regional_indicator && !odd_indicator_;
        previous_ = cluster;
        started_ = true;
        return result;
    }

private:
    enum class Pictographic : std::uint8_t { none, base, joined };

    bool joins(const GraphemeProperties& next) const {
        using enum ClusterBreak;
        const auto a = previous_, b = next.cluster;
        if (!started_) return false;                                                   // GB1
        if (a == cr && b == lf) return true;                                           // GB3
        if (a == cr || a == lf || a == control) return false;                          // GB4
        if (b == cr || b == lf || b == control) return false;                          // GB5
        if (a == l && (b == l || b == v || b == lv || b == lvt)) return true;          // GB6
        if ((a == lv || a == v) && (b == v || b == t)) return true;                    // GB7
        if ((a == lvt || a == t) && b == t) return true;                               // GB8
        if (b == extend || b == zwj || b == spacing_mark || a == prepend) return true; // GB9, GB9a, GB9b
        if (linked_ && next.conjunct == ConjunctBreak::consonant) return true;         // GB9c
        if (pictographic_ == Pictographic::joined && next.pictographic) return true;   // GB11
        return b == regional_indicator && odd_indicator_;                              // GB12, GB13
    }

    ClusterBreak previous_ = ClusterBreak::other;
    Pictographic pictographic_ = Pictographic::none; // A pictograph and Extend scalars, then a ZWJ after them.
    bool linked_ = false;                            // A conjunct linker and conjunct extenders after it.
    bool odd_indicator_ = false;                     // An odd number of regional indicators in a row.
    bool started_ = false;
};

// Decodes the scalar at `at` and moves past it. A malformed byte reads as U+FFFD and moves one byte.
inline char32_t decode_scalar(std::string_view text, std::size_t& at) {
    const auto lead = static_cast<unsigned char>(text[at]);
    const std::size_t length = lead < 0x80           ? 1
                               : (lead >> 5) == 0x6  ? 2
                               : (lead >> 4) == 0xe  ? 3
                               : (lead >> 3) == 0x1e ? 4
                                                     : 0;
    if (length == 0 || length > text.size() - at) {
        ++at;
        return 0xfffd;
    }
    char32_t value = length == 1 ? lead : lead & (0x7f >> length);
    for (std::size_t i = 1; i < length; ++i) {
        const auto byte = static_cast<unsigned char>(text[at + i]);
        if ((byte & 0xc0) != 0x80) {
            ++at;
            return 0xfffd;
        }
        value = (value << 6) | (byte & 0x3f);
    }
    at += length;
    return value;
}

} // namespace kumihimo::detail
