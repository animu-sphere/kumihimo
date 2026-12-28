# Documentation

Start with [Getting Started](guides/getting-started.md) and [your first app](guides/first-app.md) to build an application. For repository changes, read [current work](roadmap/current.md) and the code/docs near the change.

## Canonical owners

One fact, one owner; many links. Each kind of information has one owning page, and other pages link to it instead of keeping a second description. A short introduction or runnable example elsewhere is fine, but it is not a second specification.

| Owner | Owns | Does not own |
| --- | --- | --- |
| [README](../README.md) | Product entry and the shortest path to a first build | Capability lists, validation, plans |
| [AGENTS](../AGENTS.md) | Agent-specific rules, reading order and Git workflow | CLI reference, restated contracts |
| [CONTRIBUTING](../CONTRIBUTING.md) | How people contribute and what review expects | Build and test commands |
| This page | Documentation categories, owners and update rules | A second feature catalog |
| [Product](product/) | Purpose, principles, intended consumers and non-goals | Implementation status |
| [Architecture](architecture/) | Current technical contracts: ownership, lifetime, errors, determinism and boundaries. **Implemented** sections link source-backed APIs; **Proposed** sections state direction | Test results, task lists, detailed future designs |
| [Guides](guides/) | How to reach a goal: build, run, compose and operate | Exhaustive API tables, internal algorithms |
| [Development](guides/development.md) | Common configure, build and test commands and the development environment | Per-feature test coverage |
| [Testing](guides/testing.md) | Test selection and the owner tests behind each guarantee | Run results, complete CLI options |
| [Reference](reference/) | [Current support and limits](reference/support-matrix.md) with validation conditions, [dependency choices](reference/dependencies.md), the [agent RPC protocol](reference/agent-rpc.md) and [MCP server](reference/agent-mcp.md) | Tutorials, future plans |
| [Current](roadmap/current.md) | Selected unfinished work and its exit criteria | Completed work, full specifications |
| [Backlog](roadmap/backlog.md) | Unselected candidates and why they would be chosen | Detailed designs, promised dates |
| [Proposals](proposals/) | Unadopted designs, options and adoption criteria | Another version of a current contract |
| [Integrations](integrations/) | A consumer's requirements, its own responsibilities and how it connects | Shared runtime contracts |
| [Images](assets/README.md) | The logo, the README screenshots, and how each was made | Design references of an example |
| [Changelog](../CHANGELOG.md) | Dated history of delivered changes | A complete list of current capabilities |
| [Releases](releases/README.md) | Per-version entry points, release-specific migration and distribution | A copy of the changelog |
| Pull requests, CI and pinned commits | Checks that were run, their environment and results | Definitions of current behavior |

Code and data own their own facts. Public C++ declarations own signatures and types; the registration code owns CLI options (each tool's `--help`) and CTest names; `CMakeLists.txt` and [presets](../CMakePresets.json) own the build configuration; [VERSION](../VERSION) owns the version. [JSON v1](../formats/kumihimo-ui/README.md) owns serialized UI document fields, and tests keep it equal to the codec. Slang `Parameters` structs and the manifests reflected from them own shader parameters.

Architecture owns semantic guarantees, and owner tests back them. When code and a documented contract disagree, treat it as a bug or as a deliberate contract change made in the owner; do not rewrite the contract to match the code unconditionally. Code without evidence is not a support claim.

## Update the owner

| Change | Update |
| --- | --- |
| Public runtime contract | The architecture page, its owner test and that test's entry in the [testing guide](guides/testing.md#verification-ownership) |
| API signature, CLI or schema | The declaration, registration or codec, and the matching reference |
| Usage | The guide or example |
| Supported configuration or validated scope | The [support matrix](reference/support-matrix.md) and its evidence |
| New design under consideration | A proposal |
| Selected work | [Current](roadmap/current.md) or [backlog](roadmap/backlog.md) |
| Delivered change that users notice | The [changelog](../CHANGELOG.md) |

A change updates only the owners it affects, in the same pull request. An internal refactor that changes no contract, usage or validation claim needs no documentation change. A pull request says which of contract, usage, supported scope or plan changed, whether only those owners were updated, and why when no documentation changed. Documentation changes run the [documentation checks](guides/development.md#documentation-checks). Page-wide review dates, scheduled full reviews and per-feature status reports are not kept; they become copies that drift.

### Proposal lifecycle

A proposal is drafted, selected, partially implemented, and finally implemented, rejected or superseded. Where its content lives shows its state; no separate progress ledger is kept.

1. A proposal states the problem, options, adoption criteria and open questions.
2. Selected work gets a short entry in [current](roadmap/current.md) that links the proposal.
3. A contract with an implementation and owner tests moves to its architecture page or reference.
4. The support matrix records only validated scope, and the changelog only changes users notice.
5. The proposal drops implemented text and keeps the remaining work or a short pointer to the owner. When nothing remains, fix the links to it and delete it; keep design history only as a pinned-commit link or short decision record where it has value.
6. Current and backlog keep only unfinished work, as the [planning rules](roadmap/README.md#planning-rules) state.

## Architecture

[Overview](architecture/overview.md) · [Reactive runtime](architecture/reactive-runtime.md) · [UI model](architecture/ui-model.md) · [Layout](architecture/layout.md) · [Styling](architecture/styling.md) · [Rendering](architecture/rendering.md) · [Text](architecture/text.md) · [Localization](architecture/localization.md) · [Input](architecture/input.md) · [Commands](architecture/commands.md) · [Semantics](architecture/semantics.md) · [Replay](architecture/replay.md) · [Inspection](architecture/inspection.md) · [Agent API](architecture/agent-api.md)

## Guides

[Getting Started](guides/getting-started.md) · [First app](guides/first-app.md) · [Settings starter](guides/settings-starter.md) · [Hierarchy / Inspector](guides/inspector-hierarchy.md) · [SplitPane](guides/split-pane.md) · [Docking](guides/docking.md) · [Scrollbar](guides/scrollbar.md) · [Stack](guides/stack.md) · [Grid](guides/grid.md) · [Table and DataGrid](guides/table.md) · [TreeTable](guides/tree-table.md) · [Property reflection](guides/property-reflection.md) · [Portal](guides/portal.md) · [Popup/Tooltip](guides/popup-tooltip.md) · [Modal/Dialog](guides/modal-dialog.md) · [Floating panel](guides/floating-panel.md) · [Command palette](guides/command-palette.md) · [TreeView/ListView](guides/tree-list.md) · [Drag preview](guides/drag-preview.md) · [Drop target feedback](guides/drop-target-feedback.md) · [Virtual ListView/TreeView](guides/virtual-list.md) · [Menu/ContextMenu](guides/menu-context.md) · [MenuBar](guides/menu-bar.md) · [RadioGroup](guides/radio-group.md) · [Tabs/Toolbar](guides/tabs-toolbar.md) · [Accordion](guides/accordion.md) · [ComboBox](guides/combobox.md) · [SearchableComboBox](guides/searchable-combobox.md) · [ColorPicker](guides/color-picker.md) · [Checkbox/Switch](guides/checkbox-switch.md) · [TextInput/NumberInput](guides/text-number-input.md) · [TextEditor](guides/text-editor.md) · [SearchBox](guides/search-box.md) · [FilePathInput](guides/file-path-input.md) · [ProgressBar](guides/progress-bar.md) · [Spinner](guides/spinner.md) · [LinePlot](guides/line-plot.md) · [PerformancePanel](guides/performance-panel.md) · [Toast](guides/toast.md) · [StatusBar](guides/status-bar.md) · [Breadcrumb](guides/breadcrumb.md) · [RichText](guides/rich-text.md) · [External texture](guides/external-texture.md) · [SVG icons](guides/vector-image.md) · [VectorInput](guides/vector-input.md) · [Renderer telemetry](guides/renderer-diagnostics.md) · [UI Kit](guides/ui-kit.md) · [Agent RPC](guides/agent-rpc.md) · [Development](guides/development.md) · [Testing](guides/testing.md)

## Product and consumers

[Vision](product/vision.md) · [Principles](product/principles.md) · [Use cases](product/use-cases.md) · [Non-goals](product/non-goals.md)

[Settings application](integrations/settings-app.md) · [Renderer diagnostics](integrations/renderer-diagnostics.md) · [Game UI](integrations/game-ui.md) · [Path-finder](integrations/path-finder.md) · [Graph editor](integrations/graph-editor.md) · [Conversational UI](integrations/conversational-ui.md)

## Proposals

[C++ authoring](proposals/cpp-authoring.md) · [`.kumihimo` language](proposals/kumihimo-language.md) · [Component lifecycle](proposals/automatic-component-lifecycle.md) · [Async resources](proposals/async-resources.md) · [Error boundaries](proposals/error-boundaries.md) · [Property reflection](proposals/property-reflection.md) · [Overlays/portals](proposals/overlays-and-portals.md) · [Live reload](proposals/live-reload.md) · [Virtualization](proposals/virtualization.md) · [Incremental evaluation](proposals/incremental-evaluation.md) · [Command palette](proposals/command-palette.md) · [Look / visual rendering](proposals/look.md) · [Animation](proposals/animation.md) · [Snapshot bundles/CLI](proposals/snapshot-bundles.md) · [Agent API and protocols](proposals/agent-api.md) · [Agent capability manifest](proposals/agent-capability-manifest.md) · [Generation history](proposals/generation-history.md) · [Performance Inspector](proposals/performance-inspector.md) · [Startup and footprint](proposals/startup.md) · [Installed SDK](proposals/installed-sdk.md) · [Fonts](proposals/fonts.md) · [Web host](proposals/web-host.md)
