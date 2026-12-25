# Backlog

Unselected, unfinished candidates. [Current](current.md) owns selected work, the [support matrix](../reference/support-matrix.md) implementation and validation status, the [changelog](../../CHANGELOG.md) delivery history and architecture pages their contracts.

## Reading and maintaining this page

- **Areas and priority.** Candidates are grouped by area. **P0** is the foundation an ordinary application needs next, **P1** makes applications practical and **P2** widens what they can do. [Foundations](#foundations) (authoring, performance, CI, distribution and platforms) have no area priority. Priorities guide selection without assigning versions or dates; a concrete consumer still selects each row.
- **One notation.** Each area is a table of `Candidate | Remaining scope | Done when`. Remaining scope names only what is missing; Done when names an observable outcome. Where every row shares one outcome, the table drops the column and states the outcome once below it. Link to an owner instead of restating its contract.
- **One place per candidate.** A candidate lives in one area; others link to it.
- **Only unfinished work**, under the [planning rules](README.md#planning-rules). The pull request that implements a candidate deletes it, or its delivered part, from this page; do not mark items done, in progress or partial. Selecting a candidate moves it to current, leaving only its unselected remainder here.
- **Check before writing.** Before adding or rewording a candidate, check the public headers, owner tests, the guide's stated limits and the support matrix, and write only the remaining scope.
- **Compose first.** A new widget is first tried as a composition of existing primitives, under the [product principles](../product/principles.md). Widget names below are candidates to add, strengthen or make public, not a list of what is missing.

## Order across areas

The framework is built on [components and styles](../architecture/ui-model.md#implemented-kumihimo-views) in this dependency order. A step says which candidates come first when several could be chosen; it is not a release plan, and identity, accessibility and input contracts are considered from the first step rather than left to a later one.

1. **Reactive updates and the design system**: [stage invalidation](#reactive-evaluation-and-presentation), [motion tokens](#tokens-and-widget-looks) and [transactional reload](#authoring-and-tooling).
2. **Interaction and meaning**: context under [reactive composition](#authoring-and-tooling), [overlays, focus, event routing and gestures](#p0--overlay-focus-and-interaction), and [commands and semantics](#p1--accessibility-and-os-integration) shared by people, programs and agents.
3. **Scale and customization**: [virtual collections](#collections-and-containers), [control templates](#p1--custom-widgets-and-extensibility) and [motion](#p1--motion).
4. **Tools and agents**: the [component catalog, observation and external access](#p2--agent-experience).

[Modifier rules](#authoring-and-tooling), [container queries](#p0--composition-and-layout) and further rendering optimization follow use and measurement.

## P0 — Composition and layout

The [public Box](../architecture/ui-model.md#implemented-c-form-authoring), one name for each layout field in both authoring paths, Center, Surface and Card, and [width layouts](../architecture/layout.md#implemented-width-layouts) written in both paths are in place, shown together by the [UI Kit](../guides/ui-kit.md)'s application screen. These candidates extend the [layout](../architecture/layout.md) engine beyond that, chosen by concrete consumers rather than CSS compatibility. Full-tree layout stays the reference, layout stays independent of backends and windows, and identical normalized input gives identical logical geometry.

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Container queries | Reusable conditions on named containers, such as a dock panel, so descendants follow an ancestor's width as [width layouts](../architecture/layout.md#implemented-width-layouts) follow a box's own | One component adapts identically in two differently sized containers; a condition that would change the size it reads is diagnosed, never iterated |
| Nested scrolling and zoom | Nested scroll routing, inertia or snapping as needed; reusable pan/zoom coordinate mapping | An editor navigates a canvas or large nested view with bounded scrolling and correct hit testing |
| Custom layout policy | Side-effect-free measure and arrange contract with stable identifiers, recorded in Replay with version and parameters; `.kumihimo` refers to registered policies | A radial or masonry consumer lays out through the shared contract; an unavailable policy is diagnosed on playback |
| Constraint layout | Only when a concrete layout cannot use the mechanisms above | A consumer shows the need; conflicting or unsatisfiable rules are diagnosed |

Anchored placement and docking are under [overlay and interaction](#p0--overlay-focus-and-interaction), further incremental layout under [performance](#layout-text-and-large-collections), direction-aware layout under [localization](#localization-and-international-layout).

## P0 — Styling and visual quality

Every widget has [public parts and a token-driven default look](../architecture/styling.md#implemented-widget-parts), shown in the [UI Kit](../guides/ui-kit.md). The candidates below build on them. The [Look proposal](../proposals/look.md) owns the design rules for the visual rendering candidates. Each is a small slice that a consumer can see, shown on the UI Kit or another reference screen with resize, parameter editing, host time and explicit CPU and backend fallbacks, not in a demo of its own. CPU performance, Web rendering and typography stay in their own areas.

### Tokens and widget looks

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Motion tokens | Typed tokens for motion (duration, easing) beside the [widget tokens](../architecture/styling.md#implemented-widget-looks), read by widget defaults and `.kumihimo` transitions | A dark or brand theme changes timings through tokens alone; token-timed transitions reproduce in Replay |
| State combinations and transitions | Combined states such as focused and hovered, and clocked transitions between interaction states in widget defaults | An Inspector control and a custom HUD control share behavior while their presentation differs; clocked transitions reproduce |
| Gradient borders | Gradient paint on borders and outlines, beside the existing [inset shadows](../architecture/rendering.md#implemented-box-shadows) and focus rings | A card or focus ring draws a gradient border identically on the CPU reference and Vulkan |

### Shape and vector graphics

| Candidate | Remaining scope |
| --- | --- |
| Shape clipping | Clip descendant content to vector paths or a custom SDF shape's own distance, beyond the [background shape](../architecture/rendering.md#implemented-shape-clipping); shape-aware clipping of input |
| Continuous corners | An opt-in corner whose curvature changes gradually (a squircle), the same for fill, border, outline, shadow and clip; existing corners keep their shape, and no exact match with another platform is promised |
| Analytic shapes | Arcs, rings, polygons, stars, [ellipse](../architecture/rendering.md#implemented-analytic-fills) strokes and local glow as a consumer needs them |
| Advanced strokes | Round dash caps and custom joins for [outlines](../architecture/rendering.md#implemented-outlines-and-dashed-strokes), outlines along arbitrary paths, dashed [vector paths](../architecture/rendering.md#implemented-vector-paths), variable-width strokes |
| Shape boolean operations | Union, intersection, subtraction, XOR and smooth SDF composition with declared distance semantics |
| Shape-aware hit testing | Opt-in CPU geometry for input; never an implicit GPU shader for hit testing |
| Advanced antialiasing | Beyond [smooth edges](../proposals/look.md#smooth-edges): derivative-based distance coverage where it measures faster than the sample grid, and strokes too thin for the grid, against reference coverage with declared tolerances |
| Snapped outlines and content | Extend [edge snapping](../architecture/rendering.md#implemented-edge-snapping) to outlines, so a focus ring keeps its distance to a snapped box, and to children that fill a bordered parent, which can leave a one-pixel gap at fractional scales |
| SVG features | Gradients, `use` and clip paths beyond the implemented [SVG subset](../architecture/rendering.md#implemented-vector-paths) |

### Paint, images and color

| Candidate | Remaining scope |
| --- | --- |
| Mesh gradients | Beyond the [linear](../architecture/rendering.md#implemented-linear-gradients), [radial](../architecture/rendering.md#implemented-radial-gradients) and [conic](../architecture/rendering.md#implemented-conic-gradients) gradients, with defined interpolation and degenerate cases |
| Multi-layer fills | Several paints on one shape with explicit order, opacity and blending |
| Texture sampling | Mipmaps, integer texel access and explicit sampler controls for [texture-enabled fills](../architecture/rendering.md#implemented-texture-enabled-procedural-fills) |
| Nine-slice images | Fixed corners with defined edge and center scaling |
| Color management | Opt-in OKLab/OKLCH interpolation, then explicit working and output color spaces and wide-gamut assets |
| HDR output | Extended-range rendering, tone mapping and host/display negotiation without changing SDR semantics |

### Effects and composition

Starting from [offscreen layers](../architecture/rendering.md#implemented-offscreen-layers) and [backdrop blur](../architecture/rendering.md#implemented-backdrop-blur), and only after measuring GPU cost and composition order:

| Candidate | Remaining scope |
| --- | --- |
| Masks | Alpha and luminance masks of a subtree from images, shapes or procedural output, with explicit coverage semantics |
| Blend modes | Bounded source/destination composition beyond source-over, with explicit isolation and alpha rules |
| Foreground filters | Blur, color matrix, saturation and related operations on a rendered subtree |
| Coverage shadows | Shadows of actual coverage (text, paths, images), beyond the rounded-box [shadows](../architecture/rendering.md#implemented-box-shadows) and glow |
| Effect chains | Ordered composition of bounded effects, with pass fusion where equivalent |
| Custom Slang layer effects | Sampling rendered subtree content through a declared shader profile with explicit output bounds |
| Backdrop distortion | Bounded sampling of prior content for refraction and displacement |
| Layer bounds and budgets | Author-controlled bounds where necessary, bounded intermediate surfaces, observable resource exhaustion |

### Slang and GPU resources

| Candidate | Remaining scope |
| --- | --- |
| Runtime shape/fill composition | Without a prebuilt [pair artifact](../architecture/rendering.md#implemented-shaped-fills) per combination; cache by module revision, specialization, target and ABI |
| Custom shape textures | Texture inputs for [custom shapes](../architecture/rendering.md#implemented-custom-shapes) under a separately validated profile |
| Modules and material instances | Reusable Slang modules and material instances with independent parameters and shared compatible artifacts |
| Multi-pass profiles | Explicit inputs, outputs, dependencies and bounded intermediate resources |
| Compute integration | Host-scheduled, bounded GPU tasks producing resources that drawing consumes, without moving UI state evaluation into shaders |
| GPU particles | A concrete consumer of bounded compute and rendering, not a general simulation engine |
| Temporal effects | Managed history resources, reset behavior, frame scheduling and replay semantics |
| Shader hot reload | Reusable host integration and asynchronous compilation beyond the [Win32 menu host](../architecture/rendering.md#implemented-shader-hot-reload) |

Done when, for every visual rendering row: the slice matches the CPU reference within declared tolerances, states its backend fallbacks and is checked under [Look verification](../guides/testing.md#look-and-effect-verification). No row commits to a full graphics subsystem rewrite.

## P0 — Overlay, focus and interaction

Treat popups, modals and drags as contracts over input, focus and lifetime on the [Portal](../architecture/layout.md#implemented-portals) layers, not as paint stacked on top, under the [overlays proposal](../proposals/overlays-and-portals.md).

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Nested overlays and focus scopes | Focus scopes and traps for layers that are not modal; popups nested with modals; Escape, outside-press and parent-removal rules between them; one z-order, clip and input routing for every layer | A ComboBox inside a Dialog and a submenu inside a ContextMenu work and restore focus on close; nested popup focus, clipping, dismissal, restoration and rejected updates have owner checks |
| Anchored placement | Anchors inside another layer, such as a ComboBox list in a Dialog, and anchor nesting beyond [MenuBar submenus](../guides/menu-bar.md#submenus), keeping the [side flip and boundary shift](../architecture/layout.md#implemented-anchored-popups) | Scroll, DPI, clip, transform, z-order, anchor loss and edge collisions have owner checks |
| Menus and command palette | [Menu/ContextMenu](../guides/menu-context.md) submenus, hover delay and pointer path, check/radio items, separators, shortcut text and [MenuBar](../guides/menu-bar.md) access keys; palette argument prompts, history and filtered reuse ([proposal](../proposals/command-palette.md)) | An Inspector or editor workflow is operable by pointer and keyboard and restores focus after dismissal |
| Event routing and gestures | [Capture, target and bubble order](../architecture/input.md#proposed-event-routing) where one binding owner per event is not enough; long press, double click, pan/pinch or marquee selection where a concrete widget needs them, with explicit conflict and cancellation rules | Pointer capture, focus, removal and competing scrolls, drags and clicks produce defined results with owner checks |
| Explicit interaction states | Named states and transitions for compound controls, such as a select, menu, dialog or drag, where several booleans can disagree; a single boolean stays a boolean | One control's open, closing, cancelled and rejected paths are listed and tested as transitions, with unchanged behavior elsewhere |
| Drag and drop | Multi-item and cross-collection drags, auto-scroll while dragging, keyboard and semantic drags, cancellation, reorderable presentation | Accepted, rejected and cancelled moves keep stable keys, selection and history |
| [Docking](../guides/docking.md) and floating panels | Floating panels, closing and reopening panels, keyboard docking, saved layouts, tab closing, reordering and overflow; multi-window docking once host windows are explicit | A workspace saves and restores its layout; panel identity and focus survive moves; host window lifetime is explicit |

External OS drags are under [OS integration](#p1--accessibility-and-os-integration).

## P1 — Typography and text editing

Practical text handling, including mixed Latin and Japanese text. The [text](../architecture/text.md) page owns the contract and the [fonts proposal](../proposals/fonts.md#slices) the font slices.

### Text editing

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| [TextEditor](../guides/text-editor.md) | Double-click word selection, scrolling inside the editor and while drag-selecting, caret blinking, editing presentation in Replay and snapshot bundles, multiple-line fields in the [editor fixture](../integrations/path-finder.md) | Inspector Notes survives long documents, selection across viewport edges, cancellation and replay |
| Undo and redo | Undo inside text fields with editing-first routing; Control+Z/Control+Shift+Z for ordinary label-history commands, one host-owned entry per accepted change and none for a rejected one | Editing-first undo routing is tested; a rejected change leaves no history entry |
| Clipboard | Asynchronous results, further consumers and clipboard types beyond the [Inspector's synchronous name copy, cut and paste](../guides/inspector-hierarchy.md#host-and-observation-boundary), with host shortcut adapters | A second consumer copies and pastes through the same host boundary; a late or failed result is rejected without changing accepted state |
| Japanese IME | Physical IME validation, clause decoration, candidate window position and reconversion after the [Inspector composition](../guides/inspector-hierarchy.md#japanese-ime-composition) | Composition, commit and cancel are validated with a physical IME, with the candidate window beside the caret |
| Unicode editing | Grapheme-cluster caret movement and deletion, BiDi, Unicode line breaking and script segmentation (F7) | Input, selection and editing of Japanese, English, emoji and combining sequences have tests |

### Fonts and typography

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| F5 FreeType and HarfBuzz hardening | Complex shaping fixtures and metrics on the existing [font shaper](../architecture/text.md#implemented-font-shaper) | Combining marks, Arabic and mixed-direction fixtures verify within declared support |
| F6 Snapshot and Inspector | Backend identity in snapshot manifests; resolved face, fallback, missing glyphs, cache and atlas measurements in the Inspector | Backend metadata, pinned fonts and measurements are observable from a bundle and the live panel |
| Spacing and truncation | Letter spacing and truncation with an ellipsis, beside the existing line height | A narrow label truncates identically on every backend and keeps its full text in semantics |
| Advanced font rendering | Real-font caret and selection geometry, color glyphs, variable fonts, MSDF and advanced OpenType (F8); font metadata and licensing hooks under [font licensing](../reference/dependencies.md#font-licensing) | The selected feature is pinned in deterministic font fixtures |
| [RichText](../guides/rich-text.md) and MarkdownView | Baseline alignment, italic and decorations, wrapping inside long words and links; selection, copying and inline content; structured Markdown | A document or conversational message displays and copies predictably; links and content boundaries are safe |
| CodeEditor | Line numbers, token highlighting, diagnostics, search/replace and indentation on TextEditor, on a text base shared with RichText; completion and folding as needed | A `.kumihimo` or Slang source is edited and its diagnostics located without a separate text engine |

F4, the dynamic atlas, is the persistent glyph atlas [performance candidate](#render-preparation-and-gpu-resources).

### Localization and international layout

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Messages and catalogs | Locale and message identity, typed arguments, provider integration; versioned catalogs, fallback, runtime switching and atomic replacement; plural/select and locale formatting | Locale transitions are inspectable and reproduce in Replay |
| Direction-aware layout | Direction-aware layout, text and icons under the [proposed logical edges](../architecture/layout.md#proposed-logical-direction-and-edges) | A right-to-left fixture mirrors layout, focus order and icons |

See [localization](../architecture/localization.md), [dependency choices](../reference/dependencies.md#proposed-localization-choices) and [fixture selection](../guides/testing.md#localization-fixtures). A concrete localization library stays outside core.

## P1 — Motion

Motion is a reproducible change of state on the explicit host clock, under the [animation proposal](../proposals/animation.md). The same initial state, input and time sequence give the same animation state, and an element that is leaving never remains an input target.

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Reduced shader motion | A way for a procedural fill, custom shape or shader parameter track to declare itself decorative, so the [motion preference](../architecture/styling.md#implemented-motion-preference) holds it still | A decorative fill stands still under reduced motion while a progress effect keeps moving |
| Keyframes and composition | Keyframe animation, sequence and parallel composition, springs, custom curves for shader parameter tracks; `.kumihimo` `animation` declarations and transitions written on an element rather than in a style | A reference HUD reproduces timed observations and interruption behavior |
| Clips in turned boxes | Clipping, scrolling and backdrop blur inside a rotated or skewed [box](../architecture/layout.md#implemented-box-transforms), when an application needs one | A turned card clips its image and takes input only where the image shows |
| Enter, exit and stagger | Enter and exit beyond the implemented [fades](../architecture/styling.md#implemented-enter-and-exit-animation), those fades declared in `.kumihimo`, staggered lists, visibility-aware frame requests for style transitions and fades | A list that inserts and removes items animates them, and removed items take no input |
| Interruption and gestures | Reversal and interruption midway, gesture-driven animation | Reversing a running transition and following a drag stay continuous and deterministic |
| Shape morphing | Interpolating compatible geometry or explicit SDF parameters, with defined interruption and bounds | A morphing badge interrupts cleanly and keeps its bounds |
| Shared element transitions | After the motion foundation above is stable | An element moves between two screens with consistent identity |
| Lottie playback | Bounded shape and keyframe playback for a concrete consumer, without full format compatibility | The consumer's assets play deterministically within the declared subset |

## P1 — Custom widgets and extensibility

A custom widget takes part in the same contracts as a built-in one, without core gaining code specific to any widget. Reuse the existing authoring, input, styling, animation, overlay and semantic contracts; there is no separate widget runtime.

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Behavior and presentation | Reusable interaction contracts; custom paint and content without exposing private node structure | Default and custom presentations produce equivalent value, focus, command and semantic results; cancellation and rejection work in both |
| Control templates | Replacing a widget's generated structure, not only its parts' looks, under the [proposed template rules](../architecture/styling.md#proposed-control-templates), one representative widget at a time | A Slider with a replaced template keeps its input, focus, command and semantic results; a template without a required part is rejected at its location |
| Custom widget contract | Extension points for properties, state and bindings, layout, input and paint or shader; how a widget joins semantics, parts, styles, inspection and Replay; its lifetime, ownership and errors written down; registration in C++ and use from `.kumihimo` | A representative custom widget, such as the [CurveEditor](#graphics-and-tool-widgets), gets identity, props, commands, diagnostics and semantic observations equivalent to a built-in one, with no second registration or execution model |
| Shared widget schema | Descriptors registered by the code that owns each widget; Inspector, Path-finder and agent metadata and custom widgets from the same descriptors | A tool reads kinds, properties and types without a table of its own |
| Component lifecycle and fault containment | [Lifecycle conveniences](../proposals/automatic-component-lifecycle.md) with deterministic mount, dispose and resource release; [contained UI fallback](../proposals/error-boundaries.md); [owned async resources](../proposals/async-resources.md) with cancellation and stale-result rejection | A keyed row creates state, survives reorder, is removed, rejects late completion and is recreated; a failed subtree shows its fallback while the rest stays usable |

## P1 — Application components

Everyday controls and containers, chosen from [Settings](../integrations/settings-app.md), the [Inspector / Hierarchy](../guides/inspector-hierarchy.md), [Path-finder](../integrations/path-finder.md) or another concrete consumer. Keep host-owned state and validated command paths.

### Editing and form controls

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| [NumberInput](../guides/text-number-input.md) / [VectorInput](../guides/vector-input.md) | Caret painting and pointer placement, numeric range semantics, increment/decrement actions, unit/step handling, modifier-scaled or vertical scrubbing; linked vector fields | Inspector transform editing supports precise and coarse changes with one accepted history operation per gesture |
| Mixed-value property editing | Shared Inspector properties across a selection, with distinct mixed and unset states and an explicit multi-target change policy | Mixed values display correctly; a rejected group edit keeps the earlier accepted values under the chosen transaction contract |
| [ColorPicker](../guides/color-picker.md) | Hex or numeric channel entry, alpha, revert on Escape, numeric range semantics for its area and strip; further color spaces or HDR when rendering permits | Numeric and pointer edits agree; cancel restores the original value; color-space conversion is tested |
| Choice and validation | Multiple selection, type-ahead and option groups for ComboBox, Autocomplete, TagInput, field validation feedback and recoverable rejection feedback for a non-text operation; asynchronous suggestions through existing resource ownership | Keyboard and semantic selection, stale-suggestion rejection and invalid values work without shadow state; an invalid field has a token-driven look, shown in the UI Kit |
| Range and specialized inputs | RangeSlider, KeyBindingInput, DatePicker/TimePicker, AssetPicker and [FilePathInput](../guides/file-path-input.md) follow-ups | Range constraints, conflicts, host resources and cancellation are explicit for the selected control |

### Collections and containers

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| [Virtual collections](../guides/virtual-list.md) | Measured, estimated or variable row extents, follow-end, VirtualGrid and horizontal/table virtualization, lazy loading, under the [virtualization proposal](../proposals/virtualization.md) | A large variable-height log or asset collection keeps scroll anchors across insertion, measurement and resize; realization stays bounded |
| [DataGrid](../guides/table.md) / [TreeTable](../guides/tree-table.md) | An application composing a DataGrid directly, interactive column resizing and sorting, pinned columns, richer cell editing; virtual TreeTable for large stages | A large Inspector table supports keyboard navigation and stable selection through edits and sorting; virtual and fully realized references agree |
| Containers | Drawer, collapsible panel, stepper, Breadcrumb overflow, notification history | The selected container has defined layout, focus, visibility and lifetime behavior |
| Display and navigation pieces | Badge, Avatar, Chip, Skeleton, Callout, EmptyState, Pagination and NavigationRail as compositions of Box and the UI Kit tokens | Each selected piece is a documented composition with parts, shown in the UI Kit, without a new node kind |

## P1 — Accessibility and OS integration

The semantic tree and ordinary action path reach the operating system. Each adapter validates its own platform and lifetime boundary on the shared [semantics](../architecture/semantics.md), [commands](../architecture/commands.md) and [inspection](../architecture/inspection.md).

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Native accessibility | The semantic tree on the operating system's accessibility API, starting with one platform | A screen reader names, navigates and activates the reference applications' controls |
| Semantic completeness | Missing roles, relations, range values and actions for compound and custom-presented controls | Semantic actions use the ordinary validated change path and expose equivalent accepted state |
| Command contract | Descriptors that state whether an operation can be undone, and one descriptor behind buttons, menus, toolbars, shortcuts, the palette and external requests, under the [proposed registry](../architecture/commands.md#proposed-command-registry) | One command run from each of those sources has the same arguments, eligibility, result and errors |
| Keyboard, contrast and DPI | Keyboard-only operation of the reference applications, contrast of the shipped themes and DPI changes | Each reference application completes its main operation with the keyboard alone; contrast and DPI checks run on its snapshots |
| OS drag and drop and clipboard types | External OS drags and clipboard types beyond [moves within one collection](../architecture/input.md#implemented-collection-item-dragging) and [typed pointer drags between nodes](../architecture/input.md#implemented-typed-drag-and-drop) | A file dropped from the OS reaches a typed drop target through a host adapter |
| Application shells | Consumer-driven native windows and menus, resources, context and extension boundaries as the application needs them | The selected shell feature has an explicit host lifetime |
| Device-loss diagnostics | Resource and device-loss diagnostics in the runtime adapters | A lost device is reported and recovered without losing accepted UI state |

## P2 — Advanced widgets

Specialized, GPU-native and developer-tool widgets on the shared UI model. Write a proposal only when a contract spanning several widgets needs one during implementation.

### Graphics and tool widgets

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Graph canvas primitives | Pan/zoom, spatial hit testing, grid/snapping, selection and connection presentation reusable by domain editors | A graph fixture selects and moves objects and navigates a larger canvas |
| Node editor | [Graph-editor](../integrations/graph-editor.md) stages on the canvas primitives: nodes, ports and connections; graph drag, history and clipboard; spatial indexing, culling and LOD; subgraphs, layout providers, profiling and deterministic agent operations | Stages follow a domain application's requirements |
| Timeline / KeyframeEditor | Time-axis navigation, tracks, key selection and movement, interpolation and scrubbing | An animation consumer edits keys and seeks through the host clock with consistent preview and history |
| GradientEditor | Stable keyed stops, adding, removing and moving them, color and alpha editing, interpolation and preview | A material or theme consumer edits a gradient through the existing paint contract; reordering and cancellation keep identity |
| CurveEditor | Control points, interpolation, tangent handles, pan/zoom and snapping | An animation or parameter-mapping consumer edits and samples a curve consistently; undo and replay are verified |
| Plots and ProfilerView | Bar, area and scatter plots, histograms, waveforms and profiling tracks beyond the [LinePlot](../guides/line-plot.md), starting with the stacked CPU-stage bars the [Performance Inspector](../proposals/performance-inspector.md) needs | A representative live workload displays and inspects data with measured update and render costs and deterministic sample input |
| ShaderPreview and shader tools | A preview beside the [shader parameter editor](../guides/property-reflection.md#edit-shader-parameters), texture parameter selection | A graphics application edits its shaders' parameters live and keeps the last accepted values and paint on rejection |
| Viewport composition | Overlay controls on an [external texture](../guides/external-texture.md) viewport, gizmos and virtual joystick | A graphics host composes overlays with correct coordinates, focus and input |

### Game UI

Further scenarios of the [game UI reference application](../integrations/game-ui.md#proposed-scenarios), which also states what a scenario may add to core. Each builds on the linked capability candidates, which stay in their own areas.

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Inventory and equipment | An item grid with equipment slots and item tooltips, on [virtual collections](#collections-and-containers) and [drag and drop](#p0--overlay-focus-and-interaction) | A large inventory is browsed and rearranged by pointer and by gamepad alone; a move the game rejects or the player cancels leaves items, selection and focus as they were |
| Character preview and minimap | [External textures](../guides/external-texture.md) with markers and controls over them | Markers stay on their targets and presses map back to the producer through resize, scale and fit changes |
| Skill tree and radial menu | Free placement, [pan and zoom](#p0--composition-and-layout), [shape-aware hit testing](#shape-and-vector-graphics) and selection by direction | Every node and sector is reached by direction and by pointer, and paint agrees with hit testing |
| Dialogue and results | Text revealed by grapheme cluster without shaping or laying it out again, with pause, skip and show all; choices, and subtitles with adjustable size and background | Mixed Latin and Japanese dialogue reveals the same way in Replay, never splits a cluster, and exposes its full text in semantics |
| Directional navigation | [Wrapping and explicit neighbors](../architecture/input.md#proposed-directional-navigation), and leaving a RadioGroup by direction, for a screen that geometric movement serves badly | A menu whose layout defeats geometric movement is operated by gamepad alone, and every required control is reached |
| Game UI Kit | An optional module of compositions the scenarios proved, such as gauges, item slots and dialogue boxes | A second screen uses the kit through public APIs, and core has no game-specific kind |

### Content and developer views

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| LogViewer / DiffViewer | Search, filtering, follow-end, large content and structured change display | A tool displays a representative large log or diff without realizing the whole document |
| ImageViewer / TerminalView | Image pan/zoom and pixel inspection; ANSI/cell presentation for a concrete terminal consumer | Coordinate mapping or terminal cell updates are correct; process lifetime stays host-owned |
| Conversational workspace | [Conversational workspace](../integrations/conversational-ui.md) stages: message, composer and streaming; Markdown and code blocks on the [content views](#fonts-and-typography), attachments and tool results; branching and persistence; approvals, terminal, files and docking; interactive blocks and collaboration | Representative long, streaming and tool-heavy workloads validate each stage |

## P2 — Agent experience

Operation and verification by meaning, on the same state-transition contract as human input. The external access rows below build on the [agent API](../architecture/agent-api.md) and its adapters under the [agent API proposal](../proposals/agent-api.md). [Source maps](#kumihimo-language-candidates) and the [shared widget schema](#p1--custom-widgets-and-extensibility) stay in their own areas.

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Observation | Selection, focus, layout and command results easier to trace through existing [inspection](../architecture/inspection.md); the rule, token or default each style value came from, component boundaries, and why a node updated | A failed operation, an unexpected style value and an unexpected update are each attributed to their cause from inspection records alone |
| Component catalog and previews | An application's own components with their props, commands, slots, parts, descriptions and dependencies as data, beside the built-in kinds `kumihimo_view schema` prints; previews of one component with chosen props, theme and interaction state, captured as [snapshot bundles](../architecture/inspection.md#implemented-snapshot-bundle-tooling) | A tool lists a project's components without parsing sources, and a component change is reviewed as a snapshot diff in both themes without writing an example |
| Snapshot bundle artifacts | Invariant declarations, source maps, inspection property records, perceptual and GPU-tolerance comparison, font-profile or GPU capture through the CLI, under the [snapshot proposal](../proposals/snapshot-bundles.md) | An agent verifies a change from the bundle without the live process |
| Verified edits | [Candidate UI edits](../proposals/agent-api.md#verified-edits) validated, previewed, verified and committed or rejected, once live reload and [source-aware editing](#kumihimo-language-candidates) can carry them; edit-to-verification measurements | An agent's failing candidate leaves the accepted UI in place, and a passing one is committed |
| Remote Inspector | The Inspector's views on another process through the agent API; semantic entries matched to the drawn regions of a capture | A developer inspects a running application from a separate window |
| Discovery and history | A [capability manifest](../proposals/agent-capability-manifest.md) reader and further adapters; [generation history](../proposals/generation-history.md); recording tools | A tool reads a saved manifest and steps through retained generations |
| Developer views | SemanticTreeViewer and ReplayTimeline on the existing inspection and replay records | A developer steps a recording and sees semantic changes per generation |

## Foundations

### Authoring and tooling

Join the [C++ authoring API](../proposals/cpp-authoring.md), [`.kumihimo` sources](../proposals/kumihimo-language.md), Slang and [transactional live reload](../proposals/live-reload.md) on the common deterministic runtime, so that `edit -> reload -> inspect -> interact -> capture -> verify` becomes a practical workflow. The first references are the [Settings](../integrations/settings-app.md) application and the [first app](../guides/first-app.md) in both C++ and `.kumihimo`, then the [Hierarchy / Inspector](../guides/inspector-hierarchy.md) and a Slang HUD. Units follow use and technical dependency; independent units run in parallel. The reload foundation can start on the existing IR before the C++ API or reactive composition are done, and Replay events and source maps are designed in from the start. The [authoring priorities](../proposals/cpp-authoring.md#priorities) and [language priorities](../proposals/kumihimo-language.md#priorities) put props, binding, identity, the shared widget schema and the typed view interface first.

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| C++ API | [Props and modifier rules](../proposals/cpp-authoring.md#proposed-props-and-modifier-rules) with tested equivalence, replacement, order and defaults; [bindings](../proposals/cpp-authoring.md#proposed-typed-binding) for SearchableComboBox and collections | Settings and the Inspector are written and run without runtime internals or dispatchers of their own; equivalent props and modifiers normalize alike |
| Reactive composition | `When` / `Match`, scoped context such as theme and locale, command scopes, on the [component scopes](../architecture/ui-model.md#implemented-component-scopes-and-instance-state) | A toggled branch has defined lifetime and focus movement; context resolves to the nearest provider, updates and disposes per scope |
| Reload foundation | Candidate preparation, accept/reject, last known good, state migration, broader reload migration; [style-only reload](../proposals/live-reload.md#reload-control) that keeps the tree | State preservation and continued operation on failure pass over existing JSON/IR; a file fixed after a rejected reload is accepted |
| Live loading | A reusable file watching adapter beyond the [Settings starter's view watch](../guides/settings-starter.md#reload-an-edited-view), operating-system notifications instead of polling, HMR adapters, revisions tied to Replay | A second host, such as the Inspector, reloads its views through the shared adapter; the Web host takes HMR updates |
| Slang and styles | Typed shader parameter handles (the editing UI is the [shader parameter editor](../guides/property-reflection.md#edit-shader-parameters)), named C++ styles that lower to the shared cascade as `.kumihimo` styles do ([proposal](../proposals/cpp-authoring.md#proposed-widgets-interaction-styles-and-themes)), shader reload in the authoring loop ([renderer-side replacement](#slang-and-gpu-resources) is separate), resource retirement | GPU paint continues; incompatible shaders are rejected safely and keep the last good paint; switching a standard fill to a Slang fill keeps the shape |
| Editing and reproduction | Replay of reloads, the Path-finder connection and broader editor transports | Accepted changes reproduce; conflicting edits are rejected |
| Property reflection | Node property metadata, derived and read-only values, declaration and default origins, under the [property reflection proposal](../proposals/property-reflection.md) | A generic Inspector discovers a node property's editor without a table of its own |

#### `.kumihimo` language candidates

The [language proposal](../proposals/kumihimo-language.md) holds the design and priority of each candidate. Each builds on the shared contracts above, the [API facade follow-ups](#api-facade-follow-ups) and the [custom widget area](#p1--custom-widgets-and-extensibility) (which owns the shared widget schema), and adds no second runtime. Motion declarations are under [motion](#p1--motion).

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Structured values | Record and list literals, records in props, lists inside records, and shader resources in views and as command arguments | Inspector collection operations use no shadow state and replay correctly |
| Per-item editing | A control in a `for` that shows a value of its item and requests a command with the new value, such as a Slider per record; [per-row selection](../guides/table.md#select-a-row) covers choosing one entry to edit | A host edits every entry of a list it owns in place, with no state per item |
| HUD elements | ProgressBar and Toast as view kinds, with their roles; `clip_shape`; gradient angles and stops that read a value | The [game UI](../integrations/game-ui.md#hud-composition) presents its gauges, notices and a round cooldown alike in a view and in C++, and their semantics name them |
| Language tooling | A language server on the compiler's resolver and the published widget descriptors, beside `kumihimo_view check` | An editor locates the errors CI's check reports, at the same places |
| Source-aware editing | Source maps, comment-preserving CST or structured patches, revision checks | Path-finder applies a minimal edit and rejects a conflicting one |
| Distribution and host parity | Typed code generation, prevalidated IR, Web host mapping; other authoring frontends lowering to the [common IR](../proposals/kumihimo-language.md#shared-pipeline) | Source and ahead-of-time loads, and supported native and Web observations, agree |

#### API facade follow-ups

Select by concrete authoring friction in a representative consumer. Extend the existing facade and shared UI model rather than adding a parallel state, event or execution model; the binding and change contract underlies projections, typed arguments and undo integration.

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Projected bindings | Typed member and keyed-item projections of host structs through the existing change path | The Inspector edits a structured model without shadow state; rejected edits keep the earlier value and stale projections are diagnosed |
| Collection authoring | Observable and derived (filtered, sorted, mapped) keyed collections, with host-owned data and selection semantics | Insert, remove, reorder and filter preserve valid identity and selection without redundant state |
| Unified diagnostics | Stage, node identity and revision on the shared `Diagnostic` record for construction, change, reload and shader preparation failures | A C++ consumer or tool attributes a failure to its stage and node from the record alone |
| Facade simplification | Remove unnecessary wrappers and inconsistent entry points; keep public headers lean | A representative app uses the ordinary facade without internal headers; existing contracts and compile-cost checks pass |

### Performance

Reduce avoidable runtime work before accelerating what remains, in slices measured on representative consumers. Preserve accepted-generation consistency, backend-neutral draw contracts, completion-safe retirement and the full-tree and [scalar reference](../architecture/rendering.md#implemented-scalar-cpu-reference-backend) output. Contracts and proposals: [incremental evaluation](../proposals/incremental-evaluation.md), [virtualization](../proposals/virtualization.md), [reactive runtime](../architecture/reactive-runtime.md), [layout](../architecture/layout.md), [text](../architecture/text.md), [rendering](../architecture/rendering.md), [inspection](../architecture/inspection.md); measurement conditions: [testing](../guides/testing.md#image-regression-and-performance).

Done when, for every performance row: a concrete consumer, a baseline, reference-equivalence checks, explicit dependency and lifetime rules, and evidence of reduced work or resource use.

#### Measurement and regression evidence

| Candidate | Remaining scope |
| --- | --- |
| Benchmark workloads | Idle UI, focus moves, local edits, scrolling, mixed Japanese text, Slang animation, large collections, resize and DPI changes, resource churn in the [Inspector benchmark](../guides/development.md#performance-benchmark-suite), with per-stage timings, work counters, cache statistics and allocation/upload counts |
| Performance Inspector | Asynchronous Vulkan timestamps, then a combined CPU/GPU view in the [PerformancePanel](../guides/performance-panel.md), as [proposal slices](../proposals/performance-inspector.md#remaining-slices); timing stays outside replay equality |
| Regression comparisons | Deterministic work-count checks and environment-aware timing baselines, outside required PR checks unless evidence justifies promotion |

#### Startup and footprint

From process launch to the first completed operation, under the [startup proposal](../proposals/startup.md), which owns the measurement points, provisional targets and slices. The measurement row comes first; the others wait for what it finds.

| Candidate | Remaining scope |
| --- | --- |
| Startup measurement | Launch, host, device, first update, first present and first operation of representative native applications, beyond the in-process `launch` workload; warm and cold baselines, memory and shipped size |
| Unnecessary startup work | Initialization, linked dependencies and resources that the first view does not need, where the baseline shows their cost |
| Startup caches | A Vulkan pipeline cache with a safe fallback, only if pipeline creation proves expensive; views prepared at build time are under [distribution and host parity](#kumihimo-language-candidates) |

#### Reactive evaluation and presentation

| Candidate | Remaining scope |
| --- | --- |
| Stage-based invalidation | Making and destroying the elements a composition makes anew, beyond [lowering only those that differ](../architecture/styling.md#implemented-stage-invalidation); measurement apart from placement |
| Incremental style resolution | Across theme or sheet changes, keeping the styles of nodes whose declarations and inherited values are unchanged |
| Dirty scheduling | Instead of full scans, keeping lazy evaluation, dependency order, equality suppression and deterministic failure |
| Keyed subtree reuse | Structural sharing where ownership, immutable snapshots and measurements justify it |
| Frame scheduling | Idle scheduling, coalesced requests and priority queues beyond the [visibility-aware frame requests](../architecture/rendering.md#implemented-visibility-aware-frame-requests) |

#### Layout, text and large collections

| Candidate | Remaining scope |
| --- | --- |
| Incremental layout | Beyond [following the layout before](../architecture/layout.md#implemented-incremental-layout): measurement that stops at a box whose size stays the same, subtrees that did not move taken over without visiting them, and node comparisons shared with style resolution |
| Scroll fast paths | Proven layout boundaries that update clipping, hit testing and semantic geometry without remeasurement |
| Incremental text | Analysis, shaping and wrapping reuse keyed by font, locale, constraint and resource revision |
| Spatial hit-test index | For large realized trees or canvases, preserving paint order, transforms, clips and input eligibility |
| Item recycling | Keyed recycling with bounded retained state for [virtual collections](#collections-and-containers), carrying no state from the item shown before |

#### Render preparation and GPU resources

| Candidate | Remaining scope |
| --- | --- |
| Persistent glyph atlas | Pages, incremental uploads and completion-safe eviction beyond the [frame-local atlas](../architecture/rendering.md#implemented-frame-local-glyph-atlas): the [dynamic font atlas](../proposals/fonts.md#dynamic-font-atlas) |
| Upload storage | Reusable mapped storage or frame-slot/ring allocation in place of the per-submission Vulkan vertex buffer |
| Retained render packets | Partial buffer uploads and stable batch reuse when resolved paint permits |
| Parameter-only updates | For [parameter animation](../architecture/rendering.md#implemented-procedural-parameter-animation) and procedural effects, without reevaluating unrelated stages |
| Culling and caching | Subtree visibility culling, descriptor/binding reuse and bounded layer raster caching |
| Coverage early-outs | Exact early-outs that keep the 4x4 coverage for strokes and custom shapes; pixel-changing antialiasing is [advanced antialiasing](#shape-and-vector-graphics) |
| Rounded clips without a layer | [Shape clipping](../architecture/rendering.md#implemented-shape-clipping) that attenuates its content directly where the result equals the offscreen layer's, once measurements show the layer's cost |
| GPU-driven submission | Only after CPU preparation, upload and batching measurements identify a remaining bottleneck |

#### CPU execution and memory

| Candidate | Remaining scope |
| --- | --- |
| SIMD | Coverage, blending, sampling and distance evaluation with a scalar fallback and reference parity, measured per target |
| Tiled rasterization | Tile binning and parallel CPU rasterization with ordered composition; damage-based repaint after dirty-region correctness |
| CPU fallback | Host-selected CPU compatibility fallback when no GPU backend is available |
| Allocation reuse | Frame arenas, scratch-buffer reuse and bounded pools for measured short-lived allocations |

### Validation and CI

The [PR Core / main Integration split](../guides/development.md#ci-scopes-and-reproducible-measurements) remains the baseline.

| Candidate | Remaining scope |
| --- | --- |
| Diagnostics fixtures | Further fixture reduction or finer test selection if [measurements](../guides/development.md#focused-checks-and-timing) justify the maintenance cost |
| Required checks | Changes after validating replacement coverage under the [testing policy](../guides/testing.md#measurement-and-safe-reduction) |
| Public header includes | Fewer or lighter includes, measured one header at a time; [precompiling](https://github.com/animu-sphere/kumihimo/blob/fde66994902f2bdb8b98570944db60b6402bbadc/docs/reference/support-matrix.md#local-precompiled-header-measurement-2026-11-30) changed what some checks mean |
| Inspector smoke cost | Debug cost spread over style resolution, layout, document validation and property lookup ([profile](https://github.com/animu-sphere/kumihimo/blob/fde66994902f2bdb8b98570944db60b6402bbadc/docs/reference/support-matrix.md#debug-inspector-cost-2026-11-30)), if `history`, `notes` and `material` are to leave the extended checks |
| PR build generator | The PR workflow builds with Visual Studio and no compiler cache, which it must not write from untrusted code; Ninja alone shortened [Integration](https://github.com/animu-sphere/kumihimo/blob/fde66994902f2bdb8b98570944db60b6402bbadc/docs/reference/support-matrix.md#hosted-generator-comparison-2026-11-30) builds by about 30 % |

Done when, for every row: a measurement shows the saving and the replacement coverage.

### Installed SDK

Remaining [installed SDK slices](../proposals/installed-sdk.md#slices); the proposal owns their design.

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Package managers | vcpkg and Conan recipes | The same public targets through either manager |
| Shared library and ABI | Symbol export, visibility, RPATH and a compatibility policy | A shared core installs and its compatibility rule is stated |

### Language bindings and host boundary

Bind the high-level authoring and host model on the common [UI model](../architecture/ui-model.md) rather than mirroring internals; compatibility commitments follow downstream evidence.

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| Language bindings | Python first, then Rust or Go, for an independent scripting or tooling consumer; handles, ownership, invalidation and errors, with a C ABI facade only where useful | The consumer drives a view and its commands without internal headers |
| External texture follow-ups | Importing images, memory or semaphores from another API or process (Vulkan external memory, D3D11/D3D12 or OpenGL shared handles), a producer viewport in the [Win32 Vulkan host](../architecture/rendering.md#implemented-win32-vulkan-example-host), corner-radius clipping, recorded bindings for Replay and snapshot bundles, each for a concrete producer beyond the [implemented textures](../architecture/rendering.md#implemented-external-textures) | The producer's image shows with explicit synchronization and lifetime |

### Web, WASM and world-space UI

Web hosting, WebGPU rendering and browser text and input on the common runtime, with platform parity fixtures under [Web host](../proposals/web-host.md). The first unit can start alongside the authoring work; workers, OffscreenCanvas and large optimizations follow measurement, and world-space adapters, streamed resources and further native backends follow consumer requirements.

| Candidate | Remaining scope | Done when |
| --- | --- | --- |
| WASM core spike | The first app headless in WASM | Semantic, layout and paint parity hold, and its size is measured |
| Minimal browser WebGPU host | The same first app in a browser | It displays, resizes, takes pointer and keyboard input, toggles its Checkbox and reports semantics |
| TypeScript facade and Web lifecycle | Typed state and commands, disposal, asynchronous results, batched boundaries | Each is verified with native parity |
| Web editing and accessibility | Japanese IME, focus round trips, clipboard, screen reader | Each is checked on real browsers |
| Web shaders, reload and replay | WGSL artifacts, HMR, accepted revisions | They replay with native/Web comparison |
| World-space views | A UI drawn into a target the host places in its world, under the [game UI boundary](../integrations/game-ui.md#world-space-views): logical positions from the host's ray hits, focus among several views | A host shows an interactive panel on a turned surface, and one view at a time takes a pointer |
| Playground and Path-finder | Editing UI and Slang, preview, diagnostics and snapshots | They work as one operation |

## Explicitly deferred

See [non-goals](../product/non-goals.md) for product exclusions. No candidate commits to a release date or makes its full scope a prerequisite for ordinary feature work.
