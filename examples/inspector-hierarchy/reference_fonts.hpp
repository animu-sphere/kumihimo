#pragma once

// The pinned real fonts of the reference applications' `--fonts <backend>` runs: Inter and JetBrains Mono, which
// kumihimo::default_fonts embeds, and the Japanese pack's Noto Sans JP, read from third_party/fonts. No system font
// is looked up, and the same build gives the same text on every machine. "builtin" shapes and rasterizes through
// kumihimo::fonts_builtin; "profile" through a sealed font profile of the optional kumihimo::fonts, whose digest the
// recording declares.
#ifdef KUMIHIMO_EXAMPLE_LIBRARY // A program that only draws an application's screen needs the types, not the fonts.
#undef REFERENCE_FONTS_JAPANESE
#undef REFERENCE_FONTS_PROFILE
#endif
#include <kumihimo/replay/replay.hpp>
#include <kumihimo/style/font_roles.hpp>
#include <kumihimo/text/glyph_cache.hpp>
#include <kumihimo/text/text.hpp>
#ifdef REFERENCE_FONTS_JAPANESE
#include <kumihimo/default_fonts/default_fonts.hpp>
#include <kumihimo/default_fonts/font_roles.hpp>
#include <kumihimo/default_fonts/japanese_fonts.hpp>
#include <kumihimo/fonts_builtin/builtin_font_shaper.hpp>
#ifdef REFERENCE_FONTS_PROFILE
#include <kumihimo/fonts/replay_fonts.hpp>
#endif
#endif
#include <algorithm>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace reference_fonts {

struct Fonts {
    std::shared_ptr<kumihimo::TextShaper> shaper;
    std::shared_ptr<kumihimo::GlyphRasterizer> rasterizer;
    kumihimo::FontRoles roles;
    // The recording's text declaration, and the bundle's text service when that declaration cannot name it.
    kumihimo::ReplayText declared;
    std::optional<std::string> service;
    std::string glyphs; // The bundle's glyph coverage source.
    kumihimo::FontBackend backend;
    std::vector<std::pair<kumihimo::FontId, std::string>> faces; // What each registered face is called.
};

inline void check(const std::vector<kumihimo::Diagnostic>& diagnostics) {
    std::string message;
    for (const auto& error : diagnostics)
        if (error.severity == kumihimo::Severity::error)
            message += error.code + " at " + error.path + ": " + error.message + "\n";
    if (!message.empty()) throw std::runtime_error("The reference fonts were rejected:\n" + message);
}

// Text no pinned face can show would be drawn as boxes in a bundle that claims real fonts.
inline void require_glyphs(const kumihimo::UiDrawList& paint) {
    for (const auto& command : paint.commands)
        if (const auto* text = std::get_if<kumihimo::DrawGlyphRun>(&command))
            for (const auto& glyph : text->run.glyphs)
                if (glyph.id == 0) throw std::runtime_error("The reference fonts have no glyph for some shown text");
}

#ifdef REFERENCE_FONTS_JAPANESE
inline std::vector<std::byte> read(kumihimo::default_fonts::JapaneseFont font) {
    const auto& record = kumihimo::default_fonts::japanese_font(font);
    const auto path = std::string(REFERENCE_FONTS_JAPANESE) + "/" + std::string(record.file);
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("Cannot read " + path);
    const std::vector<char> text{std::istreambuf_iterator<char>(file), {}};
    const auto* bytes = reinterpret_cast<const std::byte*>(text.data());
    return {bytes, bytes + text.size()};
}

// Registers the default fonts and the Japanese pack, whose sizes and SHA-256 it checks.
inline kumihimo::FontRoles register_all(kumihimo::FontRegistrar& registrar) {
    using namespace kumihimo::default_fonts;
    auto roles = register_default_fonts(registrar);
    if (!roles) check(roles.diagnostics);
    const auto regular = read(JapaneseFont::noto_sans_jp_regular), bold = read(JapaneseFont::noto_sans_jp_bold);
    check(register_japanese_fonts(registrar, {regular, bold}));
    return *roles.value;
}

// The family and weight of every face register_all registers.
inline std::vector<std::pair<kumihimo::FontId, std::string>> face_names() {
    using namespace kumihimo::default_fonts;
    std::vector<std::pair<kumihimo::FontId, std::string>> names;
    const auto add = [&](auto records, kumihimo::FontId first) {
        for (const auto& record : records) {
            names.emplace_back(first, std::string(record.family) + " " + std::to_string(record.weight));
            ++first.value;
        }
    };
    add(fonts(), DefaultFontIds{}.first_face);
    add(japanese_fonts(), JapaneseFontIds{}.first_face);
    return names;
}

#ifdef REFERENCE_FONTS_PROFILE
// Writes what is registered through it down as a font profile, so both backends get the same registrations.
class ProfileWriter final : public kumihimo::FontRegistrar {
public:
    kumihimo::FontProfile profile;
    std::vector<kumihimo::Diagnostic> set_face(kumihimo::FontId font, std::vector<std::byte> data,
                                               std::uint32_t face_index) override {
        const auto id = "face-" + std::to_string(font.value);
        profile.assets.push_back({id, "kumihimo-font-manifest-1", std::move(data)});
        profile.faces.push_back({font, id, face_index});
        return {};
    }
    bool has_face(kumihimo::FontId font) const override {
        return std::any_of(profile.faces.begin(), profile.faces.end(),
                           [&](const kumihimo::FontProfileFace& face) { return face.font == font; });
    }
    std::vector<kumihimo::Diagnostic> set_fallback(kumihimo::FontId font,
                                                   std::vector<kumihimo::FontId> fallbacks) override {
        profile.fallbacks.push_back({font, std::move(fallbacks)});
        return {};
    }
    std::vector<kumihimo::Diagnostic> set_family(std::string name,
                                                 std::vector<kumihimo::FontFamilyFace> faces) override {
        profile.families.push_back({std::move(name), std::move(faces)});
        return {};
    }
    // The Japanese pack rebinds the aliases of the default fonts.
    std::vector<kumihimo::Diagnostic> set_alias(kumihimo::FontId font, std::string name,
                                                std::vector<std::string> families) override {
        std::erase_if(profile.aliases, [&](const kumihimo::FontProfileAlias& alias) { return alias.font == font; });
        profile.aliases.push_back({font, std::move(name), std::move(families)});
        return {};
    }
    std::optional<kumihimo::FontId> find_alias(std::string_view name) const override {
        for (const auto& alias : profile.aliases)
            if (alias.name == name) return alias.font;
        return std::nullopt;
    }
};
#endif
#endif

inline Fonts load(std::string_view backend) {
#ifdef REFERENCE_FONTS_JAPANESE
    if (backend == "builtin") {
        auto shaper = std::make_shared<kumihimo::BuiltinFontShaper>();
        auto roles = register_all(*shaper);
        return {shaper,
                shaper,
                std::move(roles),
                {},
                "reference-fonts-builtin",
                "stb-truetype-grayscale",
                kumihimo::BuiltinFontShaper::backend(),
                face_names()};
    }
    if (backend == "profile") {
#ifdef REFERENCE_FONTS_PROFILE
        ProfileWriter writer;
        auto roles = register_all(writer);
        auto digest = kumihimo::font_profile_sha256(writer.profile);
        if (!digest) check(digest.diagnostics);
        auto created = kumihimo::ProfileFontShaper::create(std::move(writer.profile));
        if (!created) check(created.diagnostics);
        auto shaper = std::make_shared<kumihimo::ProfileFontShaper>(std::move(*created.value));
        return {shaper,
                shaper,
                std::move(roles),
                {kumihimo::ReplayText::Kind::font_profile, "reference-fonts", std::move(*digest.value)},
                std::nullopt,
                "freetype-grayscale",
                kumihimo::FontShaper::backend(),
                face_names()};
#else
        throw std::runtime_error("--fonts profile requires a build with KUMIHIMO_BUILD_FONTS=ON");
#endif
    }
    throw std::runtime_error("--fonts takes builtin or profile, not '" + std::string(backend) + "'");
#else
    (void)backend;
    throw std::runtime_error(
        "--fonts requires a build with KUMIHIMO_BUILD_FONTS_BUILTIN=ON and KUMIHIMO_BUILD_DEFAULT_FONTS=ON");
#endif
}

} // namespace reference_fonts
