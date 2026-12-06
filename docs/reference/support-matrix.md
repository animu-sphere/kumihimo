# Support matrix

What is implemented, where it is validated, and what is excluded or still unvalidated. The linked contracts and guides describe behavior; this page does not repeat it. Evidence names the pull request or pinned record where the stated checks ran; routine new results belong in PR/CI. History is kept in pinned records: [checks up to v0.6.0](https://github.com/animu-sphere/kumihimo/blob/cf86d0992d0f81f606b557e46ad0ddcba758eaf7/docs/reference/support-matrix.md), with fresh v0.6.0 validation in [release PR #152][#152], and the [2026-11-30 CI and build measurements](https://github.com/animu-sphere/kumihimo/blob/fde66994902f2bdb8b98570944db60b6402bbadc/docs/reference/support-matrix.md#hosted-ci-parallelism-2026-11-30).

## Reading the table

| Column | Meaning |
| --- | --- |
| Implementation | **Implemented**: code exists. **Development-only**: implemented for development hosts, not applications. **Placeholder**: a stand-in ships and an optional module adds the real implementation |
| Validated scope | The [configurations](#configurations) and checks that establish the claim. Validation is stated independently of implementation |
| Unvalidated / excluded | **No** marks an explicit limit of the implementation. **Unvalidated** marks missing evidence, not failure |
| Contract | The owner of the behavior, its limits and its rejections |
| Evidence | Where the stated checks ran |

Capabilities without a row have no claim here. Planned work lives in the [backlog](../roadmap/backlog.md) and [proposals](../README.md#proposals), not in this table.

## Configurations

| ID | Configuration | Scope and limits |
| --- | --- | --- |
| `core` | Windows x64 / MSVC, Debug and Release | Core build including widget owner checks and four independent add_subdirectory imports; no external runtime dependencies. Hosted Integration builds with Ninja + MSVC and Nightly with the Visual Studio generator; both generators passed the same checks locally, also through sccache ([measurements](https://github.com/animu-sphere/kumihimo/blob/fde66994902f2bdb8b98570944db60b6402bbadc/docs/reference/support-matrix.md#local-generator-comparison-2026-11-30)). A row naming only Debug or only Release is limited to it |
| `win` | Injected Win32 CPU host | The Settings and Inspector window hosts driven by injected window messages, presented on the CPU with GDI fixed-cell glyphs. Not physical devices or IME sessions |
| `vk` | Vulkan offscreen | One Windows x64 NVIDIA RTX A5000 configuration with build-time `slangc` 2026.8 artifacts, through reference, batch and repeat paths. "Four scales" means device scales 1, 1.25, 1.5 and 2. No hosted GPU CI and no other driver or platform |
| `menu` | Win32 Vulkan menu | The [example host](../architecture/rendering.md#implemented-win32-vulkan-example-host) on the `vk` device, one FIFO-swapchain configuration, with placeholder or explicit real fonts |
| `fonts` | Optional fonts | HarfBuzz 10.2.0 / FreeType 2.13.3 from vcpkg classic `x64-windows`, with committed Noto fixtures; other acquisitions and triplets unvalidated |
| `phys` | Physical input | The Win32 menu with one mouse, a USB DualSense and an original Bluetooth Joy-Con L/R pair |
| — | Other platforms | Linux, macOS and other Windows toolchains unvalidated |
| — | Distribution | Source only; no install/export package or prebuilt binaries; [release records](../releases/README.md) |

The source uses Kumihimo names for headers, namespaces, CMake targets, options and tools. Snapshot bundle and shader parameter manifest readers accept both the Tessera and Kumihimo version 1 format identifiers; see the [migration guide](../guides/getting-started.md#migration-from-tessera).

A row claims the `win` host, `vk` or `menu` only where it names them. Native accessibility adapters, physical IME sessions and physical input outside `phys` are unvalidated for every row. No RPC/MCP transport, WebGPU/browser host or perceptual snapshot comparison is implemented. Vulkan submission counts are not timing evidence.

## Applications and workflows

| Capability | Implementation | Validated scope | Unvalidated / excluded | Contract | Evidence |
| --- | --- | --- | --- | --- | --- |
| Hierarchy / Inspector application | Implemented | `core` window-free smoke cases for the guide's operations, including Undo/Redo, menus, docking, drags, item checks, injected IME composition and inspection, semantic and Replay outcomes; `win` for the operations listed in the [host boundary](../guides/inspector-hierarchy.md#host-and-observation-boundary); snapshot scenarios | Replay records host-built views, not application execution. Unvalidated: physical devices and IME, real shaping, GPU presentation, persistence | [guide](../guides/inspector-hierarchy.md) | [#159][], later Inspector PRs per row below |
| Inspector appearance | Implemented | `core` window-free decoration pixels at four scales, stable geometry, hover/press/cancel/once-only selection, Slider feedback and track containment at the 320-unit pane minimum; `win` presents the full form | No skin API. Unvalidated: glyph shaping, GPU, performance | [appearance](../guides/inspector-hierarchy.md#application-appearance) | [#167][] |
| Inspector clipboard | Implemented, with a Win32 Unicode clipboard adapter | `core` window-free and `win` checks through injected clipboard services; the OS clipboard is untouched | No asynchronous results or clipboard replay. Unvalidated: live OS clipboard exchange | [host boundary](../guides/inspector-hierarchy.md#host-and-observation-boundary) | [#160][], [#161][] |
| Inspector name rejection feedback | Implemented | `core` window-free and `win`: rejected name input and presentation keep accepted edits, selection, focus and inspection for retry | Caption feedback is host-only, outside semantics and Replay; the frame-wide glyph budget can reject names within the editor's byte bound | [host boundary](../guides/inspector-hierarchy.md#host-and-observation-boundary) | [#162][] |
| Performance Benchmark Suite | Implemented | `inspector_hierarchy_benchmark` runs every workload twice in CTest and fails on fixture failures or inconsistent counters | Fixed-cell placeholder text and synthetic glyph coverage; timing comparisons need matching run conditions. Excludes native presentation, GPU execution, real shaping, file IO and process startup | [procedure](../guides/development.md#performance-benchmark-suite) | [#255][] |
| Settings starter | Implemented | Debug/Release copied three-file app: drafts, sections, scrolling, Apply/Cancel; optional `win` host | No persistence. Unvalidated: IME, clipboard, native editable accessibility | [guide](../guides/settings-starter.md) | [#152][] |
| First app | Implemented | `core` and both local imports; synthetic CPU capture | Unvalidated: window, real font, device session | [guide](../guides/first-app.md) | [#152][] |
| Renderer telemetry / settings | Implemented | `core` synthetic panel with material-view, key-direction and reset extensions; both local imports | Unvalidated: native renderer and device integration | [guide](../guides/renderer-diagnostics.md) | [#152][] |
| In-process editor panels | Implemented | `core` scripted Inspector, reload, history, CPU capture and Replay | No generalized topology migration. Unvalidated: native editor, real-font capture | [Path-finder](../integrations/path-finder.md) | [#152][] |
| Latest UI GPU regression | Implemented | Debug/Release `vk`: seven applications, 31 states at four scales; full reference/batch/repeat; CPU comparison within 2/255 outside bounded raster edges (>95% of pixels retained) | Placeholder text. Unvalidated: latest widgets natively, real fonts, performance | [workflow](../guides/development.md#latest-ui-gpu-regression) | [#148][] |
| Win32 Vulkan menu | Implemented | `menu` smokes with placeholder and explicit real fonts; `phys` sessions | Not a broad Windows claim | [procedure](../guides/development.md#win32-vulkan-menu-host) | [#152][] |

## Widgets and authoring

| Capability | Implementation | Validated scope | Unvalidated / excluded | Contract | Evidence |
| --- | --- | --- | --- | --- | --- |
| C++ form authoring / Settings form | Implemented | `core`: controlled form, reusable styles, interaction feedback | One session; no persistence, dynamic mounting or selection/caret semantics. Unvalidated: native host, real-font capture | [authoring](../architecture/ui-model.md#implemented-c-form-authoring) | [#152][] |
| C++ modifiers / runtime facade | Implemented | `core`: first app and Settings starter composed with modifiers, bound controls, command handles and state rules, and both local imports of each, Settings interaction feedback and Appearance switching; runtime contract test. Debug and Release `menu`, and Debug `fonts`: the Vulkan menu's native, shader hot reload, UI reload and real-font smokes run through the facade | Bindings cover the Checkbox, Switch, text field, integer and decimal Slider, SplitPane, Tabs, Dropdown and ComboBox states, with no binding for other widgets such as SearchableComboBox, RadioGroup or collections; the facade routes ComboBox lists but no other popup, menu or SearchableComboBox; command handles only for Buttons and scrollbars; no IME composition, replay, `.kumihimo` loading or binding a loaded document's names to state; a SplitPane keeps its composed size when layout clamps it until the application writes the clamped size back; the rest of the Settings fixture and the Inspector still compose the stages themselves | [modifiers](../architecture/ui-model.md#implemented-c-form-authoring), [facade](../architecture/ui-model.md#implemented-c-runtime-facade) | [#271][] |
| Label / Spacer | Implemented | `core`; Inspector property captions and header in the window-free smoke | No click-to-toggle, hover forwarding, keyboard mnemonics, name derivation for the target or accessibility relationship | [authoring](../architecture/ui-model.md#implemented-c-form-authoring), [input](../architecture/input.md#implemented-label-press-focus) | [#198][] |
| Separator | Implemented | `core`; both orientations in the Inspector's header toolbar and help divider, window-free smoke | No orientation semantics, inset/margin parameters, theme-driven color or cross-axis span under non-stretch alignment | [authoring](../architecture/ui-model.md#implemented-c-form-authoring), [Inspector](../guides/inspector-hierarchy.md#item-tools) | [#200][] |
| PropertyGrid / InspectorRow | Implemented | `core` Debug; both Inspector property sections with unchanged IDs and geometry, window-free smoke | No row grouping, collapsible sections, per-row reset/override indicators or semantics beyond the Label and controls | [authoring](../architecture/ui-model.md#implemented-c-form-authoring), [guide](../guides/grid.md#compose-property-rows) | [#201][] |
| Host property reflection | Implemented | `core` Release; the Inspector generates both property sections, actions, Reset values and Modified badge from one schema, with every snapshot scenario's pixels, actions, paint and capability manifest unchanged | No node-property Inspector, read-only or derived values, mixed multi-selection values, member-pointer binding, value origins or schema record in inspection or capability manifests | [UI model](../architecture/ui-model.md#implemented-host-property-reflection), [guide](../guides/property-reflection.md) | [#220][] |
| Property reflection (Box/Text metadata) | Implemented | `core`: Box/Text metadata and one authored-string editor | No generalized range/enum editor reflection | [UI model](../architecture/ui-model.md), [editor](../integrations/path-finder.md) | [#152][] |
| Accordion | Implemented | `core` Debug; Inspector help topics: Tab, keyboard and pointer toggling, retention across item selection, window-free smoke | No single-open helper, arrow/Home/End movement among headers, animation, region role, controls relationship or retained hidden content | [guide](../guides/accordion.md), [Inspector](../guides/inspector-hierarchy.md#help-topics) | [#202][] |
| Checkbox / Switch | Implemented | `core`; Inspector Enabled and Cast shadows by keyboard, pointer and `win` | No mixed state, thumb drag or built-in thumb animation | [guide](../guides/checkbox-switch.md) | [#177][] |
| TextInput / NumberInput | Implemented | `core`; Inspector Name and Scale by keyboard, pointer, rejection and `win` | No multiple-line text (see TextEditor), NumberInput caret painting or pointer placement, selection/caret or numeric range semantics, increment/decrement actions, modifier-scaled or vertical scrubbing or locale-aware formats | [guide](../guides/text-number-input.md), [editing](../guides/text-editor.md) | [#178][], [#196][], [#209][] |
| VectorInput | Implemented | `core`; Inspector Position by keyboard, pointer and `win` | No linked editing, step parts or caret | [guide](../guides/vector-input.md) | [#183][] |
| TextEditor | Implemented | `core`; Inspector Notes by keyboard, word keys, pointer selection, painted caret and selection, wrapped rows, normalized paste, composition, rejection and `win` | No double-click word selection, in-editor or drag scrolling, caret blinking, editing presentation in Replay or snapshot bundles, undo/redo or grapheme/BiDi caret movement | [guide](../guides/text-editor.md) | [#195][], [#209][] |
| SearchBox / filtering | Implemented | `core`; Inspector Hierarchy search: typing, Control+F, Escape, the clear part, Down to the first match, kept and hidden selections, disabled reordering, IME, paste, a snapshot scenario and `win` | No Unicode case folding or normalization, fuzzy matching, ranking, match highlighting, search history or editing presentation in snapshot bundles | [guide](../guides/search-box.md) | [#218][] |
| FilePathInput | Implemented | `core`; Inspector Texture: typing, host file-check statuses, Browse through an injected chooser with Cancel, failure and stale answers, Undo, the palette, a typed command and a snapshot scenario | Kumihimo opens no chooser and reads no file system; no multiple selection, recent paths, file drops, completion, path normalization or semantic validity state. Unvalidated: the Windows host's Common Item Dialog, which no automated check answers | [guide](../guides/file-path-input.md) | [#246][] |
| RadioGroup | Implemented | `core`; Inspector Visibility by keyboard, pointer and `win` | No standalone radio or mixed state | [guide](../guides/radio-group.md) | [#176][] |
| ComboBox | Implemented | `core`; Inspector Purpose by keyboard, pointer and `win`; runtime facade routing and binding in the Settings starter's Density | No editable or filtering input (see SearchableComboBox), type-ahead, multiple selection, option groups or controls/active-descendant relationship | [guide](../guides/combobox.md) | [#181][] |
| SearchableComboBox | Implemented | `core`; Inspector Material: typing, IME, keyboard, pointer, semantic expand, undo, Reset, a snapshot scenario and `win` | No multiple selection, free text, option creation, groups, ranking or fuzzy matching, match highlighting, asynchronous options or controls/active-descendant relationship | [guide](../guides/searchable-combobox.md) | [#227][] |
| ColorPicker | Implemented | `core`; CPU pixels within 24/255 of the sRGB model in the area and 5/255 on the strip, swatch, value and thumbs exact; Inspector Display color by keyboard, pointer and `win` | No hex/channel entry, alpha, other color spaces, revert or numeric range semantics. Unvalidated: GPU comparison | [guide](../guides/color-picker.md) | [#194][] |
| Tabs / Toolbar | Implemented | `core`; Inspector property sections and item tools by keyboard, pointer and `win` | No manual activation, vertical orientation, tab panel role, remembered toolbar focus or overflow | [guide](../guides/tabs-toolbar.md) | [#179][] |
| Menu / ContextMenu | Implemented | `core`: single-level controlled command menus | No submenus, richer items or Portal | [guide](../guides/menu-context.md) | [#147][] |
| MenuBar | Implemented | `core` and `win`; Inspector menu bar and View > Panels submenu, snapshot scenarios | No hover delay or submenu pointer path, Menu/ContextMenu submenus, check/radio items, separators, shortcut text, access keys, Alt-alone entry or native platform menu | [guide](../guides/menu-bar.md) | [#228][], [#229][] |
| Command palette | Implemented | `core` Release; Inspector: Control+Shift+P and F1, keyboard, pointer, gamepad and the `--invoke` agent adapter; `win` uses F1 | Row category/shortcut text has no semantic entry; no argument prompts, recent-command history, Unicode case folding or match highlighting | [guide](../guides/command-palette.md) | [#219][] |
| Modal / Dialog | Implemented | `core`: one root-modal confirmation | No nested or stacked modals, modal-anchored Popups or Portal | [guide](../guides/modal-dialog.md) | [#145][] |
| Popup / Tooltip | Implemented | `core`: root-sibling anchors and hover/focus help | No generalized Portal or modal scope | [guide](../guides/popup-tooltip.md) | [#144][] |
| Toast | Implemented | `core`; Inspector Reset and Display color results with Undo, rejected-edit errors, host-time expiry with a focus restart, Dismiss, palette coverage, the `notices` snapshot scenario, the `win` frame timer and a native Undo press | No hover pause, other placements, title/icon/progress parts, queue policy or accessibility announcements | [guide](../guides/toast.md) | [#230][] |
| ProgressBar | Implemented | `core`; Inspector Check items driven by host time, Cancel, Close, findings, `check`/`check-done` snapshot scenarios and the `win` frame timer | No self-moving indeterminate animation (see Spinner), vertical, circular, buffered or segmented forms, numeric range semantics, live-region announcements or worker-thread example | [guide](../guides/progress-bar.md) | [#225][] |
| Spinner | Implemented | `core`; Inspector Check items while collecting, with Cancel focus kept through the switch to a ProgressBar, the `check-collecting` snapshot scenario and the `win` frame timer | No clock or self-running animation, size variants, label-less form, reduced-motion policy or live-region announcements | [guide](../guides/spinner.md) | [#226][] |
| StatusBar | Implemented | `core`; Inspector selection, a running check with its panel hidden, edits done and undone, search match count and the narrow window; every snapshot scenario | Text items only: no icons, progress parts, separators, buttons, tooltips or ellipsis | [guide](../guides/status-bar.md) | [#231][] |
| Breadcrumb | Implemented | `core`; Inspector item path: keyboard and pointer navigation to Scene, renamed, erased and shortened names, a hidden Hierarchy and the narrow window; every snapshot scenario | Text steps only: no icons, built-in overflow menu, automatic ellipsis or width-based collapsing, roving focus or editable paths. Unvalidated: `win` | [guide](../guides/breadcrumb.md) | [#232][] |
| RichText | Implemented | `core`; Inspector help topics with bold key names and a link, the window-free `help` smoke and snapshot scenarios | No selection or copy, italic or other decorations, baseline alignment or wrapping inside a word or link. Unvalidated: Unicode line-breaking conformance | [guide](../guides/rich-text.md) | [#247][] |
| TreeView / ListView | Implemented | `core`; Inspector Hierarchy: Control/Shift clicks, Shift+arrows, Control/Shift+Space, Control+A, pointer drops and Alt+Up/Down in the window-free smoke; `win` | No selection that follows focus, separate keyboard cursor, multi-item drag, virtualization (see below), cross-collection or external drag or automatic drag scrolling | [guide](../guides/tree-list.md) | [#146][], [#197][], [#208][] |
| Virtual ListView / TreeView | Implemented | `core` owner fixture: a 10,000-row list beyond the ordinary node limit, CPU pixel and geometry parity with full realization, navigation through pinned neighbors, Home/End, collapse recovery and rejection; example: a 50,000-row log and 20,400-item outline by pointer, keyboard, wheel, prepend anchoring, semantic actions and resize | No measured, estimated or variable row extents, recycled instances, follow-end policy, horizontal/grid/table virtualization, drag reordering or lazy loading | [guide](../guides/virtual-list.md) | [#204][] |
| Table / DataGrid | Implemented | `core` owner test: layout, stable focus after reordering, semantic roles, UI and Semantic JSON round trips; the Inspector's header, cells, inline editor and checkbox through its TreeTable Items tab | Unvalidated: an application composing a DataGrid directly | [guide](../guides/table.md) | [#244][] |
| TreeTable | Implemented | `core` owner test: layout, preorder rows, tree navigation, focus recovery to the parent, drop targets, selectable keys, semantic nesting, UI and Semantic JSON round trips and rejection; Inspector Items smoke (disclosure from either view, selection, names, enabled state, history) and snapshot | Every row is realized: no virtual TreeTable, column resizing or sorting | [guide](../guides/tree-table.md), [Inspector](../guides/inspector-hierarchy.md#edit-items-in-a-table) | [#245][] |
| Grid | Implemented | `core`; Inspector edits and spanning hint | No explicit cell indices or implicit tracks | [guide](../guides/grid.md), [contract](../architecture/layout.md#implemented-grid-placement) | [#143][], [#180][] |
| Stack | Implemented | `core`: in-parent overlay toolbar | No Portal | [guide](../guides/stack.md), [contract](../architecture/layout.md#implemented-stack-placement) | [#142][] |
| SplitPane | Implemented | `core`; scripted and `win` Settings resizing; docked Inspector panels | No numeric accessibility range or orientation, or screen-reader adapter | [guide](../guides/split-pane.md) | [#137][] |
| Docking | Implemented | `core` Release; Inspector panels by pointer, typed `dock.move` requests, tabs and Reset panel layout; `win` stacked resizing with the vertical cursor | One window only: no floating windows, closing or reopening panels, keyboard docking or saved layouts | [guide](../guides/docking.md) | [#222][] |
| Vertical / horizontal scrollbar | Implemented | `core`: controlled sibling ScrollView composition on either axis, four-scale geometry, input, CPU, inspection and Replay for both; scripted Settings commands for the vertical control | No two-axis corner or track paging, numeric accessibility range or orientation. Unvalidated: an application consumer of the horizontal control, dedicated native or GPU scrollbar evidence | [guide](../guides/scrollbar.md) | [#157][], [#175][] |
| Slider / Dropdown | Implemented | `core`: controlled preferences and both local-source imports; a decimal Slider bound to float state | Inline Dropdown choices; a Slider moves between discrete stops, at most 10000 for a decimal one, and only a bound Slider takes a decimal value | [starter](../guides/settings-starter.md) | [#133][], [#134][] |
| Drag preview | Implemented | `core` owner checks and the Release window-free Inspector smoke: row and panel tab name chips flipping above the pointer near the bottom edge, a Display color swatch; `row-drag` and `dock-drag` snapshots | No OS drag images, cursors, grab-point hotspots, enter/settle animation, keyboard or agent drag previews or Replay-specific evaluation | [guide](../guides/drag-preview.md) | [#223][] |
| Typed drag and drop | Implemented | `core` owner checks and the Release window-free Inspector smoke: a Display color copied onto Hierarchy rows through `item.color` with droppable row borders, a ring and a preview swatch | No payload values or schemas in Kumihimo, semantic drop state, droppable regions for collection or dock drags, keyboard, semantic or agent drags, multi-item payloads, external OS/browser drags, clipboard types, drag scrolling or drop cursors | [input](../architecture/input.md#implemented-typed-drag-and-drop), [guide](../guides/inspector-hierarchy.md#copy-a-display-color-by-dragging), [feedback](../guides/drop-target-feedback.md) | [#212][], [#224][] |
| External textures | Implemented | `core`, including a CPU frame protected until retirement; the window-free example host's overlay routing, camera drags in texels, resize and DPI reallocation; `vk` reference path: a host producer pass recorded before the UI in one submission at four scales within 2/255 of CPU, with per-extent reallocation and in-flight `resource_in_use` | No cross-API or cross-process import, external semaphores, Win32 Vulkan host viewport, corner-radius clipping or Replay/snapshot bindings | [guide](../guides/external-texture.md) | [#221][] |

## Runtime model, commands and observation

| Capability | Implementation | Validated scope | Unvalidated / excluded | Contract | Evidence |
| --- | --- | --- | --- | --- | --- |
| UI tree / serialization | Implemented | Box/Text documents, JSON v1, metadata and handles | — | [UI model](../architecture/ui-model.md), [format](../../formats/kumihimo-ui/README.md) | [#152][] |
| Reactive graph / cleanup / effects | Implemented | `core`: explicit host flush, publication and delivery; contained calculation faults | No presentation fallback | [reactive runtime](../architecture/reactive-runtime.md) | [#152][] |
| Keyed reconciliation | Implemented | `core`: sibling-key owner reuse and disposal | No serialized keys | [UI model](../architecture/ui-model.md) | [#152][] |
| Component mounting / local state | Implemented | `core`: keyed and invocation-tree owners, fresh setup and state-schema retention | No declared output signals, fallback or reload migration | [UI model](../architecture/ui-model.md) | [#152][] |
| Typed property bindings | Implemented | `core`: settled weak values and full-tree candidates | No style/event bindings, incremental stages or automatic publication | [UI model](../architecture/ui-model.md) | [#152][] |
| Declared cleanup / effects | Implemented | `core`: fresh-lifetime registration and explicit delivery | No declaration origins, setup-time cleanup factory, automatic publication or reload migration | [UI model](../architecture/ui-model.md) | [#152][] |
| Declared async / typed async observations | Implemented | `core`: primitive payloads and owner-bound detachment | No provider execution, resource payloads, automatic supersession/cancel delivery, recording or reload migration | [UI model](../architecture/ui-model.md) | [#152][] |
| Component descriptions / composition | Implemented | `core`: props, slots, actions, styles and bounded nested lowering | Lowering neither mounts nor serializes components | [UI model](../architecture/ui-model.md) | [#152][] |
| Component source mapping | Implemented | `core`: template, invocation and argument origins | No default-declaration or individual style-field spans or source authentication | [UI model](../architecture/ui-model.md) | [#152][] |
| Source-aware diagnostics | Implemented | `core`: owned locations across validation, lowering and staging | No encoded diagnostics or source authentication | [inspection](../architecture/inspection.md) | [#152][] |
| Commands / execution | Implemented | In-process synchronous execution, eligibility and once-only sequences | No async executor or command recording format | [commands](../architecture/commands.md) | [#152][] |
| Keyboard / gamepad shortcuts | Implemented | `core`: normalized chords and scopes | No native shortcut integration, multi-key sequences or recording schema | [commands](../architecture/commands.md) | [#152][] |
| Edit transactions / gestures | Implemented | `core`: synchronous host-owned history and gestures | No native capture adapter, automatic owner subscription, cross-command joining, async edits or serialized tokens | [commands](../architecture/commands.md) | [#152][] |
| Semantics / actions | Implemented | In-process generation-aware projection and Semantic JSON v1, including the collection state, dialog and menu roles | No platform adapter | [semantics](../architecture/semantics.md) | [#152][] |
| Replay | Implemented | In-process v1 playback, comparison and sessions; explicit v2 Boolean host state; the opt-in `clock` declaration sampling procedural fills, custom shapes and property transitions at recorded ticks, with sampled layout and input for geometry tracks | No general application recorder or provider scheduler | [replay](../architecture/replay.md) | [#152][], [#248][] |
| Inspection / source mapping | Implemented | In-process ID, role-name, path and point targets; windowless sessions | No component-key selector or transport | [inspection](../architecture/inspection.md) | [#152][] |
| UI invariants | Implemented | `core`: read-only generation assertions | No scenario encoding, runner/bundle integration, group selectors or performance predicates | [inspection](../architecture/inspection.md) | [#152][] |
| Capability manifest | Implemented | `core` and the Release Inspector smokes; the Inspector writes one per snapshot scenario | No reader, transport, live invocation through the adapter, property or invariant operation or production build switch | [inspection](../architecture/inspection.md#implemented-capability-manifest), [Inspector](../guides/inspector-hierarchy.md#capability-manifest) | [#210][] |
| Semantic diff | Implemented | `core` and the Release Inspector and CLI smokes; the Inspector writes one per snapshot scenario against its launch state | No reader, `labelled_by` comparison, subscription, retained history, expected-change assertion or transport | [inspection](../architecture/inspection.md#implemented-semantic-diff), [Inspector](../guides/inspector-hierarchy.md#semantic-diff) | [#211][] |
| Offscreen runner / capture | Implemented | Explicit Replay v1/v2 adapters; CPU and placeholder or real-font Vulkan capture | No backend substitution. PNG files and the CLI are in the next row | [inspection](../architecture/inspection.md) | [#152][] |
| Snapshot bundles / CLI | Implemented | `core`: byte-identical members for equal input, bounded v1 loading with version rejection, `verify` and `diff`; CLI capture of placeholder-text recordings with CPU frames and synthetic glyph marks; Inspector scenarios with its cell text service and, on Windows, GDI glyphs that depend on installed fonts | No perceptual or GPU-tolerance comparison, performance counter diff, invariant or source-map member, font-profile or GPU capture through the CLI, or transport | [inspection](../architecture/inspection.md#implemented-snapshot-bundle-tooling), [Inspector](../guides/inspector-hierarchy.md#snapshot-bundles) | [#206][], [#207][] |

## Layout, style and motion

| Capability | Implementation | Validated scope | Unvalidated / excluded | Contract | Evidence |
| --- | --- | --- | --- | --- | --- |
| Layout | Implemented | Flex with row wrapping, clips, scrolling and assigned-width text wrapping; parent padding-box absolute positioning; sibling `z_index` stacking; CPU pixel and hit order for each. Consumers: Inspector Visibility choices, Modified badge and selection elevation. Stack, Grid and SplitPane scope is in their rows | No positioned-ancestor containing boxes, column or reverse wrapping or `align-content` choices | [layout](../architecture/layout.md) | [#152][], [#180][], [#182][], [#184][] |
| Stylesheets / pseudo states | Implemented | Host-built C++ resolver with hover, active, focus, disabled and drop target/over states | No authored syntax or automatic invalidation | [styling](../architecture/styling.md) | [#152][], [#224][] |
| Theme variables | Implemented | `core`: typed host-built themes and full-tree presentation | No subtree providers, authored syntax or automatic invalidation | [styling](../architecture/styling.md) | [#152][] |
| Property transitions | Implemented | `core` owner checks, Replay v1/v2 and the Release window-free and `win` Inspector smokes; the Inspector's Windows host requests frames only while a transition runs and honors the Windows animation setting | One duration and one preset easing per declaration | [contract](../architecture/styling.md#implemented-property-transitions), [Inspector](../guides/inspector-hierarchy.md#feedback-motion) | [#213][] |
| Geometry and transform transitions | Implemented | Core owners: retargeting, fixed/automatic switches, scaled scroll routing and clipped pointer activation at a recorded Replay tick; Replay v1/v2 round trips; the Release Inspector Switch thumb and Enabled dot and its `shadows-motion` scenario | Translation and positive axis scale only; one duration and easing per declaration | [styling](../architecture/styling.md#implemented-property-transitions), [layout](../architecture/layout.md#implemented-box-transforms) | [#256][] |
| Enter and exit animation | Implemented | Clocked Replay v1/v2, CPU paint and Inspector notice motion | Group-opacity fades of named direct children of a stable parent only | [styling](../architecture/styling.md#implemented-enter-and-exit-animation), [Inspector](../guides/inspector-hierarchy.md#notices) | [#257][] |
| Compatible pointer snapshots | Implemented | `core`, Replay v1/v2 and the window-free Inspector consumer; independent Debug core import | The default tree-identity policy is unchanged. Unvalidated: hydra-toon and native integration since the change | [input](../architecture/input.md#implemented-pointer-dispatch), [Inspector](../guides/grid.md) | [#156][] |

## Rendering

| Capability | Implementation | Validated scope | Unvalidated / excluded | Contract | Evidence |
| --- | --- | --- | --- | --- | --- |
| Paint / Vulkan | Implemented | `vk` offscreen primitives, images, batching, real Latin/Japanese glyph atlas and bounded CPU comparisons | GPU execution requires the stated device configuration | [rendering](../architecture/rendering.md) | [#152][] |
| Scalar CPU renderer | Implemented | RGBA8 sRGB, transforms, clips, images and grayscale atlas capture | No direct glyph rasterizer, placeholder substitution or workers. Unvalidated: performance | [rendering](../architecture/rendering.md#implemented-scalar-cpu-reference-backend) | [#152][] |
| Image binding | Implemented | Vulkan and CPU sampling, crop/tint, straight and premultiplied alpha | CPU owns bounded sRGB/UNORM copies; no application asset API | [rendering](../architecture/rendering.md) | [#152][] |
| DPI / coordinates | Implemented | Continuous geometry, fractional Vulkan scales and Win32 DPI mapping | No pixel snapping | [rendering](../architecture/rendering.md) | [#152][] |
| Analytic background fills | Implemented | `core`: style/theme, draw/paint, exact CPU circle and half/quarter-pixel coverage, independent four-scale ellipse equations, Replay v1/v2 and independent core import; Inspector circular Enabled status and smooth card pixels; `win`. `vk` within 2/255 linear-channel error of CPU at four scales, including sample grids, hard ellipse center reconstruction, transparent and multi-stop gradients, clip/mirror/skew/rotation, precision rejection/retry and retirement | No ellipse strokes, local glow, exact ellipse distance or shape-aware input; custom SDF is a separate row. Unvalidated: other drivers or platforms, performance | [contract](../architecture/rendering.md#implemented-analytic-fills), [Inspector](../guides/inspector-hierarchy.md#analytic-backgrounds) | [#170][] |
| Smooth outlines and dashed strokes | Implemented | `core`: style/theme, draw/paint, exact CPU half/quarter-pixel and sample-boundary coverage, Replay v1/v2, Inspector solid and dashed focus pixels; Debug `win` and independent core import. `vk` within 2/255 linear-channel error at four scales, including clip/mirror/skew/rotation, exact sample grids, rejection/retry and retirement | No outlines along arbitrary paths, round dash caps, custom joins, perimeter fitting or broader primitive antialiasing. Unvalidated: performance | [contract](../architecture/rendering.md#implemented-outlines-and-dashed-strokes), [focus](../guides/inspector-hierarchy.md#focus-outlines) | [#169][] |
| Linear-gradient backgrounds | Implemented | `core`: style/theme, draw/paint, exact CPU pixels, Replay v1/v2, Inspector card and `win`. `vk` within 2/255 linear-channel error at four scales, including 65-stop fills and frame-buffer retirement | Rejections listed in the contract | [contract](../architecture/rendering.md#implemented-linear-gradients) | [#163][], [#164][] |
| Radial-gradient backgrounds | Implemented | `core`: style/theme replacement and clearing, draw/paint opacity and order, exact elliptical CPU pixels, Replay v1/v2, independent core imports and the Inspector card. `vk` within 2/255 linear-channel error at four scales, including 65 stops, hard transitions, rounded borders, clip/mirror/rotation/skew, rejected submissions and retirement | No focal point or repeating spread. Unvalidated: performance | [contract](../architecture/rendering.md#implemented-radial-gradients), [card](../guides/inspector-hierarchy.md#gradient-property-card) | [#165][] |
| Distance-based outer shadows | Implemented | `core`: style/theme replacement and clearing, draw/paint order, opacity and clips, exact CPU falloff, Replay v1/v2, independent core imports, Inspector and `win`. `vk` within 2/255 linear-channel error at four scales, including clip/mirror/skew/rotation, rejection/retry and upload retirement | No Gaussian blur, spread, multiple shadows or offscreen/group opacity. Unvalidated: performance | [contract](../architecture/rendering.md#implemented-box-shadows), [card](../guides/inspector-hierarchy.md#card-shadow) | [#166][] |
| Distance-based inset shadows | Implemented | `core`: style/theme, draw/paint bounds, order and opacity, exact CPU falloff, hard/clamped/empty boxes, distant cutouts, clips/mirrors, Replay v1/v2, independent core imports; Inspector name-input pixels at four scales; `win`. `vk` within 2/255 linear-channel error at four scales for byte-aligned midtone fixtures, with clip/mirror/skew/rotation, rejection/retry and retirement | No Gaussian blur, CSS padding-box placement, spread or multiple shadows. Unvalidated: bright Inspector GPU pixels, performance | [contract](../architecture/rendering.md#implemented-box-shadows), [name input](../guides/inspector-hierarchy.md#name-input-inset-shadow) | [#168][] |
| Offscreen layers | Implemented | `core`: draw-list validation, declarations and Replay v1/v2 with unchanged legacy bytes, paint nesting, omission and limits, transition hold, snapshot paint summaries, exact CPU group pixels and the Release Inspector window-free smoke. Debug/Release `vk` at four scales: a mixed layered scene within 3/255 linear-channel error of CPU and no more than 1/255 beyond the same content without layers, single-command equivalence within one encoded step, nested layers, fractional clips and transforms, images and glyph pages inside layers, limits and surface reuse; `menu` smoke | Vulkan limits and requirements are in the contract | [contract](../architecture/rendering.md#implemented-offscreen-layers), [Inspector](../guides/inspector-hierarchy.md#reorder-the-hierarchy) | [#215][] |
| Backdrop blur | Implemented | `core` Release CPU reference: styles, Replay v1/v2, filtering, rounded transformed masks, clipping, nested layers, group opacity and keyed exit fades; the Inspector command palette and its snapshot. Debug/Release `vk` at four scales: panel, clipped, rotated, nested and repeated blurs within 3/255 linear-channel error of CPU and no more than one encoded step beyond the scene without blur, surface reuse, the root target requirement and limits; `menu` glass | Vulkan requirements are in the contract | [contract](../architecture/rendering.md#implemented-backdrop-blur), [Inspector](../guides/inspector-hierarchy.md#command-palette) | [#258][], [#262][] |
| Vector paths / SVG icons | Implemented | `core` Release: path data and icon SVG parsing with located errors, `DrawPath` validation, CPU fills and strokes under clips, transforms and device scales, atomic limit rejection, the Box `vector_image` vocabulary and the parse cache; Inspector Hierarchy rows and header tools. Release `vk` at four scales: fills, holes, strokes, clips, rotated paths and a layered skewed path within two encoded steps of CPU on every pixel with no sample decided differently, tile counts and atomic rejection | No dashes, gradients or other paint servers, text, `use`, masks or clip paths, stylesheets, CSS units, intrinsic icon sizing or shape-aware input | [contract](../architecture/rendering.md#implemented-vector-paths), [guide](../guides/vector-image.md) | [#263][], [#264][] |
| Procedural fills | Implemented | `core`: declarations and clearing, draw/paint validation and fallback, CPU fallback pixels and counts, Replay v1/v2, typed theme tokens in the `theme` owner, and host-time motion in the paint, draw-list and Replay owners. `vk`: a constant fill within 1/255 of solid fills for hard, rounded, ellipse and smooth, clipped, rotated and opacity-scaled geometry at four scales; a probe checks inputs numerically; fallback, registration, mismatch rejection, batching and retirement. fill-texture-v1: a two-texture fill within 1/255 of `DrawImage` for straight and premultiplied images under clip, rotation/skew and a layer at four scales, plus a probe for addressing, tint, alpha and `size()`. `menu`: the aurora and mosaic against independent evaluations at six host times, motion between captures, and a paused clock and no presentation while hidden | Profiles fill-v1 and fill-texture-v1 only; whole-request theme tokens only; no storage, multipass, mipmapped or integer texel access, custom SDF coverage, shape-aware input, runtime Slang compiler, CPU shader execution or sandboxing. Unvalidated: other drivers or platforms, performance | [contract](../architecture/rendering.md#implemented-procedural-fills), [menu host](../architecture/rendering.md#implemented-win32-vulkan-example-host) | [#171][], [#172][], [#203][], [#217][] |
| Custom shapes | Implemented | `core`: declarations, clearing and combination, theme tokens, draw/paint validation and host-time evaluation, CPU fallback pixels and counts, Replay v1/v2. `vk`: an ellipse equation and an exact rounded-box distance within 1/255 of the built-in ellipse and smooth rounded rectangle with solid, linear, multi-stop and radial paint, hard and 4x4 coverage, clipping and rotation/skew at four scales; a probe shape; fallback, registration, mismatch rejection, batching and retirement. `menu`: the moving blob badge against an independent evaluation at scripted host times, and the ellipse fallback | Profile sdf-v1 only: sign-based coverage, no shape textures, distance-based smoothing, shape-aware input, CPU shader execution, sandboxing or recorded host time in Replay. Unvalidated: other drivers or platforms, performance | [contract](../architecture/rendering.md#implemented-custom-shapes), [menu host](../architecture/rendering.md#implemented-win32-vulkan-example-host) | [#214][] |
| Shaped fills | Implemented | `core` Release: draw lists, resolved styles and paint, CPU fallback pixels and counts, Replay v1/v2. `vk`: ellipse-distance pairs with a solid and a two-texture fill within 1/255 of those fills in the built-in ellipse under hard and 4x4 coverage, opacity, straight and premultiplied textures, clip with rotation/skew and a layer at four scales; a probe pair; manifests, registration, per-part fallback, mismatch rejection, batching and retirement. `menu`: the badge's aurora inside the blob at six host times, rejecting the gradient fallback | One build-time artifact per shape/fill pair; no runtime pairing, shared names between the two sources, CPU shader execution or sandboxing. Unvalidated: other drivers or platforms, performance | [contract](../architecture/rendering.md#implemented-shaped-fills), [menu host](../architecture/rendering.md#implemented-win32-vulkan-example-host) | [#249][] |
| SDF stroke and glow | Implemented | Release `vk`: both Vulkan paths within 2/255 linear-light error of independent hard and 4x4 samples at four scales; `menu`: six captures of the moving stroke and glow outside the badge box within 3/255 encoded channels | The built-in fallback omits the effects; limited to the expanded local box and to distances the shape shader supplies | [contract](../architecture/rendering.md#implemented-sdf-stroke-and-glow) | [#250][] |
| Shader parameter reflection | Implemented | `core`: manifest load/save and located rejection; build-time `slangc` 2026.8 reflection for each fixture and menu artifact, rejecting scalar, array and 17-field declarations; `vk` registration and declaration queries | The host pairs each artifact with its manifest | [contract](../architecture/rendering.md#implemented-shader-parameter-reflection) | [#216][] |
| Named shader parameters | Implemented | Release `vk` checks of both paths at four scales and the `menu` aurora, badge and mosaic; Replay v1/v2 keyed and positional encodings | — | [contract](../architecture/rendering.md#implemented-named-shader-parameters) | [#251][] |
| Shader parameter editor metadata | Implemented | Owner checks of round trips, typed defaults, text, bounds and rejection; `vk` declaration queries for fills, shapes and pairs; the `menu` copies defaults into explicit requests | Unannotated manifests keep their v1 bytes | [contract](../architecture/rendering.md#implemented-shader-parameter-editor-metadata) | [#252][] |
| Procedural parameter animation | Implemented | Paint, draw-list and Replay owners; Release `menu` smoke with the animated rim amplitude and glow intensity against independent evaluations across six captures | Track and key limits are in the contract | [contract](../architecture/rendering.md#implemented-procedural-parameter-animation) | [#253][] |
| Visibility-aware frame scheduling | Implemented | `core` Debug `draw_list` owner: offscreen, clipped, nested-clip and zero-opacity-layer motion requests no frames; transforms, stroke, glow and a later visible blur still do. `menu`: minimized, covered, cloaked and locked with the display off, with no frame presented and the clock paused each time | Lock and display changes are synthetic messages; covering ignores layered, click-through, composition-only and shaped windows and rounded corners and is polled every 100 ms; transitions, enter/exit fades and the shared Settings/Inspector window do not use visibility. Unvalidated: performance | [contract](../architecture/rendering.md#implemented-visibility-aware-frame-requests), [menu host](../architecture/rendering.md#implemented-win32-vulkan-example-host) | [#259][] |
| Live animation clock recording | Implemented in the `menu` host | `menu` smoke: the replayed aurora, badge and mosaic draw requests equal live paint at each tick | Placeholder-text presentation; the playback host supplies shader artifacts and texture bindings | [contract](../architecture/replay.md#implemented-live-animation-clock-recording) | [#254][] |
| Shader hot reload | Development-only, `menu` host | Debug/Release `vk` `vulkan_menu_hot_reload`: an artifact replacement with a new declaration, a renderer refusal, a menu refusal and a restore, with pixel checks under the validation layer. The source-triggered build was exercised manually with a Visual Studio 2026 build tree | No runtime Slang compiler, library reload API, in-flight replacement without idling, manifest-to-artifact verification or primitive shader reload | [contract](../architecture/rendering.md#implemented-shader-hot-reload) | [#260][] |
| UI document reload | Development-only, `menu` host | `core` `document_reload`; Debug/Release `vk` `vulkan_menu_ui_reload`: a label change, invalid JSON, an unregistered action, a reorder, a removal and a restore while scrolled, focused and pressed, with captures under the validation layer | No style or theme reload, new actions without a rebuild, reload of C++-authored UI, state migration beyond author IDs or reload in other hosts | [contract](../architecture/rendering.md#implemented-ui-document-reload) | [#261][] |

## Text and input

| Capability | Implementation | Validated scope | Unvalidated / excluded | Contract | Evidence |
| --- | --- | --- | --- | --- | --- |
| Text shaping / fallback | Placeholder; optional HarfBuzz module | `fonts`: shaping with Noto, bounded LTR wrapping and host font aliases | Unvalidated: broader Unicode line breaking | [text](../architecture/text.md) | [#152][] |
| Glyph raster / cache / atlas | Implemented in the fonts module | `fonts`: FreeType grayscale references, bounded cache and frame-local atlas | — | [text](../architecture/text.md) | [#152][] |
| Font profiles | Implemented | Sealed profiles, JSON v1 and digest identification, real-font runner frames | No capture-bundle identification or dynamic font loading | [text](../architecture/text.md) | [#152][] |
| Pointer / focus / keyboard / gamepad | Implemented | Synthetic dispatch, recovery and scroll; Win32 normalization; `phys`. Newer modal and menu scope is in their rows | — | [input](../architecture/input.md) | [#152][] |
| Editing / IME / clipboard | Implemented | `core`: bounded single-line and LF multiple-line UTF-8 scalar editing, IME composition state and revision checks, left-to-right caret rows and stops from shaped runs | No grapheme/BiDi caret, composition decoration or reconversion, core clipboard or serialized edit events | [input](../architecture/input.md) | [#152][], [#174][] |

## Build and CI

| Capability | Implementation | Validated scope | Unvalidated / excluded | Contract | Evidence |
| --- | --- | --- | --- | --- | --- |
| Source consumption | Implemented | Debug/Release static core and optional Vulkan linkage through add_subdirectory and local FetchContent | Automatic checks cover add_subdirectory only; FetchContent is manual | [procedure](../guides/development.md#source-consumption-workflow) | [#152][] |
| Core PR CI | Implemented | Contracts with examples OFF; API, build and unknown changes add the minimal core import; full Debug/Release examples and imports run in Integration | Unvalidated: a hosted speedup | [procedure](../guides/development.md#ci-scopes-and-reproducible-measurements) | [#141][] |
| CI suites | Implemented | Every check registers in exactly one suite, and configure fails otherwise; inventory, built-program and unrun-test checks run in Integration | Vulkan and font suites are checked only by configurations that enable them | [procedure](../guides/development.md#ci-scopes-and-reproducible-measurements) | [#236][], [#237][], [measurements](https://github.com/animu-sphere/kumihimo/blob/fde66994902f2bdb8b98570944db60b6402bbadc/docs/reference/support-matrix.md#hosted-ci-parallelism-2026-11-30) |

[#133]: https://github.com/animu-sphere/kumihimo/pull/133
[#134]: https://github.com/animu-sphere/kumihimo/pull/134
[#137]: https://github.com/animu-sphere/kumihimo/pull/137
[#141]: https://github.com/animu-sphere/kumihimo/pull/141
[#142]: https://github.com/animu-sphere/kumihimo/pull/142
[#143]: https://github.com/animu-sphere/kumihimo/pull/143
[#144]: https://github.com/animu-sphere/kumihimo/pull/144
[#145]: https://github.com/animu-sphere/kumihimo/pull/145
[#146]: https://github.com/animu-sphere/kumihimo/pull/146
[#147]: https://github.com/animu-sphere/kumihimo/pull/147
[#148]: https://github.com/animu-sphere/kumihimo/pull/148
[#152]: https://github.com/animu-sphere/kumihimo/pull/152
[#156]: https://github.com/animu-sphere/kumihimo/pull/156
[#157]: https://github.com/animu-sphere/kumihimo/pull/157
[#159]: https://github.com/animu-sphere/kumihimo/pull/159
[#160]: https://github.com/animu-sphere/kumihimo/pull/160
[#161]: https://github.com/animu-sphere/kumihimo/pull/161
[#162]: https://github.com/animu-sphere/kumihimo/pull/162
[#163]: https://github.com/animu-sphere/kumihimo/pull/163
[#164]: https://github.com/animu-sphere/kumihimo/pull/164
[#165]: https://github.com/animu-sphere/kumihimo/pull/165
[#166]: https://github.com/animu-sphere/kumihimo/pull/166
[#167]: https://github.com/animu-sphere/kumihimo/pull/167
[#168]: https://github.com/animu-sphere/kumihimo/pull/168
[#169]: https://github.com/animu-sphere/kumihimo/pull/169
[#170]: https://github.com/animu-sphere/kumihimo/pull/170
[#171]: https://github.com/animu-sphere/kumihimo/pull/171
[#172]: https://github.com/animu-sphere/kumihimo/pull/172
[#174]: https://github.com/animu-sphere/kumihimo/pull/174
[#175]: https://github.com/animu-sphere/kumihimo/pull/175
[#176]: https://github.com/animu-sphere/kumihimo/pull/176
[#177]: https://github.com/animu-sphere/kumihimo/pull/177
[#178]: https://github.com/animu-sphere/kumihimo/pull/178
[#179]: https://github.com/animu-sphere/kumihimo/pull/179
[#180]: https://github.com/animu-sphere/kumihimo/pull/180
[#181]: https://github.com/animu-sphere/kumihimo/pull/181
[#182]: https://github.com/animu-sphere/kumihimo/pull/182
[#183]: https://github.com/animu-sphere/kumihimo/pull/183
[#184]: https://github.com/animu-sphere/kumihimo/pull/184
[#194]: https://github.com/animu-sphere/kumihimo/pull/194
[#195]: https://github.com/animu-sphere/kumihimo/pull/195
[#196]: https://github.com/animu-sphere/kumihimo/pull/196
[#197]: https://github.com/animu-sphere/kumihimo/pull/197
[#198]: https://github.com/animu-sphere/kumihimo/pull/198
[#200]: https://github.com/animu-sphere/kumihimo/pull/200
[#201]: https://github.com/animu-sphere/kumihimo/pull/201
[#202]: https://github.com/animu-sphere/kumihimo/pull/202
[#203]: https://github.com/animu-sphere/kumihimo/pull/203
[#204]: https://github.com/animu-sphere/kumihimo/pull/204
[#206]: https://github.com/animu-sphere/kumihimo/pull/206
[#207]: https://github.com/animu-sphere/kumihimo/pull/207
[#208]: https://github.com/animu-sphere/kumihimo/pull/208
[#209]: https://github.com/animu-sphere/kumihimo/pull/209
[#210]: https://github.com/animu-sphere/kumihimo/pull/210
[#211]: https://github.com/animu-sphere/kumihimo/pull/211
[#212]: https://github.com/animu-sphere/kumihimo/pull/212
[#213]: https://github.com/animu-sphere/kumihimo/pull/213
[#214]: https://github.com/animu-sphere/kumihimo/pull/214
[#215]: https://github.com/animu-sphere/kumihimo/pull/215
[#216]: https://github.com/animu-sphere/kumihimo/pull/216
[#217]: https://github.com/animu-sphere/kumihimo/pull/217
[#218]: https://github.com/animu-sphere/kumihimo/pull/218
[#219]: https://github.com/animu-sphere/kumihimo/pull/219
[#220]: https://github.com/animu-sphere/kumihimo/pull/220
[#221]: https://github.com/animu-sphere/kumihimo/pull/221
[#222]: https://github.com/animu-sphere/kumihimo/pull/222
[#223]: https://github.com/animu-sphere/kumihimo/pull/223
[#224]: https://github.com/animu-sphere/kumihimo/pull/224
[#225]: https://github.com/animu-sphere/kumihimo/pull/225
[#226]: https://github.com/animu-sphere/kumihimo/pull/226
[#227]: https://github.com/animu-sphere/kumihimo/pull/227
[#228]: https://github.com/animu-sphere/kumihimo/pull/228
[#229]: https://github.com/animu-sphere/kumihimo/pull/229
[#230]: https://github.com/animu-sphere/kumihimo/pull/230
[#231]: https://github.com/animu-sphere/kumihimo/pull/231
[#232]: https://github.com/animu-sphere/kumihimo/pull/232
[#236]: https://github.com/animu-sphere/kumihimo/pull/236
[#237]: https://github.com/animu-sphere/kumihimo/pull/237
[#244]: https://github.com/animu-sphere/kumihimo/pull/244
[#245]: https://github.com/animu-sphere/kumihimo/pull/245
[#246]: https://github.com/animu-sphere/kumihimo/pull/246
[#247]: https://github.com/animu-sphere/kumihimo/pull/247
[#248]: https://github.com/animu-sphere/kumihimo/pull/248
[#249]: https://github.com/animu-sphere/kumihimo/pull/249
[#250]: https://github.com/animu-sphere/kumihimo/pull/250
[#251]: https://github.com/animu-sphere/kumihimo/pull/251
[#252]: https://github.com/animu-sphere/kumihimo/pull/252
[#253]: https://github.com/animu-sphere/kumihimo/pull/253
[#254]: https://github.com/animu-sphere/kumihimo/pull/254
[#255]: https://github.com/animu-sphere/kumihimo/pull/255
[#256]: https://github.com/animu-sphere/kumihimo/pull/256
[#257]: https://github.com/animu-sphere/kumihimo/pull/257
[#258]: https://github.com/animu-sphere/kumihimo/pull/258
[#259]: https://github.com/animu-sphere/kumihimo/pull/259
[#260]: https://github.com/animu-sphere/kumihimo/pull/260
[#261]: https://github.com/animu-sphere/kumihimo/pull/261
[#262]: https://github.com/animu-sphere/kumihimo/pull/262
[#263]: https://github.com/animu-sphere/kumihimo/pull/263
[#264]: https://github.com/animu-sphere/kumihimo/pull/264
[#271]: https://github.com/animu-sphere/kumihimo/pull/271
