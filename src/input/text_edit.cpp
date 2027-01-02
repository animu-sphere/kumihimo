#include <kumihimo/input/text_edit.hpp>
#include <kumihimo/text/text_boundary.hpp>
#include "../detail/word_breaks.hpp"
#include "../ui/json_detail.hpp"
#include <algorithm>
#include <limits>

namespace kumihimo {
namespace {
Result<TextEditState> error(std::string code, std::string path, std::string message) {
    return {std::nullopt, {{std::move(code), Severity::error, std::move(path), std::move(message), {}}}};
}
bool boundary(std::string_view text, std::size_t offset) {
    return offset <= text.size() &&
           (offset == text.size() || (static_cast<unsigned char>(text[offset]) & 0xc0) != 0x80);
}
// The start, or the end, of the grapheme cluster that holds `offset`; a cluster boundary stays.
std::size_t cluster_start(std::string_view text, std::size_t offset) {
    return text_grapheme_boundary(text, offset) ? offset : text_grapheme_left(text, offset);
}
std::size_t cluster_end(std::string_view text, std::size_t offset) {
    return text_grapheme_boundary(text, offset) ? offset : text_grapheme_right(text, offset);
}
// Words, and runs of scalars that are not in words, on the line that holds an offset.
enum class WordKind : std::uint8_t { word, punctuation, space };
struct WordPart {
    std::size_t begin = 0, end = 0;
    WordKind kind = WordKind::word;
};
bool space(char32_t c) {
    return c == ' ' || c == 0x09 || c == 0x0b || c == 0x0c || c == 0xa0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200a) || c == 0x2028 || c == 0x2029 || c == 0x202f || c == 0x205f || c == 0x3000;
}
WordKind word_kind(char32_t c, const detail::WordProperties& properties) {
    using enum detail::WordBreak;
    if (space(c)) return WordKind::space;
    switch (properties.word) {
        case regional_indicator:
        case katakana:
        case hebrew_letter:
        case a_letter:
        case numeric:
        case extend_num_let:
        case han:
        case hiragana:
            return WordKind::word;
        default:
            return properties.pictographic ? WordKind::word : WordKind::punctuation;
    }
}
// Splits `line`, which holds no LF and begins at `begin` of its text. A boundary inside a grapheme cluster does not
// count, and neighboring parts that are not words are one.
std::vector<WordPart> word_parts(std::string_view line, std::size_t begin) {
    std::vector<WordPart> parts;
    detail::GraphemeBreaks clusters;
    for (const auto& scalar : detail::word_breaks(line, detail::WordTailoring::japanese)) {
        auto at = scalar.offset;
        const auto c = detail::decode_scalar(line, at);
        const bool starts = clusters.begins(detail::grapheme_properties_of(c)) && scalar.boundary;
        const auto kind = word_kind(c, scalar.properties);
        if (parts.empty() || (starts && (kind == WordKind::word || kind != parts.back().kind)))
            parts.push_back({begin + scalar.offset, 0, kind});
        parts.back().end = begin + at;
    }
    return parts;
}
Result<TextEditState> validate_text(const std::string& text, TextLines lines, const std::string& path = "/edit/text") {
    if (text.size() > max_text_edit_bytes)
        return error("text_too_long", path, "String editor accepts at most 4096 UTF-8 bytes.");
    if (!detail::valid_utf8(text)) return error("invalid_utf8", path, "Expected valid UTF-8 text.");
    if (lines == TextLines::multiple) {
        if (text.find('\r') != std::string::npos)
            return error("carriage_return", path, "Multiple-line editor accepts LF line breaks only.");
    } else if (text.find_first_of("\r\n") != std::string::npos) {
        return error("multiline_text", path, "Single-line editor rejects CR and LF.");
    }
    return {TextEditState{}, {}};
}
// Whether replacing [begin, end) with `replacement` bytes stays within the buffer limit.
bool fits(const TextEditState& state, std::size_t begin, std::size_t end, std::size_t replacement) {
    return replacement <= max_text_edit_bytes - (state.text.size() - (end - begin));
}
bool clauses_fit(const std::vector<PreeditClause>& clauses, std::string_view preedit) {
    return divides_preedit(clauses, 0, preedit.size()) &&
           std::ranges::all_of(clauses, [&](const PreeditClause& clause) { return boundary(preedit, clause.end); });
}
constexpr auto clause_rule =
    "Clauses must divide the whole preedit at UTF-8 scalar boundaries, with at most one target.";
Result<TextEditState> check_state(const TextEditState& state) {
    if (!state.owner || !state.revision)
        return error("invalid_state", "/edit/state", "Observation requires a live owner and revision.");
    if (state.lines != TextLines::single && state.lines != TextLines::multiple)
        return error("invalid_state", "/edit/state/lines", "Unknown line mode.");
    if (auto valid = validate_text(state.text, state.lines); !valid) return valid;
    if (!boundary(state.text, state.anchor) || !boundary(state.text, state.caret))
        return error("invalid_selection", "/edit/state", "Observed selection must lie on UTF-8 scalar boundaries.");
    if (const auto& composition = state.composition) {
        const auto begin = std::min(state.anchor, state.caret), end = std::max(state.anchor, state.caret);
        if (!composition->id || composition->id > state.revision || composition->begin != begin ||
            composition->end != end)
            return error("invalid_composition", "/edit/state/composition",
                         "Composition must name its starting revision and the retained selection.");
        if (auto valid = validate_text(composition->preedit, state.lines, "/edit/state/composition/preedit"); !valid)
            return valid;
        if (!boundary(composition->preedit, composition->caret))
            return error("invalid_composition", "/edit/state/composition/caret",
                         "Preedit caret must lie on a UTF-8 scalar boundary.");
        if (!clauses_fit(composition->clauses, composition->preedit))
            return error("invalid_composition", "/edit/state/composition/clauses", clause_rule);
        if (!fits(state, begin, end, composition->preedit.size()))
            return error("text_too_long", "/edit/state/composition/preedit",
                         "Composed text exceeds the 4096-byte buffer limit.");
    }
    return {TextEditState{}, {}};
}
std::uint64_t composition_id(const TextEditRequest& request) {
    if (const auto* update = std::get_if<TextCompositionUpdate>(&request.operation)) return update->id;
    if (const auto* commit = std::get_if<TextCompositionCommit>(&request.operation)) return commit->id;
    return std::get<TextCompositionCancel>(request.operation).id;
}
}
std::size_t text_word_left(std::string_view text, std::size_t offset) {
    offset = std::min(offset, text.size());
    if (!offset) return 0;
    if (text[offset - 1] == '\n') return offset - 1;
    const auto lf = text.rfind('\n', offset - 1);
    const auto begin = lf == std::string_view::npos ? 0 : lf + 1;
    // The whole line, as what follows `offset` can decide whether its word goes on.
    const auto parts = word_parts(text.substr(begin, text.find('\n', offset) - begin), begin);
    for (auto part = parts.rbegin(); part != parts.rend(); ++part)
        if (part->begin < offset && part->kind != WordKind::space) return part->begin;
    return begin;
}
std::size_t text_word_right(std::string_view text, std::size_t offset) {
    offset = std::min(offset, text.size());
    if (offset == text.size()) return offset;
    if (text[offset] == '\n') return offset + 1;
    const auto lf = offset ? text.rfind('\n', offset - 1) : std::string_view::npos;
    const auto begin = lf == std::string_view::npos ? 0 : lf + 1;
    const auto end = std::min(text.find('\n', offset), text.size());
    bool crossed = false;
    for (const auto& part : word_parts(text.substr(begin, end - begin), begin)) {
        if (part.end <= offset) continue;
        if (crossed && part.kind != WordKind::space) return part.begin;
        crossed = true;
    }
    return end;
}
TextWord text_word_at(std::string_view text, std::size_t offset) {
    offset = std::min(offset, text.size());
    const auto lf = offset ? text.rfind('\n', offset - 1) : std::string_view::npos;
    const auto begin = lf == std::string_view::npos ? 0 : lf + 1;
    const auto end = std::min(text.find('\n', offset), text.size());
    TextWord word{begin, begin};
    for (const auto& part : word_parts(text.substr(begin, end - begin), begin)) {
        word = {part.begin, part.end};
        if (offset < part.end) break;
    }
    return word;
}
TextEditSelection text_word_selection(const TextEditState& state, std::size_t offset, bool extend) {
    const auto word = text_word_at(state.text, offset);
    if (!extend) return {word.begin, word.end};
    // A selection to the right begins with its first word, and one to the left ends with it.
    TextWord first{state.anchor, state.anchor};
    if (state.caret > state.anchor) {
        first = text_word_at(state.text, state.anchor);
    } else if (state.caret < state.anchor && state.text[state.anchor - 1] != '\n') {
        // The word that ends at the anchor holds the cluster before it; none does at a line's start.
        first = text_word_at(state.text, text_grapheme_left(state.text, state.anchor));
    }
    if (offset < first.begin) return {first.end, word.begin};
    return {first.begin, std::max(first.end, word.end)};
}
Result<TextEditState> make_text_edit_state(std::uint64_t owner, std::string text, TextLines lines) {
    if (!owner) return error("invalid_owner", "/edit/owner", "Host must supply a nonzero editing lifetime.");
    if (lines != TextLines::single && lines != TextLines::multiple)
        return error("invalid_lines", "/edit/lines", "Unknown line mode.");
    if (auto valid = validate_text(text, lines); !valid) return valid;
    const auto end = text.size();
    return {TextEditState{owner, 1, std::move(text), end, end, std::nullopt, lines}, {}};
}
std::vector<Diagnostic> validate(const TextEditState& state) { return check_state(state).diagnostics; }
Result<TextEditDisplay> display_text_edit(const TextEditState& state) {
    if (auto valid = check_state(state); !valid) return {std::nullopt, std::move(valid.diagnostics)};
    if (!state.composition) return {TextEditDisplay{state.text, state.anchor, state.caret}, {}};
    const auto& composition = *state.composition;
    TextEditDisplay display;
    display.text = state.text.substr(0, composition.begin) + composition.preedit + state.text.substr(composition.end);
    display.preedit_begin = composition.begin;
    display.preedit_end = composition.begin + composition.preedit.size();
    display.anchor = display.caret = composition.begin + composition.caret;
    for (const auto& clause : composition.clauses)
        display.clauses.push_back({composition.begin + clause.begin, composition.begin + clause.end, clause.target});
    display.composing = true;
    return {std::move(display), {}};
}
Result<TextEditState> edit_text(const TextEditState& state, const TextEditRequest& request, TextEditPolicy policy) {
    if (auto valid = check_state(state); !valid) return valid;
    if (request.owner != state.owner)
        return error("stale_owner", "/edit/owner", "Request does not address this editing lifetime.");
    if (request.revision != state.revision)
        return error("stale_revision", "/edit/revision",
                     "Request must address the observed text and selection revision.");
    const auto& operation = request.operation;
    const bool cancel = std::holds_alternative<TextCompositionCancel>(operation);
    const bool continues = cancel || std::holds_alternative<TextCompositionUpdate>(operation) ||
                           std::holds_alternative<TextCompositionCommit>(operation);
    if (!cancel && !policy.enabled)
        return error("disabled_editor", "/edit", "Disabled editor rejects editing and selection.");
    const bool mutation = std::holds_alternative<TextEditInsert>(operation) ||
                          std::holds_alternative<TextEditErase>(operation) ||
                          std::holds_alternative<TextCompositionStart>(operation) || (continues && !cancel);
    if (mutation && policy.read_only)
        return error("read_only_editor", "/edit", "Read-only editor rejects text changes.");
    if (continues) {
        if (!state.composition)
            return error("no_composition", "/edit/composition", "No composition is open for this editor.");
        if (composition_id(request) != state.composition->id)
            return error("stale_composition", "/edit/composition", "Request addresses a closed composition.");
    } else if (state.composition) {
        return error("composition_active", "/edit/operation",
                     "Commit or cancel the open composition before other edits.");
    }
    if (state.revision == std::numeric_limits<std::uint64_t>::max())
        return error("revision_exhausted", "/edit/revision", "Revision cannot wrap; recreate with a fresh owner.");
    auto result = state;
    auto begin = std::min(state.anchor, state.caret), end = std::max(state.anchor, state.caret);
    if (const auto* select = std::get_if<TextEditSelection>(&operation)) {
        if (!boundary(state.text, select->anchor) || !boundary(state.text, select->caret))
            return error("invalid_selection", "/edit/selection",
                         "Selection must be in bounds at UTF-8 scalar boundaries.");
        // A selection never splits a cluster: a range grows to whole ones, and a caret inside one goes to its start.
        const bool reversed = select->caret < select->anchor;
        result.anchor = reversed ? cluster_end(state.text, select->anchor) : cluster_start(state.text, select->anchor);
        result.caret = select->caret > select->anchor ? cluster_end(state.text, select->caret)
                                                      : cluster_start(state.text, select->caret);
    } else if (const auto* insert = std::get_if<TextEditInsert>(&operation)) {
        if (auto valid = validate_text(insert->text, state.lines); !valid) return valid;
        if (!fits(state, begin, end, insert->text.size()))
            return error("text_too_long", "/edit/text", "Replacement exceeds the 4096-byte buffer limit.");
        result.text.replace(begin, end - begin, insert->text);
        result.anchor = result.caret = cluster_end(result.text, begin + insert->text.size());
    } else if (const auto* erase = std::get_if<TextEditErase>(&operation)) {
        if (begin == end) {
            switch (erase->direction) {
                case TextErase::backward:
                    begin = text_grapheme_left(state.text, begin);
                    break;
                case TextErase::forward:
                    end = text_grapheme_right(state.text, end);
                    break;
                case TextErase::word_backward:
                    begin = text_word_left(state.text, begin);
                    break;
                case TextErase::word_forward:
                    end = text_word_right(state.text, end);
                    break;
                default:
                    return error("invalid_operation", "/edit/operation", "Unknown erase direction.");
            }
        } else if (erase->direction > TextErase::word_forward) {
            return error("invalid_operation", "/edit/operation", "Unknown erase direction.");
        }
        result.text.erase(begin, end - begin);
        result.anchor = result.caret = cluster_end(result.text, begin);
    } else if (const auto* move = std::get_if<TextEditMove>(&operation)) {
        switch (move->direction) {
            case TextMove::left:
                result.caret = !move->extend && begin != end ? begin : text_grapheme_left(state.text, state.caret);
                break;
            case TextMove::right:
                result.caret = !move->extend && begin != end ? end : text_grapheme_right(state.text, state.caret);
                break;
            case TextMove::home:
                result.caret = 0;
                break;
            case TextMove::end:
                result.caret = state.text.size();
                break;
            case TextMove::word_left:
                result.caret = text_word_left(state.text, state.caret);
                break;
            case TextMove::word_right:
                result.caret = text_word_right(state.text, state.caret);
                break;
            default:
                return error("invalid_operation", "/edit/operation", "Unknown caret direction.");
        }
        if (!move->extend) result.anchor = result.caret;
    } else if (std::holds_alternative<TextCompositionStart>(operation)) {
        result.composition = TextComposition{state.revision + 1, begin, end, {}, 0, {}};
    } else if (const auto* update = std::get_if<TextCompositionUpdate>(&operation)) {
        if (auto valid = validate_text(update->preedit, state.lines, "/edit/preedit"); !valid) return valid;
        if (!boundary(update->preedit, update->caret))
            return error("invalid_composition", "/edit/caret", "Preedit caret must lie on a UTF-8 scalar boundary.");
        if (!clauses_fit(update->clauses, update->preedit))
            return error("invalid_composition", "/edit/clauses", clause_rule);
        if (!fits(state, begin, end, update->preedit.size()))
            return error("text_too_long", "/edit/preedit", "Composed text exceeds the 4096-byte buffer limit.");
        result.composition->preedit = update->preedit;
        result.composition->caret = update->caret;
        result.composition->clauses = update->clauses;
    } else if (const auto* commit = std::get_if<TextCompositionCommit>(&operation)) {
        if (auto valid = validate_text(commit->text, state.lines); !valid) return valid;
        if (!fits(state, begin, end, commit->text.size()))
            return error("text_too_long", "/edit/text", "Replacement exceeds the 4096-byte buffer limit.");
        result.text.replace(begin, end - begin, commit->text);
        result.anchor = result.caret = cluster_end(result.text, begin + commit->text.size());
        result.composition.reset();
    } else {
        result.composition.reset();
    }
    ++result.revision;
    return {std::move(result), {}};
}
} // namespace kumihimo
