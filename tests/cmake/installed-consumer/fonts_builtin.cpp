#include <kumihimo/fonts_builtin/builtin_font_shaper.hpp>
#include <cstddef>
#include <iostream>
#include <vector>

int main() {
    // Links the installed builtin text services, whose stb_truetype is compiled
    // into the library, without any font file: admission rejects the bytes.
    kumihimo::BuiltinFontShaper shaper;
    const auto diagnostics = shaper.set_face(kumihimo::FontId{0}, std::vector<std::byte>{std::byte{0}, std::byte{1}});
    if (diagnostics.empty() || shaper.has_face(kumihimo::FontId{0})) return 1;
    std::cout << "Installed fonts_builtin consumer: invalid face rejected.\n";
    return 0;
}
