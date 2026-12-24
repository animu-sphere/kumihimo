# Agent API and external protocols

> Partly implemented: the [agent API](../architecture/agent-api.md) and its [JSON-RPC adapter](../architecture/agent-api.md#implemented-json-rpc-adapter) over stdio. The rest is a proposed design, which the [backlog](../roadmap/backlog.md#p2--agent-experience) owns. Method names, fields and error codes here are illustrative until an owner test fixes them.

## Problem

An agent, a test runner or an IDE can already read what a Kumihimo UI means and compare two of its states, but only from files that a tool writes after a scripted scenario. In process it can now find a control in a running UI and operate it. It can also ask what changed since it last looked, under permissions its host decides, and do all of this from a process that started the application. It cannot yet connect to one already running, wait for a change or verify what it did. The goal is one interface for that loop: discover, understand, operate, observe, verify and replay.

The interface is a C++ API first. JSON-RPC and MCP carry it to other processes and add no operation of their own, because a protocol defines messages, not what an operation means, who may run it or when it has finished.

## What exists and what is missing

| Need | Reuse | Missing |
| --- | --- | --- |
| Read the UI | [Semantic snapshots](../architecture/semantics.md#implemented-semantic-snapshot-contract) and [inspection](../architecture/inspection.md#implemented-prototype-capture-and-target-resolution) | Reading layout and properties through a session |
| Find and operate a control | [Queries, actions and outcomes](../architecture/agent-api.md#implemented-queries-and-actions) | Connecting to an application already running |
| See what changed and what is possible | [Revisions, changes and the schema](../architecture/agent-api.md#implemented-revisions-and-schema) | Being told of changes; application components in the schema, from the [shared widget schema](../roadmap/backlog.md#p1--custom-widgets-and-extensibility) |
| Verify | [Invariants](../architecture/inspection.md#implemented-in-process-ui-invariant-boundary), [snapshot bundles](../architecture/inspection.md#implemented-snapshot-bundle-tooling) and [Replay](../architecture/replay.md), all without a window | Reaching them from another process |

## Layers

```text
MCP client          IDE / CLI / test runner
     |                        |
MCP adapter           JSON-RPC adapter -- stdio, later local IPC
     |                        |
     +------- agent API ------+
                  |
     session, exposure, dispatch to the UI thread
                  |
        runtime facade -> host application
```

- The agent API depends on the runtime. The runtime and core never depend on the agent API, a protocol or a transport, and a build without them loses nothing else.
- The JSON-RPC adapter and its transports are an optional module. The MCP adapter is another; it can call the agent API directly, so it does not require the JSON-RPC adapter.
- The host creates the session and decides whether to connect a transport at all. Nothing listens by default.

## Queries and actions

The [implemented](../architecture/agent-api.md#implemented-queries-and-actions) vocabulary stays small and fixed: a protocol adds no method for each widget, because an entry lists the actions it accepts. Still proposed:

- `set_value` on Slider, SplitPane and ColorPicker areas, once they have [range semantics](../roadmap/backlog.md#p1--accessibility-and-os-integration).
- Targets by coordinates, as a last resort, only for a consumer that needs them.

## Sessions and dispatch

[Exposure and the request queue](../architecture/agent-api.md#implemented-exposure) are implemented. A client does not resend an action whose response was lost without reading first, since neither a timeout nor a lost connection undoes anything. Closing a session drops its queued requests and subscriptions.

## Exposure and permission

Beyond the [implemented exposure](../architecture/agent-api.md#implemented-exposure):

- Requests that need a person's confirmation. Until then a host gives such a command `read` access.
- Profiles for a transport to start from: **read only**, **interactive** (the actions the host permits) or **authoring** (source edits and reload within permitted roots). Operations with outside effects, such as deleting a file, are permitted one by one, not by a profile.
- Captures and notifications leave sensitive values out as reads and changes do.
- Text shown in the UI is data. Nothing it says changes a session's permissions, and an adapter marks it as content rather than instructions where its protocol allows.
- Source edits stay within permitted roots after resolving `..` and links.
- An audit record holds the session, operation, target and outcome, without sensitive values.
- The exposure for agents is separate from the one for [operating system accessibility](../architecture/semantics.md#accessibility-and-automation-boundary).
- Every external schema carries its own version.

## JSON-RPC adapter

The [protocol reference](../reference/agent-rpc.md) owns the implemented methods. Still proposed:

| Method | Purpose |
| --- | --- |
| `ui.subscribe`, `ui.unsubscribe`, `ui.wait` | Change notifications; waiting for a condition |
| `ui.capture`, `ui.verify`, `ui.replay` | Snapshot bundles, invariants and replay |
| `ui.source`, `ui.reload` | Source locations and [live reload](live-reload.md#development-connection) |

No method calls an arbitrary function or runs code.

## Transports

- **Local IPC** comes next, beside the implemented stdio, for connecting to a GUI already running: a named pipe on Windows and a Unix domain socket elsewhere, open to the same user only, with the message boundary, ownership and shutdown written down.
- **TCP, HTTP and WebSocket** stay out until a consumer needs them and authentication, encryption and auditing are designed.

## Subscriptions and waiting

A subscription sends semantic changes from one revision to the next, filtered by scope and change kind. It merges changes a slow reader has not taken and falls back to `resync_required` rather than growing. A wait checks its condition at once, then after each revision, until it holds, times out or is cancelled, so a change between the read and the wait is not missed.

## MCP adapter

Tools such as `ui_inspect`, `ui_query`, `ui_act`, `ui_schema`, `ui_diff` and `ui_verify` map to the agent API, starting as a stdio server. The adapter follows the [MCP specification](https://modelcontextprotocol.io/specification) version it pins when work starts, including its initialization, capability negotiation, tool schemas and errors; the JSON-RPC methods above are not MCP by themselves. Tool input schemas come from the same schema as `ui.schema`. Tools a session may not use are not listed, and are still checked when called.

## Verified edits

An agent's edit to UI sources is a candidate that is validated, previewed, verified and then committed or rejected, through the [live reload transaction](live-reload.md#live-reload-transaction) and [source-aware editing](kumihimo-language.md#path-finder-and-agents). Rejecting a candidate restores the UI definition; it does not undo what the application did meanwhile.

## Open decisions

- How a request that needs a person's confirmation is reported while it waits.

## Promotion criteria

The API is promoted once a person's input and an agent's action on the same reference application give the same accepted state in an owner test. Each protocol is promoted on its own, when a client in another process completes discover, query, act and diff against that application.
