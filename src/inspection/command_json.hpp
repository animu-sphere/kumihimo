#pragma once

#include <kumihimo/commands/commands.hpp>

namespace kumihimo::detail {
// A command's descriptor and state, and an argument or result, as the capability manifest and the agent API write them.
JsonValue write_command_json(const CommandInfo&);
JsonValue write_command_value_json(const CommandValue&);
} // namespace kumihimo::detail
