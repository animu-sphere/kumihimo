#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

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

// Whether a line may end at an offset. An emergency break divides a word that is wider than its line;
// a shaper takes one only when no allowed break fits.
enum class TextBreak : std::uint8_t { prohibited, emergency, allowed };
// The Unicode line breaks of `text`: one entry for each byte offset and one for the end. Every entry inside
// a grapheme cluster is prohibited, the first entry of a text is too, and the end of a nonempty text is
// allowed. An offset after a line feed is allowed; the caller ends the line there in any case.
std::vector<TextBreak> text_line_breaks(std::string_view text);

} // namespace kumihimo
