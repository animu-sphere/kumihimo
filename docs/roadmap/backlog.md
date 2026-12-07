# Backlog

Inactive, unfinished candidates; [current](current.md) owns selected work and [support](../reference/support-matrix.md) owns implementation/validation status. Expansion for v0.8.0 and beyond follows consumer needs, without fixed version ordering or committed dates.

The backlog holds only work that is not done, under the [planning rules](README.md#planning-rules):

- The pull request that implements a candidate deletes it, or the delivered part of a partially delivered one, from this page. Do not mark items done, in progress or partial.
- Selecting a candidate moves it to current; only its unselected remainder stays here.
- Before adding or rewording a candidate, check the public headers, owner tests and support matrix, and write only the remaining scope.
- Delivery history belongs in the [changelog](../../CHANGELOG.md), contracts on their architecture pages and validated scope in the support matrix.

Use the selected Inspector / Hierarchy application to identify the next user-visible blocker. Other concrete consumers and useful visual outcomes can also motivate independent slices; the candidates below are not a prerequisite checklist.

## Near-term editing and development experience

- Clipboard follow-ups: asynchronous results and additional consumers beyond the [Inspector's synchronous name copy/cut/paste](../guides/inspector-hierarchy.md#host-and-observation-boundary).
- Japanese input follow-ups: physical IME validation, clause decoration, and reconversion after the [Inspector composition](../guides/inspector-hierarchy.md#japanese-ime-composition).
- Observation: make selection, focus, layout and command results easier to trace through existing [inspection](../architecture/inspection.md).
- Failed updates beyond name editing: select a concrete non-text operation that needs recoverable rejection feedback.
- Focused reload/development aids: shorten one edit -> update -> inspect round trip when manual repetition becomes a bottleneck.

Select these as individual application slices, not a combined release gate. Broader tooling remains below.

## Validation and CI follow-ups

The [PR Core / main Integration split](../guides/development.md#ci-scopes-and-reproducible-measurements) remains the baseline.

- Further Diagnostics fixture reduction or finer test selection if [measurements](../guides/development.md#focused-checks-and-timing) justify the maintenance cost.
- Required-check changes after validating replacement coverage under the [testing policy](../guides/testing.md#measurement-and-safe-reduction).
- Include reduction in Kumihimo's public headers: a check's includes take most of its compilation, but [precompiling](https://github.com/animu-sphere/kumihimo/blob/fde66994902f2bdb8b98570944db60b6402bbadc/docs/reference/support-matrix.md#local-precompiled-header-measurement-2026-11-30) the Kumihimo headers changed what some checks mean, so fewer or lighter includes are the remaining way to shorten uncached builds. Measure one header at a time.
- Remaining Debug cost of the Inspector smoke cases, spread over style resolution, layout, document validation and property lookup ([profile](https://github.com/animu-sphere/kumihimo/blob/fde66994902f2bdb8b98570944db60b6402bbadc/docs/reference/support-matrix.md#debug-inspector-cost-2026-11-30)), if `history`, `notes` and `material` are to leave the extended checks.
- The PR workflow still builds with the Visual Studio generator and without the compiler cache, which it must not write from untrusted code; Ninja alone shortened [Integration](https://github.com/animu-sphere/kumihimo/blob/fde66994902f2bdb8b98570944db60b6402bbadc/docs/reference/support-matrix.md#hosted-generator-comparison-2026-11-30) builds by about 30 %.

## Layout follow-ups

- Positioned-ancestor containing boxes; percentage sizing, aspect ratio and responsive rules.
- Grid explicit child cell selection, implicit tracks or advanced allocation.
- Additional intrinsic sizing, column/reverse Flex wrapping, align-content, align-self and baseline alignment.
- Anchor nesting beyond [MenuBar submenus](../guides/menu-bar.md#submenus), such as submenus in a Menu or ContextMenu.
- Virtualized layouts for larger workspaces; [docking](../guides/docking.md) follow-ups: floating windows, closing and reopening panels, keyboard docking and saved layouts.

Contracts: [layout](../architecture/layout.md), [input](../architecture/input.md); mechanisms: [overlays](../proposals/overlays-and-portals.md), [virtualization](../proposals/virtualization.md).

## Application UI follow-ups

- Composition and identity: see the [reactive composition unit](#unscheduled--authoring-and-tooling) and [API facade follow-ups](#api-facade-follow-ups).
- [TextEditor](../guides/text-editor.md) follow-ups: double-click word selection, scrolling inside the editor and while drag-selecting, caret blinking and editing presentation in Replay and snapshot bundles.
- Richer menu items, a submenu hover delay and pointer path, [MenuBar](../guides/menu-bar.md) access keys and shortcut text, additional dialogs/Inspector controls, multiple selection beyond ListView/TreeView (such as editing shared Inspector properties with mixed values or dragging several rows) and extra focus scopes.
- [ColorPicker](../guides/color-picker.md) follow-ups: hex or numeric channel entry, alpha, revert on Escape and numeric range semantics for its area and strip.
- Shared Portal behavior or nested/stacked modal lifetimes when an overlay operation needs them.
- A practical DevTools/inspection UI.

Consumers: [Settings](../integrations/settings-app.md), [Path-finder](../integrations/path-finder.md).

## Unscheduled — Authoring and Tooling

Join the [C++ authoring API](../proposals/cpp-authoring.md), [`.kumihimo` sources](../proposals/kumihimo-language.md), Slang and [transactional live reload](../proposals/live-reload.md) on the common deterministic runtime, so that `edit -> reload -> inspect -> interact -> capture -> verify` becomes a practical workflow. Units follow use and technical dependency, not versions or dates; independent units run in parallel, and each first reuses what the current contracts already provide.

| Unit | Scope | Done when |
| --- | --- | --- |
| C++ API | [Props and modifier rules](../proposals/cpp-authoring.md#proposed-props-and-modifier-rules) with tested equivalence, replacement, order and defaults; [bindings](../proposals/cpp-authoring.md#proposed-typed-binding) for SearchableComboBox, RadioGroup and collections; command handles beyond Buttons and scrollbars; facade routing for the Settings fixture's first Checkbox scenario and the Inspector's palette, menus, SearchableComboBox, ColorPicker, scrubbing and color drag | Settings and the Inspector are written and run without runtime internals or dispatchers of their own; equivalent props and modifiers normalize alike |
| Reactive composition | C++ identity scopes, `When` / `Match`, keyed `ForEach`, scoped context such as theme and locale, command scopes, overlay and modal | Reorder, removal and re-add keep identity and clean up correctly; several instances of one component never collide in IDs or commands; a toggled branch has defined lifetime and focus movement; context resolves, updates and disposes per scope |
| Reload foundation | Candidate preparation, accept/reject, last known good, state migration | State preservation and continued operation on failure pass over existing JSON/IR |
| `.kumihimo` base contract | The first app's [base syntax](../proposals/kumihimo-language.md#base-syntax), types, diagnostics and formatter; typed state, command and prop interop with C++ | Grammar, types, diagnostics and C++ parity of the first app are written down; formatting is idempotent |
| Imports and keyed UI | [Imports](../proposals/kumihimo-language.md#imports-and-name-resolution), `key` and records in [repetition](../proposals/kumihimo-language.md#conditionals-repetition-and-identity), named slots and command props on the reactive composition | A multi-file reuse example means the same in C++ and `.kumihimo`; reorder and identity have owner tests |
| Live loading | Explicit reload of the first app's and Settings' views, then file watching and HMR adapters, dependency graph, revisions | Accepted and rejected edits keep focus and scroll; saving keeps state; a mistake shows diagnostics and recovers |
| Slang, style and animation | [Shape, fill and animation facade](../proposals/cpp-authoring.md#proposed-shape-slang-and-animation-facade), shader parameter type checks and editing, named styles and typed theme tokens on the shared cascade, time-driven animation on the host clock, shader reload, resource retirement | GPU paint continues; incompatible shaders are rejected safely and keep the last good paint; switching a standard fill to a Slang fill keeps the shape |
| Editing and reproduction | Replay of reloads, Path-finder connection, structured editing | Accepted changes reproduce; conflicting edits are rejected |
| Extensions | Ahead-of-time compilation, language server, typed code generation, incremental update | Real use shows the need and the measured gain |

The units follow dependency order, not a strict sequence. The reload foundation can start on the existing IR before the C++ API or reactive composition are done, the [WASM core spike](#later--webgpu-wasm-and-world-space-ui) can run alongside the language, and Slang integration can proceed alongside the language and live loading once the reload contract exists. Replay events and source maps are designed in from the start. The [authoring priorities](../proposals/cpp-authoring.md#priorities) put the props, binding and identity rules first because every other unit builds on them.

The first reference is the existing [Settings](../integrations/settings-app.md) and [first app](../guides/first-app.md), built in both C++ and `.kumihimo`, extended later to the [Hierarchy / Inspector](../guides/inspector-hierarchy.md) and a Slang HUD. Path-finder operations come from the same loop: source-aware hierarchy/property/style editing, source navigation, actionable reload diagnostics, capture/comparison and a component browser where useful. Preserve accepted state on invalid edits and reproduce observations through ordinary [inspection](../architecture/inspection.md), reload and [replay](../architecture/replay.md).

### API facade follow-ups

Select API slices by concrete authoring friction in Settings, Inspector / Hierarchy, Path-finder or another representative consumer. Extend the existing facade and shared UI model rather than adding a parallel state, event or execution model. The units above own composition, reload, language and paint; host adapters stay under their own sections.

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Projected bindings | Typed member and keyed-item projections of host structs through the existing change path | The Inspector edits a structured model without shadow state; rejected edits keep the earlier value and stale projections are diagnosed |
| Typed command arguments | C++-typed arguments on command handles, so many controls request one registered command with their own argument; replayable argument contracts on the existing typed parameters | Multiple rows share one command; native and semantic invocation produce equivalent results |
| Collection authoring | Observable and derived (filtered, sorted, mapped) keyed collections, with host-owned data and selection semantics | Insert, remove, reorder and filter preserve valid identity and selection without redundant state |
| Unified diagnostics | Stage, node identity and revision on the shared `Diagnostic` record for construction, change, reload and shader preparation failures | A C++ consumer or tool attributes a failure to its stage and node from the record alone |
| Facade simplification | Remove unnecessary wrappers and inconsistent entry points; keep public headers lean | A representative app uses the ordinary facade without internal headers; existing contracts and compile-cost checks pass |

Keep candidates independent where possible; the binding and change contract underlies projections, typed arguments and undo integration. Prefer extending existing APIs, explicit ownership and deterministic observations. These candidates are not a release gate.

## Unscheduled — Language Bindings and Stable Host Boundary

Follow the application/host work with an independent scripting/tooling consumer when one needs bindings. Evaluate Python, then Rust/Go as needed; define handles, ownership, handle invalidation and errors, with a C ABI facade only where useful. Bind the high-level authoring/host model rather than mirroring internals.

Use the common [UI model](../architecture/ui-model.md); compatibility commitments follow downstream evidence.

[External texture](../architecture/rendering.md#implemented-external-textures) follow-ups, each selected by a concrete producer such as the hydra-toon viewport: importing images, memory or semaphores from another API or process (Vulkan external memory/semaphores, D3D11/D3D12 or OpenGL shared handles), a producer viewport in the [Win32 Vulkan host](../architecture/rendering.md#implemented-win32-vulkan-example-host), corner-radius clipping of the image, and recorded bindings for Replay and snapshot bundles.

## Later — Broader Application Model

Consumer-driven application shells, [command palette](../proposals/command-palette.md) argument prompts, history and filtered reuse, a virtual [TreeTable](../guides/tree-table.md) for large stages, and interactive column resizing and sorting for [Table and DataGrid](../guides/table.md) and TreeTable. Larger collections and drag and drop beyond [moves within one collection](../architecture/input.md#implemented-collection-item-dragging) and [typed pointer drags between nodes](../architecture/input.md#implemented-typed-drag-and-drop) include keyboard and semantic drags, external OS drags, clipboard types and drag scrolling. Add resources, async patterns, context, localization, accessibility or extension boundaries as the application needs them.

See [UI model](../architecture/ui-model.md), [layout](../architecture/layout.md) and [commands](../architecture/commands.md).

## Later — Performance and Scale

Select an identified bottleneck from representative application traces:

- [Incremental evaluation](../proposals/incremental-evaluation.md), stage dirtiness, text caches, virtualization and paint reuse.
- Retained display items, partial uploads, batching and allocation reduction.
- Bounded reactive observations and update-cause traces.
- Host-clock animation, priority queues, visibility-aware transition and preparation work beyond [shader motion frame requests](../architecture/rendering.md#implemented-visibility-aware-frame-requests), or parallel preparation where measurements justify them.

Compare against full-tree/scalar references and report workload, conditions and timing noise under [testing](../guides/testing.md#image-regression-and-performance).

## Unscheduled editor extensions

- [Lifecycle conveniences](../proposals/automatic-component-lifecycle.md) with deterministic mount, dispose and resource release; [contained UI fallback](../proposals/error-boundaries.md) that keeps the surrounding UI usable; [owned async resources](../proposals/async-resources.md) with cancellation and stale-result rejection; provider integration.
- Broader reload migration, property reflection and declaration/default origins.
- Portal/palette operations; variable-height, measured or follow-end [virtual lists](../proposals/virtualization.md) beyond the fixed-extent [VirtualListView/VirtualTreeView](../guides/virtual-list.md).
- Control+Z/Control+Shift+Z for ordinary label-history commands, preserving editing-first routing; one host-owned history entry per accepted change, and none for a rejected one.
- Multiple-line fields, clipboard/composition and host shortcut adapters for the editor fixture.
- [Snapshot bundle](../proposals/snapshot-bundles.md) members beyond capture and comparison: invariant declarations, source maps, inspection property records and font-profile or GPU capture through the CLI. Also [agent discovery](../proposals/agent-capability-manifest.md) and edit-to-verification measurements.

Use concrete friction in the [editor fixture](../integrations/path-finder.md) to choose scope, rather than treating all extensions as required.

## Unscheduled accessibility, automation, and runtime adapters

Native accessibility, external semantic invocation through the same validation path as input, recording tools, resource/device-loss diagnostics and install/export packaging. [Generation history](../proposals/generation-history.md), bounded JSON-RPC, semantic queries by stable ID, role and state, bounded subscriptions with revisions and unsubscription, or MCP follow a concrete automation consumer.

Adapters share ordinary [semantics](../architecture/semantics.md), [commands](../architecture/commands.md) and [inspection](../architecture/inspection.md); validate their own platform/lifetime boundary.

## Later — WebGPU, WASM, and world-space UI

Evaluate Web hosting, WebGPU rendering and browser text/input separately on the common runtime, with platform-specific parity fixtures under [Web host](../proposals/web-host.md). Units follow dependency, and the first can start alongside the authoring work:

| Unit | Done when |
| --- | --- |
| WASM core spike | The first app runs headless in WASM with semantic, layout and paint parity, and its size is measured |
| Minimal browser WebGPU host | The same first app displays, resizes, takes pointer and keyboard input, toggles its Checkbox and reports semantics |
| TypeScript facade and Web lifecycle | Typed state and commands, disposal, asynchronous results and batched boundaries are verified with native parity |
| Web editing and accessibility | Japanese IME, focus round trips, clipboard and a screen reader are checked on real browsers |
| Web shaders, reload and replay | WGSL artifacts, HMR and accepted revisions replay with native/Web comparison |
| Playground and Path-finder | Editing UI and Slang, preview, diagnostics and snapshots work as one operation |

Workers/OffscreenCanvas and large optimizations follow measurement.

World-space adapters, streamed resources and additional native backends follow consumer requirements.

## Later — Localization and international layout

Locale/message identity, typed arguments and provider integration; versioned catalogs, fallback, runtime switching and atomic replacement; plural/select and locale formatting; direction-aware layout/text/icons; inspection and reproducible locale transitions.

See [localization](../architecture/localization.md), [dependency choices](../reference/dependencies.md#proposed-localization-choices) and [fixture selection](../guides/testing.md#localization-fixtures). A concrete localization library stays outside core.

## Later — Typography expansion

Real-font caret/selection geometry and authored font aliases; [RichText](../guides/rich-text.md) follow-ups: selection and copy, baseline alignment, italic and decorations, wrapping inside long words and links; MSDF/variable fonts; Unicode line breaking, script segmentation/BiDi, emoji and advanced OpenType; font metadata/licensing hooks.

See [text](../architecture/text.md), [localization](#later--localization-and-international-layout) and [font licensing](../reference/dependencies.md#font-licensing).

## Unscheduled — Look and visual rendering

Improve ordinary screens and enable distinctive GPU visuals through the [Look proposal](../proposals/look.md), whose [slices](../proposals/look.md#candidate-implementation-slices) list the remaining shapes, paints, effects and composition. Candidates outside those slices:

- Verify that a [shader parameter manifest](../architecture/rendering.md#implemented-shader-parameter-reflection) belongs to its compiled artifact.
- [Shader hot reload](../architecture/rendering.md#implemented-shader-hot-reload) beyond the Win32 menu host: replacing a shader while earlier frames are in flight instead of idling the device, a reusable host helper and other hosts.
- A representative screen that grows with the features rather than a demo or snapshot catalog per effect.

This is a suggested progression, not fixed ordering or permanent shader/API limits. Promote useful slices without requiring the whole direction or expanding the v0.7.0 completion gate. Contracts: [rendering](../architecture/rendering.md), [animation](../proposals/animation.md); checks: [Look verification](../guides/testing.md#look-and-effect-verification).

## Later — Analytic primitives and CPU compatibility performance

Shared analytic coverage follows the [Look direction](#unscheduled--look-and-visual-rendering). CPU tiles, damage-based repaint, workers/SIMD and host-selected compatibility fallback follow measured workloads. Compare optimized output with the [scalar reference](../architecture/rendering.md#implemented-scalar-cpu-reference-backend) before measuring performance.

## Later — Graph canvas and node editor

[Graph-editor](../integrations/graph-editor.md) candidates: pan/zoom canvas; nodes/ports/connections and hit testing; selection/drag/history/clipboard; spatial indexing, culling/LOD; subgraphs, layout providers, profiling and deterministic agent operations. Promote stages from a domain application's requirements.

## Later — Conversational and agent workspace

[Conversational workspace](../integrations/conversational-ui.md) candidates: message/composer/streaming foundation; Markdown/code/attachments/tool results; branching/persistence; approvals, terminal/files/artifacts and docking; interactive blocks and collaboration. Select representative long/streaming/tool-heavy workloads for validation.

## Unscheduled extensions

Timeline/plotting, collaboration/presence, [animation](../proposals/animation.md) for scroll offsets, rotation and skew, additional language bindings, other authoring frontends lowering to the [common IR](../proposals/kumihimo-language.md#shared-pipeline), richer paint composition, further [SVG](../architecture/rendering.md#implemented-vector-paths) features (dashes, gradients, `use`, clip paths) and broader editor transports remain consumer-driven candidates.

## Explicitly deferred

See [non-goals](../product/non-goals.md) for product exclusions. No candidate above commits to a release date or makes its full scope a prerequisite for ordinary feature work.
