# Testing strategy

Test algorithms and boundaries heavily; appearance selectively. Prefer deterministic numeric/event assertions to a screenshot catalog. Commands are in [development](development.md); executed results belong in PR/CI, current scope and limits in [support](../reference/support-matrix.md).

## Verification ownership

Run the owner tests for changed guarantees and one consumer smoke for the application operation. Do not duplicate unchanged runtime proofs in every consumer.

| Property | Owner tests | Consumer check |
| --- | --- | --- |
| Once-only consumption and stale commands | [commands](../../tests/commands/commands_tests.cpp) | Intended handler runs once |
| Draft/selection and revision rejection | [text edit](../../tests/input/text_edit_tests.cpp) | Field routing and independent-field retention |
| Focus, pointer cancellation and scroll | [focus](../../tests/input/focus_tests.cpp), [pointer](../../tests/input/pointer_tests.cpp), [scroll](../../tests/input/scroll_tests.cpp), [scrollbar](../../tests/input/scrollbar_tests.cpp) | Reachable application operation |
| Modal scope and bounded dialog geometry | [modal](../../tests/input/modal_tests.cpp) | [Reset confirmation](../../examples/modal-dialog/main.cpp) |
| Collection order and logical ancestry | [collection](../../tests/input/collection_tests.cpp) | [Browser](../../examples/tree-list/main.cpp) selection/details |
| Checkbox/Switch state, semantics and activation | [toggle](../../tests/input/toggle_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) Enabled/Shadows |
| TextInput/NumberInput values, semantics and number grammar | [edit input](../../tests/input/edit_input_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) Name/Scale |
| NumberInput/VectorInput pointer scrubbing, threshold, cancellation and replacement | [number drag](../../tests/input/number_drag_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) Scale/Position |
| SearchBox parts, placeholder/clear presence, semantics, codecs, matching and ListView/TreeView filtering | [search box](../../tests/input/search_box_tests.cpp), [text pointer](../../tests/input/text_pointer_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) Hierarchy search |
| Host property schema validation and actions, observation checks, pending/modified state and Inspector rows equal to hand-written widgets | [property reflection](../../tests/ui/property_reflection_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) property card, Reset and Modified badge |
| ProgressBar parts, shares and indeterminate segment, percentage text, `progress_bar` role and value, UI/Semantic JSON vocabulary and a CPU frame | [progress bar](../../tests/ui/progress_bar_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) Check items |
| Spinner steps, ring geometry and clockwise order, fading trail, turning without geometry or semantic changes, indeterminate `progress_bar` role and a CPU frame | [spinner](../../tests/ui/spinner_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) Check items collecting |
| External texture vocabulary, bindings, fill/contain/cover placement, requests, texel mapping, `image` role and a CPU producer frame | [external texture](../../tests/render/external_texture_tests.cpp); GPU producer pass in [vulkan](../../tests/render/vulkan_tests.cpp) | [External texture host](../../examples/external-texture/main.cpp) overlay zoom, camera drag, resize and scale |
| Command palette listing, ranking and rejection; CommandPalette parts, semantics, rows without focus and activation | [palette](../../tests/commands/palette_tests.cpp), [command palette](../../tests/input/command_palette_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) command palette and `--invoke` |
| TextEditor parts, wrapping, semantics, caret rows/stops/ranges, word moves, pointer placement and editing paint | [text editor](../../tests/input/text_editor_tests.cpp), [text caret](../../tests/text/text_caret_tests.cpp), [text edit](../../tests/input/text_edit_tests.cpp) line modes and words, [text pointer](../../tests/input/text_pointer_tests.cpp), [paint](../../tests/render/paint_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) Notes |
| ListView/TreeView multiple selection gestures, selectable keys and `multiselectable` codecs | [collection selection](../../tests/input/collection_selection_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) Hierarchy selection |
| ListView/TreeView drag insertion points, threshold, cancellation and replacement | [collection drag](../../tests/input/collection_drag_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) Hierarchy order |

| Dock layout validation, moves, activation and resizing; DockSpace composition and indicator; dock drop targets, previews and tab dragging | [dock](../../tests/ui/dock_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) panel docking |
| Typed drag and drop operations, scope validation, nested targets, listed droppable targets, modifiers, cancellation and replacement; drop target style states | [drag and drop](../../tests/input/drag_drop_tests.cpp), [style sheet](../../tests/style/style_sheet_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) Display color copy with droppable rows |
| DragPreview placement, flipping, clamping, pointer transparency, semantic exclusion, paint order, serialization and validation | [drag preview](../../tests/input/drag_preview_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) row, tab and color previews |
| Virtual ListView/TreeView realization, full-frame parity, anchors and navigation through pinned rows | [virtual collection](../../tests/input/virtual_collection_tests.cpp) | [Virtual list](../../examples/virtual-list/main.cpp) log/outline |
| VectorInput groups, components and Tab order | [vector input](../../tests/input/vector_input_tests.cpp), [radio group](../../tests/input/radio_group_tests.cpp) sources | [Inspector](../../examples/inspector-hierarchy/main.cpp) Position |
| Radio choice, roving Tab and selection-follows-focus | [radio group](../../tests/input/radio_group_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) Visibility |
| Property transitions: easing, retargeting, snapping, interpolation and declaration | [transition](../../tests/style/transition_tests.cpp), [replay serialization](../../tests/replay/replay_serialization_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) feedback motion |
| Flex row wrapping | [flex wrap](../../tests/layout/flex_wrap_tests.cpp), [replay serialization](../../tests/replay/replay_serialization_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) Visibility choices |
| `z_index` stacking order | [z-index](../../tests/layout/z_index_tests.cpp), [replay serialization](../../tests/replay/replay_serialization_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) selection elevation |
| Grid spans and absolute positioning | [grid](../../tests/layout/grid_tests.cpp), [absolute](../../tests/layout/absolute_tests.cpp), [replay serialization](../../tests/replay/replay_serialization_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) Scale hint and Modified badge |
| Tabs selection-follows-focus and toolbar roving focus | [tabs](../../tests/input/tabs_tests.cpp), [toolbar](../../tests/input/toolbar_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) sections and item tools |
| ComboBox opening, option navigation, dismissal and width matching | [combobox](../../tests/input/combobox_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) Purpose |
| SearchableComboBox query field, filtering, active-option movement, choosing, dismissal and editable combobox vocabulary | [searchable combobox](../../tests/input/searchable_combobox_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) Material |
| ColorPicker HSV/hex model, panel adjustment, pointer capture, dismissal and CPU fill accuracy | [color picker](../../tests/input/color_picker_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) Display color |
| Menu triggers, placement and dismissal | [menu](../../tests/input/menu_tests.cpp), [popup](../../tests/input/popup_tests.cpp) | [Asset actions](../../examples/menu-context/main.cpp) |
| MenuBar triggers, F10 entry, menu switching, submenus, dismissal, origin focus and `menu_bar` vocabulary | [menu bar](../../tests/input/menu_bar_tests.cpp) | [Inspector](../../examples/inspector-hierarchy/main.cpp) menu bar |
| Application edit history, merging and traversal | Application-owned; [commands](../../tests/commands/commands_tests.cpp) eligibility | [Inspector](../../examples/inspector-hierarchy/main.cpp) Undo/Redo |
| Accepted settings after rejected staging | [Diagnostics](../../tests/integrations/renderer_diagnostics_tests.cpp), [Settings](../../examples/settings/main.cpp) | New branch and retained unrelated state |
| CPU pixels and replay | [CPU](../../tests/render/cpu_renderer_tests.cpp), [replay](../../tests/replay/replay_tests.cpp), [runner](../../tests/inspection/offscreen_runner_tests.cpp), [snapshot bundle](../../tests/tools/snapshot_bundle_tests.cpp) | Images only for changed drawing behavior |

Add tests for new failure modes, state/command paths and actual regressions. One representative pointer versus keyboard/gamepad parity check per consumer is enough when both share ordinary commands.

## Validation tiers

| Tier | Scope |
| --- | --- |
| Local | Affected targets, owner tests and consumer smoke; docs-only changes use the docs checker |
| PR | Representative core Debug contracts, examples OFF; API/build/unknown changes add the minimal independent core import |
| Integration/periodic | Full core Debug/Release, examples/fixtures, add_subdirectory imports and CPU/replay |
| Release/platform | Metadata consistency and full Debug/Release, plus optional module/GPU/font/native evidence needed by the release claims |

Repeated integration failure takes repair priority before the next release. Unavailable hardware checks are unvalidated, not replaced by compile success. FetchContent is manual when its import path changes or is recertified.

### Change selection

| Change | Local selection |
| --- | --- |
| Documentation | [Documentation checks](development.md#documentation-checks) |
| Authoring/widgets | Authoring, affected widget owner and one consumer |
| Commands/input/reactive | Affected owners, representative integration and replay |
| Render/layout | Affected owners, CPU fixture and one consumer |
| Examples | Affected smoke/fixtures; PR CI remains core-only |
| Public headers / CMake / imports | Core contracts and minimal independent host; manually exercise changed FetchContent paths |
| Vulkan/fonts/native host | Affected module and rendering/font/platform checks |
| Release metadata/workflow | Metadata and affected configuration |

[Runtime registration](../../cmake/TesseraTesting.cmake) and [consumer registration](../../tests/cmake/register.cmake) own membership. [Development](development.md#ci-scopes-and-reproducible-measurements) owns labels, suite selection and CI commands. Copied applications run in integration rather than PR CI; example-only regressions may first appear after merge.

The opt-in Settings `native` smoke requires a desktop and verifies injected message routing, not physical-device/IME behavior. See the [starter procedure](settings-starter.md#run-in-a-windows-window).

The [Hierarchy / Inspector](inspector-hierarchy.md) operation has one window-free consumer smoke, `inspector_hierarchy`, plus the opt-in `inspector_hierarchy_native` injected-message check. Appearance coverage compares actual decoration pixels for hover, press, selection and focus at four scales, checks stable row geometry, cancellation/once-only selection and stationary Slider feedback, and verifies that the full track fits the minimum pane width. Glyph commands are omitted only in these decoration comparisons; the native smoke presents the complete form. Name-input rejection coverage checks retained state/focus/inspection, text/deletion/selection staging failures and retry; the native check verifies caption feedback and recovery at the input limit. Clipboard coverage uses injected host services for selection/routing, rejection/retry and reentrant target changes, including cut write failures and rejected deletion after successful copying; native coverage checks Ctrl+C/X/V and strict Unicode conversion without changing the live OS clipboard. Composition coverage drives preedit/commit/cancel, cancellation boundaries, stale steps and caret placement through the application; native coverage injects composition strings instead of a physical IME. The two application native checks run serially because they share desktop focus and OS pointer capture. Existing widget owners retain the runtime proofs; the consumer checks retained per-item edits, actual scrolling/resizing, command wiring and shared observations rather than duplicating those contracts.

### Measurement and safe reduction

Measure configure, compile/link and CTest separately; distinguish fresh/reused builds, local/hosted execution, configurations and nested consumer builds. Keep logs, JUnit and command/exit-code evidence in PR/CI. A timeout is not an elapsed measurement.

Before removing redundant tests or changing required checks, identify equivalent owner coverage and verify replacement detection. Keep substantive slow checks in wider tiers. Quarantine needs a reason, owner and return condition. No fixed observation period or merge-time budget is imposed.

Profile expensive fixture setup before reducing observations; prefer test-side reuse over runtime caches. Evaluate consumer deduplication separately from concurrency, retaining `RUN_SERIAL` until directories, caches, processes and resources are independent. Refine file-level selection only when measurements justify it, with conservative fallback.

## High-value checks

Choose boundary and rejection cases from the affected [subsystem contract](../README.md#architecture) and its source-linked tests. Keep checks active in Release as well as Debug. Serialized fixtures assert semantics, not just formatting; incremental paths compare with full-tree references.

## Replay fixtures

Use the [replay contract](../architecture/replay.md) for controlled time/readiness and observable outputs. Start with geometry, semantics, actions and paint commands; use GPU images only for behavior those cannot prove.

## Evidence by capability kind

- Data/serialization: round trips, bounds and located rejection without a GPU SDK.
- Layout/input: numeric geometry, eligibility, lifecycle and normalized dispatch.
- Rendering: actual pixels with declared backend/device/font/tolerance; shader compilation is insufficient.
- Native adapters: their own platform smoke; injected and physical input are distinct.
- Source consumption: independent public-alias configure/build/link/run, host testing ownership and core-only dependency exclusion. Optional linkage is not GPU execution.

## Inspection and snapshot fixtures

Use in-process [inspection](../architecture/inspection.md) before transport wrappers. Select scoped/stale/ambiguous targets, coherent-generation observations and rejected state injection. Prefer numeric invariants over images; unavailable observations must not look successful. The [snapshot bundle owner](../../tests/tools/snapshot_bundle_tests.cpp) checks members, determinism, PNG round trips and decoding, directory replacement, bundle verification and comparison; `snapshot_cli`, `snapshot_cli_verify`, `snapshot_cli_diff` and `inspector_hierarchy_snapshot.<scenario>` consume it. Change the bundle format together with that owner. The [capability owner](../../tests/inspection/capabilities_tests.cpp) checks manifest projection, canonical JSON and rejection; `inspector_hierarchy_capabilities.<scenario>` consumes it. The [semantic diff owner](../../tests/inspection/semantic_diff_tests.cpp) checks identity, change kinds and order, moves, filters, canonical JSON and rejection; `snapshot_cli_semantic_diff` and `inspector_hierarchy_semantic_diff.<scenario>` consume it. Add an Inspector scenario only for a screen state that reviewers or agents need to inspect repeatedly. Transport and browser fixtures become relevant when those mechanisms are implemented.

## Localization fixtures

Select cases from [localization](../architecture/localization.md) and [text](../architecture/text.md): invalid locale/catalog inputs, fallback/missing distinctions, atomic switching and retained edits/focus. Fixed default, expanded and RTL pseudo locales cover geometry/direction without multiplying screenshots per widget; pseudo RTL does not replace mixed-script shaping tests. Fix locale data, fonts and formatting inputs for replay.

## Image regression and performance

Use a small primitive/glyph reference set with explicit size, scale, fonts, backend and tolerances. Compare GPU paths against the scalar CPU reference where applicable, and optimized CPU paths against scalar output. Do not silently substitute CPU for failing GPU execution.

The [latest-UI GPU procedure](development.md#latest-ui-gpu-regression) owns the application-state inventory, pixel oracle and local driver; its placeholder offscreen captures do not establish native input or real-font coverage.

Performance follows correctness and a representative application bottleneck. Report workload, changed work versus total size, build/hardware/backend/fonts, warmup/samples and timing noise; separate deterministic counters from timing. Optimization must retain reference output, not merely improve a benchmark.

### Look and effect verification

For [Look extensions](../proposals/look.md), select the owners of the changed guarantees and one representative consumer:

- Core validation: finite geometry, gradient stops, parameter types/bounds and ordered clip/transform behavior.
- Built-in CPU/reference: coverage, thin strokes, small sizes and alpha, including declared gradient interpolation.
- Analytic fill owners: `style_sheet`/`theme` for rectangle/ellipse, noninheritance, typed shape/boolean tokens and explicit default replacement; `draw_list`/`paint` for invalid enums, owned shape/opacity, gradients and unchanged layout/borders; `cpu_renderer` for exact circle and half/quarter-pixel coverage, clamped radii, empty boxes, transparent gradients, whole-pixel clips and independent four-scale ellipse equations; `replay_serialization` for initial/reloaded v1/v2 styles, malformed flags and unchanged default encodings. `inspector_hierarchy` checks smooth card/status decoration pixels and accepted Enabled updates with stable geometry. `vulkan` compares reference/batch/repeat with CPU at four scales within unchanged 2/255 linear-channel error, including sample grids, gradients, hard ellipse center reconstruction, mirror/skew/rotation, precision rejection/retry and retirement.
- Procedural fill owners: `style_sheet` for noninheritance, explicit clearing and located validation; `theme` for typed tokens through aliases, defaults/explicit-layer clearing, unused-token and fallback validation, no coercion from colors or gradients, and theme switches that change only the paint request and `time_dependent`; `draw_list`/`paint` for identity/parameter/time/rate/opacity bounds, one command carrying shape, coverage, faded fallback and multiplied opacity, omission of invisible requests, phase + rate * host-time evaluation with one rounding, static fills ignoring host time, unchanged layout/geometry, `time_overflow`/nonfinite host-time rejection and `time_dependent`; `cpu_renderer` for fallback pixels identical to the plain color/gradient fill and the fallback count; `replay_serialization` for typed v1/v2 round trips including time rates, unknown kinds and unchanged legacy and static-fill bytes. `vulkan` registers build-time fills on reference and batch paths: constant-fill pixels within 1/255 of solid fills across shapes, coverage, clip/rotation and opacity at four scales; numeric ABI probes reading typed `Parameters` structs; fallback/omission/gradient fallback with counters; registration, kind/count and identity rejection; batching and retirement. `vulkan_menu_smoke` compares the moving aurora backdrop with an independent evaluation at each capture's evaluated time from a scripted clock, rejects fallback and unchanged motion between captures, and checks that a minimized window presents nothing and pauses its clock.
- Texture-enabled procedural fill owners: `shader_parameters` for texture manifests, `texture_profile` and the one-to-three `texture_limit`; `draw_list` for zero handles and textures in custom shapes; `glyph_atlas` for atlas collisions with texture handles; `cpu_renderer` for the fallback with unbound textures; `replay_serialization` for handle round trips, malformed handles and the 2^53 - 1 bound; `vulkan_shader_parameters` for the four-texture build failure. `vulkan` registers a two-texture fill on reference and batch paths: pixels within 1/255 of `DrawImage` for straight and premultiplied images under clip, rotation/skew and a layer at four scales; an independent texel-center probe of repeat/clamp addressing, tint, straight alpha and `size()`; declaration, storage-image, descriptor-set and fill-v1 rejection; unbound, zero and mismatched textures; fallback without bound textures; batching by texture and in-flight texture protection. `vulkan_menu_smoke` compares every tile of the mosaic emblem and its grout joints with an independent evaluation at each capture's time and rejects unchanged glint motion and rebinding of the live tile image.
- Shader parameter reflection owners: `shader_parameters` for canonical manifest round trips, empty and 16-parameter declarations and located rejection of format, version, profile, kind, field, limit, identifier and duplicate errors; `vulkan` for each fixture's generated manifest (names, kinds, order, canonical bytes, and fill-texture-v1 for a fill with textures), declaration/profile rejection at registration, declaration queries per identity space and mismatch messages naming the parameter; `vulkan_shader_parameters` for the build step's rejection of a scalar field, an array, 17 fields and four textures.
- Custom shape owners: `style_sheet` for noninheritance, explicit clearing, located validation and the procedural combination; `theme` for typed tokens through aliases, switches, unused-token validation and no coercion from procedural fills; `draw_list`/`paint` for identity/parameter/time/rate bounds, `unsupported_combination`, one command carrying the box, fallback shape, coverage mode and faded paint with unchanged borders and layout, omission of transparent paint, host-time evaluation, `time_overflow` and `time_dependent`; `cpu_renderer` for built-in fallback pixels with color and gradient and the fallback count; `replay_serialization` for typed v1/v2 round trips including time rates, unknown kinds and unchanged legacy bytes. `vulkan` registers build-time shapes on reference and batch paths: an ellipse equation and an exact rounded-box distance must match the built-in ellipse and smooth rounded rectangle within 1/255 with solid, linear, multi-stop and radial paint, hard and antialiased coverage, clip and rotation/skew at four scales; a probe shape checks position, size, device scale, time and parameters through coverage; fallback with counters, registration, kind/count, combination and identity rejection, batching and retirement. `vulkan_menu_smoke` compares the moving blob badge with an independent rim evaluation at each capture's time and rejects its ellipse fallback and unchanged motion.
- Offscreen layer owners: `draw_list` for opacity bounds, balanced layer/clip nesting and the eight-layer limit; `paint` for wrapping a layer node's subtree under its clip, opacity accumulated from the layer node, ancestor attenuation, hidden layer nodes, omitted empty or zero-opacity layers, nested clips inside an unclipped layer and `layer_limit`; `style_sheet` and `replay_serialization` for the `composition` declaration, unknown values and unchanged legacy bytes; `transition` for holding a layer while opacity eases back; `cpu_renderer` for group pixels against per-command alpha, single-command equivalence, clip-bounded surfaces, nested opacity and transformed fractional-scale content. `vulkan` compares a mixed layered scene with CPU on reference and batch paths at four scales against the same content without layers, and checks single-command equivalence, empty layers, the missing layer command buffer, the per-submission and in-flight limits and surface reuse after resize. The Inspector smoke checks the dragged row's layer, its hidden elevation shadow and its fade back; `vulkan_menu_smoke` checks the Preview pill's border and fill pixels against one composition.
- Stroke owners: `style_sheet`/`theme` for local outlines, typed tokens and clearing; `draw_list`/`paint` for validation, outside expansion/order/opacity and unchanged layout; `cpu_renderer` for exact half/quarter-pixel and sample-boundary coverage, clamped/collapsed corners, continuous dash phase, clipping/mirroring and alpha; `replay_serialization` for initial/reloaded v1/v2 styles and unchanged legacy bytes. `inspector_hierarchy` checks solid control and dashed row focus pixels, stable geometry/data and blur removal. `vulkan` compares reference/batch/repeat with CPU at four scales within the unchanged 2/255 linear-channel tolerance, including exact sample-grid edges, rotation/skew, shader-precision rejection and frame retirement.
- Gradient owners: `style_sheet`/`theme` for linear/radial replacement, cascade, owned stops, clearing and invalid values; `draw_list`/`paint` for geometry, stop ordering/ranges, replacement/order and per-stop opacity; `cpu_renderer` for exact linear/premultiplied sampling, elliptical radial distance, nonuniform/duplicate offsets, clamping, rounded coverage and transforms/clips; `replay_serialization` for both kinds in v1/v2 and unchanged legacy bytes. `inspector_hierarchy` verifies radial card pixels against two-color and linear substitutes; `vulkan` compares reference/batch/repeat with CPU at four scales without weakening its 2/255 linear-channel tolerance, including 65-stop and exact-boundary hard transitions, rotated/skewed radial fills, precision rejection and partial/full buffer retirement.
- Backend: actual pixels for rounded/clip edges, color/opacity and fractional device scale; shader diagnostics, capability/fallback behavior and completion-safe resource lifetime.
- Shadow owners: `style_sheet`/`theme` for noninheritance, outer/inset replacement/clearing and typed/invalid tokens; `draw_list`/`paint` for outer/inset bounds, cutout offsets, fill/shadow/border order, multiplied opacity, clips and unchanged allocation; `cpu_renderer` for exact finite outer/inset distance falloff, hard/clamped/empty boxes, distant cutouts, alpha, clipping and transforms; `replay_serialization` for initial/reloaded v1/v2 styles, boolean inset validation and unchanged legacy outer bytes. `inspector_hierarchy` checks visible pixels below the card and inside the white name input, with retained outside/center pixels and focus/hover geometry. `vulkan` compares reference/batch/repeat with CPU at four scales within 2/255, including clipping, mirror/skew/rotation, rejection/retry and batch retirement; the inset fixture uses byte-aligned midtone fills under the [declared quantization conditions](../architecture/rendering.md#implemented-box-shadows).
- Host/replay: explicit evaluation time, seed, uniform values and shader/asset identity for repeatable state and draw data. Add the necessary adapter coverage when those inputs become supported.

Compare CPU/GPU output where both implement the feature, using declared tolerances; a GPU-only shader does not require arbitrary CPU Slang execution. Check a fallback as a fallback, not as proof that the requested effect rendered. Prefer numeric SDF/coverage cases and a small image set over snapshots per widget or effect.

Use the existing validation tiers for visual showcases and GPU execution. Expand PR coverage or add performance thresholds when measured risk justifies them; unavailable GPU checks remain unvalidated, not replaced by compile-only success or a mandatory all-backend rollout.

## Documentation verification

Use the [documentation command](development.md#documentation-checks). The [checker](../../scripts/check-docs.ps1) checks local links/anchors, fences, reachability from the docs index and architecture invariants; external URLs are not checked. Docs-only changes need no runtime tests.
