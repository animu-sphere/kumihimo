#pragma once

#include "protocol.hpp"
#include <stop_token>

namespace kumihimo::agent_rpc::detail {

// One connection's bytes. One thread reads while another writes.
class Channel {
public:
    virtual ~Channel() = default;
    // Waits for at least one byte; 0 at the end of the input, after a failure or once stopped.
    virtual std::size_t read(char* data, std::size_t size) = 0;
    // Writes all of it; false after a failure or once stopped.
    virtual bool write(std::string_view) = 0;
};

// Serves one connection. A stop ends the call without waiting for the host's thread: a message it has not started is
// taken back.
void serve(agent::RequestQueue&, Channel&, Protocol&, const Limits&, const std::stop_token& stop = {});
void serve(agent::RequestQueue&, Protocol&, std::istream&, std::ostream&, const Limits&);
void serve_stdio(agent::RequestQueue&, Protocol&, const Limits&);

} // namespace kumihimo::agent_rpc::detail
