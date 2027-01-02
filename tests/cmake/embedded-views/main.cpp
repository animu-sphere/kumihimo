#include "embedded_views.hpp"
#include <kumihimo/ui/runtime.hpp>
#include <iostream>

namespace ui = kumihimo::authoring;

namespace {
int fail(const std::vector<kumihimo::Diagnostic>& diagnostics) {
    for (const auto& problem : diagnostics) std::cerr << problem.code << ": " << problem.message << '\n';
    return 1;
}
} // namespace

// Mounts the embedded view, reading no file, and prints what check-embedded-views.cmake compares: the width its
// imported style gives the panel, and each of the files named as arguments that the executable holds.
int main(int argc, char** argv) {
    // The same name finds the source, resolves its imports and stands in its diagnostics.
    constexpr auto name = "views/main.kumihimo";
    const auto source = embedded_view(name);
    if (!source) return 2;
    const auto view = ui::Runtime::load_view(*source, name, embedded_view);
    if (!view) return fail(view.diagnostics);

    kumihimo::PlaceholderTextShaper text;
    ui::Runtime app({.viewport = {480, 180}, .text = &text});
    const auto summary = app.computed("summary", [] { return std::string("Embedded"); });
    const auto mounted = app.mount(*view.value);
    if (!mounted) return fail(mounted.diagnostics);

    for (const auto& element : app.inspection().elements)
        if (element.id == "panel" && element.geometry)
            std::cout << "width " << element.geometry->border_box.size.width << '\n';
    for (int i = 1; i < argc; ++i)
        if (embedded_view(argv[i])) std::cout << "holds " << argv[i] << '\n';
    return 0;
}
