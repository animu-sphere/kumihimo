#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace kumihimo {

inline constexpr std::size_t max_command_parameters = 64;
inline constexpr std::size_t max_command_string_bytes = 4096;
inline constexpr std::size_t max_command_list_items = 256;
// How deeply list and record parameters nest, counting the outermost parameter as 1.
inline constexpr std::size_t max_command_parameter_depth = 8;

// Object references are distinct from strings; the host publishes the permitted IDs.
struct CommandObjectId {
    std::string value;
    bool operator==(const CommandObjectId&) const = default;
};
struct CommandValue;
// Argument values by parameter name; a record value's fields by field name.
using CommandArguments = std::map<std::string, CommandValue, std::less<>>;
// The items of a list parameter's value, each of the type its item describes, in order.
struct CommandList {
    std::vector<CommandValue> items;
    bool operator==(const CommandList&) const;
};
// The fields of a record parameter's value by name; an optional field without a default may be absent.
struct CommandRecord {
    CommandArguments fields;
    bool operator==(const CommandRecord&) const;
};
// One argument: a bool, a finite number, a string, an object reference, a list or a record.
struct CommandValue : std::variant<bool, double, std::string, CommandObjectId, CommandList, CommandRecord> {
    using variant::variant;
    using variant::operator=;
    const variant& base() const noexcept { return *this; }
    bool operator==(const CommandValue& other) const { return base() == other.base(); }
};
inline bool CommandList::operator==(const CommandList& other) const { return items == other.items; }
inline bool CommandRecord::operator==(const CommandRecord& other) const { return fields == other.fields; }

enum class CommandParameterType : std::uint8_t { boolean, number, string, enumeration, object_id, list, record };
struct CommandParameter {
    std::string name; // [a-z][a-z0-9_]*
    CommandParameterType type = CommandParameterType::boolean;
    // False makes the parameter, or a record's field, optional: without a default an absent one stays absent.
    bool required = true;
    std::optional<CommandValue> default_value;
    std::optional<double> minimum; // Inclusive number bounds; absent means unbounded.
    std::optional<double> maximum;
    std::size_t max_bytes = max_command_string_bytes; // String/object ID bound.
    std::vector<std::string> choices;                 // Nonempty, unique UTF-8 values for enumeration only.
    // A record's fields, or for a list exactly one entry, whose name is unused, describing every item; empty for
    // the other types.
    std::vector<CommandParameter> fields;
    std::size_t max_items = max_command_list_items; // A list's item bound.
    bool operator==(const CommandParameter&) const = default;
};

} // namespace kumihimo
