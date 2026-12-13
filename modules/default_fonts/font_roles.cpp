#include <kumihimo/default_fonts/default_fonts.hpp>
#include <kumihimo/default_fonts/font_roles.hpp>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace kumihimo::default_fonts {
namespace {

Result<FontRoles> failed(std::vector<Diagnostic> diagnostics, const std::string& prefix) {
    for (auto& diagnostic : diagnostics) diagnostic.path.insert(0, prefix);
    return {std::nullopt, std::move(diagnostics)};
}

} // namespace

Result<FontRoles> register_default_fonts(FontRegistrar& registrar, const DefaultFontIds& ids) {
    const auto all = fonts();
    if (ids.first_face.value > std::numeric_limits<std::uint32_t>::max() - (all.size() - 1))
        return {std::nullopt,
                {{.code = "out_of_range",
                  .severity = Severity::error,
                  .path = "/first_face",
                  .message = "Leave room for every embedded face after first_face."}}};
    std::vector<std::pair<std::string, std::vector<FontFamilyFace>>> families;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& record = all[i];
        const FontId id{ids.first_face.value + static_cast<std::uint32_t>(i)};
        const auto bytes = reinterpret_cast<const std::byte*>(record.data.data());
        if (auto diagnostics = registrar.set_face(id, {bytes, bytes + record.data.size()}); !diagnostics.empty())
            return failed(std::move(diagnostics), "/faces/" + std::string(record.id));
        if (families.empty() || families.back().first != record.family)
            families.push_back({std::string(record.family), {}});
        families.back().second.push_back({id, record.weight});
    }
    for (std::size_t i = 0; i < families.size(); ++i)
        if (auto diagnostics = registrar.set_family(families[i].first, families[i].second); !diagnostics.empty())
            return failed(std::move(diagnostics), "/families/" + std::to_string(i));
    const std::pair<const char*, std::pair<FontId, const char*>> aliases[] = {{"ui", {ids.ui, "Inter"}},
                                                                              {"mono", {ids.mono, "JetBrains Mono"}}};
    for (const auto& [name, binding] : aliases)
        if (auto diagnostics = registrar.set_alias(binding.first, name, {binding.second}); !diagnostics.empty())
            return failed(std::move(diagnostics), std::string("/aliases/") + name);
    return {default_font_roles(ids.ui, ids.mono), {}};
}

} // namespace kumihimo::default_fonts
