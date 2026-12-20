// Widget tokens and widget looks: the token names and palettes, and how a node's shared look resolves in the
// widget-default layer, with theme variables, fallbacks, state looks, precedence and diagnostics.
#include <kumihimo/style/widget_tokens.hpp>
#include "../check.hpp"
#include <iostream>
#include <set>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;

namespace {
constexpr Color red{1, 0, 0, 1}, green{0, 1, 0, 1}, blue{0, 0, 1, 1}, white{1, 1, 1, 1};

// A root holding a control and its label, the control a box with an ID, the label a text.
std::unique_ptr<UiTree> tree() {
    UiDocument document;
    document.root.id = "root";
    UiNode control;
    control.id = "control";
    control.properties["focusable"] = true;
    UiNode label;
    label.kind = NodeKind::text;
    label.properties["text"] = std::string("Save");
    control.children.push_back(label);
    UiNode disabled = control;
    disabled.id = "disabled";
    disabled.properties["disabled"] = true;
    document.root.children = {control, disabled};
    auto created = UiTree::create(document);
    check(bool(created), "Widget look fixture document is valid");
    return std::move(*created.value);
}

std::vector<ResolvedStyle> take_styles(Result<std::vector<ResolvedStyle>> result) {
    if (!result) throw std::runtime_error(result.diagnostics.front().code + " at " + result.diagnostics.front().path);
    return std::move(*result.value);
}

ThemeBinding bind(std::string property, std::string name, std::optional<ThemeValue> fallback) {
    return {std::move(property), {std::move(name), std::move(fallback)}};
}

// A control look: a red fill and white text, green under the pointer, blue while pressed, a red border while focused.
std::shared_ptr<const WidgetLook> look() {
    return std::make_shared<const WidgetLook>(
        WidgetLook{.declarations = {.border = Edges{1, 1, 1, 1}},
                   .variables = {bind("background", "fill", red), bind("color", "ink", white)},
                   .states = {{{.hover = true}, {.background = green}, {}},
                              {{.active = true}, {}, {bind("background", "pressed", blue)}},
                              {{.focus = true}, {.border_color = red}, {}},
                              {{.disabled = true}, {.color = blue}, {}}}});
}

std::vector<WidgetDefault> defaults(const UiTree& ui, std::shared_ptr<const WidgetLook> shared) {
    std::vector<WidgetDefault> result(ui.size());
    result[ui.find("control")->index] = {{.padding = Edges{2, 2, 2, 2}}, shared};
    result[ui.find("disabled")->index] = {{}, shared};
    return result;
}

void tokens_and_palettes() {
    std::set<std::string_view> names;
    for (const auto token : all_widget_tokens) {
        const auto name = to_string(token);
        check(names.insert(name).second && find_widget_token(name) == token, "Each token has its own name");
        check(default_token_value(token).index() == dark_token_value(token).index(),
              "A token has one type in both palettes");
        check(token_reference(token) == ThemeReference{std::string(name), default_token_value(token)},
              "A token reference falls back to the default value");
    }
    check(!find_widget_token("Canvas") && !find_widget_token("font.ui"), "Token names are exact");
    check(std::get<Color>(dark_token_value(WidgetToken::canvas)) !=
              std::get<Color>(default_token_value(WidgetToken::canvas)),
          "The dark palette changes colors");
    const auto knob_light = std::get<Color>(default_token_value(WidgetToken::knob)),
               knob_dark = std::get<Color>(dark_token_value(WidgetToken::knob));
    check(knob_light.r > .9f && knob_dark.r > .9f && knob_dark.g > .9f && knob_dark.b > .9f &&
              std::get<Color>(dark_token_value(WidgetToken::surface)).r < .5f,
          "The knob is light in both palettes, unlike the surface");
    check(dark_token_value(WidgetToken::control_padding) == default_token_value(WidgetToken::control_padding) &&
              std::get<float>(default_token_value(WidgetToken::control_radius)) == 6,
          "Both palettes share geometry");
    check(std::get<float>(default_token_value(WidgetToken::control_height)) == 32 &&
              std::get<float>(default_token_value(WidgetToken::gap)) == 8 &&
              dark_token_value(WidgetToken::surface_padding) == ThemeValue{Edges{16, 16, 16, 16}},
          "The geometry tokens have their default values in both palettes");
    // Five default font roles, each a size and a weight variable and a rule for its class; icon is the host's.
    constexpr std::size_t role_variables = 10, role_rules = 5;
    for (const auto& theme : {default_theme(), dark_theme()}) {
        check(validate(theme).empty() && theme.variables.size() == widget_token_count + role_variables &&
                  theme.defaults.rules.size() == role_rules,
              "Each palette is a valid theme of every token and the default font roles' sizes and weights");
        check(theme.defaults == default_theme().defaults, "Both palettes share the font role rules");
    }
    check(font_role_size_reference(FontRole::heading) == ThemeReference{"font.heading.size", ThemeValue{18.f}} &&
              font_role_weight_reference(FontRole::heading) ==
                  ThemeReference{"font.heading.weight", ThemeValue{std::uint16_t{600}}} &&
              font_role_size_reference(FontRole::icon) == ThemeReference{"font.icon.size", ThemeValue{14.f}},
          "A role reference falls back to the default role table, and the icon role to ui");
    auto brand = default_theme();
    set_token(brand, WidgetToken::accent, green);
    set_token(brand, WidgetToken::accent, red);
    check(brand.variables.size() == widget_token_count + role_variables &&
              std::get<Color>(
                  std::get<ThemeValue>(brand.variables[static_cast<std::size_t>(WidgetToken::accent)].value)) == red,
          "set_token replaces the variable of its name");
    Theme empty;
    set_token(empty, WidgetToken::focus, blue);
    check(empty.variables.size() == 1 && empty.variables[0].name == "focus", "set_token adds a missing variable");
}

// An element naming a font role takes the role's size and weight from either palette, without a registered font, and
// set_font_roles replaces the palette's role rule with one that binds the host's font too.
void font_roles_in_palettes() {
    UiDocument document;
    UiNode caption;
    caption.kind = NodeKind::text;
    caption.id = "caption";
    caption.classes = {font_role_class(FontRole::caption)};
    caption.properties["text"] = std::string("Note");
    document.root.children = {caption};
    const auto ui = UiTree::create(document);
    check(bool(ui), "Font role fixture document is valid");
    const auto index = (*ui.value)->find("caption")->index;
    StyleSheet sheet;
    for (const auto& theme : {default_theme(), dark_theme()}) {
        const auto styles = take_styles(resolve_styles({ui.value->get(), &sheet, {}, {}, &theme}));
        check(styles[index].text.size == 12 && styles[index].text.weight == 400 &&
                  styles[index].text.font == styles[0].text.font,
              "A palette gives a role its size and weight and leaves the font inherited");
    }
    auto theme = default_theme();
    set_font_roles(theme, default_font_roles(FontId{7}, FontId{8}));
    const auto styles = take_styles(resolve_styles({ui.value->get(), &sheet, {}, {}, &theme}));
    check(styles[index].text.font == FontId{7} && styles[index].text.size == 12 &&
              theme.variables.size() == widget_token_count + 15 && theme.defaults.rules.size() == 5,
          "set_font_roles replaces a palette's role variables and rules");
}

void look_resolution() {
    const auto ui = tree();
    const auto shared = look();
    const auto widget = defaults(*ui, shared);
    const auto control = ui->find("control")->index, disabled = ui->find("disabled")->index;
    StyleSheet sheet;
    // Without a theme, the variables' fallbacks give the look, after the node's own declarations.
    auto styles = take_styles(resolve_styles({ui.get(), &sheet, {}, {}, nullptr, widget}));
    check(styles[control].background == red && styles[control].color == white &&
              styles[control].border == Edges{1, 1, 1, 1} && styles[control].padding == Edges{2, 2, 2, 2},
          "A look's base and the node's declarations apply without a theme");
    check(styles[control + 1].color == white, "A look's text color inherits to the label");
    // The theme's variables replace the fallbacks; a variable the theme leaves out keeps its fallback.
    Theme theme;
    theme.variables = {{"fill", ThemeValue{blue}}};
    styles = take_styles(resolve_styles({ui.get(), &sheet, {}, {}, &theme, widget}));
    check(styles[control].background == blue && styles[control].color == white,
          "Theme variables replace a look's fallbacks");
    // State looks follow the base in order, and match as rules do: hover with the label, focus on the node.
    const auto label = ui->children(*ui->find("control")).front();
    styles =
        take_styles(resolve_styles({ui.get(), &sheet, {{label}, {label}, ui->find("control")}, {}, nullptr, widget}));
    check(styles[control].background == blue && styles[control].border_color == red,
          "Pressed follows hover, and focus applies with them");
    styles = take_styles(resolve_styles({ui.get(), &sheet, {{label}}, {}, nullptr, widget}));
    check(styles[control].background == green, "A hovered label makes its control match hover");
    styles = take_styles(
        resolve_styles({ui.get(), &sheet, {{*ui->find("disabled")}, {}, ui->find("disabled")}, {}, nullptr, widget}));
    check(styles[disabled].color == blue && styles[disabled].background == red &&
              styles[disabled].border_color == Color{},
          "A disabled node matches its disabled look and no other state");
    // Theme and sheet rules replace the look, a base rule replacing its state looks too; an override replaces all.
    theme.defaults.rules = {{StyleSelector::of_id("control"), {.border = Edges{3, 3, 3, 3}}}};
    sheet.rules = {{StyleSelector::of_id("control"), {.color = green}}};
    std::vector<StyleDeclarations> overrides(ui->size());
    overrides[control].padding = Edges{};
    styles = take_styles(resolve_styles({ui.get(), &sheet, {{label}}, overrides, &theme, widget}));
    check(styles[control].border == Edges{3, 3, 3, 3} && styles[control].color == green &&
              styles[control].background == green && styles[control].padding == Edges{},
          "Theme rules, sheet rules and overrides outrank the widget look");
    sheet.rules = {{StyleSelector::of_id("control"), {.background = red}}};
    styles = take_styles(resolve_styles({ui.get(), &sheet, {{label}}, {}, nullptr, widget}));
    check(styles[control].background == red, "A sheet base rule outranks a look's hover state");
    // A parent state look matches the parent's states: the label shows its control's focus, and not its own.
    auto part_defaults = widget;
    part_defaults[control + 1] = {{},
                                  std::make_shared<const WidgetLook>(WidgetLook{
                                      .states = {{{.focus = true}, {.border_color = green}, {}, StateSubject::parent},
                                                 {{.hover = true}, {.color = red}, {}}}})};
    sheet.rules.clear();
    styles = take_styles(resolve_styles({ui.get(), &sheet, {{}, {}, ui->find("control")}, {}, nullptr, part_defaults}));
    check(styles[control + 1].border_color == green, "A parent state look follows the owner's focus");
    styles = take_styles(resolve_styles({ui.get(), &sheet, {{}, {}, label}, {}, nullptr, part_defaults}));
    check(styles[control + 1].border_color == Color{}, "A parent state look ignores the node's own focus");
    styles = take_styles(resolve_styles({ui.get(), &sheet, {{label}}, {}, nullptr, part_defaults}));
    check(styles[control + 1].color == red, "A state look without parent still matches the node");
    // An owner state look matches the owner the widget default names, above the parent, or the parent without one.
    const auto owned = [&](std::optional<std::uint32_t> owner) {
        auto owned_defaults = widget;
        owned_defaults[control + 1] = {
            {},
            std::make_shared<const WidgetLook>(
                WidgetLook{.states = {{{.focus = true}, {.border_color = green}, {}, StateSubject::owner}}}),
            owner};
        return owned_defaults;
    };
    const auto root = ui->root();
    styles = take_styles(resolve_styles({ui.get(), &sheet, {{}, {}, root}, {}, nullptr, owned(root.index)}));
    check(styles[control + 1].border_color == green, "An owner state look follows the owner above the parent");
    styles =
        take_styles(resolve_styles({ui.get(), &sheet, {{}, {}, ui->find("control")}, {}, nullptr, owned(root.index)}));
    check(styles[control + 1].border_color == Color{}, "An owner state look ignores the parent's focus");
    styles = take_styles(resolve_styles({ui.get(), &sheet, {{}, {}, ui->find("control")}, {}, nullptr, owned({})}));
    check(styles[control + 1].border_color == green, "An owner state look without an owner follows the parent");
    // Equal looks compare equal; nodes share one look by pointer.
    check(WidgetDefault(StyleDeclarations{}, look()) == WidgetDefault(StyleDeclarations{}, shared) &&
              WidgetDefault(StyleDeclarations{}, shared) != WidgetDefault(StyleDeclarations{}),
          "Widget defaults compare their looks by value");
}

void look_diagnostics() {
    const auto ui = tree();
    StyleSheet sheet;
    const auto control = std::to_string(ui->find("control")->index);
    const auto with = [&](WidgetLook value, const Theme* theme = nullptr) {
        return resolve_styles(
            {ui.get(), &sheet, {}, {}, theme, defaults(*ui, std::make_shared<const WidgetLook>(value))});
    };
    const auto at = "/defaults/" + control + "/look";
    auto result = with({.variables = {bind("shade", "fill", red)}});
    check(!result && has(result.diagnostics, "theme_property", at + "/variables/0/property"),
          "An unknown look property is located at the first node with the look");
    result = with({.states = {{{.hover = true}, {}, {bind("background", "fill", 2.f)}}}});
    check(!result && has(result.diagnostics, "theme_type", at + "/states/0/variables/0/variable/fallback"),
          "A state look's fallback of another type is rejected");
    result = with({.declarations = {.opacity = 2.f}});
    check(!result && has(result.diagnostics, "out_of_range", at + "/declarations/opacity"),
          "A look's literal declarations are checked");
    Theme theme;
    theme.variables = {{"fill", ThemeValue{4.f}}};
    result = with({.variables = {bind("background", "fill", red)}}, &theme);
    check(!result && has(result.diagnostics, "theme_type", at + "/variables/0/variable"),
          "A theme variable of another type rejects the resolution, and the fallback cannot hide it");
    check(has(validate(StyleInput{ui.get(),
                                  &sheet,
                                  {},
                                  {},
                                  &theme,
                                  defaults(*ui, std::make_shared<const WidgetLook>(
                                                    WidgetLook{.variables = {bind("background", "fill", red)}}))}),
              "theme_type", at + "/variables/0/variable"),
          "validate(StyleInput) reports what resolution rejects");
    // A widget default names an ancestor as its owner.
    const auto label = ui->children(*ui->find("control")).front().index;
    for (const auto owner : {label, ui->find("disabled")->index, std::uint32_t{99}}) {
        auto owned = defaults(*ui, nullptr);
        owned[label].owner = owner;
        check(has(validate(StyleInput{ui.get(), &sheet, {}, {}, nullptr, owned}), "default_owner",
                  "/defaults/" + std::to_string(label) + "/owner"),
              "An owner that is not an ancestor of the node is rejected");
    }
    auto owned = defaults(*ui, nullptr);
    owned[label].owner = 0;
    check(validate(StyleInput{ui.get(), &sheet, {}, {}, nullptr, owned}).empty(), "An ancestor owner is accepted");
}
} // namespace

int main() {
    try {
        tokens_and_palettes();
        font_roles_in_palettes();
        look_resolution();
        look_diagnostics();
        std::cout << "Widget token and look checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
