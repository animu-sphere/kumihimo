#include <kumihimo/default_fonts/japanese_fonts.hpp>
#include "../../src/detail/sha256.hpp"
#include <limits>
#include <string>
#include <utility>

namespace kumihimo::default_fonts {
namespace {

std::vector<Diagnostic> prefixed(std::vector<Diagnostic> diagnostics, const std::string& prefix) {
    for (auto& diagnostic : diagnostics) diagnostic.path.insert(0, prefix);
    return diagnostics;
}

} // namespace

std::vector<Diagnostic> register_japanese_fonts(FontRegistrar& registrar, const JapaneseFontFiles& files,
                                                const JapaneseFontIds& ids) {
    const std::span<const std::byte> data[] = {files.regular, files.bold};
    const auto records = japanese_fonts().first(std::size(data)); // JapaneseFontFiles names every record.
    std::vector<Diagnostic> problems;
    if (ids.first_face.value > std::numeric_limits<std::uint32_t>::max() - (records.size() - 1))
        problems.push_back({.code = "out_of_range",
                            .severity = Severity::error,
                            .path = "/first_face",
                            .message = "Leave room for every pack face after first_face."});
    for (std::size_t i = 0; i < records.size(); ++i) {
        const auto& record = records[i];
        const auto bytes = data[i];
        const bool same =
            bytes.size() == record.bytes &&
            detail::sha256_hex({reinterpret_cast<const char*>(bytes.data()), bytes.size()}) == record.sha256;
        if (!same)
            problems.push_back({.code = "font_pack_mismatch",
                                .severity = Severity::error,
                                .path = "/files/" + std::string(record.id),
                                .message = "Supply " + std::string(record.file) + " of " + std::string(record.family) +
                                           " " + std::string(record.version) +
                                           ", whose size and SHA-256 the manifest records."});
    }
    const std::pair<const char*, const char*> aliases[] = {{"ui", "Inter"}, {"mono", "JetBrains Mono"}};
    for (const auto& [name, latin] : aliases)
        if (!registrar.find_alias(name))
            problems.push_back({.code = "unknown_font",
                                .severity = Severity::error,
                                .path = std::string("/aliases/") + name,
                                .message = std::string("Register the default fonts first: the alias '") + name +
                                           "' over " + latin + " does not exist."});
    if (!problems.empty()) return problems;

    std::vector<FontFamilyFace> family;
    for (std::size_t i = 0; i < records.size(); ++i) {
        const FontId id{ids.first_face.value + static_cast<std::uint32_t>(i)};
        if (auto diagnostics = registrar.set_face(id, {data[i].begin(), data[i].end()}); !diagnostics.empty())
            return prefixed(std::move(diagnostics), "/faces/" + std::string(records[i].id));
        family.push_back({id, records[i].weight});
    }
    const std::string japanese(records.front().family);
    if (auto diagnostics = registrar.set_family(japanese, family); !diagnostics.empty())
        return prefixed(std::move(diagnostics), "/families/0");
    for (const auto& [name, latin] : aliases)
        if (auto diagnostics = registrar.set_alias(*registrar.find_alias(name), name, {latin, japanese});
            !diagnostics.empty())
            return prefixed(std::move(diagnostics), std::string("/aliases/") + name);
    return {};
}

} // namespace kumihimo::default_fonts
