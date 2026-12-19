#pragma once

#include <kumihimo/style/style_sheet.hpp>

namespace kumihimo::detail {
// Syntax checks do not require a variable table. Materialization checks the
// complete candidate, including unused variables and unmatched rules.
std::vector<Diagnostic> validate_theme_bindings(const StyleSheet&);
// A widget look's own declarations and bindings checked without a variable table, located under `path`.
std::vector<Diagnostic> validate_look(const WidgetLook&, const std::string& path);
// A widget look's base and state declarations with their variables applied.
struct PreparedLook {
    StyleDeclarations declarations;
    std::vector<StyleDeclarations> states;
};
struct PreparedStyles {
    std::vector<StyleDeclarations> theme;
    std::vector<StyleDeclarations> sheet;
    std::vector<PreparedLook> looks; // One per LookSite, in order.
};
// A distinct look to materialize and where diagnostics locate it, such as /defaults/3/look.
struct LookSite {
    const WidgetLook* look;
    std::string path;
};
Result<PreparedStyles> prepare_theme(const Theme*, const StyleSheet&, std::span<const LookSite> looks = {});
} // namespace kumihimo::detail
