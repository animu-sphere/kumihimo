#include <kumihimo/style/font_roles.hpp>
#include <algorithm>

namespace kumihimo {

std::string_view to_string(FontRole role) noexcept {
    switch (role) {
        case FontRole::ui:
            return "ui";
        case FontRole::heading:
            return "heading";
        case FontRole::caption:
            return "caption";
        case FontRole::mono:
            return "mono";
        case FontRole::numeric:
            return "numeric";
        case FontRole::icon:
            return "icon";
    }
    return "ui";
}

std::optional<FontRole> find_font_role(std::string_view name) noexcept {
    for (const auto role : all_font_roles)
        if (to_string(role) == name) return role;
    return std::nullopt;
}

std::string font_role_class(FontRole role) { return "font-" + std::string(to_string(role)); }
std::string font_role_variable(FontRole role) { return "font." + std::string(to_string(role)); }
std::string font_role_size_variable(FontRole role) { return font_role_variable(role) + ".size"; }
std::string font_role_weight_variable(FontRole role) { return font_role_variable(role) + ".weight"; }

std::optional<FontRoleStyle>& FontRoles::operator[](FontRole role) noexcept {
    switch (role) {
        case FontRole::ui:
            return ui;
        case FontRole::heading:
            return heading;
        case FontRole::caption:
            return caption;
        case FontRole::mono:
            return mono;
        case FontRole::numeric:
            return numeric;
        case FontRole::icon:
            return icon;
    }
    return ui;
}
const std::optional<FontRoleStyle>& FontRoles::operator[](FontRole role) const noexcept {
    return const_cast<FontRoles&>(*this)[role];
}

FontRoles default_font_roles(FontId ui, FontId mono) {
    FontRoles roles;
    roles.ui = FontRoleStyle{ui, 14, 400};
    roles.heading = FontRoleStyle{ui, 18, 600};
    roles.caption = FontRoleStyle{ui, 12, 400};
    roles.mono = FontRoleStyle{mono, 13, 400};
    roles.numeric = FontRoleStyle{mono, 13, 400};
    return roles;
}

void set_font_roles(Theme& theme, const FontRoles& roles) {
    for (const auto role : all_font_roles) {
        const auto& style = roles[role];
        if (!style) continue;
        const auto font = font_role_variable(role), size = font_role_size_variable(role),
                   weight = font_role_weight_variable(role), selector = font_role_class(role);
        std::erase_if(theme.variables, [&](const ThemeVariable& variable) {
            return variable.name == font || variable.name == size || variable.name == weight;
        });
        theme.variables.push_back({font, ThemeValue{style->font}});
        theme.variables.push_back({size, ThemeValue{style->size}});
        theme.variables.push_back({weight, ThemeValue{style->weight}});
        std::erase_if(theme.defaults.rules, [&](const StyleRule& rule) {
            return rule.selector.kind == StyleSelector::Kind::class_name && rule.selector.name == selector &&
                   !rule.selector.states.any();
        });
        theme.defaults.rules.push_back({.selector = StyleSelector::of_class(selector),
                                        .variables = {{"text/font", {font, std::nullopt}},
                                                      {"text/size", {size, std::nullopt}},
                                                      {"text/weight", {weight, std::nullopt}}}});
    }
}

} // namespace kumihimo
