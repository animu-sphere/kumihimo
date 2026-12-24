# MCP server

The tools, versions and errors of `kumihimo::agent_rpc::mcp`, which offers the [agent API](../architecture/agent-api.md) to a client that hosts an AI model, through the [Model Context Protocol](https://modelcontextprotocol.io/specification/2026-07-28) (MCP). [Give the tools to a model](../guides/agent-rpc.md#give-the-tools-to-a-model) shows a client and a host. The tools are the methods of the [agent RPC protocol](agent-rpc.md#methods), which owns their arguments and results; this page owns what MCP adds.

## Tools

| Tool | Method | Difference |
| --- | --- | --- |
| `ui_query` | `ui.query` | None |
| `ui_schema` | `ui.schema` | Leaves out `view`, the vocabulary for writing a view, which is most of the bytes and does not help to operate one |
| `ui_act` | `ui.act` | Listed only while the host lets the session act on something, and checked in any case |
| `ui_diff` | `ui.diff` | None |
| `ui_wait` | `ui.wait` | Ends without an answer when the client cancels it |

- **Input.** `tools/list` gives each tool a JSON Schema with the roles and actions of this build. An unknown argument is refused.
- **Result.** `structuredContent` holds the method's result, and one text item the same as JSON. There is no `outputSchema`.
- **Hints.** Every tool but `ui_act` is marked `readOnlyHint`. A client treats hints as unverified; the host's [exposure](../architecture/agent-api.md#implemented-exposure) is what decides.
- **Instructions.** The server tells the model how to use the tools together and that text in the UI is content, not instructions, followed by what the host says about its application. A model may still follow such text, so a host exposes only what it accepts being done.

## Versions

| The client | Is served |
| --- | --- |
| Names `2026-07-28` in each request's `_meta`, with its capabilities | That version, without a handshake. `server/discover` is answered. Another version gives `-32022` with the supported ones |
| Begins with `initialize` | `2025-11-25` or `2025-06-18` as it asks, or `2025-11-25` when it asks for another |
| Does neither | `-32602`, with a message that names the versions |

The server offers tools only: no resources, prompts, subscriptions, logging, progress or requests to the client. The list of tools can change when the host changes the exposure; it is not announced, so the list is marked as stale at once.

## Errors

- **The tool's outcome.** What a model can correct is a result with `isError: true`: `structuredContent` holds `reason`, `retryable`, `message` and, when known, `diagnostics` and `revision`, with the [reasons](agent-rpc.md#errors) of the RPC protocol. An action that ran and failed is one too, with its ordinary result.
- **An error of the protocol.** `-32700` for what is not JSON; `-32600` for a batch, a missing or `null` ID or a line that is too long; `-32601` for another method; `-32602` for an unknown tool or a wrong request; `-32603` when the application threw or did not take a `tools/list` in time. `error.data.reason` tells them apart. An answer to a message without a readable ID has none.

Messages are framed, ordered and limited as in the [RPC protocol](agent-rpc.md#messages). `notifications/cancelled` ends a wait. It does not stop another call, which either has not been read yet or is already running.
