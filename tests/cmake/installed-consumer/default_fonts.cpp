#include <kumihimo/default_fonts/default_fonts.hpp>
#include <kumihimo/fonts_builtin/builtin_font_shaper.hpp>
#include <iostream>
#include <vector>

int main() {
    // Draws text from the installed package alone: the embedded fonts through
    // the builtin text services, with no font file and no font library.
    namespace fonts = kumihimo::default_fonts;
    const auto& inter = fonts::font(fonts::DefaultFont::inter_regular);
    if (fonts::fonts().size() != 4 || inter.family != "Inter" || inter.license_text.empty()) return 1;
    kumihimo::BuiltinFontShaper shaper;
    if (!shaper.set_face(kumihimo::FontId{0}, std::vector<std::byte>(inter.data.begin(), inter.data.end())).empty())
        return 1;
    kumihimo::TextStyle style;
    style.size = 14.0f;
    const auto run = shaper.shape("Installed default fonts", style);
    if (!run || !run.diagnostics.empty() || run.value->glyphs.size() != 23) return 1;
    std::cout << "Installed default_fonts consumer: " << inter.family << ' ' << inter.version << " shaped "
              << run.value->metrics.size.width << " px.\n";
    return 0;
}
