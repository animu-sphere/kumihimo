#pragma once

// The family and logical-alias contract of docs/architecture/text.md, checked the same way
// on every text service that offers it: the HarfBuzz font shaper and the builtin one.
// Fixture faces: FontId 0 Noto Sans, FontId 1 Noto Sans JP.

#include <kumihimo/text/glyph_cache.hpp>
#include <kumihimo/text/text.hpp>
#include "../check.hpp"
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kumihimo::test {
namespace family_checks {

constexpr FontId latin{0};
constexpr FontId japanese{1};

inline bool near(float actual, float expected) { return std::fabs(actual - expected) <= 1e-4f; }

template<class Shaper>
GlyphRun shaped(Shaper& shaper, std::string_view text, const TextStyle& style, std::size_t warnings = 0) {
    auto run = shaper.shape(text, style);
    check(run && run.diagnostics.size() == warnings, "Valid text rejected or warned: " + std::string(text));
    const auto repeated = shaper.shape(text, style);
    check(repeated && *repeated.value == *run.value, "Repeated shaping differs");
    const auto measured = shaper.measure(text, style);
    check(measured && *measured.value == run.value->metrics && measured.diagnostics == run.diagnostics,
          "Measurement and shaping disagree");
    return std::move(*run.value);
}

inline bool fonts_are(const GlyphRun& run, std::size_t count, FontId first, FontId rest) {
    for (std::size_t i = 0; i < run.glyphs.size(); ++i)
        if (run.glyphs[i].font != (i < count ? first : rest)) return false;
    return true;
}

} // namespace family_checks

template<class Shaper> void family_alias_selection(std::vector<std::byte> (*read_font)(const char*)) {
    using namespace family_checks;
    Shaper shaper;
    check(shaper.set_face(latin, read_font("NotoSans-Regular.ttf")).empty() &&
              shaper.set_face(japanese, read_font("NotoSansJP-Regular.otf")).empty(),
          "Fixture faces rejected");
    constexpr FontId ui{20}, heading{21}, extra{3};
    check(shaper.set_face(extra, read_font("NotoSansJP-Regular.otf")).empty(), "Extra face rejected");
    // Deliberately assign different fixture faces to weights to make selection observable;
    // these host declarations do not claim that the Japanese fixture is a bold Latin face.
    check(shaper.set_family("Latin", {{japanese, 700}, {latin, 400}}).empty(), "Weighted family rejected");
    check(shaper.set_family("日本語", {{extra, 700}, {japanese, 400}}).empty(), "CJK family rejected");
    check(shaper.set_alias(ui, "ui-sans", {"Latin", "日本語"}).empty(), "Alias rejected");
    check(shaper.find_alias("ui-sans") == ui && !shaper.find_alias("UI-SANS") && !shaper.find_alias("absent"),
          "Logical names must resolve exactly without implicit defaults");
    check(!shaper.has_face(ui) && shaper.face_revision(ui) == 0, "Alias must not masquerade as a raster face");
    TextStyle style;
    style.font = ui;
    style.size = 20;
    auto expected_style = style;
    expected_style.font = latin;
    check(shaper.set_fallback(latin, {japanese}).empty(), "Reference fallback rejected");
    const auto expected = shaped<Shaper>(shaper, "Start スタート", expected_style);
    const auto regular = shaped<Shaper>(shaper, "Start スタート", style);
    auto compared = regular;
    compared.font = latin;
    check(compared == expected && regular.font == ui && fonts_are(regular, 6, latin, japanese),
          "Alias must preserve concrete-face glyphs, primary metrics and fallback geometry");
    const auto wrapped = shaper.shape("Start スタート", style, {70.1f});
    const auto measured = shaper.measure("Start スタート", style, {70.1f});
    check(wrapped && measured && *measured.value == wrapped.value->metrics && wrapped.value->metrics.lines == 2 &&
              fonts_are(*wrapped.value, 6, latin, japanese),
          "Alias wrapping must preserve measurement and fallback faces");

    for (const auto weight : {1, 400, 549, 550, 551, 700, 1000}) {
        style.weight = static_cast<std::uint16_t>(weight);
        const auto chosen = weight <= 550 ? latin : japanese;
        expected_style = style;
        expected_style.font = chosen;
        auto actual = shaped<Shaper>(shaper, "Hello", style);
        actual.font = chosen;
        check(actual == shaped<Shaper>(shaper, "Hello", expected_style),
              "Nearest declared weight or lower-weight tie differs");
    }
    style.weight = 700;
    const auto missing_weighted = shaper.shape("\xf4\x8f\xbf\xbf", style); // U+10FFFF is absent from both fixtures.
    check(missing_weighted && missing_weighted.value->glyphs.size() == 1 &&
              missing_weighted.value->glyphs.front().font == extra && missing_weighted.value->glyphs.front().id == 0 &&
              missing_weighted.diagnostics.size() == 1 &&
              missing_weighted.diagnostics.front().severity == Severity::warning,
          "Fallback families must select the requested weight and retain one missing-glyph warning");
    style.weight = 400;
    // The stack names the faces those runs tried: an alias by weight, a concrete face with its own fallback.
    const auto stack = [&](FontId font, std::uint16_t weight) {
        auto asked = style;
        asked.font = font;
        asked.weight = weight;
        return shaper.face_stack(asked);
    };
    using Faces = std::vector<FontId>;
    check(stack(ui, 400) == Faces{latin, japanese} && stack(ui, 700) == Faces{japanese, extra} &&
              stack(latin, 700) == Faces{latin, japanese} && stack(extra, 400) == Faces{extra},
          "The face stack must name the faces that shaping tries");
    const auto revision = shaper.face_revision(latin);
    // Every registration that is accepted may shape text differently, and no value comes back or is shared.
    auto shaping = shaper.shaping_revision();
    check(shaping && shaping != Shaper().shaping_revision(), "Two services share a shaping revision");
    const auto registered = [&] { return std::exchange(shaping, shaper.shaping_revision()) != shaping; };
    const auto preserved = [&] {
        check(shaped<Shaper>(shaper, "Start スタート", style) == regular, "Rejected update changed selection");
    };
    check(has(shaper.set_family("Latin", {}), "out_of_range", "/faces"), "Empty family accepted");
    check(has(shaper.set_family("Latin", {{latin, 400}, {japanese, 400}}), "duplicate_font_weight", "/faces/1/weight"),
          "Duplicate family weights accepted");
    check(has(shaper.set_family("Latin", {{{999}, 400}}), "unknown_font", "/faces/0/font"),
          "Unknown family face accepted");
    check(has(shaper.set_family("Latin", {{ui, 400}}), "unknown_font", "/faces/0/font"),
          "Recursive alias face accepted");
    check(has(shaper.set_family("Latin", {{latin, 0}}), "out_of_range", "/faces/0/weight") &&
              has(shaper.set_family("Latin", {{latin, 1001}}), "out_of_range", "/faces/0/weight"),
          "Invalid weights accepted");
    check(has(shaper.set_family("", {{latin, 400}}), "invalid_font_name", "/name") &&
              has(shaper.set_family(std::string(257, 'x'), {{latin, 400}}), "invalid_font_name", "/name") &&
              has(shaper.set_family(std::string("a\0b", 3), {{latin, 400}}), "invalid_font_name", "/name") &&
              has(shaper.set_family("\xff", {{latin, 400}}), "invalid_utf8", "/name"),
          "Invalid family names accepted");
    check(has(shaper.set_family("Latin", std::vector<FontFamilyFace>(65, {latin, 400})), "out_of_range", "/faces"),
          "Oversized family accepted");
    check(has(shaper.set_alias(ui, "ui-sans", {}), "out_of_range", "/families") &&
              has(shaper.set_alias(ui, "ui-sans", std::vector<std::string>(65, "Latin")), "out_of_range", "/families"),
          "Alias stack bounds ignored");
    check(has(shaper.set_alias(ui, "ui-sans", {"Latin", "missing"}), "unknown_font_family", "/families/1") &&
              has(shaper.set_alias(ui, "ui-sans", {"Latin", "Latin"}), "duplicate_font_family", "/families/1"),
          "Invalid family stack accepted");
    check(has(shaper.set_alias(ui, "ui-sans", {"\xff"}), "invalid_utf8", "/families/0") &&
              has(shaper.set_alias(heading, "bad\nname", {"Latin"}), "invalid_font_name", "/name"),
          "Invalid alias names accepted");
    check(has(shaper.set_alias(latin, "body", {"Latin"}), "font_id_conflict", "/font") &&
              has(shaper.set_alias(heading, "ui-sans", {"Latin"}), "font_alias_conflict", "/name") &&
              has(shaper.set_alias(ui, "body", {"Latin"}), "font_alias_conflict", "/name") &&
              has(shaper.set_face(ui, read_font("NotoSans-Regular.ttf")), "font_id_conflict", "/font"),
          "Identity conflict accepted");
    preserved();
    check(!registered(), "A rejected registration changed the shaping revision");
    check(shaper.face_revision(latin) == revision && shaper.find_alias("ui-sans") == ui && !shaper.find_alias("body"),
          "Selection registration must preserve face revisions and stable logical names");

    GlyphCache cache(shaper);
    const auto glyph = regular.glyphs.front();
    const auto bitmap = cache.get({glyph.font, glyph.id, 20 * 64});
    check(static_cast<bool>(bitmap), "Selected concrete face cannot rasterize");
    check(has(shaper.rasterize({ui, glyph.id, 20 * 64}).diagnostics, "unknown_font", "/font"),
          "Logical alias rasterized directly");
    // Explicit alias stacks do not borrow the fallback policy of a shared primary face.
    check(shaper.set_alias(heading, "heading", {"Latin"}).empty() && registered(), "Second alias rejected");
    auto heading_style = style;
    heading_style.font = heading;
    check(shaped<Shaper>(shaper, "メ", heading_style, 1).glyphs.front().id == 0,
          "Alias inherited a concrete fallback stack");
    check(shaper.set_family("Shared", {{latin, 400}}).empty() &&
              shaper.set_alias(heading, "heading", {"Latin", "Shared"}).empty(),
          "Shared face stack rejected");
    const auto missing = shaper.shape("メ", heading_style);
    check(missing && missing.value->glyphs.front().font == latin && near(missing.value->metrics.size.width, 12) &&
              missing.diagnostics.size() == 1,
          "Selected duplicate faces must be tried once");
    check(shaper.set_alias(ui, "ui-sans", {"日本語", "Latin"}).empty(), "Alias rebind rejected");
    expected_style = style;
    expected_style.font = japanese;
    auto rebound = shaped<Shaper>(shaper, "Hello", style);
    rebound.font = japanese;
    check(rebound == shaped<Shaper>(shaper, "Hello", expected_style) && shaper.find_alias("ui-sans") == ui,
          "Rebinding must change primary metrics while preserving logical identity");
    check(shaper.face_revision(latin) == revision && cache.get({glyph.font, glyph.id, 20 * 64}).value == bitmap.value,
          "Alias rebind invalidated an unchanged raster face");
    check(shaper.set_family("日本語", {{latin, 400}}).empty(), "Family replacement rejected");
    check(registered(), "A replaced family kept the shaping revision");
    auto updated = shaped<Shaper>(shaper, "Hello", style);
    updated.font = latin;
    expected_style.font = latin;
    check(updated == shaped<Shaper>(shaper, "Hello", expected_style),
          "Family replacement not visible to existing alias");
    check(shaper.set_face(latin, read_font("NotoSansJP-Regular.otf")).empty(), "Selected face replacement rejected");
    check(registered(), "A replaced face kept the shaping revision");
    const auto replaced = shaped<Shaper>(shaper, "メ", style);
    check(replaced.glyphs.front().font == latin && replaced.glyphs.front().id == 1362 &&
              shaper.face_revision(latin) != revision,
          "Existing family must use replaced face and new revision");
    check(shaper.set_fallback(latin, {}).empty() && registered(), "Another fallback stack kept the shaping revision");
    auto moved = std::move(shaper);
    check(moved.shaping_revision() == shaping, "A moved service shapes as before");
    check(moved.find_alias("ui-sans") == ui && shaped<Shaper>(moved, "メ", style) == replaced,
          "Move lost family/alias bindings");
    Shaper default_alias;
    check(default_alias.set_face(extra, read_font("NotoSans-Regular.ttf")).empty() &&
              default_alias.set_family("default", {{extra, 400}}).empty() &&
              default_alias.set_alias({0}, "body", {"default"}).empty(),
          "Default FontId alias rejected");
    style.font = {};
    const auto default_run = shaped<Shaper>(default_alias, "Hello", style);
    check(default_run.font == FontId{} && default_run.glyphs.front().font == extra,
          "Default logical font must select its concrete face");
}

} // namespace kumihimo::test
