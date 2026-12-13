#pragma once

#include <kumihimo/text/text.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace kumihimo::default_fonts {

// The optional Japanese pack: Noto Sans JP files listed in third_party/fonts/manifest.json with
// "pack": "japanese", in manifest order. The library carries their records, not their bytes: an
// application ships the files as its own assets and loads them itself.
enum class JapaneseFont : std::uint8_t {
    noto_sans_jp_regular,
    noto_sans_jp_bold,
};

// One pack file's manifest entry. Every view refers to static storage, valid for the life of the program.
struct FontPackRecord {
    JapaneseFont font;
    std::string_view id;           // The manifest id, such as "noto_sans_jp_regular".
    std::string_view family;       // "Noto Sans JP".
    std::uint16_t weight;          // The declared weight, 1..1000.
    std::string_view version;      // The upstream release.
    std::string_view file;         // The file name, such as "NotoSansJP-Regular.otf".
    std::size_t bytes;             // The file's size.
    std::string_view sha256;       // Of the file, as 64 lowercase hexadecimal digits.
    std::string_view license;      // SPDX identifier.
    std::string_view license_text; // The full license to ship with the files.
};

std::span<const FontPackRecord> japanese_fonts() noexcept;
const FontPackRecord& japanese_font(JapaneseFont font) noexcept;

// The bytes of each pack file, as the application loaded them.
struct JapaneseFontFiles {
    std::span<const std::byte> regular; // NotoSansJP-Regular.otf
    std::span<const std::byte> bold;    // NotoSansJP-Bold.otf
};
struct JapaneseFontIds {
    FontId first_face{6}; // JapaneseFont i registers as first_face + i.
};

// Adds the pack to what register_default_fonts registered: checks each file's size and SHA-256 against its
// record (font_pack_mismatch at /files/<id>) and that the aliases "ui" and "mono" exist (unknown_font at
// /aliases/<name>) before registering anything, then registers the files as faces and the family
// "Noto Sans JP", and rebinds "ui" to Inter then Noto Sans JP and "mono" to JetBrains Mono then Noto Sans JP.
// The default roles then fall back to the face of the nearest weight for Japanese text. A rejected registration
// returns its diagnostic under /faces/<id>, /families/0 or /aliases/<name> and keeps what came before it.
std::vector<Diagnostic> register_japanese_fonts(FontRegistrar&, const JapaneseFontFiles& files,
                                                const JapaneseFontIds& = {});

} // namespace kumihimo::default_fonts
