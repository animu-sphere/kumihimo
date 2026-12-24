#pragma once

#include <kumihimo/agent/request_queue.hpp>
#include <chrono>
#include <cstdint>
#include <exception>
#include <iosfwd>
#include <string>
#include <string_view>

// Carries the operations of an agent::Session to another process as JSON-RPC 2.0. It adds no operation of its own,
// and nothing listens or reads until the host calls serve. docs/reference/agent-rpc.md describes the methods.
namespace kumihimo::agent_rpc {

inline constexpr std::uint32_t api_version = 1;

struct Limits {
    std::size_t max_message_bytes = std::size_t(8) << 20;  // One line, without its end; a recording is one.
    std::size_t max_response_bytes = std::size_t(8) << 20; // One response line, a batch's included.
    std::size_t max_batch = 32;                            // Requests in one batch.
    // How long a message may wait for the host to drain its queue before it is dropped unrun.
    std::chrono::milliseconds timeout{10000};
    std::size_t max_waits = 8;                  // ui.wait requests of one connection at a time.
    std::chrono::milliseconds max_wait{300000}; // The longest timeout_ms of a ui.wait.
};

struct Reply {
    // One JSON value without a line end; empty when the message asks for no answer, as a notification does.
    std::string text;
    // The first exception application code threw. Its request was answered with internal_error.
    std::exception_ptr thrown;
};

// Answers one message, a request or a batch, on the session's thread. For a host with a transport of its own. It cannot
// wait, so it refuses ui.wait.
Reply handle(agent::Session&, std::string_view message, const Limits& = {});

// Reads one JSON message per line and writes one line for each that has an answer, until the input ends, the output
// fails or the queue closes. Blocks its caller, which is a thread of its own beside the one that drains the queue, and
// writes on another one. The next message is read once the previous one is answered, so a client can send ahead and at
// most one message waits in the queue. Only a ui.wait is answered later, when it ends, and the messages after it are
// read meanwhile; the end of the call takes back the ones still waiting. A last line without its end is taken as cut off and does not run. An exception from
// application code is answered, then leaves RequestQueue::drain on the host's thread.
void serve(agent::RequestQueue&, std::istream& in, std::ostream& out, const Limits& = {});

// serve over the process's standard input and output, which it switches to binary on Windows. Elsewhere it ignores
// SIGPIPE if the host left that at its default, so a client that disappears ends the call and not the process.
// Standard output then belongs to the protocol: the host writes its own messages to standard error.
void serve_stdio(agent::RequestQueue&, const Limits& = {});

} // namespace kumihimo::agent_rpc
