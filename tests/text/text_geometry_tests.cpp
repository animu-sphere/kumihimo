#include <kumihimo/fonts/font_shaper.hpp>
#include <kumihimo/fonts_builtin/builtin_font_shaper.hpp>
#include <kumihimo/text/text_boundary.hpp>
#include <kumihimo/text/text_caret.hpp>
#include <kumihimo/text/text_overflow.hpp>
#include "../check.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

// Real fonts on both shapers: measured widths, drawn glyphs, caret stops, hit testing and selection describe
// the same places for combining marks, ligatures and mixed Latin and Japanese text.
using namespace kumihimo;
using kumihimo::test::check;
namespace {
constexpr FontId noto{0}, japanese{1}, inter{2}, mono{3};

std::vector<std::byte> font_bytes(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    check(bool(file), "Cannot read " + path.string());
    std::vector<std::byte> bytes(static_cast<std::size_t>(file.tellg()));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return bytes;
}
// Each Latin face falls back to the Japanese one, which falls back to Noto Sans and then Inter.
void register_faces(FontRegistrar& shaper) {
    const std::filesystem::path fixtures = KUMIHIMO_FONT_DIR, bundled = KUMIHIMO_BUNDLED_FONT_DIR;
    check(shaper.set_face(noto, font_bytes(fixtures / "NotoSans-Regular.ttf"), 0).empty() &&
              shaper.set_face(japanese, font_bytes(fixtures / "NotoSansJP-Regular.otf"), 0).empty() &&
              shaper.set_face(inter, font_bytes(bundled / "inter/Inter-Regular.ttf"), 0).empty() &&
              shaper.set_face(mono, font_bytes(bundled / "jetbrains-mono/JetBrainsMono-Regular.ttf"), 0).empty() &&
              shaper.set_fallback(noto, {japanese}).empty() && shaper.set_fallback(inter, {japanese}).empty() &&
              shaper.set_fallback(mono, {japanese}).empty() && shaper.set_fallback(japanese, {noto, inter}).empty(),
          "Faces rejected");
}
TextStyle style_of(FontId font) {
    TextStyle style;
    style.font = font;
    style.size = 100;
    return style;
}
bool near(float a, float b, float tolerance = 0.05f) { return std::abs(a - b) <= tolerance; }

GlyphRun shaped(TextShaper& shaper, std::string_view text, FontId font) {
    auto result = shaper.shape(text, style_of(font));
    check(bool(result), "Shaping failed: " + std::string(text));
    return std::move(*result.value);
}
TextCaretLayout carets(TextShaper& shaper, std::string_view text, const TextStyle& style,
                       const TextConstraints& width = {}) {
    auto result = layout_text_carets(shaper, text, style, width);
    check(bool(result), "Caret layout failed: " + std::string(text));
    return std::move(*result.value);
}
TextCaretLayout carets(TextShaper& shaper, std::string_view text, FontId font, const TextConstraints& width = {}) {
    return carets(shaper, text, style_of(font), width);
}
void check_stops(const TextCaretLayout& layout, const std::vector<TextCaretStop>& expected, const std::string& name) {
    const auto& stops = layout.lines.at(0).stops;
    check(layout.lines.size() == 1 && stops.size() == expected.size(), name + ": stop count differs");
    for (std::size_t i = 0; i < stops.size(); ++i)
        check(stops[i].offset == expected[i].offset && near(stops[i].x, expected[i].x),
              name + ": stop " + std::to_string(i) + " is at " + std::to_string(stops[i].x));
}

// What every text has to satisfy on every face, whole and wrapped.
void agreement(TextShaper& shaper, const std::string& backend, float spacing) {
    const std::string texts[] = {
        "office affine ->=> fi",
        "q\xcc\x83 x\xcc\xa3y l\xcc\x83l W\xcd\x9c e\xcc\x81\xcc\xa3",
        "か\xe3\x82\x99か\xe3\x82\x9a あ\xe3\x82\x99い q\xe3\x82\x99",
        "assets/官房\xcc\x81/葛\xf3\xa0\x84\x80 office.txt\nfi か\xe3\x82\x99 fl",
        "👩\xe2\x80\x8d👧 日本語 UI 16.67 ms",
    };
    for (const auto font : {noto, japanese, inter, mono})
        for (const auto& text : texts)
            for (const std::optional<float> width :
                 {std::optional<float>{}, std::optional<float>{260.f}, std::optional<float>{0.f}}) {
                const auto name = backend + " font " + std::to_string(font.value) + " width " +
                                  std::to_string(width.value_or(-1)) + " spacing " + std::to_string(spacing) + ": " +
                                  text;
                auto style = style_of(font);
                style.letter_spacing = spacing;
                const auto run = shaper.shape(text, style, {width});
                const auto measured = shaper.measure(text, style, {width});
                const auto layout = carets(shaper, text, style, {width});
                check(run && measured && run.value->metrics == *measured.value, name + ": measurement differs");
                check(layout.lines.size() == run.value->metrics.lines, name + ": rows differ");
                float widest = 0;
                std::vector<std::size_t> offsets;
                for (std::size_t i = 0; i < layout.lines.size(); ++i) {
                    const auto& line = layout.lines[i];
                    widest = std::max(widest, line.right);
                    for (std::size_t s = 0; s < line.stops.size(); ++s) {
                        const auto& stop = line.stops[s];
                        offsets.push_back(stop.offset);
                        check(layout.caret(stop.offset) == Rect{{stop.x, line.top}, {1, layout.line_height}},
                              name + ": the caret left its stop");
                        check(!s || stop.x >= line.stops[s - 1].x, name + ": stops run backwards");
                        // Hit testing returns to the stop, unless an earlier one shares its place.
                        if (!s || stop.x > line.stops[s - 1].x)
                            check(layout.offset_at(i, stop.x) == stop.offset, name + ": hit testing missed a stop");
                        // The selection of one character spans from its stop to the next one's.
                        const auto next = s + 1 < line.stops.size() ? line.stops[s + 1].offset : line.end;
                        const auto right = s + 1 < line.stops.size() ? line.stops[s + 1].x : line.right;
                        const auto selected = layout.range(stop.offset, next);
                        if (next > stop.offset && right > stop.x)
                            check(selected ==
                                      std::vector<Rect>{{{stop.x, line.top}, {right - stop.x, layout.line_height}}},
                                  name + ": a selected character differs");
                    }
                }
                check(near(widest, run.value->metrics.size.width), name + ": rows are not as wide as measured");
                // One stop for each grapheme cluster, and one at the end.
                std::vector<std::size_t> expected;
                for (std::size_t at = 0; at < text.size(); at = text_grapheme_right(text, at)) expected.push_back(at);
                expected.push_back(text.size());
                check(offsets == expected, name + ": stops are not the grapheme clusters");
                // Drawn glyphs: one face in a cluster, and its first glyph where the caret stands.
                const auto& glyphs = run.value->glyphs;
                for (std::size_t i = 0; i < glyphs.size(); ++i) {
                    const auto cluster = glyphs[i].cluster;
                    check(text_grapheme_boundary(text, cluster), name + ": a shaped cluster divides a character");
                    if (i && glyphs[i - 1].cluster == cluster)
                        check(glyphs[i].font == glyphs[i - 1].font, name + ": a character mixes faces");
                    else
                        check(near(glyphs[i].position.x, layout.caret(cluster).origin.x),
                              name + ": a character is drawn beside its caret");
                }
            }
}

void ligatures(FontShaper& advanced, BuiltinFontShaper& builtin) {
    // One glyph for three letters: the caret still stops between them.
    check(shaped(advanced, "office", noto).glyphs.size() == 4, "Noto Sans no longer joins ffi");
    check_stops(carets(advanced, "office", noto),
                {{0, 0}, {1, 60.5f}, {2, 92.03f}, {3, 123.57f}, {4, 155.1f}, {5, 203.1f}, {6, 259.5f}}, "office");
    const auto arrow = carets(advanced, "a->b", inter);
    check(shaped(advanced, "a->b", inter).glyphs.size() == 3, "Inter no longer joins ->");
    const auto& stops = arrow.lines[0].stops;
    check(stops.size() == 5 && near(stops[2].x, (stops[1].x + stops[3].x) / 2), "-> is not halved");
    // The builtin shaper draws the letters apart, at the same width.
    check(shaped(builtin, "office", noto).glyphs.size() == 6 &&
              near(carets(builtin, "office", noto).lines[0].right, 259.5f),
          "Builtin letters of a ligature differ");
    // A ligature that ends a wrapped row is divided too.
    const auto wrapped = carets(advanced, "ffi ffi", noto, {130.f});
    check(wrapped.lines.size() == 2 && wrapped.lines[1].stops.size() == 4 && wrapped.offset_at(1, 35) == 5 &&
              wrapped.lines[0].stops.size() == 4,
          "Wrapped ligature stops differ");
}

void marks(FontShaper& advanced, BuiltinFontShaper& builtin) {
    // A mark wider than its letter reaches left of it; the caret stays at the letter.
    const auto wide = shaped(advanced, "al\xcc\x83", inter);
    check(wide.glyphs.size() == 3 && wide.glyphs[2].position.x < wide.glyphs[1].position.x,
          "Inter's tilde no longer reaches left of l");
    check(near(carets(advanced, "al\xcc\x83", inter).caret(1).origin.x, wide.glyphs[1].position.x),
          "A mark moved the caret");
    // Inter gives its dot below an advance. The builtin shaper centers it over the letter, as Inter's anchors do.
    const auto a = shaped(advanced, "x\xcc\xa3y", inter), b = shaped(builtin, "x\xcc\xa3y", inter);
    check(a.glyphs.size() == 3 && b.glyphs.size() == 3 && near(a.metrics.size.width, b.metrics.size.width, 1) &&
              near(a.glyphs[1].position.x, b.glyphs[1].position.x, 1),
          "A mark with an advance widens the builtin text");
}

// Cut texts keep to their room, whole characters and their source offsets on real fonts too.
void ellipses(TextShaper& shaper, const std::string& backend) {
    for (const auto font : {noto, japanese, inter, mono})
        for (const std::string text :
             {"office/affine/waffle", "e\xcc\x81q\xcc\x83x\xcc\xa3 caf", "assets/屋上カメラ/か\xe3\x82\x99 office.txt"})
            for (float width = 0; width < 1400; width += 37) {
                const auto name = backend + " font " + std::to_string(font.value) + " cut at " + std::to_string(width);
                const auto style = style_of(font);
                const auto run = shape_text(shaper, text, style, {width}, TextOverflow::ellipsis);
                const auto measured = measure_text(shaper, text, style, {width}, TextOverflow::ellipsis);
                const auto whole = shaped(shaper, text, font);
                const float mark = shaper.measure("…", style).value->size.width;
                check(run && measured && run.value->metrics == *measured.value && run.value->metrics.lines == 1,
                      name + ": measurement differs");
                if (!exceeds(whole.metrics.size.width, width)) {
                    check(*run.value == whole, name + ": a text that fits changed");
                    continue;
                }
                const auto& last = run.value->glyphs.back();
                check(near(run.value->metrics.size.width, std::max(width, mark)) &&
                          !exceeds(last.position.x + mark, std::max(width, mark)),
                      name + ": the ellipsis leaves its room");
                // The ellipsis comes as soon as the next character has no room beside it.
                const auto stops = carets(shaper, text, font).lines[0].stops;
                const auto hidden = std::ranges::find(stops, std::size_t(last.cluster), &TextCaretStop::offset);
                check(hidden != stops.end() && hidden + 1 != stops.end(), name + ": a cut divides a character");
                check(text[last.cluster] == ' ' || (hidden + 1)->x + mark > width - 8, name + ": the cut is too early");
            }
}

// Spacing moves every character by the same step, draws the letters of a ligature apart and keeps marks in place.
void letter_spacing(TextShaper& shaper, const std::string& backend) {
    for (const auto font : {noto, japanese, inter, mono})
        for (const std::string text : {"office", "a->b", "xe\xcc\x81q\xcc\x83x\xcc\xa3", "AV 日本語 か\xe3\x82\x99x"}) {
            const auto name = backend + " font " + std::to_string(font.value) + " spaced: " + text;
            // A spacing too small to see still draws the letters apart, so only the step differs.
            auto tight = style_of(font), wide = tight;
            tight.letter_spacing = 1e-6f;
            wide.letter_spacing = 10;
            const auto a = carets(shaper, text, tight), b = carets(shaper, text, wide);
            const auto &from = a.lines[0].stops, &to = b.lines[0].stops;
            check(from.size() == to.size(), name + ": stops differ");
            for (std::size_t i = 0; i < from.size(); ++i)
                check(near(to[i].x, from[i].x + 10.f * static_cast<float>(i)),
                      name + ": stop " + std::to_string(i) + " is at " + std::to_string(to[i].x));
            const auto before = *shaper.shape(text, tight).value, after = *shaper.shape(text, wide).value;
            check(before.glyphs.size() == after.glyphs.size(), name + ": glyphs differ");
            for (std::size_t i = 0; i < after.glyphs.size(); ++i) {
                const auto& glyph = after.glyphs[i];
                const auto moved = b.caret(glyph.cluster).origin.x - a.caret(glyph.cluster).origin.x;
                check(glyph.id == before.glyphs[i].id && near(glyph.position.x - before.glyphs[i].position.x, moved),
                      name + ": a glyph left its character");
            }
            const auto cut = shape_text(shaper, text, wide, {200.f}, TextOverflow::ellipsis);
            check(cut && !exceeds(cut.value->metrics.size.width, 200), name + ": the ellipsis ignores the spacing");
        }
    auto style = style_of(noto);
    style.letter_spacing = 10;
    check(shaper.shape("office", style).value->glyphs.size() == 6, backend + ": spaced letters still join");
    style.letter_spacing = -500;
    check(near(shaper.measure("office", style).value->size.width, 0), backend + ": the pen runs backwards");
}

struct Drawn {
    std::uint32_t font, cluster;
    bool missing;
    bool operator==(const Drawn&) const = default;
};
std::vector<Drawn> drawn(TextShaper& shaper, std::string_view text, FontId font) {
    std::vector<Drawn> result;
    for (const auto& glyph : shaped(shaper, text, font).glyphs)
        result.push_back({glyph.font.value, glyph.cluster, glyph.id == 0});
    return result;
}
void fallback(TextShaper& shaper, const std::string& backend) {
    using Glyphs = std::vector<Drawn>;
    // Noto Sans JP has q and not the tilde: Noto Sans draws both, and JP the next letter.
    check(drawn(shaper, "q\xcc\x83x", japanese) == Glyphs{{0, 0, false}, {0, 0, false}, {1, 3, false}},
          backend + ": a fallback divided a letter from its mark");
    // JetBrains Mono has q and not the voiced mark.
    check(drawn(shaper, "q\xe3\x82\x99q", mono) == Glyphs{{1, 0, false}, {1, 0, false}, {3, 4, false}},
          backend + ": a fallback divided a letter from a kana mark");
    // Neither face has the double breve: the letter stays in the face that has it, beside one missing mark.
    check(drawn(shaper,
                "aW\xcd\x9c"
                "a",
                mono) == Glyphs{{3, 0, false}, {3, 1, false}, {3, 1, true}, {3, 4, false}},
          backend + ": a missing mark took its letter to another face");
    const auto warning = shaper.shape("W\xcd\x9c", style_of(mono)).diagnostics;
    check(warning.size() == 1 && warning[0].code == "missing_glyph" && warning[0].message.find("1 glyph") == 0,
          backend + ": the missing mark is not reported once");
    // Variation selectors draw nothing and need no glyph.
    const auto plain = shaper.shape("a", style_of(mono)), selected = shaper.shape("a\xef\xb8\x8f", style_of(mono));
    check(selected && selected.diagnostics.empty() && selected.value->metrics == plain.value->metrics &&
              selected.value->glyphs[0] == plain.value->glyphs[0],
          backend + ": a variation selector shows");
}
} // namespace

int main() {
    try {
        FontShaper advanced;
        BuiltinFontShaper builtin;
        register_faces(advanced);
        register_faces(builtin);
        ligatures(advanced, builtin);
        marks(advanced, builtin);
        fallback(advanced, "Advanced");
        fallback(builtin, "Builtin");
        ellipses(advanced, "Advanced");
        ellipses(builtin, "Builtin");
        letter_spacing(advanced, "Advanced");
        letter_spacing(builtin, "Builtin");
        for (const float spacing : {0.f, 7.5f, -4.f}) {
            agreement(advanced, "Advanced", spacing);
            agreement(builtin, "Builtin", spacing);
        }
        std::cout << "Mark, ligature, fallback, letter spacing and caret geometry checks passed on both shapers.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
