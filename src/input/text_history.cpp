#include <kumihimo/input/text_history.hpp>
#include <algorithm>
#include <limits>
#include <string_view>
#include <utility>

namespace kumihimo {
namespace {

bool continues_byte(char c) { return (static_cast<unsigned char>(c) & 0xc0) == 0x80; }

// Whether the text at this scalar is white space: ASCII, no-break space or the ideographic space.
bool space_at(std::string_view text, std::size_t at) {
    const auto rest = text.substr(at);
    return rest.starts_with(' ') || rest.starts_with('\t') || rest.starts_with('\n') || rest.starts_with("\xc2\xa0") ||
           rest.starts_with("\xe3\x80\x80");
}
bool ends_in_space(std::string_view text) {
    if (text.empty()) return false;
    auto at = text.size() - 1;
    while (at > 0 && continues_byte(text[at])) --at;
    return space_at(text, at);
}

// Where two different texts part and meet again, at scalar boundaries.
struct Difference {
    std::size_t at, removed, inserted;
};
Difference difference(std::string_view before, std::string_view after) {
    const auto shorter = std::min(before.size(), after.size());
    std::size_t at = 0, tail = 0;
    while (at < shorter && before[at] == after[at]) ++at;
    const auto inside = [](std::string_view text, std::size_t offset) {
        return offset < text.size() && continues_byte(text[offset]);
    };
    while (at > 0 && (inside(before, at) || inside(after, at))) --at;
    while (tail < shorter - at && before[before.size() - tail - 1] == after[after.size() - tail - 1]) ++tail;
    while (tail > 0 && inside(before, before.size() - tail)) --tail;
    return {at, before.size() - at - tail, after.size() - at - tail};
}

} // namespace

bool TextHistory::fits(const TextEditState& state) const {
    return state.owner == owner_ && !state.composition && state.text == text_ &&
           state.revision < std::numeric_limits<std::uint64_t>::max();
}

void TextHistory::record(const TextEditState& before, const TextEditState& after, TextChange change) {
    if (before.owner != after.owner) return clear();
    if (before.text == after.text) return;
    if (before.owner != owner_ || before.text != text_) {
        clear();
        owner_ = before.owner;
        text_ = before.text;
    }
    steps_.resize(cursor_);
    const bool joins = cursor_ > 0 && change != TextChange::separate && change == change_ && before.revision == open_ &&
                       before.anchor == before.caret;
    const auto made = [&](const std::string& from, std::size_t anchor, std::size_t caret) {
        const auto [at, removed, inserted] = difference(from, after.text);
        return Step{at,         from.substr(at, removed), after.text.substr(at, inserted), anchor, caret, after.anchor,
                    after.caret};
    };
    bool joined = false;
    if (joins) {
        auto& last = steps_.back();
        const auto next = made(before.text, before.anchor, before.caret);
        // A word that begins after white space is a step of its own.
        if (change != TextChange::typed || !ends_in_space(last.inserted) || space_at(next.inserted, 0)) {
            auto from = before.text;
            from.replace(last.at, last.inserted.size(), last.removed);
            last = made(from, last.anchor, last.caret);
            joined = true;
        }
    }
    if (!joined) {
        steps_.push_back(made(before.text, before.anchor, before.caret));
        if (steps_.size() > max_steps) steps_.erase(steps_.begin());
    }
    cursor_ = steps_.size();
    text_ = after.text;
    open_ = after.revision;
    change_ = change;
}

std::optional<TextEditState> TextHistory::undo(const TextEditState& state) const {
    if (cursor_ == 0 || !fits(state)) return std::nullopt;
    const auto& step = steps_[cursor_ - 1];
    auto next = state;
    next.text.replace(step.at, step.inserted.size(), step.removed);
    next.anchor = step.anchor;
    next.caret = step.caret;
    ++next.revision;
    return next;
}

std::optional<TextEditState> TextHistory::redo(const TextEditState& state) const {
    if (cursor_ == steps_.size() || !fits(state)) return std::nullopt;
    const auto& step = steps_[cursor_];
    auto next = state;
    next.text.replace(step.at, step.removed.size(), step.inserted);
    next.anchor = step.after_anchor;
    next.caret = step.after_caret;
    ++next.revision;
    return next;
}

void TextHistory::undone() {
    if (cursor_ == 0) return;
    const auto& step = steps_[--cursor_];
    text_.replace(step.at, step.inserted.size(), step.removed);
    change_ = TextChange::separate;
}

void TextHistory::redone() {
    if (cursor_ == steps_.size()) return;
    const auto& step = steps_[cursor_++];
    text_.replace(step.at, step.removed.size(), step.inserted);
    change_ = TextChange::separate;
}

void TextHistory::clear() { *this = TextHistory(); }

} // namespace kumihimo
