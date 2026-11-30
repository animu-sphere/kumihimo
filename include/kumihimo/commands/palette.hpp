#pragma once

#include <kumihimo/commands/commands.hpp>
#include <span>

namespace kumihimo {

inline constexpr std::size_t max_palette_shortcut_bytes = 128;

// One host-declared palette command: an exact command ID and the shortcut text the host shows beside
// it. The text is presentation only; routing stays with the host or CommandShortcuts.
struct PaletteCommand {
    std::string command;
    std::string shortcut;
    bool operator==(const PaletteCommand&) const = default;
};
// Why an entry matched the query, from the strongest match to the weakest. Entries are ordered by
// this tier, then by declaration order.
enum class PaletteMatch : std::uint8_t {
    all,          // Empty query: every entry, in declaration order.
    label_prefix, // The label starts with the query.
    word_prefix,  // A later word of the label starts with the query.
    label,        // The label contains the query.
    category,     // "<category> <label>" contains the query.
    description,  // The description or the command ID contains the query.
    fuzzy,        // The query's non-space characters appear in order in the label.
};
struct PaletteEntry {
    CommandInfo command; // Descriptor and state from the snapshot.
    std::string shortcut;
    PaletteMatch match = PaletteMatch::all;
    // A required parameter has no default, so invoking the command needs arguments the palette
    // does not collect.
    bool needs_arguments = false;
    bool operator==(const PaletteEntry&) const = default;
};

// The declared commands the snapshot can discover that match `query`, ranked by PaletteMatch and then
// by declaration order, so a host can put recently used commands first. Matching ignores leading and
// trailing ASCII whitespace of the query and compares ASCII letters case-insensitively and every
// other byte exactly. Disabled entries stay in place with their state and disabled reason. A declared
// command the snapshot cannot discover, because it is unknown or unavailable in the snapshot's mode,
// is left out, as discover() leaves it out. Rejects more than max_commands declarations, malformed or
// repeated command IDs, shortcut text that is not valid UTF-8 within max_palette_shortcut_bytes, and a
// query that is not valid UTF-8 within max_command_string_bytes. No callback runs; the same snapshot,
// declarations and query always give the same entries, for a person typing and an agent searching.
Result<std::vector<PaletteEntry>> search_palette(const CommandSnapshot&, std::span<const PaletteCommand>,
                                                 std::string_view query);

} // namespace kumihimo
