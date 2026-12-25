# Product non-goals

Kumihimo does not aim to replace Qt completely, reproduce all CSS, implement a browser engine or adopt a JavaScript VM as a core requirement. A broad widget catalog and framework API compatibility are not product prerequisites. Other frameworks inform the design, but their mechanisms, such as a virtual DOM or the full CSS cascade, are not ported.

An approachable authoring API and practical widget library are product goals. They do not require a separate widget runtime, styling engine, state runtime, execution model per language, or agent-only UI system, and convenience never bypasses commands. Ordinary C++ authoring needs no custom DSL or macros, and not every internal API gets a high-level facade. Stable syntax, complete platform coverage and generalized infrastructure must not become implicit prerequisites for a bounded application workflow. UI sources are not a general-purpose scripting language: arbitrary code, external I/O and implicit time or randomness stay in the host.

Kumihimo does not own language model providers, API keys, prompts or conversation memory, and external access offers no arbitrary function call or code execution.

The runtime does not own application data, domain graph schemas, world scenes, edit history, external execution providers or editor orchestration. Those reach it through explicit host/adaptor boundaries in [architecture](../architecture/overview.md#ecosystem-ownership). [Game UI](../integrations/game-ui.md) changes none of this: Kumihimo is not a game engine and has no ECS, physics, audio, particle simulation or general render graph, and core models no health, items or quests.

Backend-neutral design does not require every backend or platform adapter to exist, and an intended use case does not establish support. [Current work](../roadmap/current.md) owns active scope, [backlog](../roadmap/backlog.md) owns inactive candidates, and [support](../reference/support-matrix.md) owns capability/configuration evidence.
