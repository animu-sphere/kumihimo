#pragma once

#include <kumihimo/agent_rpc/server.hpp>
#include <kumihimo/ui/document.hpp>
#include <optional>
#include <vector>

namespace kumihimo::agent_rpc::detail {

struct Error {
    int code = 0;
    std::string reason;
    std::string message;
    bool retryable = false; // Whether the same intent can succeed after reading the UI again.
    std::vector<Diagnostic> diagnostics;
    std::optional<std::uint64_t> revision; // The present one, when the session was asked.
};

// One request of a message, or why it is not one.
struct Call {
    JsonValue id;              // null when it could not be read.
    bool notification = false; // Valid, but without an ID, so it is never answered.
    std::string method;
    JsonValue::Object params;
    std::optional<Error> error; // Already refused.
};
struct Message {
    std::vector<Call> calls;
    bool batch = false;
};

// Reads a message without a session, so on any thread.
Message parse(std::string_view, const Limits&);
Reply answer(agent::Session&, const Message&, const Limits&);
// Answers every request that would have run with one error.
std::string refuse(const Message&, const Error&);
// For a message whose bytes were not kept.
Error too_large(const Limits&);
Error timed_out();
Error busy();
Error closed();

} // namespace kumihimo::agent_rpc::detail
