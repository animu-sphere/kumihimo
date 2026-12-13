#pragma once

#include <kumihimo/style/style_sheet.hpp>
#include <kumihimo/text/text.hpp>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace kumihimo {

// Logical text roles widgets name instead of physical fonts. A role is a font, a size and a
// weight that a theme supplies; C++ elements and `.kumihimo` views name the same roles.
enum class FontRole : std::uint8_t { ui, heading, caption, mono, numeric, icon };
inline constexpr std::array<FontRole, 6> all_font_roles{FontRole::ui,   FontRole::heading, FontRole::caption,
                                                        FontRole::mono, FontRole::numeric, FontRole::icon};

// "ui", "heading", "caption", "mono", "numeric" or "icon": the name a view writes.
std::string_view to_string(FontRole) noexcept;
std::optional<FontRole> find_font_role(std::string_view name) noexcept;
// The class an element naming the role carries, "font-<name>", which the theme's role rule matches.
std::string font_role_class(FontRole);
// The theme variables of a role: "font.<name>" (FontId), "font.<name>.size" (float, logical units per em)
// and "font.<name>.weight" (uint16_t).
std::string font_role_variable(FontRole);
std::string font_role_size_variable(FontRole);
std::string font_role_weight_variable(FontRole);

// What a role resolves to. The font is usually a logical alias, so the weight selects a face of each
// family in its stack, as for any TextStyle.
struct FontRoleStyle {
    FontId font;
    float size = 14;
    std::uint16_t weight = 400;
    bool operator==(const FontRoleStyle&) const = default;
};

// The roles a theme supplies; an absent role has no variables and no rule.
struct FontRoles {
    std::optional<FontRoleStyle> ui;
    std::optional<FontRoleStyle> heading;
    std::optional<FontRoleStyle> caption;
    std::optional<FontRoleStyle> mono;
    std::optional<FontRoleStyle> numeric;
    std::optional<FontRoleStyle> icon;
    std::optional<FontRoleStyle>& operator[](FontRole) noexcept;
    const std::optional<FontRoleStyle>& operator[](FontRole) const noexcept;
    bool operator==(const FontRoles&) const = default;
};

// The default role table over a proportional font `ui` and a monospaced font `mono`: ui 14 at 400,
// heading 18 at 600, caption 12 at 400, mono and numeric `mono` 13 at 400. Icon is absent: an
// application registers its icon face and sets that role itself.
FontRoles default_font_roles(FontId ui, FontId mono);

// Sets each present role in the theme: its three variables, replacing variables of those names, and a
// default rule for its class that binds text/font, text/size and text/weight to them, replacing an
// earlier stateless rule for that class. Roles absent from `roles` are left as the theme has them.
// The theme validates the values when it resolves, as it does any variable.
void set_font_roles(Theme&, const FontRoles& roles);

} // namespace kumihimo
