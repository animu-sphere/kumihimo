#pragma once

#include <kumihimo/agent_rpc/server.hpp>
#include <memory>
#include <string>
#include <string_view>

namespace kumihimo::agent_rpc {

// Where a name's connection is: \\.\pipe\kumihimo.<name> on Windows, and kumihimo.<name>.sock elsewhere, in
// $XDG_RUNTIME_DIR or, without one, in /tmp/kumihimo-<user ID>. Fails with invalid_name unless the name has 1 to 64
// letters, digits, '_', '-' and '.', and does not start with '.'.
Result<std::string> local_address(std::string_view name);

// Lets other processes of the same user connect to an application that is already running, and answers them as serve
// does. One connection is served at a time and the next waits for it. The session behind the queue is the host's and
// outlives a connection, so a client that lost its connection continues from the revision it had.
class LocalServer final {
public:
    // Listens until destroyed, on a thread of its own. The queue must outlive the server. Fails with invalid_name,
    // address_in_use when another process has the name, or listen_failed.
    static Result<std::unique_ptr<LocalServer>> listen(agent::RequestQueue&, std::string_view name, const Limits& = {});
    // Ends the connection and the thread. It does not wait for the queue to be drained, so the thread that drains may
    // destroy the server, but not from within a request.
    ~LocalServer();
    LocalServer(const LocalServer&) = delete;
    LocalServer& operator=(const LocalServer&) = delete;

    const std::string& address() const noexcept;

private:
    struct State;
    explicit LocalServer(std::unique_ptr<State>);
    std::unique_ptr<State> state_;
};

} // namespace kumihimo::agent_rpc
