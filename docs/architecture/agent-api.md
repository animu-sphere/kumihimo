# Agent API

## Core invariants

- An agent finds and operates controls by meaning, through the path a person's input takes: the same eligibility, commands, validation rules and rejection.
- The agent API depends on the runtime facade; the runtime and the rest of core never depend on it, on a protocol or on a transport.
- A request that did not run is reported apart from one that ran and failed.

## Implemented queries and actions

[session.hpp](../../include/kumihimo/agent/session.hpp) defines `agent::Session`, which borrows a mounted [`authoring::Runtime`](ui-model.md#implemented-c-runtime-facade) on its thread and keeps no UI state of its own. It works in process. It decides no permissions, so a host gives it only to code it trusts with every control; permissions, revisions and protocols are [proposed](../proposals/agent-api.md).

- **Query.** `query(Query)` returns the [semantic entries](semantics.md#implemented-prototype-projection) of the accepted presentation that match every given filter, in document order: author ID, role, exact name, enabled, focused, selected and expanded state, an action the entry accepts now, and `within`. `within` names an element by author ID and keeps the entries below it, by document parents or by semantic parents, so a tree row contains the rows it nests only logically; the element needs no entry of its own. No match is an empty result. A `within` that names nothing is `target_not_found` at `/within`.
- **Entry.** An `Entry` carries the semantic state and `actions`, exactly what `act` accepts for it now. Its `identity` is a [`SemanticIdentity`](semantics.md#implemented-semantic-snapshot-contract) of the current command generation, which addresses an entry without an author ID until the next replacement; an author ID also addresses the entry afterwards.
- **Target.** `act` addresses one entry by author ID, by role and exact name, or by identity. No match is `target_not_found`, several are `ambiguous_target`, an identity of an earlier generation is `stale_target`, a hidden element is `hidden_target`, one that is disabled or behind an active Modal is `disabled_target`, and a visible element without an entry, such as a label or container, is `unsupported_target`, all at `/target`.
- **Actions.** `activate`, `expand` and `collapse` request the entry's semantic action. Activating an item, tab or option selects it. `focus` moves keyboard focus and scrolls the control into view, as Tab does. `set_value` replaces the whole text of a text field in one edit, as typing over a full selection does, without moving focus. A number input then applies the text as Enter does, and text that is not a number fails and stays as its draft. An IME composition in the field fails the edit rather than being ended. Slider, SplitPane and ColorPicker areas have no semantic value and do not accept `set_value`.
- **Commands.** `invoke(command, arguments)` runs a command by ID without a control, with its ordinary [resolution](commands.md#implemented-in-process-command-boundary).
- **Outcome.** `succeeded` means the presentation the request asked for was accepted. `failed` means it ran and a command failed or the replacement was rejected. `refused` means nothing ran: the target, action, value, command or arguments cannot be used now, with located diagnostics. `changed` says whether the semantic entries differ from before, so a command that only saves a file succeeds without a change, and a failed number edit can change its draft. `executions` lists the commands that ran with their arguments and outcomes; a rejected replacement reports its diagnostics without them. Work the host continues later is a later change.

Every request carries `CommandSource::agent` and is [recorded](ui-model.md#implemented-c-runtime-facade) like other runtime calls. The runtime calls beneath it, `act`, `focus` and `set_text`, take a node handle and are available to hosts directly.

## Verification

[Session checks](../../tests/agent/session_tests.cpp) cover each filter, logical tree nesting, every refusal, failed commands and rejected replacements, an open composition and Modal, and the same edits made by keyboard and by actions giving equal semantics, frames, commands and arguments, with both recordings playing back to the last frame.
