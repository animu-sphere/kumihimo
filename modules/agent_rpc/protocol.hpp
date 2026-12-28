#pragma once

#include <kumihimo/agent_rpc/mcp.hpp>
#include <kumihimo/agent_rpc/server.hpp>
#include <kumihimo/ui/document.hpp>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace kumihimo::agent_rpc::detail {

struct Error {
    int code = 0;
    std::string reason;
    std::string message;
    bool retryable = false; // Whether the same intent can succeed after reading the UI again.
    std::vector<Diagnostic> diagnostics;
    std::optional<std::uint64_t> revision;        // The present one, when the session was asked.
    std::optional<JsonValue::Object> result = {}; // Of an operation that ran and failed.
};

struct Call;
// How a protocol spells the answers to a call.
class Format {
public:
    virtual ~Format() = default;
    virtual std::string result(const Call&, JsonValue::Object) const = 0;
    virtual std::string error(const Call&, const Error&) const = 0;
};
// Turns a method's result into the one another protocol gives.
using Shape = std::function<JsonValue::Object(JsonValue::Object)>;

// One request of a message, or why it is not one.
struct Call {
    JsonValue id;              // null when it could not be read.
    bool notification = false; // Valid, but without an ID, so it is never answered.
    std::string method;
    JsonValue::Object params;
    std::optional<Error> error; // Already refused.
    Shape shape;
    std::shared_ptr<const Format> format; // Plain JSON-RPC when empty.
};
struct Message {
    std::vector<Call> calls;
    bool batch = false;
    std::optional<std::string> ready; // The answer, when it needs no session; empty for none.
    std::optional<JsonValue> cancels; // The ID of an earlier request that nobody waits for any more.
    std::optional<JsonValue> ends;    // The ID of a wait that ends now, as if its time had run out.
};

// Reads the lines of one connection, in order and on one thread.
class Protocol {
public:
    virtual ~Protocol() = default;
    virtual Message read(std::string_view line, const Limits&) = 0;
    // A line that could not be kept.
    virtual Message refused(Error) = 0;
    // A notice for the client that it was given a list of methods that is no longer right; empty when it takes none.
    virtual std::string relist() const { return {}; }
};
// With `relists`, clients are told that relist() can come.
std::unique_ptr<Protocol> mcp_protocol(const mcp::Identity&, bool relists = false);
class JsonRpc final : public Protocol {
public:
    Message read(std::string_view line, const Limits&) override;
    Message refused(Error) override;
};

// The code of an operation that ran and failed, whose Error has its result.
inline constexpr int operation_failed = -32007;

// Reads a message without a session, so on any thread.
Message parse(std::string_view, const Limits&);
// Runs a method of agent.capabilities; a refusal is thrown as an Error.
JsonValue::Object run_method(std::string_view name, agent::Session&, const JsonValue::Object& params, const Limits&);
Reply answer(agent::Session&, const Message&, const Limits&);
// A ui.wait on its own, which serve answers when it ends.
struct Wait {
    std::chrono::milliseconds timeout{};
    // The answer once the wait is over. An exception from the application is kept in the reply.
    std::function<std::optional<Reply>(agent::Session&)> check;
    std::string timed_out; // The answer when the time runs out first.
};
// Nothing for any other message; an error for a wait that cannot begin is left to answer().
std::optional<Wait> read_wait(const Message&, const Limits&);
// Answers every request that would have run with one error.
std::string refuse(const Message&, const Error&);
// For a message whose bytes were not kept.
Error too_large(const Limits&);
Error timed_out();
Error busy();
Error closed();
// The members of an error that a client branches on.
JsonValue::Object error_data(const Error&);
void write(std::string&, const JsonValue&);

} // namespace kumihimo::agent_rpc::detail
