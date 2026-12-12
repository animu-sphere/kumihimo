#pragma once

// The bounded menu wrapping profile of docs/architecture/text.md, shared by the
// text services in the optional font modules. Not a Unicode line-break
// implementation; the rules apply only at boundaries a shaper offers. Header-only:
// the modules include it from the source tree.

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string_view>
#include <vector>

namespace kumihimo::detail {

struct Scalar {
    std::uint32_t offset;
    char32_t value;
};

// Decodes text that validate_text_input already accepted as UTF-8.
inline std::vector<Scalar> scalars(std::string_view text) {
    std::vector<Scalar> result;
    for (std::size_t i = 0; i < text.size();) {
        const auto start = i;
        const auto lead = static_cast<unsigned char>(text[i++]);
        const unsigned count = lead < 0x80 ? 0 : lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        char32_t value = count == 0 ? lead : lead & (0x3f >> count);
        for (unsigned j = 0; j < count; ++j) value = (value << 6) | (static_cast<unsigned char>(text[i++]) & 0x3f);
        result.push_back({static_cast<std::uint32_t>(start), value});
    }
    return result;
}

inline bool contains(std::u32string_view set, char32_t value) { return set.find(value) != std::u32string_view::npos; }
inline bool break_space(char32_t value) { return value == U' ' || value == U'　'; }
inline bool glue(char32_t value) { return contains(U"  ⁠﻿", value); }
inline bool opening(char32_t value) { return contains(U"([{‘“〈《「『【〔〖〘〚（［｛｟｢", value); }
inline bool nonstarter(char32_t value) {
    return contains(U")]}’”〉》」』】〕〗〙〛）］｝｠｣、。，．！？：；・…‥々〻ゝゞヽヾー"
                    U"ぁぃぅぇぉっゃゅょゎゕゖァィゥェォッャュョヮヵヶｧｨｩｪｫｯｬｭｮｰ!?.,:;",
                    value) ||
           (value >= 0x31f0 && value <= 0x31ff);
}
inline bool japanese_character(char32_t value) {
    return (value >= 0x3040 && value <= 0x30ff) || (value >= 0x31f0 && value <= 0x31ff) ||
           (value >= 0x3400 && value <= 0x4dbf) || (value >= 0x4e00 && value <= 0x9fff) ||
           (value >= 0xf900 && value <= 0xfaff) || (value >= 0xff66 && value <= 0xff9f);
}

enum class Break { prohibited, emergency, preferred };

// The opportunity at byte `offset` of one LF-free line whose scalars are `text`.
inline Break line_break(const std::vector<Scalar>& text, std::uint32_t offset) {
    const auto right = std::lower_bound(text.begin(), text.end(), offset,
                                        [](const Scalar& scalar, std::uint32_t at) { return scalar.offset < at; });
    if (right == text.end()) return Break::preferred; // End of the LF segment always terminates it.
    if (right == text.begin() || right->offset != offset) return Break::prohibited;
    const auto left = std::prev(right);
    // No emergency split overrides punctuation or explicit no-break characters.
    if (glue(left->value) || glue(right->value) || break_space(right->value) || nonstarter(right->value))
        return Break::prohibited;
    auto before_spaces = left;
    while (break_space(before_spaces->value) && before_spaces != text.begin()) --before_spaces;
    if (opening(before_spaces->value)) return Break::prohibited;
    if (break_space(left->value) || left->value == U'-' || left->value == U'‐' || japanese_character(left->value) ||
        japanese_character(right->value))
        return Break::preferred;
    return Break::emergency;
}

} // namespace kumihimo::detail
