#include <kumihimo/snapshot/snapshot_bundle.hpp>
#include <charconv>
#include <string>

namespace kumihimo {
namespace {

const JsonValue* field(const JsonValue& value, std::string_view key) {
    const auto* object = std::get_if<JsonValue::Object>(&value.value);
    if (!object) return nullptr;
    const auto found = object->find(key);
    return found == object->end() ? nullptr : &found->second;
}
const JsonValue::Array* list(const JsonValue* value) {
    return value ? std::get_if<JsonValue::Array>(&value->value) : nullptr;
}
std::optional<double> real(const JsonValue* value) {
    const auto* number = value ? std::get_if<double>(&value->value) : nullptr;
    return number ? std::optional(*number) : std::nullopt;
}
std::string text(const JsonValue* value) {
    const auto* string = value ? std::get_if<std::string>(&value->value) : nullptr;
    return string ? *string : std::string();
}
// Layout numbers were written from floats; print them as the floats they were.
std::string number(std::optional<double> value, std::string_view absent) {
    if (!value) return std::string(absent);
    std::array<char, 32> buffer{};
    const auto [end, ec] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), float(*value));
    return ec == std::errc{} ? std::string(buffer.data(), end) : std::string(absent);
}

std::string axis(const JsonValue& a, std::string_view name) {
    const auto source = text(field(a, "source"));
    const auto available = number(real(field(a, "available")), "an indefinite size");
    const auto requested = number(real(field(a, "requested")), "?");
    const auto natural = number(real(field(a, "natural")), "?");
    const auto min = number(real(field(a, "min")), "?");
    const auto max = number(real(field(a, "max")), "none");
    std::string why;
    if (source == "fixed")
        why = "a fixed size of " + requested;
    else if (source == "percent")
        why = requested + ", a percentage of the available " + available;
    else if (source == "min_content")
        why = "its min-content width " + requested;
    else if (source == "max_content")
        why = "its max-content width " + requested;
    else if (source == "fit_content")
        why = "fit-content: the available " + available + " kept between " + min + " and " + max;
    else if (source == "aspect_ratio")
        why = requested + " from its other axis through the aspect ratio";
    else if (source == "content")
        why = "its content, " + natural;
    else if (source == "viewport")
        why = "the root filling the viewport's " + available;
    else if (source == "stretched")
        why = "stretched by its parent from " + requested;
    else if (source == "grown")
        why = "grown from " + requested + " along its parent's main axis";
    else if (source == "shrunk")
        why = "shrunk from " + requested + " along its parent's main axis";
    else if (source == "offsets")
        why = "between its offsets in a containing box of " + available;
    else if (source == "layer")
        why = "fitted from " + requested + " to the viewport boundary or its anchor";
    else if (source == "narrowed")
        why = "narrowed from " + requested + " to its parent's room, not below its min-content width";
    else
        why = source;
    const auto limited = field(a, "limited");
    if (limited && limited->value == JsonValue{true}.value) {
        const auto r = real(field(a, "requested")).value_or(0);
        why += r < real(field(a, "min")).value_or(0) ? "; its minimum " + min + " raised " + requested
                                                     : "; its maximum " + max + " lowered " + requested;
    }
    return "  " + std::string(name) + " " + number(real(field(a, "size")), "?") + ": " + why + " (available " +
           available + ", natural " + natural + ", min " + min + ", max " + max + ")\n";
}

Result<std::string> failure(std::string code, std::string path, std::string message) {
    return {std::nullopt, {{std::move(code), Severity::error, std::move(path), std::move(message)}}};
}

} // namespace

Result<std::string> explain_snapshot_layout(const LoadedSnapshotBundle& bundle, std::string_view node,
                                            std::optional<std::uint64_t> generation) {
    if (bundle.generations.empty()) return failure("not_found", "/generation", "The bundle lists no generation.");
    const LoadedSnapshotGeneration* g = &bundle.generations.back();
    if (generation) {
        g = nullptr;
        for (const auto& listed : bundle.generations)
            if (listed.generation == *generation) g = &listed;
        if (!g)
            return failure("not_found", "/generation",
                           "The bundle does not list generation " + std::to_string(*generation) + ".");
    }
    const auto* nodes = list(field(g->layout, "nodes"));
    const JsonValue* found = nullptr;
    std::size_t index = 0;
    for (std::size_t i = 0; nodes && i < nodes->size(); ++i) {
        const auto& entry = (*nodes)[i];
        const auto id = field(entry, "id");
        const bool by_id = id && std::holds_alternative<std::string>(id->value) && text(id) == node;
        if (by_id || (node.starts_with('#') && node.substr(1) == std::to_string(i))) {
            found = &entry;
            index = i;
            break;
        }
    }
    const auto label = "g" + std::to_string(g->generation) + " node " + std::to_string(index);
    if (!found)
        return failure("not_found", "/node",
                       "Generation " + std::to_string(g->generation) + " has no node \"" + std::string(node) +
                           "\"; name an author ID or #<preorder index>.");
    const auto* explanation = field(*found, "explanation");
    if (!explanation) {
        const auto* displayed = field(*found, "displayed");
        return failure("unexplained", "/node",
                       displayed && displayed->value == JsonValue{false}.value
                           ? label + " is not displayed and has no size."
                           : label + " has no explanation; capture the bundle with layout explanations.");
    }
    const auto* id = field(*found, "id");
    std::string out = label + (id && std::holds_alternative<std::string>(id->value) ? " \"" + text(id) + "\"" : "") +
                      " (" + text(field(*found, "kind")) + ")";
    if (const auto* box = list(field(*found, "border_box")); box && box->size() == 4)
        out += ": border box " + number(real(&(*box)[2]), "?") + " x " + number(real(&(*box)[3]), "?");
    out += "\n";
    if (const auto* width = field(*explanation, "width")) out += axis(*width, "width");
    if (const auto* height = field(*explanation, "height")) out += axis(*height, "height");
    out += "  text measurements: " + number(real(field(*explanation, "measures")), "0") + "\n";
    if (const auto* issues = list(field(*explanation, "issues")))
        for (const auto& issue : *issues)
            out += "  warning " + text(field(issue, "code")) + " at " + text(field(issue, "path")) + ": " +
                   text(field(issue, "message")) + "\n";
    return {std::move(out), {}};
}

} // namespace kumihimo
