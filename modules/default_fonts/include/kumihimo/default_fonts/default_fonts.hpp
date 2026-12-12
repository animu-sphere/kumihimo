#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace kumihimo::default_fonts {

// The fonts compiled into kumihimo::default_fonts, in the order of
// third_party/fonts/manifest.json.
enum class DefaultFont : std::uint8_t {
    inter_regular,
    inter_semibold,
    jetbrains_mono_regular,
    jetbrains_mono_bold,
};

// One embedded font file and its manifest entry. Every view refers to static
// storage, valid for the life of the program.
struct DefaultFontRecord {
    DefaultFont font;
    std::string_view id;           // The manifest id, such as "inter_regular".
    std::string_view family;       // "Inter" or "JetBrains Mono".
    std::uint16_t weight;          // The declared weight, 1..1000.
    std::string_view version;      // The upstream release.
    std::string_view file;         // The file name, such as "Inter-Regular.ttf".
    std::string_view sha256;       // Of data, as 64 lowercase hexadecimal digits.
    std::string_view license;      // SPDX identifier.
    std::string_view license_text; // The full license and copyright notice to ship with the font.
    std::span<const std::byte> data;
};

// Every embedded font, one record per DefaultFont in enumeration order.
std::span<const DefaultFontRecord> fonts() noexcept;
const DefaultFontRecord& font(DefaultFont font) noexcept;

} // namespace kumihimo::default_fonts
