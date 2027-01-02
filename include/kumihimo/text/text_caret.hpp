#pragma once

#include <kumihimo/text/text.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace kumihimo {

// One caret position: a UTF-8 byte offset and its x relative to the text box left.
struct TextCaretStop {
    std::size_t offset = 0;
    float x = 0;
    bool operator==(const TextCaretStop&) const = default;
};

// One visual line of shaped text. [begin, end) are UTF-8 bytes excluding any LF. A hard
// line ends at an LF or the text end; a soft line ends where wrapping starts the next.
struct TextCaretLine {
    std::size_t begin = 0, end = 0;
    bool hard = true;
    float top = 0; // Relative to the text box top.
    // Increasing offsets: the line start, each later grapheme cluster start and, for a hard line,
    // its end. A soft line's end is the next line's first stop.
    std::vector<TextCaretStop> stops;
    // The x of the line's trailing edge: a hard line's end stop, or the first stop plus the
    // measured advance of a soft line's text, which includes its last cluster.
    float right = 0;
    bool operator==(const TextCaretLine&) const = default;
};

// Logical caret geometry for one text box, derived from the shaped run that layout and
// paint use for the same text, style and constraints. Visual lines follow LF and the
// run's wrapped glyph rows; stop x values come from glyph pen positions, and a hard line's
// end from measuring the line. Caret stops sit where a grapheme cluster (text_boundary.hpp)
// begins, so offsets inside a letter with marks or an emoji sequence present at its start.
// Where one shaped cluster draws several grapheme clusters, as a ligature does, they share its
// advance equally. Geometry assumes left-to-right lines; it does not reorder bidirectional text.
struct TextCaretLayout {
    std::vector<TextCaretLine> lines; // At least one line, including for empty text.
    float line_height = 0;
    bool operator==(const TextCaretLayout&) const = default;

    // The line presenting `offset`. A wrap boundary belongs to the following line; offsets
    // past the text clamp to the last line.
    std::size_t line_of(std::size_t offset) const;
    // A 1-unit-wide, line-height-tall rectangle at the last stop at or before `offset`.
    Rect caret(std::size_t offset) const;
    // The stop nearest `x` on `line`, clamped to the existing lines; ties take the earlier stop.
    std::size_t offset_at(std::size_t line, float x) const;
    // The stop nearest `point` on the line containing its y, clamped to the first and last line.
    std::size_t offset_at(Point point) const;
    // The start of the grapheme cluster drawn at `point`, whichever half of it the point is on, or a hard line's
    // end past its text; clamped as offset_at is. What a double click takes its word from.
    std::size_t character_at(Point point) const;
    // The last caret offset that still presents on `line`: its end for a hard line, or its last
    // stop for a soft line, whose end presents at the start of the next line.
    std::size_t line_end(std::size_t line) const;
    // One rectangle per visual line presenting part of the byte range [begin, end), in line
    // order and relative to the text box; the bounds may come in either order and clamp to the
    // text. Each spans from the x of its first offset to that of its last, or to the line's
    // `right` edge where the range continues onto the next line. A hard line whose LF lies in
    // the range extends by half a line height so selected breaks and empty lines stay visible.
    // An empty range has no rectangles.
    std::vector<Rect> range(std::size_t begin, std::size_t end) const;
};

// A two-unit underline at the bottom of each row of TextCaretLayout::range, to mark a preedit instead of a selection.
std::vector<Rect> text_underlines(std::vector<Rect> rows);

// A part of a preedit that an IME converts as a unit, in UTF-8 bytes. `target` marks the one being converted now.
struct PreeditClause {
    std::size_t begin = 0, end = 0;
    bool target = false;
    bool operator==(const PreeditClause&) const = default;
};
// Whether the clauses divide [begin, end): each nonempty, from `begin` on without gaps up to `end`, with at most one
// target. No clauses are valid too.
bool divides_preedit(std::span<const PreeditClause>, std::size_t begin, std::size_t end);
// Underlines the preedit [begin, end) as text_underlines does, or each clause by itself, two units short of the next
// one. While a clause is the target, the others have one unit instead of two. Offsets are those of the laid out text.
std::vector<Rect> preedit_underlines(const TextCaretLayout&, std::size_t begin, std::size_t end,
                                     std::span<const PreeditClause> clauses = {});

// Shapes `utf8` once with the supplied constraints, then measures each hard line's text
// without constraints. Shaping and measurement diagnostics pass through unchanged.
Result<TextCaretLayout> layout_text_carets(TextShaper&, std::string_view utf8, const TextStyle&,
                                           const TextConstraints& = {});

} // namespace kumihimo
