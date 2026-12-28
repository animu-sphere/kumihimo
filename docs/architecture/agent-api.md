# Agent API

## Core invariants

- An agent finds and operates controls by meaning, through the path a person's input takes: the same eligibility, commands, validation rules and rejection.
- The agent API depends on the runtime facade; the runtime and the rest of core never depend on it, on a protocol or on a transport.
- What a session may see and do is decided by its host, and being enabled or operable grants nothing. What is hidden is answered as what does not exist.
- A request that did not run is reported apart from one that ran and failed.

## Implemented queries and actions

[session.hpp](../../include/kumihimo/agent/session.hpp) defines `agent::Session`, which borrows a mounted [`authoring::Runtime`](ui-model.md#implemented-c-runtime-facade) on its thread; the only state it keeps is the [revisions](#implemented-revisions-and-schema) it has read. It works in process; the [JSON-RPC adapter](#implemented-json-rpc-adapter) carries it to another one.

- **Query.** `query(Query)` returns the present revision and the [semantic entries](semantics.md#implemented-prototype-projection) of the accepted presentation that match every given filter, in document order: author ID, role, exact name, enabled, focused, selected and expanded state, an action the entry accepts now, and `within`. `within` names an element by author ID and keeps the entries below it, by document parents or by semantic parents, so a tree row contains the rows it nests only logically; the element needs no entry of its own. No match is an empty result. A `within` that names nothing is `target_not_found` at `/within`.
- **Entry.** An `Entry` carries the semantic state and `actions`, exactly what `act` accepts for it now. Its `identity` is a [`SemanticIdentity`](semantics.md#implemented-semantic-snapshot-contract) of the current command generation, which addresses an entry without an author ID until the next replacement; an author ID also addresses the entry afterwards.
- **Target.** `act` addresses one entry by author ID, by role and exact name, or by identity. No match is `target_not_found`, several are `ambiguous_target`, an identity of an earlier generation is `stale_target`, a hidden element is `hidden_target`, one that is disabled or behind an active Modal is `disabled_target`, and a visible element without an entry, such as a label or container, is `unsupported_target`, all at `/target`.
- **Actions.** `activate`, `expand` and `collapse` request the entry's semantic action. Activating an item, tab or option selects it. `focus` moves keyboard focus and scrolls the control into view, as Tab does. `set_value` replaces the whole text of a text field in one edit, as typing over a full selection does, without moving focus. A number input then applies the text as Enter does, and text that is not a number fails and stays as its draft. An IME composition in the field fails the edit rather than being ended. Slider, SplitPane and ColorPicker areas have no semantic value and do not accept `set_value`.
- **Commands.** `invoke(command, arguments)` runs a command by ID without a control, with its ordinary [resolution](commands.md#implemented-in-process-command-boundary).
- **Outcome.** `succeeded` means the presentation the request asked for was accepted. `failed` means it ran and a command failed or the replacement was rejected. `refused` means nothing ran: the target, action, value, command or arguments cannot be used now, with located diagnostics. `revision` is the one after the request, and `changed` says whether the request advanced it, so a command that only saves a file succeeds without a change, and a failed number edit can change its draft. `commands` lists the commands that ran with their status and declared results; a rejected replacement reports its diagnostics without them. Work the host continues later is a later change.

Every request carries `CommandSource::agent` and is [recorded](ui-model.md#implemented-c-runtime-facade) like other runtime calls. The runtime calls beneath it, `act`, `focus` and `set_text`, take a node handle and are available to hosts directly.

## Implemented revisions and schema

- **Revision.** A revision numbers one meaning of the UI, its semantic entries, within one session, from 1. Each call first reads the accepted presentation and advances the revision when the entries differ from those last read. Paint, animation and restyles therefore advance nothing, and neither does a replacement that means the same; a meaning that came and went between two calls is not numbered. The command generation still guards identities and invocations, since a replacement can keep the revision.
- **Expected revision.** A request can name the revision it was decided on. Once the UI has another one the request is refused as `stale_revision` at `/expected_revision`, whoever caused the change. Without it the target is resolved as the UI stands.
- **Changes.** `changes_since(revision, options)` compares a kept revision with the present one through the [semantic diff](inspection.md#implemented-semantic-diff), with its scope and kind filters. The diff's generations are the command generations its snapshots were read in, so a change's `after_node` with `to_generation` is an identity `act` accepts. The diff can be empty although the revision advanced, when entries only took other places in the document.
- **Retention.** `SessionOptions` bounds the kept revisions by count (64) and estimated bytes (8 MiB); the present one is always kept. An evicted revision is `resync_required` and one the session never had `unknown_revision`, both at `/revision`.
- **Schema.** `schema()` returns the commands available in the runtime's mode, with their state and schemas, among them those the application registered and those bound controls generated, and the permitted object IDs. `save_schema` writes them as one line of `kumihimo-agent-schema` JSON v1 with the action vocabulary (`action_descriptors`) and, under `view`, the widget kinds and properties `kumihimo_view schema` prints. Commands have the [capability manifest](inspection.md#implemented-capability-manifest)'s record. An application's own `.kumihimo` components are not listed.

## Implemented verification

`verify(invariants)` evaluates declared [UI invariants](inspection.md#implemented-in-process-ui-invariant-boundary) against the accepted presentation and the runtime's viewport, and returns their report with the present revision. A report that did not pass is a successful call.

- **Targets.** Author IDs, or roles and exact names. Paths and points are refused as `unsupported_target` and a scope as `unsupported_scope`, because they would tell where hidden elements are. A target needs a semantic entry only for the checks that read one, so a container can be checked for its place.
- **Exposure.** `read` is enough. A hidden element gives the same `target_not_found` as a missing one, also when it is expected not to be visible. A name the host withholds is neither confirmed nor denied: its check is an error, `invariant_withheld`.
- **Layout is not meaning.** A resize or restyle can break an invariant without advancing the revision, so verify again rather than comparing revisions.
- **Place, not pixels.** Checks read the laid-out boxes, not a rendered frame. An observation carries its target's bounds, and an identity of it for `act`.

## Implemented pictures

`capture()` renders the accepted frame through the host's [`FrameCapture`](rendering.md#implemented-capture-boundary) and returns its pixels with the revision, the command generation and the viewport, at one pixel per logical unit.

- **The host's choice.** `SessionOptions::frames` lends the renderer, with the glyphs and images of the host's own frames. Without it a picture is `capture_unavailable`, so an exposure alone shows no pixels.
- **Exposure.** What a hidden or sensitive element and everything below it paint is left out, and an exposed element inside a hidden one still shows. Nothing moves: the space stays empty, so a picture can tell where something was left out, though not what. A session that hides anything also leaves out elements that left the UI and still fade, since nothing says any more whether they were hidden. With nothing left out, the picture is exactly the accepted frame.
- **Paint is not meaning.** A hover, an animation or a restyle can give another picture within one revision.
- **Failures.** The renderer's diagnostics are returned; a renderer without a frame is `capture_failed` and a frame of another size or format `capture_mismatch`. A frame over [`max_capture_bytes`](../../include/kumihimo/inspection/offscreen_runner.hpp) is `out_of_range`.

## Implemented recording and playback

`record()` and `stop_recording()` record the running UI as a [Replay recording](replay.md), a person's input included, and `replay(recording)` plays one back without a window.

- **The host's choice.** `SessionOptions::recording` declares the environment and lends the text service. Without it both are `recording_unavailable`.
- **All or nothing.** A recording holds the whole UI, documents, styles and command arguments included, so it cannot leave parts out. While the exposure hides or withholds anything, whether or not the UI has it now, recording is `recording_withheld`, and `expose()` with such rules drops one that has begun.
- **One at a time.** The runtime keeps one recording. While the host or another session records, it is `recording_active`. A session that ends takes its recording with it; one that only loses its connection keeps recording until someone stops it. Recording costs work and memory for each accepted presentation, so it is meant to be short.
- **Beside the UI.** Playback neither reads nor changes the running UI, and occupies its thread until it ends. The result tells the steps, the generations and the last viewport, with the last presentation as pixels when the session takes [pictures](#implemented-pictures). It equals the picture taken when the recording ended, except that playback paints no external textures and paints time-dependent fills at time 0 unless the environment declares the clock.
- **Same text.** A recording made with another text service is `text_service_unavailable`. A recording holds resolved styles and documents, so playing it in a later build checks layout, paint and input, not the application's own code.

## Implemented exposure

`SessionOptions::exposure` declares what the session's caller may see and do, and `expose()` replaces it from the next request on. The host still trusts its own code: the exposure bounds what a session returns and requests, not what C++ code can reach beside it.

- **Access.** `none` hides, `read` lists and describes, `operate` also allows actions. `Exposure::access` is the default for everything and starts as `read`. `elements` sets it by author ID for that element and everything below it in the document, where the nearest named element decides. `commands` sets it by command ID.
- **Acting.** An action needs `operate` on its element and, when it requests a command, on that command too, so exposing a button does not expose a command the host withheld. Otherwise it is `not_permitted`, at `/target`, `/action` or `/command`, and an entry's `actions` leave it out. Permission is checked before eligibility and arguments.
- **Hidden.** A hidden element or command answers exactly as an unknown one, `target_not_found` or `unknown_command`, for author IDs, names, identities and `within`. Exposed entries below a hidden one move to the nearest exposed ancestor. A change to something hidden advances no revision. The schema lists only exposed commands, and object IDs only while an operable command takes one.
- **Sensitive.** `sensitive` names elements whose values are left out, with everything below them. Their entries are marked `withheld`; names read from content are empty and names from a label stay. The text can still be set, without reporting it or a change. A failed request on such a target keeps its diagnostic codes and paths but not its messages. A command's declared results are returned to whoever may see the command, so a host does not declare a secret there.
- **Revisions.** Kept revisions hold only what was exposed. `expose()` drops them, so `changes_since` asks for a new read.

## Implemented host operations

A host answers what no control shows, such as a query of its data, by offering an `Operation` to the session: a name, a description, a JSON Schema of the arguments, whether it only reads, and a function from a JSON object to a JSON object, which it can mark as a failure, or to a refusal. The [guide](../guides/agent-rpc.md#offer-operations-of-your-own) shows one.

- **Where.** `offer`, `withdraw`, `operation` and `operations` belong to the session, so every transport that serves the session offers the same ones without knowing them. An operation can be offered and withdrawn at any time, also while it runs.
- **Names.** `agent`, `ui` and `rpc` before a `.` or `_` are Kumihimo's. `.` and `_` name the same operation, so a transport can spell a name for clients that take no `.` and still find it without keeping a table.
- **What Kumihimo checks.** That the schema is an object schema, and that an answer is JSON: a number that is not finite, text that is not UTF-8 or nesting too deep for its own reader is the host's error, as an exception is. It does not check arguments against the schema.
- **Outcomes.** A refusal did not run. A failure ran, and its whole result goes to the caller. The mark is beside the result, not in it, because every member of the result is the host's.
- **What the host decides.** What an operation permits. `Exposure` does not cover it, because the session cannot know what it reads. It is no command: it is not recorded, needs no mounted UI and advances the revision only when it changes the UI's meaning.

## Implemented request queue

[request_queue.hpp](../../include/kumihimo/agent/request_queue.hpp) defines `agent::RequestQueue`, which carries requests from other threads, such as a transport's reader, to the UI thread. The host drains it at an update point; nothing blocks the UI thread, and the runtime keeps its [single-thread contract](overview.md#update-and-snapshot-rules).

- `post` and `cancel` work from any thread. The queue holds at most its capacity (64); a full or closed queue refuses with `queue_full` or `queue_closed`. An optional `wake` tells a sleeping host to drain.
- Every accepted request ends exactly once: it runs on the draining thread, or it is dropped as `cancelled`, `expired` or `closed`. A deadline and a cancellation act only before a request starts, so neither undoes anything.
- `drain` runs at most `limit` (16) of the requests that waited when it was called, in posting order. A request posted meanwhile waits for the next drain, and a request that throws leaves the rest waiting. `close`, which the destructor calls, drops what waits.
- `watch` keeps a check until it is met, for waiting on a state. It runs at the first drain and then at each drain that finds a new revision, so a state that already holds is not missed and an unchanged UI costs no check. A watch ends once, as a request does. A person's change is noticed at the next drain, so a host drains after input too, or at a short interval. While something watches, each drain reads the semantic entries once.

## Implemented JSON-RPC adapter

[server.hpp](../../modules/agent_rpc/include/kumihimo/agent_rpc/server.hpp) defines the optional `kumihimo::agent_rpc` library, which answers JSON-RPC 2.0 messages with what the session above does and adds nothing. The [protocol reference](../reference/agent-rpc.md) owns the methods, errors and limits. Core never depends on it.

- `handle` answers one message on the session's thread, for a host with its own transport. `serve` reads lines from a stream, posts each to a request queue, waits for its answer and writes it, so reading and writing never block the UI thread and one connection holds at most one place in the queue. A `ui.wait` becomes a watch and is answered when it ends, while later messages go on; when the connection ends, its watches are taken back. `serve_stdio` does so over standard input and output. Nothing is read until the host calls one of them.
- [local.hpp](../../modules/agent_rpc/include/kumihimo/agent_rpc/local.hpp) defines `LocalServer`, which lets other processes connect by name to an application that is already running, over a named pipe on Windows and a Unix domain socket elsewhere.
  - **Same user only.** The pipe's access list names the host's user and refuses remote clients. The socket lies in a directory only that user can enter, and each peer's user is checked. A second server at a name in use fails with `address_in_use`.
  - **One connection at a time.** The next client waits. The session is the host's and outlives a connection, so a client that lost its connection compares from the revision it had. A client that leaves in the middle of a message or stops reading ends or holds its own connection, not the host.
  - **Ending.** Destroying the server ends the connection without waiting for the client or for the queue to be drained, and takes back a message that has not started.
- `serve` returns when the input ends, the output fails or the queue closes. A message without its line end is taken as cut off and does not run. A message the host does not take in time is taken back and answered as not run; one that started is waited for.
- A session's exposure holds for every answer. An unknown command and a hidden one give the same answer. The library writes no log, and an answer never quotes the message it could not read.
- An exception a command throws fails the command, and one thrown elsewhere is answered with `internal_error`; neither answer holds its text. The latter then leaves `RequestQueue::drain`, or `Reply::thrown`, for the host.

## Implemented MCP adapter

[mcp.hpp](../../modules/agent_rpc/include/kumihimo/agent_rpc/mcp.hpp) offers the same as tools of the Model Context Protocol, over standard input and output or a pair of streams. The [MCP server reference](../reference/agent-mcp.md) owns the tools, versions and errors.

- It is part of `kumihimo::agent_rpc` and shares the reading, queueing, waits and limits of the JSON-RPC adapter. A tool call becomes a call of its method, so both mean the same and neither can do more.
- While the session exposes nothing of the UI, only the host's operations are offered. The session is asked when a client begins and lists the tools; a relay cannot ask before the application runs, so its program can say it instead.
- `relay` serves the tools for an application that already runs and listens with `LocalServer`; the `kumihimo_mcp` program is that function over standard input and output. It speaks MCP to the client and the JSON-RPC methods to the application, so the application needs no MCP and its exposure holds as for any other connection. It connects for a call and leaves when idle, since one connection is served at a time, and it reports whether a call that failed on the way may have run.
- A server keeps nothing between requests but whether the client opened with `initialize`, which earlier protocol versions require. The session and its revisions are the host's.

## Verification

[Session checks](../../tests/agent/session_tests.cpp) cover each filter, logical tree nesting, every refusal, failed commands and rejected replacements, an open composition and Modal, and the same edits made by keyboard and by actions giving equal semantics, frames and commands, with both recordings playing back to the last frame. They also cover revisions that advance only with meaning, stale requests after a person's change, addressing an entry from a change, filters, eviction by count and by bytes, and the schema's commands and JSON. Verification checks cover the statuses, a layout that breaks within one revision, hidden elements answering as missing ones and withheld names. Picture checks compare one with the accepted frame, cover its refusals, and show that a hidden element and a sensitive value make no difference to any pixel while exposed elements keep their place. Recording checks play a session's own actions and a person's input back to the picture it took, leave the running UI alone, and cover each rule that refuses or drops a recording. Exposure checks cover the read-only default, nearest named elements, hidden elements and commands answering as unknown ones for every form of target, commands withheld from an exposed control, replaced rules, and a secret that appears in no entry, change, outcome or schema. [Queue checks](../../tests/agent/request_queue_tests.cpp) cover order, limits, cancellation, deadlines, reentry, exceptions, closing, and four threads whose requests each end once on the draining thread. [Protocol checks](../../tests/agent/agent_rpc_tests.cpp) cover every method, malformed messages, IDs, notifications, batches, limits, framing with requests sent ahead, cut-off messages, time-outs and closing, waits that are met, run out or are left behind, and search every answer for a sensitive value. A [client in another process](../../tests/agent/stdio_client.cpp) operates the Settings starter over two pipes, verifies the same invariants before and after its change, plays its recording back to the picture it took there and in a second host, disconnects in the middle of a message and of an answer, and connects by name to a host already running. [MCP checks](../../tests/agent/mcp_tests.cpp) cover the versions and how each begins, every tool, that each declared argument is one its method reads, which failures are a tool's and which the protocol's, permissions, cancelled waits and malformed messages. [Relay checks](../../tests/agent/relay_tests.cpp) cover an application that starts late, ends and comes back, its permissions and refusals, waits that are met, cancelled, lost or left behind, and two relays that share one application. The client in another process also does its work through the tools and through `kumihimo_mcp`. [Local server checks](../../tests/agent/local_server_tests.cpp) cover names, access, reconnecting, waiting clients and ending the server in each state.
