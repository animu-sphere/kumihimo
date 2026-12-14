#pragma once

#include <map>
#include <string>
#include <variant>

namespace kumihimo {

// Object references are distinct from strings; the host publishes the permitted IDs.
struct CommandObjectId {
    std::string value;
    bool operator==(const CommandObjectId&) const = default;
};
using CommandValue = std::variant<bool, double, std::string, CommandObjectId>;
using CommandArguments = std::map<std::string, CommandValue, std::less<>>;

} // namespace kumihimo
