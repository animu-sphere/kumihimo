#pragma once

#include <kumihimo/text/text.hpp>
#include <cstdint>
#include <string_view>

namespace kumihimo {

// What a text does with a line that is wider than its room. wrap: continues on the next line. ellipsis: stays
// on one line, which ends with an ellipsis in place of what does not fit.
enum class TextOverflow : std::uint8_t { wrap, ellipsis };

// TextShaper::measure and shape for a text with this overflow; layout and paint call these. With wrap, or without
// a width, they are the shaper's own results.
//
// With ellipsis, only LF starts a line. A line whose advance exceeds() the width keeps the grapheme clusters that
// fit before an ellipsis, without the spaces that would end them, and is as wide as its room. A width too narrow for
// the ellipsis still shows it, overflowing. The ellipsis is U+2026, or three periods in a font without it, and its
// glyphs carry the cluster of the first byte it hides. Glyph clusters are offsets into `utf8`, and `utf8` itself
// is never changed: semantics, inspection and copying keep all of it.
Result<TextMetrics> measure_text(TextShaper&, std::string_view utf8, const TextStyle&, const TextConstraints&,
                                 TextOverflow);
Result<GlyphRun> shape_text(TextShaper&, std::string_view utf8, const TextStyle&, const TextConstraints&, TextOverflow);

} // namespace kumihimo
