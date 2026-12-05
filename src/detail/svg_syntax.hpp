#pragma once

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>
#include <system_error>

namespace kumihimo::detail {

// Lexical helpers shared by SVG path data and the SVG icon subset. Offsets are UTF-8 byte offsets from `base`.
class SvgScanner {
public:
    explicit SvgScanner(std::string_view text, std::size_t base = 0) : text_(text), base_(base) {}

    bool done() const noexcept { return position_ >= text_.size(); }
    char peek() const noexcept { return done() ? '\0' : text_[position_]; }
    void advance() noexcept { ++position_; }
    std::size_t offset() const noexcept { return base_ + position_; }
    std::size_t position() const noexcept { return position_; }
    std::string_view rest() const noexcept { return text_.substr(std::min(position_, text_.size())); }

    static bool space(char c) noexcept { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'; }
    static bool digit(char c) noexcept { return c >= '0' && c <= '9'; }

    void skip_space() noexcept {
        while (!done() && space(peek())) advance();
    }
    // SVG comma-wsp: whitespace with at most one comma.
    void skip_separator() noexcept {
        skip_space();
        if (peek() == ',') {
            advance();
            skip_space();
        }
    }
    // True when a number follows the next separator, without consuming anything.
    bool number_follows() const noexcept {
        SvgScanner copy = *this;
        copy.skip_separator();
        return copy.number_start();
    }
    bool number_start() const noexcept {
        const auto c = peek();
        if (digit(c)) return true;
        if (c == '.') return position_ + 1 < text_.size() && digit(text_[position_ + 1]);
        if (c == '+' || c == '-') {
            if (position_ + 1 >= text_.size()) return false;
            const auto next = text_[position_ + 1];
            return digit(next) || (next == '.' && position_ + 2 < text_.size() && digit(text_[position_ + 2]));
        }
        return false;
    }
    // SVG number: sign? (digits ('.' digits?)? | '.' digits) exponent?; the exponent is taken only when digits
    // follow it, so "1em" leaves "em". The value is finite or the scan fails without consuming.
    bool number(double& value) noexcept {
        if (!number_start()) return false;
        const auto begin = position_;
        if (peek() == '+' || peek() == '-') advance();
        while (digit(peek())) advance();
        if (peek() == '.') {
            advance();
            while (digit(peek())) advance();
        }
        if (peek() == 'e' || peek() == 'E') {
            auto look = position_ + 1;
            if (look < text_.size() && (text_[look] == '+' || text_[look] == '-')) ++look;
            if (look < text_.size() && digit(text_[look])) {
                position_ = look;
                while (digit(peek())) advance();
            }
        }
        auto token = text_.substr(begin, position_ - begin);
        if (!token.empty() && token.front() == '+') token.remove_prefix(1);
        double parsed = 0;
        const auto result = std::from_chars(token.data(), token.data() + token.size(), parsed);
        if (result.ec != std::errc{} || result.ptr != token.data() + token.size() || !std::isfinite(parsed)) {
            position_ = begin;
            return false;
        }
        value = parsed;
        return true;
    }
    bool consume(std::string_view word) noexcept {
        if (rest().substr(0, word.size()) != word) return false;
        position_ += word.size();
        return true;
    }

private:
    std::string_view text_;
    std::size_t base_ = 0;
    std::size_t position_ = 0;
};

} // namespace kumihimo::detail
