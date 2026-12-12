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

## Performance follow-ups

Reduce avoidable runtime work before accelerating what remains. Select independently measurable slices from representative consumers; this list is neither a release gate nor a fixed sequence. Preserve accepted-generation consistency, backend-neutral draw contracts, completion-safe retirement and the full-tree and [scalar reference](../architecture/rendering.md#implemented-scalar-cpu-reference-backend) output. Build and CI cost stays under [validation and CI](#validation-and-ci-follow-ups).

### Measurement and regression evidence

- Extend the [Inspector benchmark](../guides/development.md#performance-benchmark-suite) with representative workloads (idle UI, focus moves, local edits, scrolling, mixed Japanese text, Slang animation, large collections, resize and DPI changes, resource churn), per-stage timings and work counters, cache statistics and allocation/upload counts.
- Performance Inspector: optional completion-safe asynchronous Vulkan timestamps and a combined CPU/GPU view in the [PerformancePanel](../guides/performance-panel.md). Keep timing outside deterministic replay equality; expose missing samples and profiling overhead. Select independent slices from the [Performance Inspector proposal](../proposals/performance-inspector.md).
- Performance regression comparisons with deterministic work-count checks and environment-aware timing baselines. Keep expensive or noisy measurements outside required PR checks unless evidence justifies promotion.

### Reactive evaluation and presentation

- Stage-based invalidation from the existing [property effects](../architecture/styling.md#property-effects), distinguishing style, measurement, placement, paint, input and semantic consumers.
- Incremental presentation evaluation and style resolution, including inherited values, pseudo-states and theme dependencies.
- Dirty computation scheduling instead of unnecessary full scans, keeping lazy evaluation, dependency order, equality suppression and deterministic failure behavior.
- Keyed subtree reuse and structural sharing where ownership, immutable snapshots and measurements justify them.
- Idle scheduling, coalesced frame requests and priority queues beyond the [visibility-aware frame requests](../architecture/rendering.md#implemented-visibility-aware-frame-requests), where host workloads show remaining redundant work.

### Layout, text and large collections

- Incremental measurement and placement, intrinsic measurement caches that last beyond one pass and safe propagation stopping on unchanged outputs.
- Scroll-only fast paths and proven layout boundaries that update clipping, hit testing and semantic geometry without remeasurement.
- Incremental text analysis, shaping and wrapping reuse keyed by font, locale, constraint and resource revision.
- Spatial hit-test indexing for large realized trees or canvases, preserving paint order, transforms, clips and input eligibility.
- Keyed item recycling with bounded retained state for [virtual collections](#collections-and-workspaces), which own variable and two-axis extents.

### Render preparation and GPU resources

- Persistent glyph atlas pages, incremental uploads and completion-safe eviction beyond the [frame-local atlas](../architecture/rendering.md#implemented-frame-local-glyph-atlas), the [dynamic font atlas](../proposals/fonts.md#dynamic-font-atlas).
- Reusable mapped upload storage or frame-slot/ring allocation in place of the per-submission Vulkan vertex buffer, keeping in-flight ownership and failure atomicity.
- Retained render packets, partial buffer uploads and stable batch reuse when resolved paint changes permit them.
- Shader parameter-only updates for [parameter animation](../architecture/rendering.md#implemented-procedural-parameter-animation) and procedural effects, without reevaluating unrelated UI stages.
- Subtree visibility culling, descriptor/binding reuse and bounded layer raster caching where measured workloads justify them.
- Exact coverage early-outs for analytic shapes and strokes that keep the current 4x4 coverage; antialiasing that changes pixels is the Look [advanced antialiasing](#shape-and-vector-graphics) candidate.
- GPU-driven submission only after CPU preparation, upload and batching measurements identify a remaining bottleneck.

### CPU execution and memory

- SIMD coverage, blending, sampling and distance evaluation with a scalar fallback and reference parity; measure x86-64, ARM64 and later Wasm SIMD targets independently.
- Tile binning and parallel CPU rasterization with ordered per-tile composition; damage-based repaint only after dirty-region correctness is established.
- Host-selected CPU compatibility fallback when a GPU backend is unavailable, following measured workloads.
- Frame arenas, scratch-buffer reuse and bounded allocation pools for measured short-lived allocations, without extending borrowed data beyond its declared lifetime.

Contracts and proposals: [incremental evaluation](../proposals/incremental-evaluation.md), [virtualization](../proposals/virtualization.md), [reactive runtime](../architecture/reactive-runtime.md), [layout](../architecture/layout.md), [text](../architecture/text.md), [rendering](../architecture/rendering.md), [inspection](../architecture/inspection.md); measurement conditions: [testing](../guides/testing.md#image-regression-and-performance).

Promote a slice only with a concrete consumer, a baseline, reference-equivalence checks, explicit dependency and lifetime rules, and evidence of reduced work or resource use.

## Layout follow-ups

Extend the existing Flex, Grid, Stack, absolute, anchored and scrolling [layout](../architecture/layout.md) so that C++ and `.kumihimo` describe the same layouts through one resolved-style model, chosen by concrete consumers rather than CSS compatibility. Keep full-tree layout as the reference, layout independent of backends and windows, and identical logical geometry for identical normalized input. The tables list remaining candidates, not a release gate or fixed order.

### Adaptive composition and positioning

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Container queries | Reusable conditions on named containers, so descendants can follow an ancestor's width as [width layouts](../architecture/layout.md#implemented-width-layouts) follow a box's own | One component adapts identically in two differently sized containers |
| Portal | Presentation reparenting into another layer while state, events, focus and semantics keep their logical parent, under [overlays](../proposals/overlays-and-portals.md); Popup, Tooltip and Modal move onto it rather than gaining a second overlay path | A popup inside a clipped scroll area escapes the clip and keeps focus, dismissal and semantics |
| Anchored placement | Anchor nesting beyond [MenuBar submenus](../guides/menu-bar.md#submenus), which [Menu and ContextMenu submenus](#collections-and-workspaces) need, and anchors in a Portal layer, keeping the existing [side flip and boundary shift](../architecture/layout.md#implemented-anchored-popups) | Scroll, DPI, clip, transform, z-order, anchor loss and edge collisions have owner checks |
| Custom layout policy | Side-effect-free measure and arrange contract with stable identifiers, recorded in Replay with version and parameters; `.kumihimo` refers to registered policies | A radial or masonry consumer lays out through the shared contract; an unavailable policy is diagnosed on playback |
| Constraint layout | Only when a concrete layout cannot use the mechanisms above | A consumer shows the need; conflicting or unsatisfiable rules are diagnosed |

### Presentation and tooling

| Candidate | Remaining scope | Done when |
| --- | --- | --- |

Docking follow-ups and virtual collections are [widget candidates](#collections-and-workspaces); measurement caches and incremental layout are [performance candidates](#layout-text-and-large-collections); direction-aware layout belongs to [localization](#later--localization-and-international-layout). Contracts: [layout](../architecture/layout.md), [input](../architecture/input.md).

## Unscheduled — Widgets

Improve existing controls and enable custom and graphics-oriented widgets on the shared UI model. Select small, independent slices from [Settings](../integrations/settings-app.md), [Inspector / Hierarchy](../guides/inspector-hierarchy.md), [Path-finder](../integrations/path-finder.md), a shader tool or another concrete consumer. Reuse the existing authoring, input, styling, animation, overlay and semantic contracts; do not introduce a separate widget runtime. Keep host-owned state and validated command paths. The tables list remaining candidates, not a release gate.

Typed props and bindings, identity, named slots and registration APIs belong to [Authoring and Tooling](#unscheduled--authoring-and-tooling); rendering, style and text foundations to [Look](#unscheduled--look-and-visual-rendering) and [Typography](#later--typography-expansion). This section names the widget outcomes that use them.

### Shared widget mechanisms

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Behavior and presentation | Reusable interaction contracts and stable named parts for a representative Slider or ComboBox; custom paint and content without exposing private node structure | Default and custom presentations produce equivalent value, focus, command and semantic results; cancellation and rejection work in both |
| Widget styling | Public part/state customization, variants and missing state combinations; existing state rules and animation for interaction transitions | An Inspector control and a custom HUD control share behavior while their presentation differs; clocked transitions reproduce |
| Overlay and focus | Additional focus scopes and nested or stacked modal lifetimes on the [Portal](#adaptive-composition-and-positioning) layer, as one operation needs them | Nested popup/modal focus, clipping, dismissal, restoration and rejected updates have owner checks |
| Gesture and selection helpers | Long press, double click, pan/pinch or marquee selection where a concrete widget needs them, with explicit conflict and cancellation rules | Pointer capture, competing gestures, focus and removal produce defined results |
| Semantic completeness | Missing roles, relations, range values and actions for compound and custom-presented controls | Semantic actions use the ordinary validated change path and expose equivalent accepted state; native adapters remain separate |
| Custom widget consumption | A representative custom widget usable from C++ and `.kumihimo` through the existing authoring extension boundary and the [shared widget schema](#kumihimo-language-candidates) | Equivalent identity, props, commands, diagnostics and semantic observations; no second registration or execution model |

### Editing and form controls

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| [TextEditor](../guides/text-editor.md) | Double-click word selection, scrolling inside the editor and while drag-selecting, caret blinking, editing presentation in Replay and snapshot bundles, editing undo/redo and grapheme/BiDi caret movement as text contracts permit | Inspector Notes survives long documents, selection across viewport edges, cancellation and replay; editing-first undo routing is tested |
| [NumberInput](../guides/text-number-input.md) / [VectorInput](../guides/vector-input.md) | Caret painting and pointer placement, numeric range semantics, increment/decrement actions, unit/step handling, modifier-scaled or vertical scrubbing; linked vector fields where useful | Inspector transform editing supports precise and coarse changes with one accepted history operation per gesture |
| Mixed-value property editing | Shared Inspector properties across a selection, with distinct mixed and unset states and an explicit multi-target change policy | Mixed values display correctly; a rejected group edit keeps the earlier accepted values under the chosen transaction contract |
| [ColorPicker](../guides/color-picker.md) | Hex or numeric channel entry, alpha, revert on Escape, numeric range semantics for its area and strip; further color spaces or HDR when rendering contracts permit | Numeric and pointer edits agree; cancel restores the original value; color-space conversion is tested |
| GradientEditor | Stable keyed stops, adding, removing and moving them, color and alpha editing, interpolation and preview | A material or theme consumer edits a gradient through the existing paint contract; reordering and cancellation keep identity |
| CurveEditor | Control points, interpolation, tangent handles, pan/zoom and snapping, with further modes when needed | An animation or parameter-mapping consumer edits and samples a curve consistently; undo and replay are verified |
| Choice and validation controls | Multiple selection, type-ahead and option groups for ComboBox, autocomplete, TagInput and field validation feedback; asynchronous suggestions through existing resource ownership | Keyboard and semantic selection, stale-suggestion rejection and invalid values work without shadow state |
| Range and specialized inputs | RangeSlider, KeyBindingInput, DatePicker/TimePicker, AssetPicker and [FilePathInput](../guides/file-path-input.md) follow-ups where a consumer needs them | Range constraints, conflicts, host resources and cancellation are explicit for the selected control |

### Text and content views

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| CodeEditor | Line numbers, token highlighting, diagnostics, search/replace and indentation on TextEditor; completion and folding as needed | A `.kumihimo` or Slang source is edited and its diagnostics located without a separate text engine |
| [RichText](../guides/rich-text.md) / MarkdownView | Selection, copying and inline content within existing typography contracts; structured Markdown rendering | A document or conversational message displays and copies predictably; links and content boundaries are safe |
| LogViewer / DiffViewer | Search, filtering, follow-end, large content and structured change display | A tool displays a representative large log or diff without realizing the whole document |
| ImageViewer / TerminalView | Image pan/zoom and pixel inspection; ANSI/cell presentation for a concrete terminal consumer | Coordinate mapping or terminal cell updates are correct; process lifetime stays host-owned |

### Collections and workspaces

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| [Virtual collections](../guides/virtual-list.md) | Measured, estimated or variable row extents, follow-end, VirtualGrid and horizontal/table virtualization; lazy loading where needed | A large variable-height log or asset collection keeps scroll anchors across insertion, measurement and resize; realization stays bounded |
| [DataGrid](../guides/table.md) / [TreeTable](../guides/tree-table.md) | An application composing a DataGrid directly, interactive column resizing and sorting, pinned columns and richer cell editing; virtual TreeTable for large stages | A large Inspector table supports keyboard navigation and stable selection through edits and sorting; virtual and fully realized references agree |
| Collection interaction | Multi-item and cross-collection drags, drag scrolling, keyboard and semantic drags, reorderable presentation | Accepted, rejected and cancelled moves keep stable keys, selection and history; external OS drags stay with [host adapters](#later--broader-application-model) |
| ScrollView / ZoomView | Nested scroll routing, inertia or snapping as needed; reusable pan/zoom coordinate mapping | An editor navigates a canvas or large nested view with bounded scrolling and correct hit testing |
| Menus and [command palette](../proposals/command-palette.md) | [Menu/ContextMenu](../guides/menu-context.md) submenus, hover delay and pointer path, check/radio items, separators, shortcut text and [MenuBar](../guides/menu-bar.md) access keys; palette argument prompts, history and filtered reuse | An Inspector or editor workflow is operable by pointer and keyboard and restores focus after dismissal |
| [Docking](../guides/docking.md) / tabs | Floating windows, closing and reopening panels, keyboard docking, saved layouts; tab closing, reordering and overflow as needed | A workspace saves and restores its supported layout; panel identity and focus survive moves; host window lifetime is explicit |
| Additional containers | Drawer, collapsible panel, stepper, Breadcrumb overflow, notification history and masonry presentation for concrete consumers | The selected container has defined layout, focus, visibility and lifetime behavior |

### Graphics and tool widgets

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Graph canvas primitives | Pan/zoom, spatial hit testing, grid/snapping, selection and connection presentation reusable by domain editors | A graph fixture selects and moves objects and navigates a larger canvas; graph domain operations stay in the [graph editor](#later--graph-canvas-and-node-editor) |
| Timeline / KeyframeEditor | Time-axis navigation, tracks, key selection and movement, interpolation and scrubbing | An animation consumer edits keys and seeks through the host clock with consistent preview and history |
| Plot / ProfilerView | Area and scatter plots, histograms, waveforms and profiling tracks beyond the [LinePlot](../guides/line-plot.md); begin with the stacked CPU-stage bars the [Performance Inspector](../proposals/performance-inspector.md) needs | A representative live workload displays and inspects data with measured update/render costs and deterministic sample input |
| ShaderPreview and shader tools | A preview beside the [shader parameter editor](../guides/property-reflection.md#edit-shader-parameters), texture parameter selection, and an application that tunes its shaders through them | A graphics application edits its shaders' parameters live and keeps the last accepted values and paint on rejection |
| Viewport and HUD composition | Overlays on an [external texture](../guides/external-texture.md) viewport, gizmos, minimap, radial menu, gauges and virtual joystick where needed | A concrete graphics host composes overlays with correct coordinates, focus and input; resource import stays a rendering/host contract |

Contracts: [UI model](../architecture/ui-model.md), [input](../architecture/input.md), [commands](../architecture/commands.md), [semantics](../architecture/semantics.md), [layout](../architecture/layout.md), [styling](../architecture/styling.md), [rendering](../architecture/rendering.md), [replay](../architecture/replay.md). Reuse [overlays](../proposals/overlays-and-portals.md), [virtualization](../proposals/virtualization.md), [animation](../proposals/animation.md) and the authoring proposals rather than duplicating their contracts. Write a proposal only when a contract spanning several widgets needs one during implementation.

## Unscheduled — Authoring and Tooling

Join the [C++ authoring API](../proposals/cpp-authoring.md), [`.kumihimo` sources](../proposals/kumihimo-language.md), Slang and [transactional live reload](../proposals/live-reload.md) on the common deterministic runtime, so that `edit -> reload -> inspect -> interact -> capture -> verify` becomes a practical workflow. Units follow use and technical dependency, not versions or dates; independent units run in parallel, and each first reuses what the current contracts already provide.

| Unit | Scope | Done when |
| --- | --- | --- |
| C++ API | [Props and modifier rules](../proposals/cpp-authoring.md#proposed-props-and-modifier-rules) with tested equivalence, replacement, order and defaults; [bindings](../proposals/cpp-authoring.md#proposed-typed-binding) for SearchableComboBox and collections; command handles beyond Buttons and scrollbars | Settings and the Inspector are written and run without runtime internals or dispatchers of their own; equivalent props and modifiers normalize alike |
| Reactive composition | C++ identity scopes, `When` / `Match`, keyed `ForEach`, scoped context such as theme and locale, command scopes, overlay and modal | Reorder, removal and re-add keep identity and clean up correctly; several instances of one component never collide in IDs or commands; a toggled branch has defined lifetime and focus movement; context resolves, updates and disposes per scope |
| Reload foundation | Candidate preparation, accept/reject, last known good, state migration | State preservation and continued operation on failure pass over existing JSON/IR |
| Live loading | A reusable file watching adapter beyond the [Settings starter's view watch](../guides/settings-starter.md#reload-an-edited-view), notifications from the operating system instead of polling, HMR adapters, revisions tied to Replay | A second host, such as the Inspector, reloads its views through the shared adapter; the Web host takes HMR updates |
| Slang, style and animation | Geometry and layout easing in the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade), whose paint already eases transitions, and Replay recording of its eased presentations ([facade proposal](../proposals/cpp-authoring.md#proposed-shape-slang-and-animation-facade)), typed parameter handles (the editing UI is the [shader parameter editor](../guides/property-reflection.md#edit-shader-parameters)), named styles and typed theme tokens on the shared cascade, time-driven animation on the host clock, shader reload in the authoring loop (renderer-side replacement is a [Look candidate](#slang-and-gpu-resources)), resource retirement | GPU paint continues; incompatible shaders are rejected safely and keep the last good paint; switching a standard fill to a Slang fill keeps the shape |
| Editing and reproduction | Replay of reloads and the Path-finder connection; source-aware editing is a [language candidate](#kumihimo-language-candidates) | Accepted changes reproduce; conflicting edits are rejected |

The units follow dependency order, not a strict sequence. The reload foundation can start on the existing IR before the C++ API or reactive composition are done, the [WASM core spike](#later--webgpu-wasm-and-world-space-ui) can run alongside the language, and Slang integration can proceed alongside the language and live loading once the reload contract exists. Replay events and source maps are designed in from the start. The [authoring priorities](../proposals/cpp-authoring.md#priorities) put the props, binding and identity rules first because every other unit builds on them, and the [language priorities](../proposals/kumihimo-language.md#priorities) put the shared widget schema, the typed view interface and scoped identity first for the same reason.

The first reference is the existing [Settings](../integrations/settings-app.md) and [first app](../guides/first-app.md), built in both C++ and `.kumihimo`, extended later to the [Hierarchy / Inspector](../guides/inspector-hierarchy.md) and a Slang HUD. Path-finder operations come from the same loop: source-aware hierarchy/property/style editing, source navigation, actionable reload diagnostics, capture/comparison, a component browser and a practical DevTools/inspection UI where useful. Preserve accepted state on invalid edits and reproduce observations through ordinary [inspection](../architecture/inspection.md), reload and [replay](../architecture/replay.md).

### `.kumihimo` language candidates

The [language proposal](../proposals/kumihimo-language.md) holds the design and priority of each candidate. Each builds on the shared contracts that the units above, the [API facade follow-ups](#api-facade-follow-ups) and the [shared widget mechanisms](#shared-widget-mechanisms) own, and adds no second runtime; the shared watcher stays the Live loading unit and incremental evaluation a [performance candidate](#reactive-evaluation-and-presentation).

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Shared widget schema | Descriptors registered by the code that owns each widget; a compound widget with commands and parts such as ColorPicker; Inspector, Path-finder and agent metadata and custom widget consumption from the same descriptors | A compound widget has C++/view parity, and a tool reads kinds, properties and types without a table of its own |
| Component authoring | Writable props, IDs scoped by owner path and key, slot props and UI-local state as needed | Multiple keyed instances keep identity, focus and validated edits without colliding IDs, state or commands |
| Structured values and command arguments | Record, list, optional and resource types and command parameters in views, over the facade's typed command arguments | Inspector collection operations use no shadow state and replay correctly |
| Style and theme sources | `style` declarations, typed token references and `part` blocks lowering into the shared cascade and widget styling | A HUD presentation written as a view and in C++ lowers alike; undefined tokens and type errors are located |
| Slang and resource sources | Host-resolved shader and resource imports, reflection-checked parameter bindings | A Slang HUD written as a view updates its parameters and keeps the accepted paint on rejection |
| Motion declarations | `transition` and `animation` declarations over the shared transitions and host-clock animation | A reference HUD reproduces timed observations and interruption behavior |
| Imports and exports | Aliases, selective imports and exports once a multi-file consumer collides on names | Two components of one name are used together; unexported and ambiguous names are located |
| Language tooling | A language server on the compiler's resolver and the published widget descriptors, beside `kumihimo_view check` | An editor locates the errors CI's check reports, at the same places |
| Source-aware editing | Source maps, comment-preserving CST or structured patches, revision checks | Path-finder applies a minimal edit and rejects a conflicting one |
| Distribution and host parity | Typed code generation, prevalidated IR, Web host mapping | Source and ahead-of-time loads, and supported native and Web observations, agree |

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

## Unscheduled — Installed SDK

Remaining slices of the [installed SDK proposal](../proposals/installed-sdk.md#slices); the proposal owns their design.

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Package managers | vcpkg and Conan recipes | The same public targets through either manager |
| Shared library and ABI | Symbol export, visibility, RPATH and a compatibility policy | A shared core installs and its compatibility rule is stated |

## Unscheduled — Fonts and default typography

Slices of the [fonts proposal](../proposals/fonts.md#slices), which owns their design. SDK dependency resolution goes first; the builtin backend must not delay the Advanced SDK.

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| F1 SDK dependency resolution | A binary SDK that carries static FreeType and HarfBuzz for the `fonts` component, beside the core-only archive | An external project builds each offered profile from the extracted SDK alone, without preinstalled dependency packages |
| F2 Builtin backend | Vendored stb_truetype and a basic shaper behind the existing `TextShaper` and `GlyphRasterizer` | Basic UI draws without FreeType or HarfBuzz; existing `fonts` behavior does not regress |
| F3 Default fonts and roles | Embedded Inter and JetBrains Mono, an optional Noto Sans JP pack, font roles as theme tokens shared by C++ and `.kumihimo`, license manifest | The proposal's [acceptance](../proposals/fonts.md#acceptance) criteria and ownership tests pass |
| F5 FreeType and HarfBuzz hardening | Complex shaping fixtures and metrics on the existing [font shaper](../architecture/text.md#implemented-font-shaper) | Combining marks, Arabic and mixed-direction fixtures verify within declared support |
| F6 Snapshot and Inspector | Backend identity in snapshot manifests; resolved face, fallback, missing glyphs, cache and atlas measurements in the Inspector | Backend metadata, pinned fonts and measurements are observable from a bundle and the live panel |

F4, the dynamic atlas, is the persistent glyph atlas [performance candidate](#render-preparation-and-gpu-resources); F7 and F8 (Unicode editing, BiDi, IME, color glyphs, variable fonts, MSDF) are in [typography expansion](#later--typography-expansion).

## Unscheduled — Language Bindings and Stable Host Boundary

Follow the application/host work with an independent scripting/tooling consumer when one needs bindings. Evaluate Python, then Rust/Go as needed; define handles, ownership, handle invalidation and errors, with a C ABI facade only where useful. Bind the high-level authoring/host model rather than mirroring internals.

Use the common [UI model](../architecture/ui-model.md); compatibility commitments follow downstream evidence.

[External texture](../architecture/rendering.md#implemented-external-textures) follow-ups, each selected by a concrete producer such as the hydra-toon viewport: importing images, memory or semaphores from another API or process (Vulkan external memory/semaphores, D3D11/D3D12 or OpenGL shared handles), a producer viewport in the [Win32 Vulkan host](../architecture/rendering.md#implemented-win32-vulkan-example-host), corner-radius clipping of the image, and recorded bindings for Replay and snapshot bundles.

## Later — Broader Application Model

Consumer-driven application shells. Host adapters for drag and drop beyond [moves within one collection](../architecture/input.md#implemented-collection-item-dragging) and [typed pointer drags between nodes](../architecture/input.md#implemented-typed-drag-and-drop): external OS drags and clipboard types; drags and tables inside the UI are [widget candidates](#collections-and-workspaces). Add resources, async patterns, context, localization, accessibility or extension boundaries as the application needs them.

See [UI model](../architecture/ui-model.md), [layout](../architecture/layout.md) and [commands](../architecture/commands.md).

## Unscheduled editor extensions

- [Lifecycle conveniences](../proposals/automatic-component-lifecycle.md) with deterministic mount, dispose and resource release; [contained UI fallback](../proposals/error-boundaries.md) that keeps the surrounding UI usable; [owned async resources](../proposals/async-resources.md) with cancellation and stale-result rejection; provider integration.
- Broader reload migration, property reflection and declaration/default origins.
- Control+Z/Control+Shift+Z for ordinary label-history commands, preserving editing-first routing; one host-owned history entry per accepted change, and none for a rejected one.
- Multiple-line fields, clipboard/composition and host shortcut adapters for the editor fixture.
- [Snapshot bundle](../proposals/snapshot-bundles.md) members beyond capture and comparison: invariant declarations, source maps, inspection property records and font-profile or GPU capture through the CLI. Also [agent discovery](../proposals/agent-capability-manifest.md) and edit-to-verification measurements.

Use concrete friction in the [editor fixture](../integrations/path-finder.md) to choose scope, rather than treating all extensions as required.

## Unscheduled accessibility, automation, and runtime adapters

Native accessibility, external semantic invocation through the same validation path as input, recording tools and resource/device-loss diagnostics. [Generation history](../proposals/generation-history.md), bounded JSON-RPC, semantic queries by stable ID, role and state, bounded subscriptions with revisions and unsubscription, or MCP follow a concrete automation consumer.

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

Real-font caret/selection geometry; [RichText](../guides/rich-text.md) text follow-ups: baseline alignment, italic and decorations, wrapping inside long words and links; MSDF/variable fonts; Unicode line breaking, script segmentation/BiDi, emoji and advanced OpenType; font metadata/licensing hooks.

Authored font roles and default fonts are [fonts candidates](#unscheduled--fonts-and-default-typography). See [text](../architecture/text.md), [localization](#later--localization-and-international-layout), the [fonts proposal](../proposals/fonts.md) and [font licensing](../reference/dependencies.md#font-licensing).

## Unscheduled — Look and visual rendering

Improve ordinary UI quality and enable distinctive GPU-native visuals through the [Look proposal](../proposals/look.md), which owns the design rules for choosing and defining these candidates. Select independent, consumer-visible slices; the groups below are neither release gates nor a fixed implementation sequence. CPU performance, Web rendering and typography stay in their own sections.

### Shape and vector graphics

- Shape clipping beyond the [background shape](../architecture/rendering.md#implemented-shape-clipping): clip descendant content to vector paths or a custom SDF shape's own distance, and shape-aware clipping of input.
- Analytic shape expansion: arcs, rings, polygons, stars, squircles and [ellipse](../architecture/rendering.md#implemented-analytic-fills) strokes and local glow as a consumer needs them.
- Advanced strokes: round dash caps and custom joins for [outlines](../architecture/rendering.md#implemented-outlines-and-dashed-strokes), outlines along arbitrary paths, dashed [vector paths](../architecture/rendering.md#implemented-vector-paths) and variable-width strokes where useful.
- Shape boolean operations: union, intersection, subtraction, XOR and smooth SDF composition with declared distance semantics.
- Shape morphing: interpolate compatible geometry or explicit SDF parameters, with defined interruption and bounds behavior.
- Shape-aware hit testing: opt-in CPU geometry for input; never implicitly execute a GPU shader for hit testing.
- Advanced antialiasing: derivative-based distance coverage and improved thin or transformed edges, validated against reference coverage with declared tolerances.

### Paint, images and color

- Mesh gradients: extend the [linear](../architecture/rendering.md#implemented-linear-gradients), [radial](../architecture/rendering.md#implemented-radial-gradients) and [conic](../architecture/rendering.md#implemented-conic-gradients) gradients with defined interpolation and degenerate cases.
- Multi-layer fills: compose several paints on one shape with explicit order, opacity and blending.
- Advanced texture sampling: mipmaps, integer texel access and explicit supported sampler controls for [texture-enabled fills](../architecture/rendering.md#implemented-texture-enabled-procedural-fills).
- Nine-slice images: keep corners and define edge and center scaling.
- Color interpolation and management: opt-in OKLab/OKLCH interpolation, then explicit working and output color spaces and wide-gamut assets where needed.
- HDR output: extended-range rendering, tone mapping and host/display negotiation without changing existing SDR semantics.

### Effects and composition

Starting from [offscreen layers](../architecture/rendering.md#implemented-offscreen-layers) and [backdrop blur](../architecture/rendering.md#implemented-backdrop-blur):

- Alpha and luminance masks: mask a subtree with images, shapes or procedural output under explicit coverage semantics.
- Blend modes: bounded source/destination composition beyond source-over, with explicit isolation and alpha rules.
- Foreground filters: blur, color matrix, saturation and related operations on a rendered subtree.
- Shadow composition: shadows of actual coverage (text, paths, images), beyond the rounded-box [Gaussian and distance-based shadows](../architecture/rendering.md#implemented-box-shadows) and glow.
- Effect chains: ordered composition of bounded effects, with pass fusion where equivalent.
- Custom Slang layer effects: sample rendered subtree content through a declared shader profile with explicit output bounds.
- Backdrop distortion: bounded sampling of prior content for refraction and displacement effects.
- Layer bounds and budgets: author-controlled bounds where necessary, bounded intermediate surfaces and observable resource exhaustion.

### Slang and GPU resources

- Runtime shape/fill composition without a prebuilt [pair artifact](../architecture/rendering.md#implemented-shaped-fills) for every combination; cache by module revision, specialization, target and ABI.
- [Custom shape](../architecture/rendering.md#implemented-custom-shapes) texture inputs under a separately validated profile.
- Reusable Slang modules and material instances with independent parameter values and shared compatible compiled artifacts.
- Multi-pass shader profiles with explicit inputs, outputs, dependencies and bounded intermediate resources.
- Compute integration: host-scheduled, bounded GPU tasks producing resources consumed by drawing, without moving UI state evaluation into shaders.
- GPU particle effects: a concrete consumer of bounded compute and rendering, not a general simulation engine.
- Temporal effects: explicitly managed history resources, reset behavior, frame scheduling and replay semantics.
- Extend [shader hot reload](../architecture/rendering.md#implemented-shader-hot-reload) beyond the Win32 menu host: reusable host integration and asynchronous compilation where supported.

### Consumer and verification follow-ups

- Grow one representative screen with ordinary controls, a styled card and an interactive effect preview, rather than a demo or snapshot catalog per effect; exercise resize, parameter editing, host time and explicit CPU/backend fallbacks. Include an Inspector or other CPU-hosted consumer of procedural fills where useful.
- Evaluate bounded Lottie shape/keyframe playback only for a concrete consumer; do not require full format compatibility. Text decorations belong to [typography](#later--typography-expansion).

Contracts: [rendering](../architecture/rendering.md), [animation](../proposals/animation.md). Checks: [Look verification](../guides/testing.md#look-and-effect-verification). Select and deliver useful slices independently. No candidate commits to a version, date or full graphics subsystem rewrite.

## Later — Graph canvas and node editor

[Graph-editor](../integrations/graph-editor.md) candidates on the [graph canvas primitives](#graphics-and-tool-widgets): nodes, ports and connections; graph drag/history/clipboard; spatial indexing, culling/LOD; subgraphs, layout providers, profiling and deterministic agent operations. Promote stages from a domain application's requirements.

## Later — Conversational and agent workspace

[Conversational workspace](../integrations/conversational-ui.md) candidates: message/composer/streaming foundation; Markdown and code blocks on the [content views](#text-and-content-views), attachments and tool results; branching/persistence; approvals, terminal/files/artifacts and docking; interactive blocks and collaboration. Select representative long/streaming/tool-heavy workloads for validation.

## Unscheduled extensions

Collaboration/presence, [animation](../proposals/animation.md) for scroll offsets, rotation and skew, additional language bindings, other authoring frontends lowering to the [common IR](../proposals/kumihimo-language.md#shared-pipeline), further [SVG](../architecture/rendering.md#implemented-vector-paths) features (gradients, `use`, clip paths) and broader editor transports remain consumer-driven candidates.

## Explicitly deferred

See [non-goals](../product/non-goals.md) for product exclusions. No candidate above commits to a release date or makes its full scope a prerequisite for ordinary feature work.
