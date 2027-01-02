#pragma once

// Fallback stacks, families and logical aliases of docs/architecture/text.md, shared by
// the text services in the optional font modules so both register and select faces alike.
// The service owns its faces and passes `has_face` for them. Header-only: the modules
// include it from the source tree.

#include <kumihimo/text/text.hpp>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace kumihimo::detail {

// Family and alias names: case-sensitive UTF-8 of 1..256 bytes without ASCII controls.
inline std::vector<Diagnostic> validate_font_name(std::string_view name, std::string path) {
    if (name.empty() || name.size() > 256)
        return {
            {"invalid_font_name", Severity::error, std::move(path), "Expected a font name of 1..256 UTF-8 bytes.", {}}};
    auto errors = validate_text_input(name, {});
    for (auto& error : errors) error.path = path;
    if (std::any_of(name.begin(), name.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
        errors.push_back(
            {"invalid_font_name", Severity::error, std::move(path), "Font names cannot contain ASCII controls.", {}});
    return errors;
}

class FontRegistry {
public:
    // The faces one shaping call uses: the primary face supplies glyphs and line metrics,
    // and the others, in order, the clusters it cannot map.
    struct Selection {
        FontId primary;
        std::vector<FontId> fallbacks;
    };

    // TextShaper::shaping_revision of the service. No two registries of a process share a value, so a service that
    // takes the place of another at the same address is told apart.
    std::uint64_t revision() const { return revision_; }
    // Another registration, here or of a face by the service, that can change what text shapes to.
    void changed() { revision_ = next_revision(); }

    bool is_alias(FontId font) const { return aliases_.contains(font.value); }

    // Diagnostic for set_face on an alias FontId.
    static Diagnostic alias_conflict() {
        return {"font_id_conflict",
                Severity::error,
                "/font",
                "This FontId names a logical alias; use a distinct concrete face FontId.",
                {}};
    }

    template<class HasFace>
    std::vector<Diagnostic> set_fallback(FontId font, std::vector<FontId> fallbacks, const HasFace& has_face) {
        const auto unknown = [](FontId id, std::string path) {
            return Diagnostic{"unknown_font",
                              Severity::error,
                              std::move(path),
                              "No face is registered for FontId " + std::to_string(id.value) + "; call set_face first.",
                              {}};
        };
        std::vector<Diagnostic> errors;
        if (!has_face(font)) errors.push_back(unknown(font, "/font"));
        for (std::size_t i = 0; i < fallbacks.size(); ++i) {
            auto path = "/fallback/" + std::to_string(i);
            const auto earlier = fallbacks.begin() + static_cast<std::ptrdiff_t>(i);
            if (fallbacks[i] == font || std::find(fallbacks.begin(), earlier, fallbacks[i]) != earlier)
                errors.push_back({"duplicate_font",
                                  Severity::error,
                                  std::move(path),
                                  "FontId " + std::to_string(fallbacks[i].value) + " already appears in this stack.",
                                  {}});
            else if (!has_face(fallbacks[i]))
                errors.push_back(unknown(fallbacks[i], std::move(path)));
        }
        if (!errors.empty()) return errors;
        if (fallbacks.empty())
            fallbacks_.erase(font.value);
        else
            fallbacks_.insert_or_assign(font.value, std::move(fallbacks));
        changed();
        return {};
    }

    template<class HasFace>
    std::vector<Diagnostic> set_family(std::string name, std::vector<FontFamilyFace> faces, const HasFace& has_face) {
        auto errors = validate_font_name(name, "/name");
        if (faces.empty() || faces.size() > 64) {
            errors.push_back(
                {"out_of_range", Severity::error, "/faces", "Expected 1..64 weighted concrete faces.", {}});
            return errors;
        }
        for (std::size_t i = 0; i < faces.size(); ++i) {
            const auto path = "/faces/" + std::to_string(i);
            if (!has_face(faces[i].font))
                errors.push_back({"unknown_font",
                                  Severity::error,
                                  path + "/font",
                                  "Register this concrete face with set_face first.",
                                  {}});
            if (faces[i].weight < 1 || faces[i].weight > 1000)
                errors.push_back({"out_of_range",
                                  Severity::error,
                                  path + "/weight",
                                  "Expected a declared weight in [1, 1000].",
                                  {}});
            const auto earlier = faces.begin() + static_cast<std::ptrdiff_t>(i);
            if (std::any_of(faces.begin(), earlier, [&](const auto& entry) { return entry.weight == faces[i].weight; }))
                errors.push_back({"duplicate_font_weight",
                                  Severity::error,
                                  path + "/weight",
                                  "Each family weight must appear once.",
                                  {}});
        }
        if (!errors.empty()) return errors;
        families_.insert_or_assign(std::move(name), std::move(faces));
        changed();
        return {};
    }

    // `is_face` says whether `font` already names a concrete face of the service.
    std::vector<Diagnostic> set_alias(FontId font, std::string name, std::vector<std::string> families, bool is_face) {
        auto errors = validate_font_name(name, "/name");
        if (is_face)
            errors.push_back({"font_id_conflict",
                              Severity::error,
                              "/font",
                              "This FontId names a concrete face; use a distinct alias FontId.",
                              {}});
        const auto previous = aliases_.find(font.value);
        if (previous != aliases_.end() && previous->second.name != name)
            errors.push_back({"font_alias_conflict",
                              Severity::error,
                              "/name",
                              "A logical FontId keeps its original alias name.",
                              {}});
        const auto named = find_alias(name);
        if (named && *named != font)
            errors.push_back({"font_alias_conflict",
                              Severity::error,
                              "/name",
                              "This alias name already belongs to another FontId.",
                              {}});
        if (families.empty() || families.size() > 64) {
            errors.push_back(
                {"out_of_range", Severity::error, "/families", "Expected 1..64 distinct registered families.", {}});
            return errors;
        }
        for (std::size_t i = 0; i < families.size(); ++i) {
            auto path = "/families/" + std::to_string(i);
            auto invalid = validate_font_name(families[i], path);
            errors.insert(errors.end(), std::make_move_iterator(invalid.begin()),
                          std::make_move_iterator(invalid.end()));
            const auto earlier = families.begin() + static_cast<std::ptrdiff_t>(i);
            if (std::find(families.begin(), earlier, families[i]) != earlier)
                errors.push_back({"duplicate_font_family",
                                  Severity::error,
                                  std::move(path),
                                  "Each family must appear once in an alias stack.",
                                  {}});
            else if (!families_.contains(families[i]))
                errors.push_back({"unknown_font_family",
                                  Severity::error,
                                  std::move(path),
                                  "Register this family with set_family first.",
                                  {}});
        }
        if (!errors.empty()) return errors;
        aliases_.insert_or_assign(font.value, Alias{std::move(name), std::move(families)});
        changed();
        return {};
    }

    std::optional<FontId> find_alias(std::string_view name) const {
        for (const auto& [id, alias] : aliases_)
            if (alias.name == name) return FontId{id};
        return std::nullopt;
    }

    // An alias selects the nearest declared weight of each family, the lower on a tie, and
    // ignores concrete-face fallback stacks; repeated selected faces are tried once. Any other
    // FontId is its own primary face with its fallback stack. The primary may name no face.
    Selection select(const TextStyle& style) const {
        const auto alias = aliases_.find(style.font.value);
        if (alias == aliases_.end()) {
            const auto stack = fallbacks_.find(style.font.value);
            return {style.font, stack == fallbacks_.end() ? std::vector<FontId>{} : stack->second};
        }
        std::vector<FontId> selected;
        for (const auto& name : alias->second.families) {
            const auto& family = families_.at(name);
            const auto best = std::min_element(family.begin(), family.end(), [&](const auto& a, const auto& b) {
                const auto da = std::abs(static_cast<int>(a.weight) - style.weight);
                const auto db = std::abs(static_cast<int>(b.weight) - style.weight);
                return da < db || (da == db && a.weight < b.weight);
            });
            if (std::find(selected.begin(), selected.end(), best->font) == selected.end())
                selected.push_back(best->font);
        }
        return {selected.front(), {std::next(selected.begin()), selected.end()}};
    }

    // TextShaper::face_stack of the service.
    std::vector<FontId> face_stack(const TextStyle& style) const {
        auto selected = select(style);
        selected.fallbacks.insert(selected.fallbacks.begin(), selected.primary);
        return std::move(selected.fallbacks);
    }

private:
    static std::uint64_t next_revision() {
        static std::atomic<std::uint64_t> last{0};
        return ++last;
    }
    std::uint64_t revision_ = next_revision();
    struct Alias {
        std::string name;
        std::vector<std::string> families;
    };
    std::unordered_map<std::uint32_t, std::vector<FontId>> fallbacks_;
    std::unordered_map<std::string, std::vector<FontFamilyFace>> families_;
    std::unordered_map<std::uint32_t, Alias> aliases_;
};

} // namespace kumihimo::detail
