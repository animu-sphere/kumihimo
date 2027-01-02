#include <kumihimo/text/text_overflow.hpp>
#include <kumihimo/text/text_boundary.hpp>
#include <kumihimo/text/text_caret.hpp>
#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace kumihimo {
namespace {

struct Ellipsis {
    std::string_view text;
    float width = 0;
};

Result<Ellipsis> ellipsis_of(TextShaper& shaper, const TextStyle& style) {
    std::string_view text = "\xe2\x80\xa6"; // U+2026
    auto measured = shaper.measure(text, style);
    if (measured && std::ranges::any_of(measured.diagnostics, [](const Diagnostic& diagnostic) {
            return diagnostic.code == "missing_glyph";
        })) {
        text = "...";
        measured = shaper.measure(text, style);
    }
    if (!measured) return {std::nullopt, std::move(measured.diagnostics)};
    return {Ellipsis{text, measured.value->size.width}, {}};
}

// Checks a width that the shaper does not see, as the shaper would.
std::vector<Diagnostic> width_errors(const TextStyle& style, const TextConstraints& constraints) {
    return validate_text_input({}, style, constraints);
}

// A text wider than its room is as wide as it, so a box sized to the result has the same room again.
float shown_width(float natural, float room, float ellipsis) {
    return exceeds(natural, room) ? std::min(natural, std::max(room, ellipsis)) : natural;
}

// Where a hidden part begins: source offsets from `source` on stand at `shown` in the displayed text.
struct Piece {
    std::size_t shown = 0, source = 0;
    std::size_t kept = 0; // Bytes of the source shown from here on; an ellipsis may follow them.
};
} // namespace

Result<TextMetrics> measure_text(TextShaper& shaper, std::string_view utf8, const TextStyle& style,
                                 const TextConstraints& constraints, TextOverflow overflow) {
    if (overflow == TextOverflow::wrap || !constraints.max_width) return shaper.measure(utf8, style, constraints);
    if (auto errors = width_errors(style, constraints); !errors.empty()) return {std::nullopt, std::move(errors)};
    auto measured = shaper.measure(utf8, style);
    if (!measured || !exceeds(measured.value->size.width, *constraints.max_width)) return measured;
    auto ellipsis = ellipsis_of(shaper, style);
    if (!ellipsis) return {std::nullopt, std::move(ellipsis.diagnostics)};
    auto& width = measured.value->size.width;
    width = shown_width(width, *constraints.max_width, ellipsis.value->width);
    return measured;
}

Result<GlyphRun> shape_text(TextShaper& shaper, std::string_view utf8, const TextStyle& style,
                            const TextConstraints& constraints, TextOverflow overflow) {
    if (overflow == TextOverflow::wrap || !constraints.max_width) return shaper.shape(utf8, style, constraints);
    if (auto errors = width_errors(style, constraints); !errors.empty()) return {std::nullopt, std::move(errors)};
    const float room = *constraints.max_width;
    auto whole = shaper.shape(utf8, style);
    if (!whole || !exceeds(whole.value->metrics.size.width, room)) return whole;
    auto ellipsis = ellipsis_of(shaper, style);
    if (!ellipsis) return {std::nullopt, std::move(ellipsis.diagnostics)};
    const auto carets = layout_text_carets(shaper, utf8, style);
    if (!carets) return {std::nullopt, carets.diagnostics};

    std::string shown;
    std::vector<Piece> pieces;
    for (const auto& line : carets.value->lines) {
        if (line.begin) shown += '\n';
        auto text = utf8.substr(line.begin, line.end - line.begin);
        const auto at = shown.size();
        if (!exceeds(line.right - line.stops.front().x, room)) {
            pieces.push_back({at, line.begin, text.size()});
            shown += text;
            continue;
        }
        // The stops tell about where to cut. Shaping the rest with its ellipsis can still change its width, as at a
        // ligature that the cut divides, so the last characters go until it fits.
        const float budget = room - ellipsis.value->width + line.stops.front().x;
        std::size_t kept = 0;
        for (const auto& stop : line.stops)
            if (stop.offset < line.end && !exceeds(stop.x, budget)) kept = stop.offset - line.begin;
        for (;; kept = text_grapheme_left(text, kept)) {
            while (kept && text[kept - 1] == ' ') --kept;
            shown.resize(at);
            shown += text.substr(0, kept);
            shown += ellipsis.value->text;
            if (!kept) break;
            const auto measured = shaper.measure(std::string_view(shown).substr(at), style);
            if (!measured) return {std::nullopt, measured.diagnostics};
            if (!exceeds(measured.value->size.width, room)) break;
        }
        pieces.push_back({at, line.begin, kept});
    }

    auto run = shaper.shape(shown, style);
    if (!run) return run;
    for (auto& glyph : run.value->glyphs) {
        const auto after =
            std::upper_bound(pieces.begin(), pieces.end(), std::size_t(glyph.cluster),
                             [](std::size_t offset, const Piece& piece) { return offset < piece.shown; });
        const auto& piece = *std::prev(after); // The first piece begins at 0.
        glyph.cluster = static_cast<std::uint32_t>(piece.source + std::min(glyph.cluster - piece.shown, piece.kept));
    }
    run.value->metrics.size.width = shown_width(whole.value->metrics.size.width, room, ellipsis.value->width);
    // The whole text's own warnings: what is hidden now may be shown at another width.
    run.diagnostics = std::move(whole.diagnostics);
    return run;
}

} // namespace kumihimo
