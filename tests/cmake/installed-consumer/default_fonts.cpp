#include <kumihimo/default_fonts/default_fonts.hpp>
#include <kumihimo/default_fonts/font_roles.hpp>
#include <kumihimo/fonts_builtin/builtin_font_shaper.hpp>
#include <iostream>

int main() {
    // Draws text from the installed package alone: the embedded fonts through
    // the builtin text services, with no font file and no font library.
    namespace fonts = kumihimo::default_fonts;
    const auto& inter = fonts::font(fonts::DefaultFont::inter_regular);
    if (fonts::fonts().size() != 4 || inter.family != "Inter" || inter.license_text.empty()) return 1;
    kumihimo::BuiltinFontShaper shaper;
    const auto roles = fonts::register_default_fonts(shaper);
    if (!roles || !roles.value->heading) return 1;
    kumihimo::Theme theme;
    kumihimo::set_font_roles(theme, *roles.value);
    if (!kumihimo::validate(theme).empty()) return 1;
    const auto& heading = *roles.value->heading;
    const auto run = shaper.shape("Installed default fonts", {heading.font, heading.size, {}, heading.weight});
    if (!run || !run.diagnostics.empty() || run.value->glyphs.size() != 23) return 1;
    std::cout << "Installed default_fonts consumer: " << inter.family << ' ' << inter.version << " heading shaped "
              << run.value->metrics.size.width << " px.\n";
    return 0;
}
