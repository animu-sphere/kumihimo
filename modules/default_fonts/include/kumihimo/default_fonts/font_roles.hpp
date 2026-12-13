#pragma once

#include <kumihimo/style/font_roles.hpp>
#include <kumihimo/text/text.hpp>

namespace kumihimo::default_fonts {

// The FontIds register_default_fonts gives the embedded fonts and the aliases over them.
struct DefaultFontIds {
    FontId first_face{1}; // DefaultFont i registers as first_face + i.
    FontId ui{0};         // Alias "ui" over the family "Inter"; 0 makes it the host default font.
    FontId mono{5};       // Alias "mono" over the family "JetBrains Mono".
};

// Registers every embedded font as a face, one family per record family ("Inter", "JetBrains Mono") with the
// records' weights, and the aliases "ui" and "mono" over them, then returns default_font_roles(ui, mono) for
// set_font_roles. Works with any FontRegistrar, so the builtin and HarfBuzz shapers get the same faces. Stops at
// the first rejected registration and returns its diagnostics under /faces/<id>, /families/<i> or
// /aliases/<name>; what it registered before stays registered.
Result<FontRoles> register_default_fonts(FontRegistrar&, const DefaultFontIds& = {});

} // namespace kumihimo::default_fonts
