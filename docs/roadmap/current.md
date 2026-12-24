# Current

## v0.10.0 candidate: Application Experience

Shift from widget coverage to making an ordinary desktop application comfortable to build, operate, inspect and verify.

### Agent subscriptions and waits

Let a connected program learn that the UI changed instead of asking again and again. The [agent API proposal](../proposals/agent-api.md#subscriptions-and-waiting) owns the design. The reference is the [Settings starter](../guides/agent-rpc.md) over a local connection.

Exit criteria:

- A client connected to a running application waits for a state without polling, and a state that holds already ends the wait at once.
- A subscriber learns each change of meaning in its scope. One that falls behind or reconnects is told to read again, and holds no growing memory in the host.
- Waiting and subscribing never hold the UI thread, and a client that disconnects leaves nothing behind.

### Next operation

Choose the next bounded editing or observation need from the [Hierarchy / Inspector application](../guides/inspector-hierarchy.md) or the [backlog](backlog.md). [Snapshot bundles](../architecture/inspection.md#implemented-snapshot-bundle-tooling) can now be captured, verified and compared, so a change to an [Inspector scenario](../guides/inspector-hierarchy.md#snapshot-bundles) can be checked from files.

Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
