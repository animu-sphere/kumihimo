#include <kumihimo/style/font_roles.hpp>
#include <kumihimo/style/style_sheet.hpp>
#include "../check.hpp"
#include <algorithm>
#include <iostream>
#include <memory>

using namespace kumihimo;
using kumihimo::test::check;

namespace {

// A heading box with a text child, a caption text and an unstyled text.
std::unique_ptr<UiTree> tree() {
    UiDocument document;
    document.root.id = "root";
    UiNode heading;
    heading.id = "heading";
    heading.classes = {font_role_class(FontRole::heading)};
    UiNode title;
    title.id = "title";
    title.kind = NodeKind::text;
    title.properties["text"] = std::string("Settings");
    heading.children.push_back(title);
    UiNode caption;
    caption.id = "caption";
    caption.kind = NodeKind::text;
    caption.classes = {font_role_class(FontRole::caption)};
    caption.properties["text"] = std::string("Saved");
    UiNode plain;
    plain.id = "plain";
    plain.kind = NodeKind::text;
    plain.properties["text"] = std::string("Ready");
    document.root.children = {heading, caption, plain};
    auto created = UiTree::create(document);
    check(bool(created), "The role fixture document is valid");
    return std::move(*created.value);
}

void names() {
    for (const auto role : all_font_roles) {
        check(find_font_role(to_string(role)) == role, "A role's name must find the role");
        check(font_role_class(role) == "font-" + std::string(to_string(role)) &&
                  font_role_variable(role) == "font." + std::string(to_string(role)) &&
                  font_role_size_variable(role) == font_role_variable(role) + ".size" &&
                  font_role_weight_variable(role) == font_role_variable(role) + ".weight",
              "A role's class and variables must follow its name");
    }
    check(to_string(FontRole::ui) == "ui" && to_string(FontRole::numeric) == "numeric" && !find_font_role("body") &&
              !find_font_role("Heading"),
          "Role names must be the declared lowercase words only");
}

// The proposal's table: Inter-like ui roles and monospaced roles at their sizes and weights; no icon face.
void defaults() {
    const auto roles = default_font_roles(FontId{2}, FontId{3});
    check(roles.ui == FontRoleStyle{FontId{2}, 14, 400} && roles.heading == FontRoleStyle{FontId{2}, 18, 600} &&
              roles.caption == FontRoleStyle{FontId{2}, 12, 400} && roles.mono == FontRoleStyle{FontId{3}, 13, 400} &&
              roles.numeric == FontRoleStyle{FontId{3}, 13, 400} && !roles.icon,
          "Default roles must carry the proposal's faces, sizes and weights");
    check(&roles[FontRole::heading] == &roles.heading && &roles[FontRole::icon] == &roles.icon,
          "Indexing must reach each role's field");
}

void resolution() {
    const auto ui = tree();
    Theme theme;
    set_font_roles(theme, default_font_roles(FontId{2}, FontId{3}));
    check(validate(theme).empty() && theme.variables.size() == 15 && theme.defaults.rules.size() == 5,
          "Five roles must give fifteen variables and five rules");
    StyleSheet sheet;
    auto resolved = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(bool(resolved), "A role theme must resolve");
    const auto text = [&](std::string_view id) { return resolved.value->at(ui->find(id)->index).text; };
    check(text("heading") == TextStyle{FontId{2}, 18, std::nullopt, 600} &&
              text("title") == TextStyle{FontId{2}, 18, std::nullopt, 600},
          "A role must set its element's text, which its children inherit");
    check(text("caption") == TextStyle{FontId{2}, 12, std::nullopt, 400}, "A text element can name a role itself");
    check(text("plain") == TextStyle{}, "Text that names no role must keep the default text style");

    // A theme changes a role's size by setting the roles again; the class names stay.
    auto compact = default_font_roles(FontId{2}, FontId{3});
    compact.heading->size = 16.0f;
    set_font_roles(theme, compact);
    check(theme.variables.size() == 15 && theme.defaults.rules.size() == 5,
          "Setting roles again must replace their variables and rules");
    resolved = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    check(resolved && text("title").size == 16, "A replaced role size must reach the element");

    // Roles are the theme layer: an explicit rule and an instance override outrank them.
    sheet.rules.push_back({StyleSelector::of_id("heading"), StyleDeclarations{.text = {.weight = 700}}});
    std::vector<StyleDeclarations> overrides(ui->size());
    overrides[ui->find("caption")->index].text.size = 11.0f;
    resolved = resolve_styles({ui.get(), &sheet, {}, overrides, &theme});
    check(resolved && text("title").weight == 700 && text("title").size == 16 && text("caption").size == 11 &&
              text("caption").font == FontId{2},
          "Explicit rules and instance overrides must outrank a role");

    // An absent role leaves what the theme has: here the icon role the application set.
    FontRoles icon;
    icon.icon = FontRoleStyle{FontId{9}, 16, 400};
    set_font_roles(theme, icon);
    FontRoles none;
    set_font_roles(theme, none);
    check(theme.variables.size() == 18 && theme.defaults.rules.size() == 6,
          "Absent roles must leave the theme's other roles in place");

    // Role values validate as the text fields they bind.
    auto bad = default_font_roles(FontId{2}, FontId{3});
    bad.caption->size = 0.0f;
    set_font_roles(theme, bad);
    sheet.rules.clear();
    const auto rejected = resolve_styles({ui.get(), &sheet, {}, {}, &theme});
    const auto at_size = [](const Diagnostic& diagnostic) {
        return diagnostic.code == "out_of_range" && diagnostic.path.starts_with("/theme/defaults/rules/") &&
               diagnostic.path.ends_with("/text/size");
    };
    check(!rejected && std::any_of(rejected.diagnostics.begin(), rejected.diagnostics.end(), at_size),
          "A role size of zero must be rejected at the role rule's text size");
}

} // namespace

int main() {
    try {
        names();
        defaults();
        resolution();
        std::cout << "Font role checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
