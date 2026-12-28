#pragma once

#include <kumihimo/agent_rpc/server.hpp>
#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>

// Offers the operations of an agent::Session as tools of the Model Context Protocol (MCP), for a client that hosts an
// AI model. The tools are the ui.* methods of server.hpp and the agent::Operations of the session, and mean the same.
// docs/reference/agent-mcp.md describes them.
namespace kumihimo::agent_rpc::mcp {

// The protocol version in which each request names its own.
inline constexpr std::string_view protocol_version = "2026-07-28";

// How the server introduces itself.
struct Identity {
    std::string name = "kumihimo";
    std::string version = "0";
    std::string instructions; // What the application is for, told to the model after how to use the tools.
};

// As agent_rpc::serve and agent_rpc::serve_stdio, in MCP. Clients of 2026-07-28 are answered request by request, and
// clients that open with initialize in 2025-11-25 or 2025-06-18.
void serve(agent::RequestQueue&, std::istream& in, std::ostream& out, const Identity& = {}, const Limits& = {});
void serve_stdio(agent::RequestQueue&, const Identity& = {}, const Limits& = {});

// Serves MCP for an application that listens at a name with LocalServer, which a client cannot start itself. It
// connects for a call and disconnects soon after the last answer, so the application may start, end and serve others
// meanwhile; a call it cannot reach says so. Blocks its caller until the input ends. The limits are for the client's
// messages; the application's own apply to its answers. Fails with invalid_name.
std::vector<Diagnostic> relay(std::string_view name, std::istream& in, std::ostream& out, const Identity& = {},
                              const Limits& = {});
std::vector<Diagnostic> relay_stdio(std::string_view name, const Identity& = {}, const Limits& = {});

} // namespace kumihimo::agent_rpc::mcp
