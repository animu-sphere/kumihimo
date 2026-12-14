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

// Object references are distinct from strings; the host publishes the permitted IDs.
struct CommandObjectId {
    std::string value;
    bool operator==(const CommandObjectId&) const = default;
};
using CommandValue = std::variant<bool, double, std::string, CommandObjectId>;
using CommandArguments = std::map<std::string, CommandValue, std::less<>>;
enum class CommandParameterType : std::uint8_t { boolean, number, string, enumeration, object_id };
struct CommandParameter {
    std::string name; // [a-z][a-z0-9_]*
    CommandParameterType type = CommandParameterType::boolean;
    bool required = true;
    std::optional<CommandValue> default_value;
    std::optional<double> minimum; // Inclusive number bounds; absent means unbounded.
    std::optional<double> maximum;
    std::size_t max_bytes = max_command_string_bytes; // String/object ID bound.
    std::vector<std::string> choices;                 // Nonempty, unique UTF-8 values for enumeration only.
    bool operator==(const CommandParameter&) const = default;
};

} // namespace kumihimo
