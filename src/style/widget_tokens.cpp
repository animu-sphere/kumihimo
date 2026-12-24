#include <kumihimo/style/widget_tokens.hpp>
#include <algorithm>
#include <string>

namespace kumihimo {
namespace {
constexpr std::array<std::string_view, widget_token_count> names{"canvas",
                                                                 "surface",
                                                                 "control",
                                                                 "control_hover",
                                                                 "control_pressed",
                                                                 "border",
                                                                 "border_strong",
                                                                 "text",
                                                                 "text_secondary",
                                                                 "text_muted",
                                                                 "text_disabled",
                                                                 "accent",
                                                                 "on_accent",
                                                                 "focus",
                                                                 "selection",
                                                                 "knob",
                                                                 "control_radius",
                                                                 "control_padding",
                                                                 "control_height",
                                                                 "control_gap",
                                                                 "gap_small",
                                                                 "gap",
                                                                 "gap_large",
                                                                 "surface_radius",
                                                                 "surface_padding",
                                                                 "elevation_raised",
                                                                 "elevation_floating"};

// An opaque sRGB color from 0xRRGGBB.
constexpr Color hex(std::uint32_t rgb) {
    return {static_cast<float>((rgb >> 16) & 0xff) / 255.f, static_cast<float>((rgb >> 8) & 0xff) / 255.f,
            static_cast<float>(rgb & 0xff) / 255.f, 1};
}

struct Values {
    std::uint32_t light;
    std::uint32_t dark;
};
// The colors of both palettes, by token, up to and including knob.
constexpr std::array<Values, 16> colors{{
    {0xF7F7F9, 0x111113}, // canvas
    {0xFFFFFF, 0x18181B}, // surface
    {0xEFEFF3, 0x2A2A2F}, // control
    {0xE5E5EB, 0x34343B}, // control_hover
    {0xD9D9E1, 0x3F3F47}, // control_pressed
    {0xE0E0E6, 0x303036}, // border
    {0x858590, 0x777780}, // border_strong
    {0x18181B, 0xF4F4F5}, // text
    {0x52525B, 0xA1A1AA}, // text_secondary
    {0x646470, 0x8B8B96}, // text_muted
    {0xA1A1AA, 0x5C5C66}, // text_disabled
    {0x5558D9, 0xA5A6FF}, // accent
    {0xFFFFFF, 0x18181B}, // on_accent
    {0x5558D9, 0xA5A6FF}, // focus
    {0xE6E6FA, 0x2C2D4F}, // selection
    {0xFFFFFF, 0xF4F4F5}, // knob
}};

// Geometry is the same in both palettes.
ThemeValue value(WidgetToken token, bool dark) {
    switch (token) {
        case WidgetToken::control_radius:
            return 6.f;
        case WidgetToken::control_padding:
            return Edges{5, 12, 5, 12};
        case WidgetToken::control_height:
            return 32.f;
        case WidgetToken::control_gap:
            return 6.f;
        case WidgetToken::gap_small:
            return 4.f;
        case WidgetToken::gap:
            return 8.f;
        case WidgetToken::gap_large:
            return 16.f;
        case WidgetToken::surface_radius:
            return 8.f;
        case WidgetToken::surface_padding:
            return Edges{16, 16, 16, 16};
        // A shadow under a dark surface needs more depth to show.
        case WidgetToken::elevation_raised:
            return std::optional<BoxShadow>{BoxShadow{{0, 1}, 3, {0, 0, 0, dark ? .5f : .3f}}};
        case WidgetToken::elevation_floating:
            return std::optional<BoxShadow>{dark ? BoxShadow{{0, 6}, 16, {0, 0, 0, .5f}}
                                                 : BoxShadow{{0, 4}, 12, {.1f, .14f, .25f, .2f}}};
        default: {
            const auto& pair = colors[static_cast<std::size_t>(token)];
            return hex(dark ? pair.dark : pair.light);
        }
    }
}

// The default role table's size and weight, which needs no font; a role it leaves out, the icon role, takes ui's.
FontRoleStyle role_style(FontRole role) {
    static const auto roles = default_font_roles({}, {});
    return roles[role].value_or(*roles.ui);
}

Theme palette(bool dark) {
    Theme theme;
    theme.variables.reserve(widget_token_count + 2 * all_font_roles.size());
    for (const auto token : all_widget_tokens)
        theme.variables.push_back({std::string(to_string(token)), value(token, dark)});
    // The default roles' sizes and weights, and the rules that bind an element naming a role to them; the role's
    // font stays the host's to set.
    const auto roles = default_font_roles({}, {});
    for (const auto role : all_font_roles) {
        const auto& style = roles[role];
        if (!style) continue;
        const auto size = font_role_size_variable(role), weight = font_role_weight_variable(role);
        theme.variables.push_back({size, ThemeValue{style->size}});
        theme.variables.push_back({weight, ThemeValue{style->weight}});
        theme.defaults.rules.push_back(
            {.selector = StyleSelector::of_class(font_role_class(role)),
             .variables = {{"text/size", {size, std::nullopt}}, {"text/weight", {weight, std::nullopt}}}});
    }
    return theme;
}
} // namespace

std::string_view to_string(WidgetToken token) noexcept { return names[static_cast<std::size_t>(token)]; }

std::optional<WidgetToken> find_widget_token(std::string_view name) noexcept {
    const auto found = std::find(names.begin(), names.end(), name);
    if (found == names.end()) return std::nullopt;
    return all_widget_tokens[static_cast<std::size_t>(found - names.begin())];
}

ThemeValue default_token_value(WidgetToken token) { return value(token, false); }
ThemeValue dark_token_value(WidgetToken token) { return value(token, true); }
ThemeReference token_reference(WidgetToken token) {
    return {std::string(to_string(token)), default_token_value(token)};
}

ThemeReference font_role_size_reference(FontRole role) {
    return {font_role_size_variable(role), ThemeValue{role_style(role).size}};
}
ThemeReference font_role_weight_reference(FontRole role) {
    return {font_role_weight_variable(role), ThemeValue{role_style(role).weight}};
}

Theme default_theme() { return palette(false); }
Theme dark_theme() { return palette(true); }

void set_token(Theme& theme, WidgetToken token, ThemeValue value) {
    const auto name = to_string(token);
    const auto found = std::find_if(theme.variables.begin(), theme.variables.end(),
                                    [&](const ThemeVariable& variable) { return variable.name == name; });
    if (found != theme.variables.end())
        found->value = std::move(value);
    else
        theme.variables.push_back({std::string(name), std::move(value)});
}

} // namespace kumihimo
