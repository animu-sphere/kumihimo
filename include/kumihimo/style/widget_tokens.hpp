#pragma once

#include <kumihimo/style/font_roles.hpp>
#include <kumihimo/style/style_sheet.hpp>
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace kumihimo {

// The semantic tokens widget looks read: theme variables of these names, which a `.kumihimo` view reads with
// token(<name>) too. Colors are Color; the geometry tokens are floats, except control_padding and surface_padding,
// which are Edges. Geometry is the same in both palettes. The elevations are std::optional<BoxShadow>, empty for none.
enum class WidgetToken : std::uint8_t {
    canvas,             // The window's background.
    surface,            // A panel or card on the canvas.
    control,            // A control's fill, such as a Button's.
    control_hover,      // A control's fill under the pointer.
    control_pressed,    // A control's fill while pressed.
    border,             // A subtle border, such as a control's outline.
    border_strong,      // A border a control needs to be told apart from its surface.
    text,               // Body text.
    text_secondary,     // Supporting text.
    text_muted,         // Captions and placeholders.
    text_disabled,      // The text of a disabled control.
    accent,             // The emphasis color, such as a selection or a primary action.
    on_accent,          // Text on an accent fill.
    focus,              // The focused control's indicator.
    selection,          // A selected row's fill, under body text.
    knob,               // A thumb that moves along a track, such as a Switch's or a Slider's: light in both palettes.
    control_radius,     // A control's corner radius, in logical units.
    control_padding,    // The space inside a control around its content, in logical units.
    control_height,     // A single-line control's minimum height, such as a Button's.
    control_gap,        // The space between a control's own parts, such as a Button's icon and label.
    gap_small,          // The space between closely related items, such as the lines of one group.
    gap,                // The space between the items of a group, such as a card's rows.
    gap_large,          // The space between groups, such as cards.
    surface_radius,     // A surface's corner radius, such as a card's or a panel's.
    surface_padding,    // The space inside a surface around its content.
    elevation_raised,   // The shadow of a small part above its control, such as a Slider's thumb.
    elevation_floating, // The shadow of a card that floats over the content, such as a Popup, a Dialog or a toast.
};
inline constexpr std::size_t widget_token_count = 27;
inline constexpr std::array<WidgetToken, widget_token_count> all_widget_tokens{WidgetToken::canvas,
                                                                               WidgetToken::surface,
                                                                               WidgetToken::control,
                                                                               WidgetToken::control_hover,
                                                                               WidgetToken::control_pressed,
                                                                               WidgetToken::border,
                                                                               WidgetToken::border_strong,
                                                                               WidgetToken::text,
                                                                               WidgetToken::text_secondary,
                                                                               WidgetToken::text_muted,
                                                                               WidgetToken::text_disabled,
                                                                               WidgetToken::accent,
                                                                               WidgetToken::on_accent,
                                                                               WidgetToken::focus,
                                                                               WidgetToken::selection,
                                                                               WidgetToken::knob,
                                                                               WidgetToken::control_radius,
                                                                               WidgetToken::control_padding,
                                                                               WidgetToken::control_height,
                                                                               WidgetToken::control_gap,
                                                                               WidgetToken::gap_small,
                                                                               WidgetToken::gap,
                                                                               WidgetToken::gap_large,
                                                                               WidgetToken::surface_radius,
                                                                               WidgetToken::surface_padding,
                                                                               WidgetToken::elevation_raised,
                                                                               WidgetToken::elevation_floating};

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

// A font role's size and weight in the default look, which widget looks bind a node's text to: the size and weight
// variables of the role, font_role_size_variable and font_role_weight_variable, falling back to these.
ThemeReference font_role_size_reference(FontRole);
ThemeReference font_role_weight_reference(FontRole);

// A theme holding every token's variable with its default or dark value, the size and weight variables of the
// default font roles, and for each of those roles a rule binding its class's text size and weight to them. The font
// of a role is the host's, so these rules leave the font as inherited until set_font_roles replaces them. Switching
// between the two changes only colors and shadows, which move no box: widgets read the same tokens in both. A host adds its own variables and
// rules, such as its fonts, or replaces some tokens, such as the accent of its brand.
Theme default_theme();
Theme dark_theme();
// Sets the token's variable in the theme, replacing a variable of that name. The theme validates the value's type
// when it resolves, as it does any variable.
void set_token(Theme&, WidgetToken, ThemeValue);

} // namespace kumihimo
