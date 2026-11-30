#include <kumihimo/commands/palette.hpp>
#include "../check.hpp"
#include <iostream>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;

namespace {
template<class T> T take(Result<T> result) {
    if (!result) {
        std::string message;
        for (const auto& error : result.diagnostics)
            message += error.code + " at " + error.path + ": " + error.message + "\n";
        throw std::runtime_error(message);
    }
    return std::move(*result.value);
}
CommandSnapshot snapshot(CommandMode mode = CommandMode::production) {
    std::vector<CommandDescriptor> descriptors{
        {"file.open", "Open file", "Open a document from disk.", "File"},
        {"file.save", "Save", "Write the document.", "File"},
        {"view.zoom_in", "Zoom in", "", "View"},
        {"view.toggle_grid", "Toggle grid", "Show or hide the grid.", "View"},
        {"edit.find", "Find in files", "Search every open document.", "Edit"},
        {.id = "node.create",
         .label = "Create node",
         .category = "Node",
         .parameters = {{.name = "kind", .type = CommandParameterType::string}}},
        {.id = "node.duplicate",
         .label = "Duplicate node",
         .category = "Node",
         .parameters = {{.name = "count", .type = CommandParameterType::number, .default_value = 1.0}}},
        {"view.cafe", "Caf\xc3\xa9 cr\xc3\xa8me", "", "View"},
        {.id = "dev.reload", .label = "Reload UI", .availability = CommandAvailability::development},
    };
    CommandStates states;
    for (const auto& descriptor : descriptors) states.emplace(descriptor.id, CommandState{true});
    states["file.save"] = {false, false, "Nothing changed."};
    return take(
        CommandSnapshot::publish(take(CommandRegistry::create(std::move(descriptors))), 1, mode, std::move(states)));
}
const std::vector<PaletteCommand> declared{
    {"file.open", "Ctrl+O"}, {"file.save", "Ctrl+S"}, {"view.zoom_in"}, {"view.toggle_grid"}, {"edit.find"},
    {"node.create"},         {"node.duplicate"},      {"view.cafe"},    {"dev.reload"},       {"missing.command"}};
std::vector<std::string> ids(const std::vector<PaletteEntry>& entries) {
    std::vector<std::string> result;
    for (const auto& entry : entries) result.push_back(entry.command.descriptor.id);
    return result;
}
using Ids = std::vector<std::string>;

void listing() {
    const auto commands = snapshot();
    const auto entries = take(search_palette(commands, declared, ""));
    // Unknown and development-only commands are left out in production, as discover() leaves them out.
    check(ids(entries) == Ids{"file.open", "file.save", "view.zoom_in", "view.toggle_grid", "edit.find", "node.create",
                              "node.duplicate", "view.cafe"},
          "An empty query must list every discoverable declared command in declaration order");
    for (const auto& entry : entries) check(entry.match == PaletteMatch::all, "An empty query matches everything");
    check(entries[0].shortcut == "Ctrl+O" && entries[2].shortcut.empty(), "Shortcut text must be kept");
    check(!entries[1].command.state.enabled && entries[1].command.state.disabled_reason == "Nothing changed." &&
              entries[1].command.descriptor.label == "Save",
          "A disabled command must stay listed with its state");
    check(entries[5].needs_arguments && !entries[6].needs_arguments && !entries[0].needs_arguments,
          "Only a required parameter without a default needs arguments");
    const auto development = take(search_palette(snapshot(CommandMode::development), declared, ""));
    check(ids(development).back() == "dev.reload", "A development snapshot must list development commands");
    check(take(search_palette(commands, declared, " \t ")) == entries, "A blank query must list everything");
    check(take(search_palette(commands, std::vector<PaletteCommand>{}, "save")).empty(),
          "No declarations list nothing");
}

void ranking() {
    const auto commands = snapshot();
    const auto search = [&](std::string_view query) { return take(search_palette(commands, declared, query)); };
    // Each tier, ignoring ASCII case and surrounding whitespace.
    auto entries = search("  ZOOM ");
    check(ids(entries) == Ids{"view.zoom_in"} && entries[0].match == PaletteMatch::label_prefix, "Label prefix");
    entries = search("grid");
    check(ids(entries) == Ids{"view.toggle_grid"} && entries[0].match == PaletteMatch::word_prefix, "Word prefix");
    entries = search("ggle");
    check(ids(entries) == Ids{"view.toggle_grid"} && entries[0].match == PaletteMatch::label, "Label substring");
    entries = search("view zoom");
    check(ids(entries) == Ids{"view.zoom_in"} && entries[0].match == PaletteMatch::category, "Category and label");
    entries = search("disk");
    check(ids(entries) == Ids{"file.open"} && entries[0].match == PaletteMatch::description, "Description");
    entries = search("file.op");
    check(ids(entries) == Ids{"file.open"} && entries[0].match == PaletteMatch::description, "Command ID");
    entries = search("tgrd");
    check(ids(entries) == Ids{"view.toggle_grid"} && entries[0].match == PaletteMatch::fuzzy, "Fuzzy label");
    check(search("zzz").empty(), "Nothing must match an unrelated query");

    // Tiers order the result; declaration order breaks ties. A disabled entry is not demoted.
    entries = search("fi");
    check(ids(entries) == Ids{"edit.find", "file.open", "file.save"} &&
              entries[0].match == PaletteMatch::label_prefix && entries[1].match == PaletteMatch::word_prefix &&
              entries[2].match == PaletteMatch::category,
          "Stronger matches must come first");
    entries = search("node");
    check(ids(entries) == Ids{"node.create", "node.duplicate"} && entries[0].match == PaletteMatch::word_prefix,
          "Equal matches must keep declaration order");
    entries = search("s");
    check(ids(entries).front() == "file.save" && !entries.front().command.state.enabled,
          "A disabled label prefix must still rank first");

    // Non-ASCII bytes compare exactly, without case folding, and fuzzy matching steps over whole characters.
    check(ids(search("CAF\xc3\xa9")) == Ids{"view.cafe"}, "ASCII folding must keep UTF-8 bytes exact");
    check(search("caf\xc3\x89").empty(), "Non-ASCII letters must not fold");
    entries = search("c\xc3\xa8m");
    check(ids(entries) == Ids{"view.cafe"} && entries[0].match == PaletteMatch::fuzzy,
          "Fuzzy matching must compare whole UTF-8 characters");

    // The same snapshot, declarations and query always give the same entries.
    check(search("fi") == search("fi") && search("") == search(""), "Search must be deterministic");
}

void rejection() {
    const auto commands = snapshot();
    const auto rejected = [&](std::vector<PaletteCommand> list, std::string_view query, std::string_view code,
                              std::string_view path) {
        const auto result = search_palette(commands, list, query);
        check(!result && has(result.diagnostics, code, path),
              std::string("Expected ") + std::string(code) + " at " + std::string(path));
    };
    rejected({{"file.open"}, {"file.open"}}, "", "duplicate_command", "/commands/1/command");
    rejected({{"Bad"}}, "", "invalid_identifier", "/commands/0/command");
    rejected({{"single"}}, "", "invalid_identifier", "/commands/0/command");
    rejected({{"file..open"}}, "", "invalid_identifier", "/commands/0/command");
    rejected({{"file.open", "\xff"}}, "", "invalid_utf8", "/commands/0/shortcut");
    rejected({{"file.open", std::string(max_palette_shortcut_bytes + 1, 'k')}}, "", "out_of_range",
             "/commands/0/shortcut");
    rejected({{"file.open"}}, "\xc3", "invalid_utf8", "/query");
    rejected({{"file.open"}}, std::string(max_command_string_bytes + 1, 'q'), "out_of_range", "/query");
    rejected(std::vector<PaletteCommand>(max_commands + 1, {"file.open"}), "", "out_of_range", "/commands");
    const std::vector<PaletteCommand> bounded{{"file.open", std::string(max_palette_shortcut_bytes, 'k')}};
    check(static_cast<bool>(search_palette(commands, bounded, std::string(max_command_string_bytes, 'q'))),
          "Bounds must be inclusive");
}
} // namespace

int main() {
    try {
        listing();
        ranking();
        rejection();
        std::cout << "Command palette listing, ranking and rejection checks passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
