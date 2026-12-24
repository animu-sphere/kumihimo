# Current

## v0.10.0 candidate: Application Experience

Shift from widget coverage to making an ordinary desktop application comfortable to build, operate, inspect and verify.

### Agent operation

Let a program outside the application find a control by meaning, operate it, and see what changed, through the same path as a person's input. Reading, comparing and verifying a UI already work [from files](../architecture/inspection.md#implemented-capability-manifest); operating a running one does not. The [agent API proposal](../proposals/agent-api.md) owns the design and lists what is reused; this section names only outcomes. Each slice is its own pull request, in this order.

- **Queries and actions.** In process and without a protocol, a caller queries entries by ID, role, name, state, action and ancestor, and activates, focuses, expands or sets the value of one, or runs a command. Every request returns one structured result.
- **Revisions, differences and schema.** Reads name a revision, a caller gets the semantic changes since one, and one response describes the available widgets, actions and commands, including those the application registered.
- **Exposure and dispatch.** The host decides per session what is visible and permitted, sensitive values are left out everywhere, and requests from another thread run on the UI thread at an update point.
- **JSON-RPC over stdio.** An optional module carries the same operations to another process.
- **Reference.** The [Settings starter](../guides/settings-starter.md), which already runs without a window, driven by a small test client. No new example is needed.

Exit criteria:

- The same edit made by input events and by agent actions gives the same accepted state, semantics and command results, and existing Replay recordings and snapshot bundles are unchanged.
- A client in another process completes capabilities, query, act and diff against the Settings starter.
- Owner tests cover missing, ambiguous, disabled and stale targets, wrong types, refused permission and an evicted revision, and that a sensitive value appears in no response, diagnostic or log.
- Protocol tests cover malformed JSON, unknown methods, notifications, batches, request IDs, message framing, simultaneous requests, size limits and an abrupt disconnect.
- Core and the runtime build and install without the module, and no connection opens unless the host asks for one.
- A guide shows the client, and a protocol reference states the methods, errors and compatibility policy.

### Next operation

Choose the next bounded editing or observation need from the [Hierarchy / Inspector application](../guides/inspector-hierarchy.md) or the [backlog](backlog.md). [Snapshot bundles](../architecture/inspection.md#implemented-snapshot-bundle-tooling) can now be captured, verified and compared, so a change to an [Inspector scenario](../guides/inspector-hierarchy.md#snapshot-bundles) can be checked from files.

Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
