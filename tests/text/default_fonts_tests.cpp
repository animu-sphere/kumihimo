#include <kumihimo/default_fonts/default_fonts.hpp>
#include "../../src/detail/sha256.hpp"
#include "../check.hpp"
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#ifdef KUMIHIMO_HAS_FONTS_BUILTIN
#include <kumihimo/default_fonts/font_roles.hpp>
#include <kumihimo/default_fonts/japanese_fonts.hpp>
#include <kumihimo/fonts_builtin/builtin_font_shaper.hpp>
#include <kumihimo/inspection/inspection.hpp>
#include <kumihimo/ui/runtime.hpp>
#endif

using namespace kumihimo;
using kumihimo::default_fonts::DefaultFont;
namespace fonts = kumihimo::default_fonts;
using kumihimo::test::check;
namespace {

struct Expected {
    std::string_view id, family;
    std::uint16_t weight;
    std::string_view version, file;
    std::size_t bytes;
    std::string_view copyright;
};
constexpr Expected expected[] = {
    {"inter_regular", "Inter", 400, "4.1", "Inter-Regular.ttf", 411640, "The Inter Project Authors"},
    {"inter_semibold", "Inter", 600, "4.1", "Inter-SemiBold.ttf", 419744, "The Inter Project Authors"},
    {"jetbrains_mono_regular", "JetBrains Mono", 400, "2.304", "JetBrainsMono-Regular.ttf", 273900,
     "The JetBrains Mono Project Authors"},
    {"jetbrains_mono_bold", "JetBrains Mono", 700, "2.304", "JetBrainsMono-Bold.ttf", 277828,
     "The JetBrains Mono Project Authors"},
};

std::string read_manifest() {
    std::ifstream file(KUMIHIMO_FONT_MANIFEST, std::ios::binary);
    check(bool(file), "Cannot read third_party/fonts/manifest.json");
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

// Each record carries its manifest entry, its license, and bytes whose size and
// SHA-256 are the ones the manifest records.
void records() {
    const auto all = fonts::fonts();
    check(all.size() == std::size(expected), "Record count");
    const auto manifest = read_manifest();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& record = all[i];
        const auto& want = expected[i];
        const auto name = std::string(want.id);
        check(record.font == static_cast<DefaultFont>(i) && &fonts::font(record.font) == &record,
              name + " is out of enumeration order");
        check(record.id == want.id && record.family == want.family && record.weight == want.weight &&
                  record.version == want.version && record.file == want.file && record.license == "OFL-1.1",
              name + " metadata");
        check(record.data.size() == want.bytes, name + " size");
        const auto digest =
            kumihimo::detail::sha256_hex({reinterpret_cast<const char*>(record.data.data()), record.data.size()});
        check(digest == record.sha256, name + " bytes differ from the recorded SHA-256");
        check(manifest.find("\"sha256\": \"" + digest + "\"") != std::string::npos &&
                  manifest.find("/" + std::string(want.file) + "\"") != std::string::npos,
              name + " is not the manifest's file");
        check(record.license_text.starts_with("Copyright") &&
                  record.license_text.find(want.copyright) != std::string_view::npos &&
                  record.license_text.find("SIL OPEN FONT LICENSE Version 1.1") != std::string_view::npos,
              name + " license text");
    }
    check(fonts::font(DefaultFont::inter_regular).license_text.data() ==
              fonts::font(DefaultFont::inter_semibold).license_text.data(),
          "One family's faces share their license text");
}

#ifdef KUMIHIMO_HAS_FONTS_BUILTIN
std::vector<std::byte> copy(DefaultFont font) {
    const auto data = fonts::font(font).data;
    return {data.begin(), data.end()};
}

// Latin UI text and fixed-width numbers display with no font file and no other library.
void builtin_display() {
    BuiltinFontShaper shaper;
    for (const auto& record : fonts::fonts())
        check(shaper.set_face(FontId{static_cast<std::uint32_t>(record.font)}, copy(record.font)).empty(),
              std::string(record.id) + " rejected by the builtin font shaper");
    TextStyle style;
    style.size = 14.0f;
    for (const auto& record : fonts::fonts()) {
        style.font = FontId{static_cast<std::uint32_t>(record.font)};
        const auto run = shaper.shape("Kumihimo UI / GPU 16.67 ms", style);
        check(run && run.diagnostics.empty() && run.value->glyphs.size() == 26, std::string(record.id) + " shaping");
        for (const auto& glyph : run.value->glyphs)
            check(glyph.id != 0 && glyph.font == style.font, std::string(record.id) + " has a missing glyph");
        const auto raster = shaper.rasterize({style.font, run.value->glyphs[0].id, 14 * 64});
        check(raster && raster.value->width > 0 && raster.value->height > 0 && validate(*raster.value).empty(),
              std::string(record.id) + " rasterization");
    }

    // JetBrains Mono gives every digit, letter and space one advance.
    style.font = FontId{static_cast<std::uint32_t>(DefaultFont::jetbrains_mono_regular)};
    style.size = 13.0f;
    const auto mono = shaper.shape("0123456789 il WM.", style);
    check(mono && mono.value->glyphs.size() == 17, "Monospace shaping");
    const auto cell = mono.value->glyphs[1].position.x - mono.value->glyphs[0].position.x;
    check(cell > 7.0f && cell < 8.5f, "Monospace advance");
    for (std::size_t i = 0; i < mono.value->glyphs.size(); ++i)
        check(std::abs(mono.value->glyphs[i].position.x - cell * static_cast<float>(i)) < 1e-3f,
              "Monospace glyph " + std::to_string(i) + " is off the cell grid");

    // The weights are distinct faces: SemiBold sets the same text wider than Regular.
    style.size = 14.0f;
    style.font = FontId{static_cast<std::uint32_t>(DefaultFont::inter_regular)};
    const auto regular = shaper.measure("Settings", style);
    style.font = FontId{static_cast<std::uint32_t>(DefaultFont::inter_semibold)};
    const auto semibold = shaper.measure("Settings", style);
    check(regular && semibold && semibold.value->size.width > regular.value->size.width, "Weights are not distinct");

    // The records' declared weights form a family an alias selects from by TextStyle::weight.
    std::vector<FontFamilyFace> inter;
    for (const auto& record : fonts::fonts())
        if (record.family == "Inter") inter.push_back({FontId{static_cast<std::uint32_t>(record.font)}, record.weight});
    constexpr FontId ui{10};
    check(shaper.set_family("Inter", inter).empty() && shaper.set_alias(ui, "font.ui", {"Inter"}).empty(),
          "Inter family or alias rejected");
    style.font = ui;
    for (const auto& [weight, face] :
         {std::pair{400, DefaultFont::inter_regular}, std::pair{500, DefaultFont::inter_regular},
          std::pair{501, DefaultFont::inter_semibold}, std::pair{900, DefaultFont::inter_semibold}}) {
        style.weight = static_cast<std::uint16_t>(weight);
        const auto run = shaper.shape("Settings", style);
        check(run && run.value->font == ui &&
                  run.value->glyphs.front().font == FontId{static_cast<std::uint32_t>(face)},
              "Alias selected another Inter weight for " + std::to_string(weight));
    }
}

template<class T> T take(Result<T> result) {
    check(bool(result), result.diagnostics.empty() ? "Unexpected failure" : result.diagnostics.front().message);
    return std::move(*result.value);
}
bool has(const std::vector<Diagnostic>& diagnostics, std::string_view code, std::string_view path) {
    for (const auto& diagnostic : diagnostics)
        if (diagnostic.code == code && diagnostic.path == path) return true;
    return false;
}

// register_default_fonts gives the embedded faces, families and aliases the default roles name, and C++ and
// `.kumihimo` font roles resolve to the same faces and metrics through the theme.
void roles() {
    BuiltinFontShaper shaper;
    const auto roles = take(fonts::register_default_fonts(shaper));
    check(roles == default_font_roles(FontId{0}, FontId{5}), "Registration must return the default roles");
    check(shaper.find_alias("ui") == FontId{0} && shaper.find_alias("mono") == FontId{5} &&
              shaper.has_face(FontId{1}) && shaper.has_face(FontId{4}),
          "Registration must name the aliases and faces it documents");
    check(bool(fonts::register_default_fonts(shaper)), "Registering again must replace what was registered");

    const auto face = [](DefaultFont font) { return FontId{1 + static_cast<std::uint32_t>(font)}; };
    const auto primary = [&](const TextStyle& style, std::string_view text) {
        const auto run = take(shaper.shape(text, style));
        for (const auto& glyph : run.glyphs)
            check(glyph.id != 0 && glyph.font == run.glyphs.front().font, "A role's text must use one face");
        return run.glyphs.front().font;
    };
    const auto style_of = [](const FontRoleStyle& role) { return TextStyle{role.font, role.size, {}, role.weight}; };
    check(primary(style_of(*roles.ui), "Kumihimo UI") == face(DefaultFont::inter_regular) &&
              primary(style_of(*roles.heading), "Settings") == face(DefaultFont::inter_semibold) &&
              primary(style_of(*roles.caption), "Saved") == face(DefaultFont::inter_regular) &&
              primary(style_of(*roles.mono), "GPU 16.67 ms") == face(DefaultFont::jetbrains_mono_regular) &&
              primary(style_of(*roles.numeric), "16.67") == face(DefaultFont::jetbrains_mono_regular),
          "Each role must select the face the proposal names");

    // C++ and the view name the same roles and present the same styles, geometry and frame.
    Theme theme;
    set_font_roles(theme, roles);
    using authoring::Runtime;
    Runtime cpp({.viewport = {320, 200}, .text = &shaper, .theme = &theme}),
        view({.viewport = {320, 200}, .text = &shaper, .theme = &theme});
    take(cpp.mount(authoring::Column({authoring::Text("Settings").id("title").font_role(FontRole::heading),
                                      authoring::Text("GPU 16.67 ms").id("timing").font_role(FontRole::numeric),
                                      authoring::Text("Saved").id("note").font_role(FontRole::caption),
                                      authoring::Text("Ready").id("status")})
                       .id("frame")));
    take(view.mount(take(Runtime::load_view(R"view(
view Roles {
    Column {
        id: frame
        Text { id: title text: "Settings" font_role: heading }
        Text { id: timing text: "GPU 16.67 ms" font_role: numeric }
        Text { id: note text: "Saved" font_role: caption }
        Text { id: status text: "Ready" }
    }
}
)view",
                                            "roles.kumihimo"))));
    const auto& x = cpp.inspection().elements;
    const auto& y = view.inspection().elements;
    check(x.size() == y.size() && cpp.frame() == view.frame(), "A view's roles must present the C++ frame");
    for (std::size_t i = 0; i < x.size(); ++i)
        check(x[i].id == y[i].id && x[i].geometry == y[i].geometry && x[i].style == y[i].style,
              "A view's role must resolve as the C++ role does");
    const auto resolved = [&](std::string_view id) {
        const auto& inspection = view.inspection();
        return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index].style.text;
    };
    check(resolved("title") == style_of(*roles.heading) && resolved("timing") == style_of(*roles.numeric) &&
              resolved("note") == style_of(*roles.caption),
          "Each element must take its role's font, size and weight");
    check(primary(resolved("title"), "Settings") == face(DefaultFont::inter_semibold) &&
              primary(resolved("timing"), "GPU 16.67 ms") == face(DefaultFont::jetbrains_mono_regular) &&
              primary(resolved("status"), "Ready") == face(DefaultFont::inter_regular),
          "Resolved roles must reach the faces they name; unstyled text uses the ui alias as FontId 0");

    // Rejected registrations report where they stop.
    BuiltinFontShaper other;
    auto rejected = fonts::register_default_fonts(other, {.first_face = FontId{0xFFFFFFFE}});
    check(!rejected && has(rejected.diagnostics, "out_of_range", "/first_face"), "An overflowing first face");
    rejected = fonts::register_default_fonts(other, {.first_face = FontId{1}, .ui = FontId{2}});
    check(!rejected && has(rejected.diagnostics, "font_id_conflict", "/aliases/ui/font"),
          "An alias on a face's FontId must be reported at the alias");
}

std::vector<std::byte> pack_file(const fonts::FontPackRecord& record) {
    std::ifstream file(std::string(KUMIHIMO_FONTS_DIR) + "/noto-sans-jp/" + std::string(record.file), std::ios::binary);
    check(bool(file), "Cannot read the pack file " + std::string(record.file));
    std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::vector<std::byte> out(bytes.size());
    std::memcpy(out.data(), bytes.data(), bytes.size());
    return out;
}

// The Japanese pack: records of files outside the library, verified registration, and the default roles falling
// back to the face of the nearest weight, so mixed Japanese and Latin text displays without missing glyphs.
void japanese_pack() {
    using fonts::JapaneseFont;
    const auto records = fonts::japanese_fonts();
    check(records.size() == 2, "The pack must list Regular and Bold");
    const auto manifest = read_manifest();
    for (std::size_t i = 0; i < records.size(); ++i) {
        const auto& record = records[i];
        check(record.font == static_cast<JapaneseFont>(i) && &fonts::japanese_font(record.font) == &record &&
                  record.family == "Noto Sans JP" && record.version == "2.004" && record.license == "OFL-1.1" &&
                  record.weight == (i == 0 ? 400 : 700),
              std::string(record.id) + " metadata");
        const auto bytes = pack_file(record);
        check(bytes.size() == record.bytes &&
                  kumihimo::detail::sha256_hex({reinterpret_cast<const char*>(bytes.data()), bytes.size()}) ==
                      record.sha256 &&
                  manifest.find("\"sha256\": \"" + std::string(record.sha256) + "\"") != std::string::npos,
              std::string(record.id) + " file differs from its record");
        check(record.license_text.find("SIL OPEN FONT LICENSE Version 1.1") != std::string_view::npos,
              std::string(record.id) + " license text");
    }
    const auto regular = pack_file(records[0]), bold = pack_file(records[1]);
    const fonts::JapaneseFontFiles files{regular, bold};

    // Before the default fonts exist, or with other bytes, nothing is registered.
    BuiltinFontShaper empty;
    auto rejected = fonts::register_japanese_fonts(empty, files);
    check(has(rejected, "unknown_font", "/aliases/ui") && has(rejected, "unknown_font", "/aliases/mono") &&
              !empty.has_face(FontId{6}),
          "The pack must need the default aliases");
    BuiltinFontShaper shaper;
    const auto roles = take(fonts::register_default_fonts(shaper));
    rejected = fonts::register_japanese_fonts(shaper, {bold, regular});
    check(has(rejected, "font_pack_mismatch", "/files/noto_sans_jp_regular") &&
              has(rejected, "font_pack_mismatch", "/files/noto_sans_jp_bold") && !shaper.has_face(FontId{6}),
          "Files other than the recorded ones must be rejected before registration");

    const auto style_of = [](const FontRoleStyle& role) { return TextStyle{role.font, role.size, {}, role.weight}; };
    constexpr std::string_view mixed = "\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e UI / GPU 16.67 ms";
    // Without the pack, Latin text works and the three Japanese scalars are missing, reported once.
    const auto without = take(shaper.shape(mixed, style_of(*roles.ui)));
    const auto missing = shaper.shape(mixed, style_of(*roles.ui));
    check(missing.diagnostics.size() == 1 && missing.diagnostics[0].code == "missing_glyph" &&
              missing.diagnostics[0].severity == Severity::warning && without.glyphs[0].id == 0 &&
              without.glyphs[2].id == 0 && without.glyphs[4].id != 0,
          "Without the pack, the Japanese glyphs must be missing and reported");

    check(fonts::register_japanese_fonts(shaper, files).empty(), "The recorded files must register");
    const FontId jp_regular{6}, jp_bold{7};
    const auto face = [](DefaultFont font) { return FontId{1 + static_cast<std::uint32_t>(font)}; };
    struct Case {
        FontRole role;
        FontId latin, japanese;
    };
    for (const auto& [role, latin, japanese] :
         {Case{FontRole::ui, face(DefaultFont::inter_regular), jp_regular},
          Case{FontRole::heading, face(DefaultFont::inter_semibold), jp_bold},
          Case{FontRole::caption, face(DefaultFont::inter_regular), jp_regular},
          Case{FontRole::mono, face(DefaultFont::jetbrains_mono_regular), jp_regular},
          Case{FontRole::numeric, face(DefaultFont::jetbrains_mono_regular), jp_regular}}) {
        const auto name = std::string(to_string(role));
        const auto style = style_of(*roles[role]);
        const auto run = shaper.shape(mixed, style);
        check(run && run.diagnostics.empty() && run.value->glyphs.size() == without.glyphs.size(),
              name + ": mixed text must shape without a missing glyph");
        for (std::size_t i = 0; i < run.value->glyphs.size(); ++i) {
            const auto& glyph = run.value->glyphs[i];
            check(glyph.id != 0 && glyph.font == (i < 3 ? japanese : latin),
                  name + ": glyph " + std::to_string(i) + " came from another face");
        }
        check(run.value->metrics.line_height == without.metrics.line_height || role != FontRole::ui,
              "The fallback face must not change the role's line metrics");
        const auto raster = shaper.rasterize({japanese, run.value->glyphs[0].id, 14 * 64});
        check(raster && raster.value->width > 0 && validate(*raster.value).empty(),
              name + ": the Japanese glyph must rasterize");
    }
}
#endif

} // namespace

int main() {
    try {
        records();
#ifdef KUMIHIMO_HAS_FONTS_BUILTIN
        builtin_display();
        roles();
        japanese_pack();
#endif
        std::cout << "Default fonts checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
