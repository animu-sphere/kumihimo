#include <kumihimo/style/style_sheet.hpp>
#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/ui/serialization.hpp>
#include <kumihimo/ui/tree.hpp>
#include <concepts>
#include <string>

// Requires the imported target's C++20 feature on this executable.
static_assert(std::equality_comparable<kumihimo::UiDocument>);

int main() {
    namespace ui = kumihimo::authoring;
    // Authoring, reactive state and lowering from the installed library.
    ui::Session form;
    const auto name = form.state("name", std::string("Kumihimo"));
    const auto title = form.computed("title", [name] { return name.read() + " / クミヒモ"; });
    const kumihimo::ValidationContext actions{{"apply"}};
    const auto lowered =
        form.lower(ui::Column({ui::Text(title), ui::Button("Apply", "apply", {.node = {.id = "apply"}})}), actions);
    if (!lowered || lowered.value->document.root.children[0].properties.at("text") !=
                        kumihimo::Property{std::string("Kumihimo / クミヒモ")})
        return 1;

    // UTF-8 text through the JSON codec needs the propagated /utf-8 under MSVC.
    kumihimo::UiDocument document;
    document.root.id = "panel";
    kumihimo::UiNode label;
    label.kind = kumihimo::NodeKind::text;
    label.id = "label";
    label.properties["text"] = std::string("クミヒモ");
    document.root.children.push_back(label);
    const auto saved = kumihimo::save_document(document);
    if (!saved) return 2;
    const auto loaded = kumihimo::load_document(*saved.value);
    if (!loaded || *loaded.value != document) return 3;

    // Tree, styles and layout of the lowered form.
    const auto tree = kumihimo::UiTree::create(lowered.value->document, actions);
    if (!tree) return 4;
    const kumihimo::StyleSheet sheet;
    const auto styles = kumihimo::resolve_styles({tree.value->get(), &sheet, {}, lowered.value->styles});
    if (!styles) return 5;
    kumihimo::PlaceholderTextShaper text;
    const auto layout = kumihimo::compute_layout({tree.value->get(), *styles.value, {240, 120}, &text});
    if (!layout || !(*tree.value)->find("apply")) return 6;
    return 0;
}
