#include <kumihimo/fonts/font_shaper.hpp>
#include <kumihimo/fonts_builtin/builtin_font_shaper.hpp>
#include "../check.hpp"
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#ifdef KUMIHIMO_HAS_DEFAULT_FONTS
#include <kumihimo/default_fonts/default_fonts.hpp>
#include <kumihimo/default_fonts/font_roles.hpp>
#include <kumihimo/default_fonts/japanese_fonts.hpp>
#endif

// What the builtin backend keeps from the HarfBuzz/FreeType one on the same fixture faces:
// glyphs, clusters, kerning, fallback, wrapping and line metrics for text without
// ligatures or composition, and raster boxes and coverage within a small tolerance.
using namespace kumihimo;
using kumihimo::test::check;
namespace {
std::vector<std::byte> font_bytes(const char* name) {
    std::ifstream file(std::filesystem::path(KUMIHIMO_FONT_DIR) / name, std::ios::binary | std::ios::ate);
    check(bool(file), "Cannot read fixture font");
    std::vector<std::byte> bytes(static_cast<std::size_t>(file.tellg()));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return bytes;
}
template<class Shaper> void register_faces(Shaper& shaper) {
    check(shaper.set_face({0}, font_bytes("NotoSans-Regular.ttf")).empty() &&
              shaper.set_face({1}, font_bytes("NotoSansJP-Regular.otf")).empty() &&
              shaper.set_fallback({0}, {{1}}).empty(),
          "Fixture faces rejected");
}
bool near(float a, float b) { return std::abs(a - b) <= 1e-4f * std::max(1.0f, std::abs(a)); }
bool same_metrics(const TextMetrics& a, const TextMetrics& b) {
    return near(a.size.width, b.size.width) && near(a.size.height, b.size.height) && near(a.baseline, b.baseline) &&
           near(a.line_height, b.line_height) && a.lines == b.lines;
}
void shaping(FontShaper& advanced, BuiltinFontShaper& builtin) {
    TextStyle style;
    style.size = 20;
    const std::pair<const char*, std::optional<float>> cases[] = {
        {"Hello", {}},
        {"AVATAR To WAVE", {}}, // GPOS pair kerning
        {"Start \xe3\x82\xb9\xe3\x82\xbf\xe3\x83\xbc\xe3\x83\x88", {}},
        {"Start \xe3\x82\xb9\xe3\x82\xbf\xe3\x83\xbc\xe3\x83\x88", 70.1f},
        {"\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e UI / GPU 16.67 ms", {}},
        {"Line one\nLine two", {}},
        {"Settings and preferences for the viewport", 120.0f},
        {"(Japanese) \xe3\x80\x8c\xe6\x97\xa5\xe6\x9c\xac\xe3\x80\x8d\xe3\x80\x82", 60.0f},
        {"", {}},
    };
    for (const auto& [text, width] : cases) {
        style.line_height.reset();
        const TextConstraints constraints{width};
        const auto a = advanced.shape(text, style, constraints), b = builtin.shape(text, style, constraints);
        check(a && b && a.diagnostics.empty() && b.diagnostics.empty(), std::string("Shaping failed: ") + text);
        check(same_metrics(a.value->metrics, b.value->metrics), std::string("Metrics differ: ") + text);
        check(a.value->glyphs.size() == b.value->glyphs.size(), std::string("Glyph counts differ: ") + text);
        for (std::size_t i = 0; i < a.value->glyphs.size(); ++i) {
            const auto &x = a.value->glyphs[i], &y = b.value->glyphs[i];
            check(x.id == y.id && x.cluster == y.cluster && x.font == y.font && near(x.position.x, y.position.x) &&
                      near(x.position.y, y.position.y),
                  std::string("Glyph ") + std::to_string(i) + " differs: " + text);
        }
        const auto measured = builtin.measure(text, style, constraints);
        check(measured && same_metrics(*measured.value, b.value->metrics), "Builtin measure disagrees with shape");
    }
    // Declared differences: no ligatures and no composition, at the same advance.
    const auto ligature_a = advanced.shape("ffi", style), ligature_b = builtin.shape("ffi", style);
    check(ligature_a.value->glyphs.size() == 1 && ligature_b.value->glyphs.size() == 3 &&
              near(ligature_a.value->metrics.size.width, ligature_b.value->metrics.size.width),
          "Ligature difference changed");
    const auto mark_a = advanced.shape("a\xcc\x81", style), mark_b = builtin.shape("a\xcc\x81", style);
    check(mark_a.value->glyphs.size() == 1 && mark_b.value->glyphs.size() == 2 &&
              mark_b.value->glyphs[1].cluster == 0 &&
              near(mark_a.value->metrics.size.width, mark_b.value->metrics.size.width),
          "Combining mark difference changed");
}
void rasters(FontShaper& advanced, BuiltinFontShaper& builtin, const TextStyle& style = {},
             const char* text = "Hello AVATAR gjq 16.67 \xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e") {
    const auto run = advanced.shape(text, style);
    double worst = 0;
    for (const std::uint32_t size : {12u * 64, 14u * 64, 16u * 64 + 32, 24u * 64, 48u * 64})
        for (const auto& glyph : run.value->glyphs) {
            const GlyphRasterRequest request{glyph.font, glyph.id, size};
            const auto a = advanced.rasterize(request), b = builtin.rasterize(request);
            check(a && b, "Raster failed");
            const auto &x = *a.value, &y = *b.value;
            check(std::abs(int(x.width) - int(y.width)) <= 1 && std::abs(int(x.height) - int(y.height)) <= 1 &&
                      std::abs(x.left - y.left) <= 1 && std::abs(x.top - y.top) <= 1,
                  "Raster boxes differ by more than one pixel");
            double sa = 0, sb = 0;
            for (const auto v : x.coverage) sa += v;
            for (const auto v : y.coverage) sb += v;
            if (sa == 0) {
                check(sb == 0, "Builtin inked an empty glyph");
                continue;
            }
            // A quarter pixel of coverage bounds the difference of the smallest dots.
            check(std::abs(sa - sb) <= std::max(0.03 * sa, 64.0), "Builtin coverage differs from FreeType's");
            worst = std::max(worst, std::abs(sa - sb) / sa);
        }
    std::cout << "Largest relative coverage difference: " << worst << '\n';
}
#ifdef KUMIHIMO_HAS_DEFAULT_FONTS
// The embedded default fonts on both backends. JetBrains Mono keeps every glyph
// and position for text its code ligatures and contextual forms leave alone.
// Inter keeps glyphs, clusters and line metrics, but stb_truetype misses some of
// its pair kerning, so widths only stay within 1%. Neither backend's raster
// leaves the tolerance above.
void default_font_parity() {
    FontShaper advanced;
    BuiltinFontShaper builtin;
    for (const auto& record : kumihimo::default_fonts::fonts()) {
        const FontId font{static_cast<std::uint32_t>(record.font)};
        check(advanced.set_face(font, {record.data.begin(), record.data.end()}).empty() &&
                  builtin.set_face(font, {record.data.begin(), record.data.end()}).empty(),
              std::string(record.id) + " rejected");
    }
    for (const auto& record : kumihimo::default_fonts::fonts()) {
        const auto name = std::string(record.id);
        const bool mono = record.family == "JetBrains Mono";
        TextStyle style;
        style.font = FontId{static_cast<std::uint32_t>(record.font)};
        style.size = 14;
        for (const char* text : {"Kumihimo UI / GPU 16.67 ms", "AVATAR To WAVE", "Settings and preferences",
                                 "0123456789 frame 1024 x 768"}) {
            const auto a = advanced.shape(text, style), b = builtin.shape(text, style);
            check(a && b && a.diagnostics.empty() && b.diagnostics.empty(), name + " shaping failed: " + text);
            const auto &m = a.value->metrics, &n = b.value->metrics;
            check(near(m.size.height, n.size.height) && near(m.baseline, n.baseline) &&
                      near(m.line_height, n.line_height) && m.lines == n.lines,
                  name + " line metrics differ: " + text);
            check(mono ? near(m.size.width, n.size.width)
                       : std::abs(m.size.width - n.size.width) <= 0.01f * m.size.width,
                  name + " width differs: " + text);
            check(a.value->glyphs.size() == b.value->glyphs.size(), name + " glyph counts differ: " + text);
            for (std::size_t i = 0; i < a.value->glyphs.size(); ++i) {
                const auto &x = a.value->glyphs[i], &y = b.value->glyphs[i];
                check(x.id == y.id && x.cluster == y.cluster && near(x.position.y, y.position.y) &&
                          (!mono || near(x.position.x, y.position.x)),
                      name + " glyph " + std::to_string(i) + " differs: " + text);
            }
        }
        // Declared difference: HarfBuzz applies the contextual colon between digits.
        const auto a = advanced.shape("16:67", style), b = builtin.shape("16:67", style);
        check(a.value->glyphs[2].id != b.value->glyphs[2].id && a.value->glyphs[1].id == b.value->glyphs[1].id,
              name + " contextual difference changed");
        rasters(advanced, builtin, style, "Kumihimo AVATAR gjq 16.67 ms");
    }

    // One alias registration selects the same faces on both backends: the nearest declared
    // weight, the Japanese family for clusters the first cannot map, .notdef of the last face.
    using kumihimo::default_fonts::DefaultFont;
    const FontId regular{static_cast<std::uint32_t>(DefaultFont::jetbrains_mono_regular)},
        bold{static_cast<std::uint32_t>(DefaultFont::jetbrains_mono_bold)}, japanese{10}, mono{20};
    const auto jp = font_bytes("NotoSansJP-Regular.otf");
    const auto register_alias = [&](auto& shaper) {
        check(shaper.set_face(japanese, jp).empty() &&
                  shaper.set_family("JetBrains Mono", {{regular, 400}, {bold, 700}}).empty() &&
                  shaper.set_family("Japanese", {{japanese, 400}}).empty() &&
                  shaper.set_alias(mono, "font.mono", {"JetBrains Mono", "Japanese"}).empty() &&
                  shaper.find_alias("font.mono") == mono,
              "Alias registration rejected");
    };
    register_alias(advanced);
    register_alias(builtin);
    for (const int weight : {100, 400, 550, 551, 700, 900}) {
        TextStyle style;
        style.font = mono;
        style.size = 13;
        style.weight = static_cast<std::uint16_t>(weight);
        const auto a = advanced.shape("GPU 16.67 ms \xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e \xf4\x8f\xbf\xbf", style),
                   b = builtin.shape("GPU 16.67 ms \xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e \xf4\x8f\xbf\xbf", style);
        const auto name = "weight " + std::to_string(weight);
        check(a && b && a.diagnostics.size() == 1 && b.diagnostics.size() == 1 &&
                  a.diagnostics[0].code == "missing_glyph" && b.diagnostics[0].code == "missing_glyph",
              name + ": alias shaping or its missing-glyph warning differs");
        check(a.value->font == mono && b.value->font == mono && same_metrics(a.value->metrics, b.value->metrics),
              name + ": alias metrics differ");
        check(a.value->glyphs.size() == b.value->glyphs.size(), name + ": alias glyph counts differ");
        const auto primary = weight <= 550 ? regular : bold;
        for (std::size_t i = 0; i < a.value->glyphs.size(); ++i) {
            const auto &x = a.value->glyphs[i], &y = b.value->glyphs[i];
            check(x.id == y.id && x.cluster == y.cluster && x.font == y.font && near(x.position.x, y.position.x),
                  name + ": alias glyph " + std::to_string(i) + " differs");
        }
        check(a.value->glyphs.front().font == primary && a.value->glyphs[13].font == japanese &&
                  a.value->glyphs.back().font == japanese && a.value->glyphs.back().id == 0,
              name + ": alias selected other faces");
    }
}

// register_default_fonts and the Japanese pack through FontRegistrar give both backends the same roles, which select
// the same faces with the same line metrics for mixed Latin and Japanese text; Inter widths differ only by the pair
// kerning stb_truetype misses.
void role_parity() {
    FontShaper advanced;
    BuiltinFontShaper builtin;
    const auto a_roles = kumihimo::default_fonts::register_default_fonts(advanced);
    const auto b_roles = kumihimo::default_fonts::register_default_fonts(builtin);
    check(a_roles && b_roles && *a_roles.value == *b_roles.value, "Both backends must register the same roles");
    const auto pack = [](const char* name) {
        std::ifstream file(std::filesystem::path(KUMIHIMO_PACK_DIR) / name, std::ios::binary | std::ios::ate);
        check(bool(file), "Cannot read a Japanese pack file");
        std::vector<std::byte> bytes(static_cast<std::size_t>(file.tellg()));
        file.seekg(0);
        file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return bytes;
    };
    const auto regular = pack("NotoSansJP-Regular.otf"), bold = pack("NotoSansJP-Bold.otf");
    check(kumihimo::default_fonts::register_japanese_fonts(advanced, {regular, bold}).empty() &&
              kumihimo::default_fonts::register_japanese_fonts(builtin, {regular, bold}).empty(),
          "Both backends must take the Japanese pack");
    for (const auto role : all_font_roles) {
        const auto& value = (*a_roles.value)[role];
        if (!value) continue;
        const TextStyle style{value->font, value->size, {}, value->weight};
        const auto name = std::string(to_string(role));
        const char* text =
            "Kumihimo UI / GPU 16.67 ms \xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e\xe3\x81\xae\xe8\xa8\xad\xe5\xae\x9a";
        const auto a = advanced.shape(text, style), b = builtin.shape(text, style);
        check(a && b && a.diagnostics.empty() && b.diagnostics.empty(), name + ": role shaping failed");
        const auto &m = a.value->metrics, &n = b.value->metrics;
        check(near(m.size.height, n.size.height) && near(m.baseline, n.baseline) && near(m.line_height, n.line_height),
              name + ": role line metrics differ");
        check(std::abs(m.size.width - n.size.width) <= 0.01f * m.size.width, name + ": role width differs");
        check(a.value->glyphs.size() == b.value->glyphs.size(), name + ": role glyph counts differ");
        for (std::size_t i = 0; i < a.value->glyphs.size(); ++i)
            check(a.value->glyphs[i].id == b.value->glyphs[i].id && a.value->glyphs[i].font == b.value->glyphs[i].font,
                  name + ": role glyph " + std::to_string(i) + " differs");
    }
}
#endif
} // namespace
int main() {
    try {
        FontShaper advanced;
        BuiltinFontShaper builtin;
        register_faces(advanced);
        register_faces(builtin);
        shaping(advanced, builtin);
        rasters(advanced, builtin);
#ifdef KUMIHIMO_HAS_DEFAULT_FONTS
        default_font_parity();
        role_parity();
#endif
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
