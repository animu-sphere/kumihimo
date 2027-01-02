#include <kumihimo/text/text_caret.hpp>
#include "../detail/grapheme_breaks.hpp"
#include <algorithm>
#include <cmath>

namespace kumihimo {

namespace {
// The line that `y` is on, clamped to the first and last.
std::size_t row_at(const TextCaretLayout& layout, float y) {
    if (layout.lines.empty() || !(layout.line_height > 0) || !(y > 0)) return 0;
    const float row = std::floor(y / layout.line_height);
    const auto last = layout.lines.size() - 1;
    return row >= static_cast<float>(last) ? last : static_cast<std::size_t>(row);
}
} // namespace

std::size_t TextCaretLayout::line_of(std::size_t offset) const {
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const auto& line = lines[i];
        if (offset < line.begin) return i ? i - 1 : 0;
        if (offset < line.end || (offset == line.end && line.hard)) return i;
    }
    return lines.empty() ? 0 : lines.size() - 1;
}

Rect TextCaretLayout::caret(std::size_t offset) const {
    if (lines.empty()) return {{0, 0}, {1, line_height}};
    const auto& line = lines[line_of(offset)];
    float x = line.stops.empty() ? 0 : line.stops.front().x;
    for (const auto& stop : line.stops) {
        if (stop.offset > offset) break;
        x = stop.x;
    }
    return {{x, line.top}, {1, line_height}};
}

std::size_t TextCaretLayout::offset_at(std::size_t index, float x) const {
    if (lines.empty()) return 0;
    const auto& line = lines[std::min(index, lines.size() - 1)];
    std::size_t best = line.begin;
    float distance = INFINITY;
    for (const auto& stop : line.stops)
        if (const float d = std::abs(stop.x - x); d < distance) {
            distance = d;
            best = stop.offset;
        }
    return best;
}

std::size_t TextCaretLayout::offset_at(Point point) const { return offset_at(row_at(*this, point.y), point.x); }

std::size_t TextCaretLayout::character_at(Point point) const {
    if (lines.empty()) return 0;
    const auto& line = lines[row_at(*this, point.y)];
    std::size_t at = line.begin;
    for (const auto& stop : line.stops) {
        if (stop.x > point.x) break;
        at = stop.offset;
    }
    return at;
}

std::size_t TextCaretLayout::line_end(std::size_t index) const {
    if (lines.empty()) return 0;
    const auto& line = lines[std::min(index, lines.size() - 1)];
    return line.hard || line.stops.empty() ? line.end : line.stops.back().offset;
}

std::vector<Rect> TextCaretLayout::range(std::size_t begin, std::size_t end) const {
    if (begin > end) std::swap(begin, end);
    std::vector<Rect> rects;
    if (lines.empty()) return rects;
    end = std::min(end, lines.back().end); // The last line has no LF to select.
    if (begin >= end) return rects;
    // The x of the last stop at or before `offset` on `line`.
    const auto x_at = [](const TextCaretLine& line, std::size_t offset) {
        float x = line.stops.empty() ? 0 : line.stops.front().x;
        for (const auto& stop : line.stops) {
            if (stop.offset > offset) break;
            x = stop.x;
        }
        return x;
    };
    for (const auto& line : lines) {
        // A hard line owns its LF byte at `end`; a soft line's end starts the next line.
        const auto limit = line.hard ? line.end + 1 : line.end;
        if (end <= line.begin || begin >= limit) continue;
        const float left = x_at(line, std::max(begin, line.begin));
        float right = 0;
        if (end < line.end || (end == line.end && line.hard))
            right = x_at(line, end);
        else
            right = line.right + (line.hard ? line_height / 2 : 0);
        if (right > left) rects.push_back({{left, line.top}, {right - left, line_height}});
    }
    return rects;
}

std::vector<Rect> text_underlines(std::vector<Rect> rows) {
    for (auto& rect : rows) {
        const float height = std::min(rect.size.height, 2.f);
        rect.origin.y += rect.size.height - height;
        rect.size.height = height;
    }
    return rows;
}

bool divides_preedit(std::span<const PreeditClause> clauses, std::size_t begin, std::size_t end) {
    if (clauses.empty()) return true;
    for (const auto& clause : clauses) {
        if (clause.begin != begin || clause.end <= clause.begin) return false;
        begin = clause.end;
    }
    return begin == end && std::ranges::count(clauses, true, &PreeditClause::target) <= 1;
}

std::vector<Rect> preedit_underlines(const TextCaretLayout& carets, std::size_t begin, std::size_t end,
                                     std::span<const PreeditClause> clauses) {
    if (clauses.empty()) return text_underlines(carets.range(begin, end));
    constexpr float gap = 2;
    const bool converting = std::ranges::find(clauses, true, &PreeditClause::target) != clauses.end();
    std::vector<Rect> result;
    for (const auto& clause : clauses) {
        auto rows = text_underlines(carets.range(clause.begin, clause.end));
        if (converting && !clause.target)
            for (auto& row : rows) {
                row.origin.y += row.size.height / 2;
                row.size.height /= 2;
            }
        if (!rows.empty() && &clause != &clauses.back() && rows.back().size.width > 2 * gap)
            rows.back().size.width -= gap;
        result.insert(result.end(), rows.begin(), rows.end());
    }
    return result;
}

Result<TextCaretLayout> layout_text_carets(TextShaper& shaper, std::string_view utf8, const TextStyle& style,
                                           const TextConstraints& constraints) {
    auto shaped = shaper.shape(utf8, style, constraints);
    if (!shaped) return {std::nullopt, std::move(shaped.diagnostics)};
    auto glyphs = shaped.value->glyphs;
    std::stable_sort(glyphs.begin(), glyphs.end(),
                     [](const Glyph& a, const Glyph& b) { return a.cluster < b.cluster; });
    TextCaretLayout layout;
    layout.line_height = shaped.value->metrics.line_height;
    std::vector<std::size_t> graphemes; // Where each grapheme cluster begins.
    detail::GraphemeBreaks breaks;
    for (std::size_t read = 0; read < utf8.size();) {
        const auto at = read;
        if (breaks.begins(detail::grapheme_properties_of(detail::decode_scalar(utf8, read)))) graphemes.push_back(at);
    }
    const auto begins = [&](std::size_t offset) {
        return std::binary_search(graphemes.begin(), graphemes.end(), offset);
    };
    // Shares the advance from the last stop to `x`, where `end` is, among the grapheme clusters that one
    // shaped cluster between them draws, such as the letters of a ligature.
    const auto divide = [&](TextCaretLine& line, std::size_t end, float x) {
        if (line.stops.empty()) return;
        const auto from = line.stops.back();
        const auto first = std::upper_bound(graphemes.begin(), graphemes.end(), from.offset);
        const auto inside = std::lower_bound(first, graphemes.end(), end) - first;
        const float advance = std::max(x - from.x, 0.0f);
        for (std::ptrdiff_t i = 0; i < inside; ++i)
            line.stops.push_back(
                {first[i], from.x + advance * static_cast<float>(i + 1) / static_cast<float>(inside + 1)});
    };
    std::size_t next = 0; // Next glyph in cluster order.
    float top = 0;
    // Closes `line` at `end`; a hard line's end stop follows its measured advance.
    const auto close = [&](TextCaretLine& line, std::size_t end, bool hard) -> std::vector<Diagnostic> {
        line.end = end;
        line.hard = hard;
        if (line.stops.empty() || line.stops.front().offset != line.begin)
            line.stops.insert(line.stops.begin(), {line.begin, 0});
        line.right = line.stops.front().x;
        if (end > line.begin) {
            auto measured = shaper.measure(utf8.substr(line.begin, end - line.begin), style);
            if (!measured) return std::move(measured.diagnostics);
            line.right += measured.value->size.width;
            divide(line, end, line.right);
            if (hard) line.stops.push_back({end, line.right});
        }
        layout.lines.push_back(std::move(line));
        top += layout.line_height;
        return {};
    };
    for (std::size_t begin = 0;;) {
        const auto found = utf8.find('\n', begin);
        const auto end = found == std::string_view::npos ? utf8.size() : found;
        while (next < glyphs.size() && glyphs[next].cluster < begin) ++next; // Glyphs inside an LF, if any.
        TextCaretLine line{begin, begin, true, top, {}};
        std::optional<float> row;
        for (; next < glyphs.size() && glyphs[next].cluster < end; ++next) {
            const auto& glyph = glyphs[next];
            // The first glyph of a cluster places its row and stop; a mark after it has offsets of its own.
            if (next && glyphs[next - 1].cluster == glyph.cluster) continue;
            if (row && glyph.position.y - *row > layout.line_height / 2) {
                if (auto errors = close(line, glyph.cluster, false); !errors.empty())
                    return {std::nullopt, std::move(errors)};
                line = {glyph.cluster, glyph.cluster, true, top, {}};
            }
            row = glyph.position.y;
            if (line.stops.empty())
                line.stops.push_back({glyph.cluster, glyph.position.x});
            else if (begins(glyph.cluster)) {
                divide(line, glyph.cluster, glyph.position.x);
                line.stops.push_back({glyph.cluster, glyph.position.x});
            }
        }
        if (auto errors = close(line, end, true); !errors.empty()) return {std::nullopt, std::move(errors)};
        if (found == std::string_view::npos) break;
        begin = found + 1;
    }
    return {std::move(layout), {}};
}

} // namespace kumihimo
