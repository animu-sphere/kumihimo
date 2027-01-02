#include <kumihimo/text/text_boundary.hpp>
#include "../detail/grapheme_breaks.hpp"
#include <algorithm>

namespace kumihimo {
namespace {
using detail::ClusterBreak;
using detail::ConjunctBreak;

detail::GraphemeProperties properties_at(std::string_view text, std::size_t& at) {
    return detail::grapheme_properties_of(detail::decode_scalar(text, at));
}

std::size_t scalar_left(std::string_view text, std::size_t offset) {
    if (offset) do {
            --offset;
        } while (offset && (static_cast<unsigned char>(text[offset]) & 0xc0) == 0x80);
    return offset;
}

// Where to start reading so that the rules know every boundary from `offset` on: a scalar before it
// after which nothing earlier matters. Only these carry a rule over from what precedes them.
std::size_t context(std::string_view text, std::size_t offset) {
    while (offset) {
        offset = scalar_left(text, offset);
        auto at = offset;
        const auto found = properties_at(text, at);
        if (found.cluster != ClusterBreak::extend && found.cluster != ClusterBreak::zwj &&
            found.cluster != ClusterBreak::regional_indicator && found.conjunct != ConjunctBreak::extend)
            break;
    }
    return offset;
}
} // namespace

bool text_grapheme_boundary(std::string_view text, std::size_t offset) {
    if (offset == 0 || offset >= text.size()) return offset <= text.size();
    detail::GraphemeBreaks breaks;
    for (auto at = context(text, offset); at <= offset;) {
        const auto begin = at;
        const bool boundary = breaks.begins(properties_at(text, at));
        if (begin == offset) return boundary;
    }
    return false;
}

std::size_t text_grapheme_left(std::string_view text, std::size_t offset) {
    offset = std::min(offset, text.size());
    do offset = scalar_left(text, offset);
    while (!text_grapheme_boundary(text, offset));
    return offset;
}

std::size_t text_grapheme_right(std::string_view text, std::size_t offset) {
    offset = std::min(offset, text.size());
    detail::GraphemeBreaks breaks;
    for (auto at = context(text, offset); at < text.size();) {
        const auto begin = at;
        if (breaks.begins(properties_at(text, at)) && begin > offset) return begin;
    }
    return text.size();
}

} // namespace kumihimo
