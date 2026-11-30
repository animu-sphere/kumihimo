#pragma once

#include <kumihimo/commands/execution.hpp>

namespace kumihimo::detail {
std::vector<Diagnostic> validate_command_outcome(const CommandOutcome&);
CommandOutcome command_host_exception(std::string_view message);
} // namespace kumihimo::detail
