# Agent API and external protocols

> Proposed design, not yet implemented. [Current work](../roadmap/current.md#agent-operation) selects its first slices, up to JSON-RPC over stdio; the [backlog](../roadmap/backlog.md#p2--agent-experience) owns the rest. Method names, fields and error codes here are illustrative until an owner test fixes them.

## Problem

An agent, a test runner or an IDE can already read what a Kumihimo UI means and compare two of its states, but only from files that a tool writes after a scripted scenario. It cannot find a control in a running UI, operate it and see what changed. The goal is one interface for that loop: discover, understand, operate, observe, verify and replay.

The interface is a C++ API first. JSON-RPC and MCP carry it to other processes and add no operation of their own, because a protocol defines messages, not what an operation means, who may run it or when it has finished.

## What exists and what is missing

| Need | Reuse | Missing |
| --- | --- | --- |
| Read the UI | [Semantic snapshots](../architecture/semantics.md#implemented-semantic-snapshot-contract) and [inspection](../architecture/inspection.md#implemented-prototype-capture-and-target-resolution) | A read limited to what the caller may see |
| Find a control | Target resolution by author ID, role and exact name, path or point, giving exactly one element | Queries by state, action or ancestor that return several entries |
| Operate it | `Runtime::activate` and `Runtime::invoke` in the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade), and semantic `activate`, `expand` and `collapse` requests | Focus, value and expansion requests by target through the runtime |
| Know the outcome | [Command outcomes](../architecture/commands.md#implemented-host-execution-and-result-boundary) and located diagnostics | One result for every action, whether or not it runs a command |
| See what changed | [Semantic diff](../architecture/inspection.md#implemented-semantic-diff) of two snapshots | A revision to compare from, with bounded retention |
| Know what is possible | [Capability manifest](../architecture/inspection.md#implemented-capability-manifest), command schemas and the widget kinds `kumihimo_view schema` prints | One schema response, later fed by the [shared widget schema](../roadmap/backlog.md#p1--custom-widgets-and-extensibility) |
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

- **Query.** Filters on author ID, role, name, state, available action and ancestor combine. A query returns every match with its actions and the revision it was read at; no match is an empty result, not an error.
- **Targets.** An action takes exactly one target. Missing, ambiguous, hidden and disabled targets are refused under the [target rules](../architecture/inspection.md#proposed-target-resolution-and-operations). Coordinates are a last resort.
- **Actions.** A small fixed vocabulary, `activate`, `focus`, `set_value`, `expand` and `collapse`, plus running a command by ID with typed arguments. An item, tab or option is selected by its `activate`, as a person selects it. There is no method for each widget: an entry lists the actions it accepts.
- **Same path.** `set_value` makes the request that typing or dragging makes, so the control's command, validation rules and rejection apply. A control accepts it only when its semantic entry carries a value; Slider, SplitPane and ColorPicker areas wait for [range semantics](../roadmap/backlog.md#p1--accessibility-and-os-integration).
- **Result.** Commands run synchronously, so a result reports the actual outcome: succeeded, unchanged, cancelled, failed or refused, with the revision after it, the command's declared result and located diagnostics. Work the host continues later is observed as a later change; a result never claims that it finished.

## Revisions and differences

- A **revision** numbers one settled meaning of the UI within one session. It advances when an accepted presentation changes the semantic snapshot, not on animation frames or restyles that change only paint. It is separate from the frame number and from the command generation, which keeps protecting invocations.
- Every read names its revision, and its contents belong to that revision alone.
- An action can name the revision it was decided on and is then refused as stale if the UI has changed since. Without one, the target is resolved when the action runs.
- `diff` compares a retained revision with the present one through the implemented semantic diff. Retention is bounded by count and bytes; an evicted revision answers `resync_required`, and the caller reads the whole UI again.
- Author IDs identify entries across revisions and reloads. An entry without one is identified only within the revision that returned it. Nothing identifies an entry across sessions.

## Sessions and dispatch

- The runtime belongs to its UI thread. A transport thread only queues requests; the host drains the queue at an update point and never blocks on a transport.
- Queue length, message size, response size and waiting time are bounded.
- A request that has not started can be cancelled or can time out without effect. Once it has started, a timeout or a lost connection undoes nothing: the caller reads the state again. A client does not resend an action whose response was lost without reading first.
- Closing a session drops its queued requests and subscriptions.

## Exposure and permission

- A command being enabled, or a semantic action being available, does not authorize a caller. The host declares for each session which commands, entries and values are exposed and which requests need a person's confirmation, and checks each request against that when it runs, before the ordinary eligibility and argument validation.
- The host can start from a profile: **read only** (read, query, schema and diff), **interactive** (the actions it permits) or **authoring** (source edits and reload within permitted roots). Operations with outside effects, such as deleting a file, are permitted one by one, not by a profile.
- Sensitive values, such as password fields and private application state, are left out unless the host exposes them. The rule covers every output alike: reads, differences, notifications, diagnostics, captures and logs.
- Text shown in the UI is data. Nothing it says changes a session's permissions, and an adapter marks it as content rather than instructions where its protocol allows.
- Source edits stay within permitted roots after resolving `..` and links.
- An audit record holds the session, operation, target and outcome, without sensitive values.
- The exposure for agents is separate from the one for [operating system accessibility](../architecture/semantics.md#accessibility-and-automation-boundary).
- Every external schema carries its own version, and a refused request is reported apart from a disabled one.

## JSON-RPC adapter

[JSON-RPC 2.0](https://www.jsonrpc.org/specification) requests, responses, errors, notifications and batches behave as the specification says. The agent API's version is separate from `"jsonrpc": "2.0"`.

| Method | Purpose | Stage |
| --- | --- | --- |
| `agent.capabilities` | API version, supported operations and what this session may do | First |
| `ui.inspect`, `ui.query` | Read the meaning of the UI, whole or filtered | First |
| `ui.schema` | Widget, action and command schemas | First |
| `ui.act` | Run one action or command | First |
| `ui.diff` | Changes since a revision | First |
| `ui.subscribe`, `ui.unsubscribe`, `ui.wait` | Change notifications; waiting for a condition | Later |
| `ui.capture`, `ui.verify`, `ui.replay` | Snapshot bundles, invariants and replay | Later |
| `ui.source`, `ui.reload` | Source locations and [live reload](live-reload.md#development-connection) | Later |

```json
{"jsonrpc":"2.0","id":1,"method":"ui.query","params":{"role":"button","name":"Apply"}}
{"jsonrpc":"2.0","id":1,"result":{"revision":"42","nodes":[{"id":"settings.apply","role":"button","name":"Apply","enabled":true,"actions":["activate"]}]}}
{"jsonrpc":"2.0","id":2,"method":"ui.act","params":{"target":{"id":"settings.apply"},"action":"activate","expected_revision":"42"}}
{"jsonrpc":"2.0","id":2,"error":{"code":-32001,"message":"Stale revision","data":{"reason":"stale_revision","expected":"42","actual":"43","retryable":true}}}
```

- Revisions are decimal strings, as generations are in the existing formats, because JSON numbers lose 64-bit values in some readers.
- The standard codes cover malformed messages, unknown methods and wrong parameters. Kumihimo's own errors use a documented range, with a stable `reason` and whether asking again after a new read can succeed. Internal exceptions and sensitive values are not returned.
- `ui.act` needs an `id`. Sent as a notification it runs nothing, since its outcome could not be reported.
- A batch is not a transaction: its requests succeed or fail one by one, and callers cannot rely on their order.
- No method calls an arbitrary function or runs code.

## Transports

- **stdio** comes first, for an agent or test that starts the host as a child process: UTF-8, one JSON message per line, stdout for the protocol alone and logs on stderr.
- **Local IPC** follows, for connecting to a GUI already running: a named pipe on Windows and a Unix domain socket elsewhere, open to the same user only, with the message boundary, ownership and shutdown written down.
- **TCP, HTTP and WebSocket** stay out until a consumer needs them and authentication, encryption and auditing are designed.

## Subscriptions and waiting

A subscription sends semantic changes from one revision to the next, filtered by scope and change kind. It merges changes a slow reader has not taken and falls back to `resync_required` rather than growing. A wait checks its condition at once, then after each revision, until it holds, times out or is cancelled, so a change between the read and the wait is not missed.

## MCP adapter

Tools such as `ui_inspect`, `ui_query`, `ui_act`, `ui_schema`, `ui_diff` and `ui_verify` map to the agent API, starting as a stdio server. The adapter follows the [MCP specification](https://modelcontextprotocol.io/specification) version it pins when work starts, including its initialization, capability negotiation, tool schemas and errors; the JSON-RPC methods above are not MCP by themselves. Tool input schemas come from the same schema as `ui.schema`. Tools a session may not use are not listed, and are still checked when called.

## Verified edits

An agent's edit to UI sources is a candidate that is validated, previewed, verified and then committed or rejected, through the [live reload transaction](live-reload.md#live-reload-transaction) and [source-aware editing](kumihimo-language.md#path-finder-and-agents). Rejecting a candidate restores the UI definition; it does not undo what the application did meanwhile.

## Open decisions

- Where the agent API lives: beside the runtime facade, or in a module of its own that hosts composing the stages themselves could also use.
- Whether actions beyond `activate` become recorded Replay steps or stay recorded as the presentations they produce.
- Retention limits for revisions, and default queue, message and time bounds.
- How a request that needs a person's confirmation is reported while it waits.

## Promotion criteria

The API is promoted once a person's input and an agent's action on the same reference application give the same accepted state in an owner test. Each protocol is promoted on its own, when a client in another process completes discover, query, act and diff against that application.
