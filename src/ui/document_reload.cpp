#include <kumihimo/ui/document_reload.hpp>

namespace kumihimo {
namespace {
// Length of the UTF-8 sequence starting at `at`, or 1 when it is not a valid sequence.
std::size_t sequence_length(std::string_view text, std::size_t at) {
    const auto lead = static_cast<unsigned char>(text[at]);
    std::size_t length = 0;
    unsigned char low = 0x80, high = 0xbf; // Allowed range of the second byte.
    if (lead < 0x80) return 1;
    if (lead >= 0xc2 && lead <= 0xdf)
        length = 2;
    else if (lead >= 0xe0 && lead <= 0xef) {
        length = 3;
        if (lead == 0xe0) low = 0xa0;
        if (lead == 0xed) high = 0x9f;
    } else if (lead >= 0xf0 && lead <= 0xf4) {
        length = 4;
        if (lead == 0xf0) low = 0x90;
        if (lead == 0xf4) high = 0x8f;
    } else
        return 1;
    if (at + length > text.size()) return 1;
    for (std::size_t i = 1; i < length; ++i) {
        const auto byte = static_cast<unsigned char>(text[at + i]);
        if (byte < (i == 1 ? low : 0x80) || byte > (i == 1 ? high : 0xbf)) return 1;
    }
    return length;
}
} // namespace

std::optional<TextPosition> text_position(std::string_view source, std::size_t byte_offset) {
    if (byte_offset > source.size()) return std::nullopt;
    TextPosition position;
    for (std::size_t at = 0; at < byte_offset;) {
        if (source[at] == '\n') {
            ++position.line;
            position.column = 1;
            ++at;
            continue;
        }
        const auto length = sequence_length(source, at);
        if (at + length > byte_offset) break; // The offset lies inside this character.
        ++position.column;
        at += length;
    }
    return position;
}

std::vector<std::optional<NodeHandle>> match_author_ids(const UiTree& previous, const UiTree& next) {
    std::vector<std::optional<NodeHandle>> matches(next.size());
    for (std::uint32_t index = 0; index < next.size(); ++index) {
        const auto* node = next.get({next.root().tree, index});
        if (!node->id) continue;
        const auto found = previous.find(*node->id);
        if (found && previous.get(*found)->kind == node->kind) matches[index] = found;
    }
    return matches;
}

} // namespace kumihimo
