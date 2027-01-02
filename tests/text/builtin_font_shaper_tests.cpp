#include <kumihimo/fonts_builtin/builtin_font_shaper.hpp>
#include <kumihimo/layout/layout_box.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/paint.hpp>
#include "../check.hpp"
#include "font_family_checks.hpp"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

// Expected glyphs and positions are HarfBuzz 10.2.0's for the same fixture faces;
// font_backend_parity compares the two backends directly where both are built.
using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;
namespace {
std::vector<std::byte> font_bytes(const char* name) {
    std::ifstream file(std::filesystem::path(KUMIHIMO_FONT_DIR) / name, std::ios::binary | std::ios::ate);
    check(bool(file), "Cannot read fixture font");
    std::vector<std::byte> bytes(static_cast<std::size_t>(file.tellg()));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return bytes;
}
bool near(float a, float b) { return std::abs(a - b) < 1e-3f; }
bool warns(const std::vector<Diagnostic>& diagnostics, std::string_view code) {
    for (const auto& diagnostic : diagnostics)
        if (diagnostic.code == code && diagnostic.severity == Severity::warning) return true;
    return false;
}
const auto latin = font_bytes("NotoSans-Regular.ttf");
const auto japanese = font_bytes("NotoSansJP-Regular.otf");
TextStyle style20() {
    TextStyle style;
    style.size = 20;
    return style;
}

void admission() {
    BuiltinFontShaper shaper;
    check(has(shaper.set_face({0}, {}), "invalid_font", "/font"), "Empty data accepted");
    check(has(shaper.set_face({0}, std::vector<std::byte>(5)), "invalid_font", "/font"), "Short data accepted");
    check(has(shaper.set_face({0}, std::vector<std::byte>(64)), "invalid_font", "/font"), "Zero data accepted");
    auto directory = std::vector<std::byte>(64);
    directory[1] = std::byte{1};                   // TrueType version 0x00010000
    directory[4] = directory[5] = std::byte{0xff}; // 65535 tables
    check(has(shaper.set_face({0}, directory), "invalid_font", "/font"), "Oversized table directory accepted");
    check(has(shaper.set_face({0}, {latin.begin(), latin.begin() + 2048}), "invalid_font", "/font"),
          "Truncated tables accepted");
    check(has(shaper.set_face({0}, latin, 1), "invalid_font", "/font"), "Face index beyond a single font accepted");
    check(!shaper.has_face({0}) && shaper.face_revision({0}) == 0, "Rejected data registered a face");
    check(shaper.set_face({0}, latin).empty() && shaper.has_face({0}), "Noto Sans rejected");
    const auto revision = shaper.face_revision({0});
    check(revision != 0, "Registered face has no revision");
    check(!shaper.set_face({0}, std::vector<std::byte>(16)).empty() && shaper.face_revision({0}) == revision,
          "Rejected replacement changed the face");
    check(shaper.set_face({0}, latin).empty() && shaper.face_revision({0}) > revision, "Replacement kept the revision");
    check(shaper.set_face({1}, japanese).empty(), "CFF face rejected");
    check(has(shaper.set_fallback({2}, {{0}}), "unknown_font", "/font"), "Fallback for unknown face accepted");
    check(has(shaper.set_fallback({0}, {{0}}), "duplicate_font", "/fallback/0"), "Self fallback accepted");
    check(has(shaper.set_fallback({0}, {{1}, {1}}), "duplicate_font", "/fallback/1"), "Duplicate fallback accepted");
    check(has(shaper.set_fallback({0}, {{3}}), "unknown_font", "/fallback/0"), "Unknown fallback accepted");
}

void shaping() {
    BuiltinFontShaper shaper;
    check(shaper.set_face({0}, latin).empty() && shaper.set_face({1}, japanese).empty(), "Fixture faces rejected");
    const auto style = style20();
    const auto hello = shaper.shape("Hello", style);
    check(hello && hello.diagnostics.empty(), "Latin shaping failed");
    const std::uint32_t ids[] = {43, 72, 79, 79, 82};
    const float xs[] = {0, 14.82f, 26.1f, 31.26f, 36.42f};
    check(hello.value->glyphs.size() == 5, "Latin glyph count");
    for (std::size_t i = 0; i < 5; ++i) {
        const auto& glyph = hello.value->glyphs[i];
        check(glyph.id == ids[i] && glyph.cluster == i && near(glyph.position.x, xs[i]) &&
                  near(glyph.position.y, 21.38f) && glyph.font == FontId{0},
              "Latin glyph " + std::to_string(i));
    }
    const auto& metrics = hello.value->metrics;
    check(near(metrics.size.width, 48.52f) && near(metrics.size.height, 27.24f) && near(metrics.baseline, 21.38f) &&
              near(metrics.line_height, 27.24f) && metrics.lines == 1,
          "Latin metrics");
    const auto measured = shaper.measure("Hello", style);
    check(measured && *measured.value == metrics, "measure disagrees with shape");

    // Pair kerning pulls V toward A.
    const auto kerned = shaper.shape("AV", style), a = shaper.shape("A", style);
    check(near(kerned.value->glyphs[1].position.x, 11.98f) &&
              kerned.value->glyphs[1].position.x < a.value->metrics.size.width,
          "Kerning not applied");

    // Without a fallback, Japanese scalars are missing and use .notdef.
    const auto missing = shaper.shape("A\xe6\x97\xa5", style);
    check(missing && warns(missing.diagnostics, "missing_glyph") && missing.value->glyphs[1].id == 0 &&
              missing.value->glyphs[1].cluster == 1,
          "Missing glyph not reported");
    check(shaper.set_fallback({0}, {{1}}).empty(), "Fallback rejected");
    const auto mixed = shaper.shape("Start \xe3\x82\xb9\xe3\x82\xbf\xe3\x83\xbc\xe3\x83\x88", style, {70.1f});
    check(mixed && mixed.diagnostics.empty() && mixed.value->metrics.lines == 2 &&
              near(mixed.value->metrics.size.width, 70.1f),
          "Mixed wrapping");
    const std::string label = "Session wins  12      Best  03:05";
    const auto natural = shaper.shape(label, style);
    const float width = natural.value->metrics.size.width;
    check(shaper.shape(label, style, {std::nextafter(width, 0.0f)}).value == natural.value,
          "A width short by rounding alone wrapped");
    check(shaper.shape(label, style, {width - .1f}).value->metrics.lines == 2, "A narrower width did not wrap");
    // Lines break by the Unicode rules: after a slash, inside no number, and in an emergency inside no cluster.
    const auto rows = [&](std::string_view text, float width) {
        const auto shaped = shaper.shape(text, style, {width});
        check(bool(shaped), "Wrapped text rejected");
        std::vector<std::uint32_t> starts;
        float y = -1;
        for (const auto& glyph : shaped.value->glyphs)
            if (glyph.position.y > y) {
                starts.push_back(glyph.cluster);
                y = glyph.position.y;
            }
        return starts;
    };
    using Starts = std::vector<std::uint32_t>;
    check(rows("ab/cd", 35) == Starts{0, 3} && rows("a 1.5", 35) == Starts{0, 2}, "Unicode line breaks");
    check(rows("e\xcc\x81\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa7z", 0) == Starts{0, 3, 14},
          "A line divided a grapheme cluster");
    const auto& glyphs = mixed.value->glyphs;
    check(glyphs.size() == 10 && glyphs[6].font == FontId{1} && glyphs[6].id == 1322 &&
              near(glyphs[6].position.x, 50.1f) && glyphs[7].cluster == 9 && near(glyphs[7].position.x, 0) &&
              near(glyphs[7].position.y, 48.62f),
          "Fallback glyphs or Japanese break");

    // A combining mark joins its base's cluster at the base's advance; ignorables draw nothing.
    const auto mark = shaper.shape("a\xcc\x81", style);
    check(mark && mark.value->glyphs.size() == 2 && mark.value->glyphs[1].cluster == 0 &&
              near(mark.value->glyphs[1].position.x, 11.22f) && near(mark.value->metrics.size.width, 11.22f),
          "Combining mark");
    const auto joined = shaper.shape("a\xe2\x80\x8b"
                                     "b",
                                     style),
               plain = shaper.shape("ab", style);
    check(joined && joined.diagnostics.empty() && joined.value->glyphs.size() == 3 && joined.value->glyphs[1].id == 3 &&
              joined.value->glyphs[1].cluster == 1 &&
              near(joined.value->metrics.size.width, plain.value->metrics.size.width),
          "Default-ignorable scalar");

    // Explicit lines, an empty line and an explicit line height.
    auto spaced = style;
    spaced.line_height = 30.0f;
    const auto lines = shaper.shape("A\n\nB", spaced);
    check(lines && lines.value->metrics.lines == 3 && near(lines.value->metrics.size.height, 90) &&
              near(lines.value->glyphs[1].position.y, lines.value->glyphs[0].position.y + 60) &&
              lines.value->glyphs[1].cluster == 3,
          "Explicit lines");

    auto unknown = style;
    unknown.font = {9};
    check(has(shaper.shape("A", unknown).diagnostics, "unknown_font", "/style/font"), "Unknown font shaped");
    check(has(shaper.shape("\xff", style).diagnostics, "invalid_utf8", "/text"), "Invalid UTF-8 shaped");
}

void rasterization() {
    BuiltinFontShaper shaper;
    check(shaper.set_face({0}, latin).empty() && shaper.set_face({1}, japanese).empty(), "Fixture faces rejected");
    const auto h = shaper.rasterize({{0}, 43, 16 * 64});
    check(h && h.value->width == 10 && h.value->height == 12 && h.value->left == 1 && h.value->top == 12 &&
              h.value->coverage.size() == 120 && validate(*h.value).empty(),
          "Latin raster box");
    // H's stems are solid, its counters empty and its crossbar partly covered.
    const auto at = [&](std::uint32_t x, std::uint32_t y) { return h.value->coverage[y * 10 + x]; };
    check(at(1, 2) >= 250 && at(8, 2) >= 250 && at(4, 2) == 0 && at(4, 9) == 0 && at(4, 5) > 100,
          "Latin raster coverage");
    const auto space = shaper.rasterize({{0}, 3, 16 * 64});
    check(space && space.value->width == 0 && space.value->coverage.empty(), "Space has ink");
    const auto kanji = shaper.rasterize({{1}, 6369, 24 * 64});
    check(kanji && kanji.value->width > 10 && kanji.value->height > 10, "CFF raster");
    check(has(shaper.rasterize({{0}, 1u << 20, 16 * 64}).diagnostics, "invalid_glyph", "/glyph"), "Invalid glyph");
    check(has(shaper.rasterize({{5}, 43, 16 * 64}).diagnostics, "unknown_font", "/font"), "Unknown raster font");
    check(!shaper.rasterize({{0}, 43, 0}), "Invalid raster size accepted");
}

// Text draws through the ordinary layout, paint and CPU renderer with no other library.
void drawing() {
    BuiltinFontShaper shaper;
    check(shaper.set_face({0}, latin).empty(), "Fixture face rejected");
    UiDocument document;
    document.root.kind = NodeKind::text;
    document.root.properties.emplace("text", std::string("Kumihimo"));
    const auto tree = UiTree::create(document);
    check(bool(tree), "Text tree failed");
    ResolvedStyle style;
    style.text.size = 20;
    style.color = {1, 1, 1, 1};
    const std::vector<ResolvedStyle> styles{style};
    const auto layout = compute_layout({tree.value->get(), styles, {120, 40}, &shaper});
    check(bool(layout), "Layout failed");
    const auto paint = build_paint_list({tree.value->get(), styles, &*layout.value, &shaper});
    check(bool(paint), "Paint failed");
    GlyphCache cache(shaper);
    CpuFrameCapture cpu(&cache);
    const auto extent = *capture_extent({120, 40}, 1.5f).value;
    const auto image = cpu.capture({0, {120, 40}, 1.5f, extent, &*paint.value});
    check(bool(image), "CPU capture failed");
    std::size_t inked = 0;
    for (std::size_t i = 0; i < image.value->pixels.size(); i += 4) inked += image.value->pixels[i] > 128;
    check(inked > 200, "Builtin text drew no glyphs");
}
} // namespace

int main() {
    try {
        check(BuiltinFontShaper::backend() == kumihimo::FontBackend{"stb_truetype", "1.28"},
              "The backend names the vendored library and its version");
        admission();
        shaping();
        kumihimo::test::family_alias_selection<BuiltinFontShaper>(font_bytes);
        rasterization();
        drawing();
        std::cout << "Builtin font shaper checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
