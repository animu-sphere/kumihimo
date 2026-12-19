#pragma once

#include <kumihimo/style/style_sheet.hpp>
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace kumihimo {

// The semantic tokens widget looks read: theme variables of these names, which a `.kumihimo` view reads with
// token(<name>) too. Colors are Color; control_radius is a float and control_padding is Edges.
enum class WidgetToken : std::uint8_t {
    canvas,          // The window's background.
    surface,         // A panel or card on the canvas.
    control,         // A control's fill, such as a Button's.
    control_hover,   // A control's fill under the pointer.
    control_pressed, // A control's fill while pressed.
    border,          // A subtle border, such as a control's outline.
    border_strong,   // A border a control needs to be told apart from its surface.
    text,            // Body text.
    text_secondary,  // Supporting text.
    text_muted,      // Captions and placeholders.
    text_disabled,   // The text of a disabled control.
    accent,          // The emphasis color, such as a selection or a primary action.
    on_accent,       // Text on an accent fill.
    focus,           // The focused control's indicator.
    control_radius,  // A control's corner radius, in logical units.
    control_padding, // The space inside a control around its content, in logical units.
};
inline constexpr std::size_t widget_token_count = 16;
inline constexpr std::array<WidgetToken, widget_token_count> all_widget_tokens{
    WidgetToken::canvas,          WidgetToken::surface,    WidgetToken::control,        WidgetToken::control_hover,
    WidgetToken::control_pressed, WidgetToken::border,     WidgetToken::border_strong,  WidgetToken::text,
    WidgetToken::text_secondary,  WidgetToken::text_muted, WidgetToken::text_disabled,  WidgetToken::accent,
    WidgetToken::on_accent,       WidgetToken::focus,      WidgetToken::control_radius, WidgetToken::control_padding};

// The theme variable's name, the enumerator's own, such as "control_hover".
std::string_view to_string(WidgetToken) noexcept;
std::optional<WidgetToken> find_widget_token(std::string_view name) noexcept;

// The token's value in the default look, which every widget look's reference falls back to, so a host without a
// theme, or with a theme that leaves the token out, shows it.
ThemeValue default_token_value(WidgetToken);
// The token's value in the dark palette.
ThemeValue dark_token_value(WidgetToken);
// A reference to the token's variable whose fallback is its default value: what a widget look binds.
ThemeReference token_reference(WidgetToken);

// A theme holding every token's variable with its default or dark value, and no rules. Switching between them
// changes only the values: widgets read the same tokens in both. A host adds its own variables and rules, such as
// font roles, or replaces some tokens, such as the accent of its brand.
Theme default_theme();
Theme dark_theme();
// Sets the token's variable in the theme, replacing a variable of that name. The theme validates the value's type
// when it resolves, as it does any variable.
void set_token(Theme&, WidgetToken, ThemeValue);

} // namespace kumihimo
