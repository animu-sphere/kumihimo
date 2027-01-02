#pragma once

#include <cstddef>
#include <string_view>

namespace kumihimo::detail {

// Decodes the scalar at `at` and moves past it. A malformed byte reads as U+FFFD and moves one byte.
inline char32_t decode_scalar(std::string_view text, std::size_t& at) {
    const auto lead = static_cast<unsigned char>(text[at]);
    const std::size_t length = lead < 0x80           ? 1
                               : (lead >> 5) == 0x6  ? 2
                               : (lead >> 4) == 0xe  ? 3
                               : (lead >> 3) == 0x1e ? 4
                                                     : 0;
    if (length == 0 || length > text.size() - at) {
        ++at;
        return 0xfffd;
    }
    char32_t value = length == 1 ? lead : lead & (0x7f >> length);
    for (std::size_t i = 1; i < length; ++i) {
        const auto byte = static_cast<unsigned char>(text[at + i]);
        if ((byte & 0xc0) != 0x80) {
            ++at;
            return 0xfffd;
        }
        value = (value << 6) | (byte & 0x3f);
    }
    at += length;
    return value;
}

} // namespace kumihimo::detail
