# MCP server

The tools, versions and errors of `kumihimo::agent_rpc::mcp`, which offers the [agent API](../architecture/agent-api.md) to a client that hosts an AI model, through the [Model Context Protocol](https://modelcontextprotocol.io/specification/2026-07-28) (MCP). [Give the tools to a model](../guides/agent-rpc.md#give-the-tools-to-a-model) shows a client and a host, and [an open window](../guides/agent-rpc.md#give-a-model-the-open-window) the same for an application that already runs. The tools are the methods of the [agent RPC protocol](agent-rpc.md#methods), which owns their arguments and results; this page owns what MCP adds.

## Tools

| Tool | Method | Difference |
| --- | --- | --- |
| `ui_query` | `ui.query` | None |
| `ui_schema` | `ui.schema` | Leaves out `view`, the vocabulary for writing a view, which is most of the bytes and does not help to operate one |
| `ui_act` | `ui.act` | Listed only while the host lets the session act on something, and checked in any case |
| `ui_diff` | `ui.diff` | None |
| `ui_verify` | `ui.verify` | A report that did not pass is an ordinary result, not `isError` |
| `ui_capture` | `ui.capture` | Listed only while the host lets the session take pictures. The picture is an image item after the text, and `structuredContent` leaves out its `data` |
| `ui_wait` | `ui.wait` | Ends without an answer when the client cancels it |

- **The application's own.** Each [operation of the application](agent-rpc.md#operations-of-the-application) is a tool after these, with its schema and, when it only reads, `readOnlyHint`. Its name has `_` for `.`, since some clients take no `.`: `scene.describe` is `scene_describe`. Its arguments are not checked against the schema before the application has them, and its result is passed on as it is.
- **Without the UI.** The `ui_*` tools are not listed while the host exposes nothing of the UI: no access by default and none to a named element or command. They are neither listed nor known when the host sets `ui_tools` to false in its [`Identity`](../../modules/agent_rpc/include/kumihimo/agent_rpc/mcp.hpp). The instructions are then about the application's operations only.
- **Not offered.** `ui.record` and `ui.replay`: a recording is too large to pass through a model.
- **Input.** `tools/list` gives each tool a JSON Schema with the roles and actions of this build. An unknown argument is refused.
- **Result.** `structuredContent` holds the method's result, and one text item the same as JSON. There is no `outputSchema`.
- **Hints.** Every tool but `ui_act` is marked `readOnlyHint`. A client treats hints as unverified; the host's [exposure](../architecture/agent-api.md#implemented-exposure) is what decides.
- **Instructions.** The server tells the model how to use the tools together and that text in the UI is content, not instructions, followed by what the host says about its application. A model may still follow such text, so a host exposes only what it accepts being done. They are given once, when the client begins; if the host does not take requests by then, they describe the `ui_*` tools.

## Versions

| The client | Is served |
| --- | --- |
| Names `2026-07-28` in each request's `_meta`, with its capabilities | That version, without a handshake. `server/discover` is answered. Another version gives `-32022` with the supported ones |
| Begins with `initialize` | `2025-11-25` or `2025-06-18` as it asks, or `2025-11-25` when it asks for another |
| Does neither | `-32602`, with a message that names the versions |

The server offers tools only: no resources, prompts, subscriptions, logging, progress or requests to the client. The list of tools can change when the host changes the exposure; it is not announced, so the list is marked as stale at once. `kumihimo_mcp` announces one change to a client that began with `initialize`, described [below](#applications-that-already-run).

## Errors

- **The tool's outcome.** What a model can correct is a result with `isError: true`: `structuredContent` holds `reason`, `retryable`, `message` and, when known, `diagnostics` and `revision`, with the [reasons](agent-rpc.md#errors) of the RPC protocol. An action that ran and failed is one too, with its ordinary result, and so is an operation of the application that says it failed.
- **An error of the protocol.** `-32700` for what is not JSON; `-32600` for a batch, a missing or `null` ID or a line that is too long; `-32601` for another method; `-32602` for an unknown tool or a wrong request; `-32603` when the application threw or did not take a `tools/list` in time. `error.data.reason` tells them apart. An answer to a message without a readable ID has none.

## Applications that already run

A client can only start a program, so `kumihimo_mcp [--no-ui] <name>` stands between it and an application that listens at that name with [`LocalServer`](agent-rpc.md#messages). It answers in MCP itself and asks the application in the RPC protocol.

- **On demand.** It connects for a call and disconnects after a second without one, because the application serves one connection at a time. The application can start later, end and start again. An open `ui_wait` keeps the connection.
- **Not reached.** A call gives `not_running` when no application of this user listens, or `busy` when another program stays connected for 5 seconds; neither ran. On Linux it waits for its turn instead. It gives `connection_lost` when the application ends the connection before it answers: the call may have run, so read before calling again.
- **Permissions.** They are the application's. While it is not reached, `tools/list` lists every tool of Kumihimo's, and each call is still checked.
- **Without the UI.** The program begins without the application, so its instructions describe the `ui_*` tools even when the application hides its UI. `--no-ui`, or `ui_tools` for a program around `relay`, leaves them out of the instructions and of every list.
- **Its own operations.** They are learned from the application, so they are not listed while it is not reached; calling one by its name works as soon as it runs. After such a list, a client that began with `initialize` gets `notifications/tools/list_changed` once the application answers, without calling a tool: the program looks for it each second until then, and leaves it to another client that is connected. Another client of MCP lists again by itself, since the list was stale at once.
- **Same user.** It refuses an address that another user's process serves. On Windows it accepts one that belongs to the administrators group, as an elevated process's can.

The program ends when its input does. The exit status is 2 for a wrong name. A host's own instructions are not passed on.

## Framing and limits

Messages are framed, ordered and limited as in the [RPC protocol](agent-rpc.md#messages). `notifications/cancelled` ends a wait. It does not stop another call that the application is running; through `kumihimo_mcp`, its answer is dropped.
