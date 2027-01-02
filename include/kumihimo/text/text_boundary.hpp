#pragma once

#include <cstddef>
#include <string_view>

namespace kumihimo {

// The version of the Unicode data and rules behind the boundaries below.
inline constexpr std::string_view text_unicode_version = "18.0.0";

// Boundaries of extended grapheme clusters, what a reader takes for one character: a letter with
// its combining marks, an emoji sequence or a flag. Offsets are UTF-8 bytes of valid UTF-8 and
// clamp to its size. Both ends of a text are boundaries; an offset inside a scalar is none.
bool text_grapheme_boundary(std::string_view text, std::size_t offset);
// The nearest boundary before `offset`, or 0.
std::size_t text_grapheme_left(std::string_view text, std::size_t offset);
// The nearest boundary after `offset`, or the text's size.
std::size_t text_grapheme_right(std::string_view text, std::size_t offset);

} // namespace kumihimo
