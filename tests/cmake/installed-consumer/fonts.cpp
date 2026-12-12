#include <kumihimo/fonts/font_shaper.hpp>
#include <cstddef>
#include <iostream>
#include <vector>

int main() {
    // Links the installed text services and the HarfBuzz/FreeType libraries
    // they need, without any font file: FreeType rejects the bytes.
    kumihimo::FontShaper shaper;
    const auto diagnostics = shaper.set_face(kumihimo::FontId{0}, std::vector<std::byte>{std::byte{0}, std::byte{1}});
    if (diagnostics.empty() || shaper.has_face(kumihimo::FontId{0})) return 1;
    std::cout << "Installed fonts consumer: invalid face rejected.\n";
    return 0;
}
