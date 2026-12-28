# Agent RPC protocol

The methods, errors and limits of `kumihimo::agent_rpc`, which carries the [agent API](../architecture/agent-api.md) to another process as [JSON-RPC 2.0](https://www.jsonrpc.org/specification). [Operate an application from another process](../guides/agent-rpc.md) shows a client and a host. What an operation means belongs to the agent API; this page owns its spelling.

## Messages

- **Framing.** UTF-8 without a byte order mark, one JSON value per line, ending with `\n` or `\r\n`. Empty lines are skipped. A last line without its end does not run.
- **Local address.** `\\.\pipe\kumihimo.<name>` on Windows; elsewhere `kumihimo.<name>.sock` in `$XDG_RUNTIME_DIR`, or in `/tmp/kumihimo-<user ID>` without one. A byte stream in both cases, framed as above. While another client is connected, opening the pipe fails with `ERROR_PIPE_BUSY`, and a socket connection waits.
- **Order.** Messages are answered one at a time, in order, except that a `ui.wait` is answered when it ends; tell answers apart by `id`. A client may send ahead, and must keep reading while it does.
- **Request.** `jsonrpc` is `"2.0"`. `id` is a string, `null` or a whole number of at most 53 bits, and comes back as sent. `params` is an object; positional params are refused. An unknown member of `params` is refused rather than ignored.
- **Notification.** A request without `id` gets no answer, as the specification says, and does nothing.
- **Batch.** An array of requests gives one array of answers. It is not a transaction: each request succeeds or fails by itself.
- **Numbers.** Revisions and generations are decimal strings, because JSON numbers lose 64-bit values in some readers.

## Methods

Every member of `params` is optional unless marked **required**.

| Method | `params` | `result` |
| --- | --- | --- |
| `agent.capabilities` | None | `api_version`, `methods`, `actions`, `operations` (the [application's own](#operations-of-the-application)), `ui` (whether the host exposes anything of the UI), `operate` (whether the host lets this session act on anything), `capture` (whether it lets this session take pictures), `record` (whether it lets this session record and play back) and `limits` (`message_bytes`, `response_bytes`, `batch`, `waits`, `wait_ms`) |
| `ui.query` | `id`, `role`, `name`, `enabled`, `focused`, `selected`, `expanded`, `action`, `within` | `revision` and `nodes`, the matching entries in document order; without filters, the whole UI |
| `ui.schema` | None | The `kumihimo-agent-schema` object: `revision`, `actions`, `commands` with their parameters, `objects` and `view` |
| `ui.act` | Either `target` and `action`, with `value` for `set_value`, or `command`, with `arguments`; also `expected_revision` | `status` (`succeeded` or `failed`), `revision`, `changed`, `commands` that ran with their `results`, and `diagnostics` |
| `ui.diff` | `revision` (**required**), `within` | `from`, `to` and `diff`, a [`kumihimo-semantic-diff`](../architecture/inspection.md#implemented-semantic-diff) object |
| `ui.verify` | `invariants` (**required**), an array of 1 to 256 | `revision`, `passed` (whether every one passed), `viewport` and `results`, in the order given |
| `ui.capture` | None | `revision`, `viewport` and `image`: `mime_type` (`image/png`), `width`, `height` and `data`, the file in base64 |
| `ui.record` | `active` (**required**): `true` begins a recording, `false` ends it | `active`; when it ended, also `steps` and `recording`, the [Replay JSON](../architecture/replay.md) as one string |
| `ui.replay` | `recording` (**required**), as `ui.record` returned it | `steps`, `generations`, `viewport` and, when the session takes pictures, `image` of the last presentation, as `ui.capture` gives it |
| `ui.wait` | Either `query`, an object of `ui.query` filters, with `matches` (`"some"` by default, or `"none"`), or `revision`, with `within`; also `timeout_ms` (30000) | `met`; when `true`, the `ui.query` result for a query, or the `ui.diff` result for a revision |
| `ui.cancel` | `request` (**required**), the `id` of a `ui.wait` of this connection | An empty object. The wait ends at once and gives `met: false`; an `id` that is not waiting changes nothing |

- **Entry.** `key`, `role`, `name`, `enabled`, `focused` and `actions` are always present. `id`, `parent`, `selected`, `expanded`, `value`, `item_count`, `item_position` and `multiselectable` appear when the entry has them, and `withheld: true` when the host keeps the value back.
- **Target.** Exactly one of `{"id": ...}`, `{"role": ..., "name": ...}` or `{"key": ...}`. A `key` is an object with `generation` and `node`, sent back as it was read, and lasts until the next replacement.
- **Within.** In `ui.query` it names any element and keeps the entries below it; in `ui.diff` it names an entry and compares its subtree.
- **Invariant.** `name`, unique in the call, `check` and `target`, which is `{"id": ...}` or `{"role": ..., "name": ...}`, are required. The [rules of each check](../architecture/inspection.md#implemented-in-process-ui-invariant-boundary) belong to the invariants.
  - `visible`, `enabled` and `focusable` compare a state with `expected`, `true` by default.
  - `semantic_name` compares the exact accessible name with `expected`, which it requires.
  - `inside_viewport` and `no_overlap` compare places with an optional `tolerance` in logical pixels; `no_overlap` requires `other`, a second target.
- **Verified.** Each of `results` has `name`, `status`, `observations` and `diagnostics`. `failed` means the UI does not satisfy the invariant, and `error` that it could not be checked, such as `target_not_found`, `ambiguous_target`, `invariant_unavailable` or `invariant_withheld`; neither is an error of the call. An observation, one for each target found, has its `key` and, where the check reads or knows them, `state`, `semantic_name`, `bounds` and `clip`.
- **Picture.** The UI as it is now, at one pixel per logical unit. What the host hides or withholds is [left empty](../architecture/agent-api.md#implemented-pictures). A picture can change within one revision.
- **Recording.** It holds the whole UI and everything done to it, by a person too, and is [refused](../architecture/agent-api.md#implemented-recording-and-playback) while the host hides or withholds anything. Each accepted change adds the whole document: about 80 KB for a form of a few controls. An ended recording whose answer would be over `response_bytes` is lost, so keep it short.
- **Waiting.** A wait ends at once when its state holds, and otherwise when a change of meaning makes it hold. With `query` it waits for a matching entry, or for none; with `revision`, for a change since it, within the scope if one is given. A wait whose time runs out gives `met: false`, which is not an error. A state that came and went between two updates of the host can be missed.
- **Following changes.** Send `ui.wait` with the last revision read, then again with the `to` of each answer. Changes made in between are merged into the next answer, and nothing is stored for a client that is slow or gone. After `resync_required`, read the UI again and continue from its revision.
- **Arguments.** An object ID is a string, a list an array and a record an object, as the schema's defaults show them.
- **Ran or not.** An action that ran is a `result`, even when its command failed or its replacement was rejected. One that did not run is an `error`. An [operation of the application](#operations-of-the-application) that ran and failed is an `error` of its own code.

## Operations of the application

A host can [offer operations of its own](../guides/agent-rpc.md#offer-operations-of-your-own), which are methods beside the ones above. `agent.capabilities` lists each in `operations`, ordered by name, with `name`, `title`, `description`, `input_schema`, a JSON Schema of its `params`, and `reads`, whether it changes nothing. What `params` and the result hold is the application's to say; its schema is not checked here.

- **Names.** Letters, digits, `.`, `_` and `-`. A `.` can be written as `_`. `agent.`, `ui.` and `rpc.` begin only Kumihimo's own.
- **Refusals.** `-32003` with a `reason` of the application's. It can use the code of a method for something else, and `retryable` is `false`.
- **Failures.** One that ran and did not succeed is an error too, `-32007` with the reason `operation_failed`, and `error.data.result` holds its whole result. The application marks it; no member of a result does.
- **Answers.** `response_bytes` holds for them. When an operation that is not marked `reads` answers with more, the message of `response_too_large` says that it ran.

## Errors

`error.data` holds `reason`, a stable code to branch on, and `retryable`: whether the same intent can succeed after reading the UI again or waiting. It may hold `diagnostics`, each with `code`, `path` into `params` and `message`, and the present `revision`. Messages are for people and can change.

| Code | `reason` | Meaning |
| --- | --- | --- |
| `-32700` | `parse_error` | Not JSON, not UTF-8, or too many values |
| `-32600` | `invalid_request`, `batch_too_large` | Not a request, or an empty or oversized batch |
| `-32601` | `method_not_found` | Neither a method nor an operation of `agent.capabilities` |
| `-32602` | `invalid_params` | A missing, unknown or wrongly typed member |
| `-32603` | `internal_error` | The application threw outside a command; its text is not returned. The request may have run in part |
| `-32001` | `stale_revision` | The UI means something else than at `expected_revision` |
| `-32002` | `resync_required` | The revision to compare from is no longer kept |
| `-32003` | The first diagnostic's code, such as `target_not_found`, `ambiguous_target`, `stale_target`, `not_permitted`, `disabled_target`, `unsupported_action`, `unknown_command`, `unknown_revision`, `invariant_duplicate_name` `capture_unavailable`, `recording_unavailable`, `recording_withheld`, `recording_active` or `recording_inactive` | The agent API refused the request |
| `-32003` | The application's own, or `refused` when it gives none | One of its [operations](#operations-of-the-application) refused the request |
| `-32003` | `wait_unavailable` | A `ui.wait` or `ui.cancel` in a batch, or over a transport that cannot answer later |
| `-32004` | `timed_out`, `busy`, `closed` | The host did not take the request; it did not run. `busy` also tells of too many waits, and `closed` ends a wait |
| `-32005` | `message_too_large` | The line is over `message_bytes`; answered with a `null` ID |
| `-32006` | `response_too_large` | The answer is over `response_bytes`; ask for less |
| `-32007` | `operation_failed` | One of the application's [operations](#operations-of-the-application) ran and failed; `data.result` holds its result |

A `ui.act` whose answer would be too large still tells its `status`, `revision` and `changed`, with `truncated: true` in place of its commands and diagnostics.

## Limits

[`Limits`](../../modules/agent_rpc/include/kumihimo/agent_rpc/server.hpp) sets them for a host: 8 MiB a message, 8 MiB an answer line, 32 requests a batch, 10 seconds for the host to take a message from its queue, and 8 waits of at most 5 minutes at a time. The queue's time ends only a wait, never a request that has started.

## Compatibility

`api_version` is 1 and is separate from `jsonrpc`. Within a version, methods, members of results and `reason` codes may be added, so a client ignores what it does not know. Removing or changing one raises the version. The schema and diff objects carry versions of their own. Before 1.0, a release may raise `api_version` without supporting the earlier one.
