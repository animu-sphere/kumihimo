# Product principles

Durable principles constrain design without scheduling features. Technical ownership and update rules belong to the [architecture](../architecture/overview.md).

1. Declarative composition above imperative execution.
2. Layout is independent of rendering; rendering is independent of application state.
3. UI documents are backend-neutral, serializable, deterministic, and versioned.
4. The core has no browser engine, JavaScript VM, platform SDK, or OpenUSD requirement.
5. Keyboard/gamepad interaction, text, and semantic metadata are first-class subsystems.
6. Prefer composition, explicit ownership, small interfaces, and useful diagnostics.
7. Keep dependencies modular; validate boundaries before optimizing draw calls.
8. Path-finder edits Kumihimo documents and uses the same runtime for preview.
9. DevTools, tests, and external agents share inspection and ordinary action boundaries; no agent SDK or AI model is required by core. Operations are defined in process first; a protocol such as JSON-RPC or MCP carries them and adds none.
10. Native and Web hosts share the runtime model; browser services belong to optional host adapters.
11. Applications own their state, data, and edit history. Kumihimo provides view bindings and [command and transaction boundaries](../architecture/commands.md), not an application model or undo store.
12. Pointer, keyboard, gamepad, accessibility, and agent input reach the application through one semantic action and command path with the same eligibility; no input source gets a private route.
13. Ordinary application authors work through a small authoring surface and composed widgets: simple by default, explicit when needed, with one recommended form for each meaning. Convenience lowers into the shared runtime, style and ownership model and never trades away the coherence of state, commands, semantic identity and presentation; advanced low-level control does not define the normal learning path.
14. Real application operations and measured authoring friction choose framework work. Prefer an application operation, authoring API, widget, demonstrated runtime gap, minimum fix and regression over speculative subsystem completion.
15. Performance work follows correctness, a real workload, measurement and an identified bottleneck. Significant optimizations declare a baseline, metric, expected improvement, correctness reference and regression check; full-tree evaluation remains the reference.
16. Consistent by default, customizable by design. Widgets look coherent without application styling, and every default appearance can be replaced through the public styling model, by theme or by part, without changing behavior, commands or semantic identity.
17. Keep the core minimal. A widget is first composed from existing primitives; the core grows only when several widgets need the same low-level behavior that composition cannot express correctly, never to host one high-level component.
18. The component is the unit of reuse and the widget the unit of drawing and input. A component starts as one file and is split into structure, style and C++ logic only when its author chooses; composition, props and slots come before inheritance.
19. Local by default. A component's styles, names and state do not reach other components unless it exposes them, and its public parts, tokens and variants are how others change it.
20. Discoverable is not permitted. Types, meaning and operations are machine-readable, while the host decides which of them each outside caller sees and may run.
21. Ready to work at once, and pay only for what is used. Startup is judged by the first correct frame that takes input, not by the first window, and a capability an application does not use adds no startup work, thread or connection.
