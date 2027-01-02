#include <kumihimo/text/text_boundary.hpp>
#include "../detail/grapheme_breaks.hpp"
#include "../detail/line_breaks.hpp"
#include <optional>

namespace kumihimo {
namespace {
using detail::LineBreak;

// A scalar that the rules see, after LB9 joined the marks that follow it.
struct Item {
    std::size_t offset = 0;
    detail::LineProperties properties;
    bool dotted_circle = false;
    bool after_joiner = false;  // A zero width joiner precedes it.
    bool number = false;        // Ends a run of NU (SY | IS)*.
    bool odd_indicator = false; // Ends an odd run of regional indicators.
};

// Joins that hold a word or a number together, which an emergency may divide, apart from the others: spaces,
// explicit joiners, punctuation and characters that may not begin or end a line.
enum class Join : std::uint8_t { none, word, firm };

class Rules {
public:
    explicit Rules(const std::vector<Item>& items) : items_(items) {}

    // The rules of UAX #14 in order, between the items before and at `i`, which is not the first.
    Join join(std::size_t i) const {
        using enum LineBreak;
        const auto &left = items_[i - 1], &right = items_[i];
        const auto a = left.properties.line, b = right.properties.line;
        const auto before = i > 1 ? std::optional(items_[i - 2].properties) : std::nullopt;
        const auto after = i + 1 < items_.size() ? std::optional(items_[i + 1].properties) : std::nullopt;
        const auto before_is = [&](auto... c) { return before && ((before->line == c) || ...); };
        const auto after_is = [&](auto... c) { return after && ((after->line == c) || ...); };
        if (a == cr && b == lf) return Join::firm;                       // LB5
        if (a == bk || a == cr || a == lf || a == nl) return Join::none; // LB4, LB5
        if (b == bk || b == cr || b == lf || b == nl) return Join::firm; // LB6
        if (b == sp || b == zw) return Join::firm;                       // LB7
        // The last item before `i` that is no space, if any.
        const auto spaced = spaced_[i - 1];
        const auto s = spaced ? items_[*spaced].properties.line : sp;
        if (s == zw) return Join::none;                                  // LB8
        if (right.after_joiner) return Join::firm;                       // LB8a
        if (a == wj || b == wj) return Join::firm;                       // LB11
        if (a == gl) return Join::firm;                                  // LB12
        if (b == gl && a != sp && a != hy && a != hh) return Join::firm; // LB12a
        if (b == cl || b == cp || b == ex) return Join::firm;            // LB13
        if (b == sy) return Join::word;                                  // LB13
        if (s == op) return Join::firm;                                  // LB14
        if (s == qi) {                                                   // LB15a
            if (*spaced == 0) return Join::firm;
            const auto c = items_[*spaced - 1].properties.line;
            if (hard(c) || quote(c) || c == op || c == gl || c == sp || c == zw) return Join::firm;
        }
        if (b == qf && (!after || hard(after->line) || quote(after->line) || // LB15b
                        after_is(sp, gl, wj, cl, cp, ex, is, sy, zw)))
            return Join::firm;
        if (a == sp && b == is && after_is(nu)) return Join::none;                                          // LB15c
        if (b == is) return Join::firm;                                                                     // LB15d
        if ((s == cl || s == cp) && b == ns) return Join::firm;                                             // LB16
        if (s == b2 && b == b2) return Join::firm;                                                          // LB17
        if (a == sp) return Join::none;                                                                     // LB18
        if (b == qu || b == qf || a == qu || a == qi) return Join::firm;                                    // LB19
        if (b == qi && (!left.properties.east_asian || !after || !after->east_asian)) return Join::firm;    // LB19a
        if (a == qf && (!right.properties.east_asian || !before || !before->east_asian)) return Join::firm; // LB19a
        if (a == cb || b == cb) return Join::none;                                                          // LB20
        const bool hyphen = a == hy || a == hh, letter_a = a == al || a == hl, letter_b = b == al || b == hl;
        if (hyphen && letter_b && (!before || hard(before->line) || before_is(sp, zw, cb, gl)))
            return Join::word;          // LB20a
        if (b == ns) return Join::firm; // LB21
        // The ideographic space U+3000 is the wide one of BA, and stays on its line like a space.
        if (b == ba) return right.properties.east_asian ? Join::firm : Join::word; // LB21
        if (b == hh || b == hy || a == bb) return Join::word;                      // LB21
        if (hyphen && before_is(hl) && b != hl) return Join::word;                 // LB21a
        if (a == sy && b == hl) return Join::word;                                 // LB21b
        if (b == in) return Join::firm;                                            // LB22
        const auto pictograph = [](LineBreak c) { return c == id || c == eb || c == em; };
        const bool affix_a = a == pr || a == po, affix_b = b == pr || b == po;
        if ((letter_a && b == nu) || (a == nu && letter_b)) return Join::word;           // LB23
        if ((a == pr && pictograph(b)) || (pictograph(a) && b == po)) return Join::word; // LB23a
        if ((affix_a && letter_b) || (letter_a && affix_b)) return Join::word;           // LB24
        if (affix_b && (left.number || ((a == cl || a == cp) && i > 1 && items_[i - 2].number)))
            return Join::word; // LB25
        if (affix_a && (b == nu || (b == op && (after_is(nu) || (after_is(is) && i + 2 < items_.size() &&
                                                                 items_[i + 2].properties.line == nu)))))
            return Join::word;                                                 // LB25
        if (b == nu && (a == hy || a == is || left.number)) return Join::word; // LB25
        const auto syllable = [](LineBreak c) { return c == jl || c == jv || c == jt || c == h2 || c == h3; };
        if (a == jl && (b == jl || b == jv || b == h2 || b == h3)) return Join::word; // LB26
        if ((a == jv || a == h2) && (b == jv || b == jt)) return Join::word;          // LB26
        if ((a == jt || a == h3) && b == jt) return Join::word;                       // LB26
        if ((syllable(a) && b == po) || (a == pr && syllable(b))) return Join::word;  // LB27
        if (letter_a && letter_b) return Join::word;                                  // LB28
        const auto aksara = [](const Item& item) { return item.dotted_circle || item.properties.line == ak; };
        const auto start = [&](const Item& item) { return aksara(item) || item.properties.line == as; };
        if (a == ap && start(right)) return Join::word;                                          // LB28a
        if (start(left) && (b == vf || b == vi)) return Join::word;                              // LB28a
        if (a == vi && i > 1 && start(items_[i - 2]) && aksara(right)) return Join::word;        // LB28a
        if (start(left) && start(right) && after_is(vf)) return Join::word;                      // LB28a
        if (a == is && letter_b) return Join::word;                                              // LB29
        if ((letter_a || a == nu) && b == op && !right.properties.east_asian) return Join::word; // LB30
        if (a == cp && !left.properties.east_asian && (letter_b || b == nu)) return Join::word;  // LB30
        if (b == ri && left.odd_indicator) return Join::word;                                    // LB30a
        if (b == em && (a == eb || left.properties.unassigned_pictographic)) return Join::word;  // LB30b
        return Join::none;                                                                       // LB31
    }

    // Reads the items before the rules are asked.
    void prepare() {
        spaced_.reserve(items_.size());
        for (std::size_t i = 0; i < items_.size(); ++i)
            spaced_.push_back(items_[i].properties.line != LineBreak::sp ? std::optional(i)
                              : i                                        ? spaced_[i - 1]
                                                                         : std::nullopt);
    }

private:
    static bool hard(LineBreak c) {
        using enum LineBreak;
        return c == bk || c == cr || c == lf || c == nl;
    }
    static bool quote(LineBreak c) {
        using enum LineBreak;
        return c == qu || c == qi || c == qf;
    }

    const std::vector<Item>& items_;
    std::vector<std::optional<std::size_t>> spaced_; // For each item, the last one up to it that is no space.
};
} // namespace

std::vector<TextBreak> text_line_breaks(std::string_view text) {
    using enum LineBreak;
    std::vector<TextBreak> breaks(text.size() + 1, TextBreak::prohibited);
    if (text.empty()) return breaks;
    std::vector<Item> items;
    items.reserve(text.size());
    detail::GraphemeBreaks clusters;
    bool joiner = false; // The last scalar was a zero width joiner.
    for (std::size_t at = 0; at < text.size();) {
        Item item{at, {}, false, joiner};
        const auto scalar = detail::decode_scalar(text, at);
        item.properties = detail::line_properties_of(scalar);
        item.dotted_circle = scalar == 0x25cc;
        auto& line = item.properties.line;
        // Every cluster boundary is an emergency break until the rules say more.
        if (clusters.begins(detail::grapheme_properties_of(scalar)) && item.offset)
            breaks[item.offset] = TextBreak::emergency;
        joiner = line == zwj;
        if (line == cm || line == zwj) {
            const auto base = items.empty() ? sp : items.back().properties.line;
            if (base != bk && base != cr && base != lf && base != nl && base != sp && base != zw) {
                breaks[item.offset] = TextBreak::prohibited; // LB9
                continue;
            }
            item.properties = {}; // LB10
        }
        const Item* last = items.empty() ? nullptr : &items.back();
        item.number = line == nu || ((line == sy || line == is) && last && last->number);
        item.odd_indicator = line == ri && !(last && last->odd_indicator);
        items.push_back(item);
    }
    Rules rules(items);
    rules.prepare();
    for (std::size_t i = 1; i < items.size(); ++i) {
        auto& result = breaks[items[i].offset];
        if (result == TextBreak::prohibited) continue; // Inside a grapheme cluster.
        const auto join = rules.join(i);
        result = join == Join::none   ? TextBreak::allowed
                 : join == Join::word ? TextBreak::emergency
                                      : TextBreak::prohibited;
    }
    breaks.back() = TextBreak::allowed; // LB3
    return breaks;
}

} // namespace kumihimo
