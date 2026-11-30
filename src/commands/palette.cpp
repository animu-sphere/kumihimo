#include <kumihimo/commands/palette.hpp>
#include "../ui/json_detail.hpp"
#include <algorithm>
#include <set>

namespace kumihimo {
namespace {
char fold(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
bool alphanumeric(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           static_cast<unsigned char>(c) >= 0x80;
}
std::string_view trim(std::string_view text) {
    while (!text.empty() && space(text.front())) text.remove_prefix(1);
    while (!text.empty() && space(text.back())) text.remove_suffix(1);
    return text;
}
bool starts_at(std::string_view text, std::size_t at, std::string_view query) {
    if (text.size() - at < query.size()) return false;
    for (std::size_t i = 0; i < query.size(); ++i)
        if (fold(text[at + i]) != fold(query[i])) return false;
    return true;
}
bool contains(std::string_view text, std::string_view query) {
    if (query.size() > text.size()) return false;
    for (std::size_t at = 0; at + query.size() <= text.size(); ++at)
        if (starts_at(text, at, query)) return true;
    return false;
}
// A later word of `label` starts with the query: a match after a byte that is not an ASCII letter or
// digit and not part of a UTF-8 sequence.
bool word_prefix(std::string_view label, std::string_view query) {
    for (std::size_t at = 1; at < label.size(); ++at)
        if (!alphanumeric(label[at - 1]) && starts_at(label, at, query)) return true;
    return false;
}
// The length of the UTF-8 sequence starting with a lead byte of valid text.
std::size_t sequence(unsigned char lead) { return lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4; }
// Every non-space scalar of the query appears in order in `text`, comparing whole UTF-8 sequences.
bool fuzzy(std::string_view text, std::string_view query) {
    std::size_t at = 0;
    for (std::size_t i = 0; i < query.size();) {
        const auto length = sequence(static_cast<unsigned char>(query[i]));
        const auto scalar = query.substr(i, length);
        i += length;
        if (scalar.size() == 1 && space(scalar.front())) continue;
        bool found = false;
        while (at < text.size()) {
            const auto step = sequence(static_cast<unsigned char>(text[at]));
            const bool same = step == scalar.size() && starts_at(text, at, scalar);
            at += step;
            if (same) {
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    return true;
}
std::optional<PaletteMatch> classify(const CommandDescriptor& descriptor, std::string_view query) {
    if (query.empty()) return PaletteMatch::all;
    const auto& label = descriptor.label;
    if (starts_at(label, 0, query)) return PaletteMatch::label_prefix;
    if (word_prefix(label, query)) return PaletteMatch::word_prefix;
    if (contains(label, query)) return PaletteMatch::label;
    const auto named = descriptor.category.empty() ? label : descriptor.category + " " + label;
    if (contains(named, query)) return PaletteMatch::category;
    if (contains(descriptor.description, query) || contains(descriptor.id, query)) return PaletteMatch::description;
    if (fuzzy(label, query)) return PaletteMatch::fuzzy;
    return std::nullopt;
}
bool command_id(std::string_view id) {
    if (id.empty() || id.size() > 128) return false;
    bool dot = false;
    bool start = true;
    for (const char c : id) {
        if (c == '.') {
            if (start) return false;
            dot = start = true;
            continue;
        }
        if (start ? !(c >= 'a' && c <= 'z') : !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
            return false;
        start = false;
    }
    return dot && !start;
}
} // namespace

Result<std::vector<PaletteEntry>> search_palette(const CommandSnapshot& snapshot,
                                                 std::span<const PaletteCommand> commands, std::string_view query) {
    std::vector<Diagnostic> errors;
    const auto error = [&](std::string code, std::string path, std::string message) {
        errors.push_back({std::move(code), Severity::error, std::move(path), std::move(message)});
    };
    if (commands.size() > max_commands) {
        error("out_of_range", "/commands", "Declare at most 1024 palette commands.");
        return {std::nullopt, std::move(errors)};
    }
    if (query.size() > max_command_string_bytes)
        error("out_of_range", "/query", "Keep the query within 4096 bytes.");
    else if (!detail::valid_utf8(query))
        error("invalid_utf8", "/query", "Supply the query as valid UTF-8.");
    std::set<std::string_view> seen;
    for (std::size_t i = 0; i < commands.size(); ++i) {
        const auto path = "/commands/" + std::to_string(i);
        const auto& declared = commands[i];
        if (!command_id(declared.command))
            error("invalid_identifier", path + "/command",
                  "Use at least two dot-separated lower-case identifier segments, within 128 bytes.");
        else if (!seen.insert(declared.command).second)
            error("duplicate_command", path + "/command", "Declare each palette command once.");
        if (declared.shortcut.size() > max_palette_shortcut_bytes)
            error("out_of_range", path + "/shortcut", "Keep the shortcut text within 128 bytes.");
        else if (!detail::valid_utf8(declared.shortcut))
            error("invalid_utf8", path + "/shortcut", "Supply the shortcut text as valid UTF-8.");
    }
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    const auto trimmed = trim(query);
    std::vector<PaletteEntry> entries;
    for (const auto& declared : commands) {
        auto info = snapshot.lookup(declared.command);
        if (!info) continue; // Unknown and unavailable commands are left out, as discover() leaves them out.
        const auto match = classify(info.value->descriptor, trimmed);
        if (!match) continue;
        const auto& parameters = info.value->descriptor.parameters;
        const bool needs_arguments = std::any_of(parameters.begin(), parameters.end(), [](const CommandParameter& p) {
            return p.required && !p.default_value;
        });
        entries.push_back({std::move(*info.value), declared.shortcut, *match, needs_arguments});
    }
    std::stable_sort(entries.begin(), entries.end(),
                     [](const PaletteEntry& a, const PaletteEntry& b) { return a.match < b.match; });
    return {std::move(entries), {}};
}

} // namespace kumihimo
