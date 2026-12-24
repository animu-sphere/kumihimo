# `.kumihimo` source language

> Partly implemented: a `view` and its `component`s, of the Settings starter's widgets and LinePlot, published as widget descriptors, with layout and style properties, bindings, commands, `if`, `for` over lists of strings or keyed records, bounded expressions, commands requested with named arguments, string, bool, number, command and binding props, IDs qualified by an invocation's ID or key, default and named slots, and components imported from other files, all of them or those an import list names under aliases, with exports, whose names the host binds or a runtime resolves to its own, with its grammar, canonical formatter, typed view interface, host-free check and explicit reload of a mounted view, is [Implemented `.kumihimo` views](../architecture/ui-model.md#implemented-kumihimo-views). The rest of this page is proposed: its extended syntax and names are candidates, not a grammar or API contract, and none of them runs on the current parser. Unscheduled work is in the [backlog](../roadmap/backlog.md#kumihimo-language-candidates), active scope in [current work](../roadmap/current.md).

## Goal

Make `.kumihimo` a primary way to build Kumihimo UI rather than only an external description of C++ UI. Narrow the gap between what C++ and `.kumihimo` can express until game HUDs, the Inspector and shader tools are practical to write in it. The priority is not more syntax but the foundation it needs: shared types and widget contracts, a typed connection to the host, reusable components, GPU visuals and change over time.

Application developers write, edit and verify UI without hand-building documents: human-readable `.kumihimo` sources for UI structure, styles, value references, bindings and motion, `.slang` sources for custom paint, procedural fills and SDF shapes, and C++ or, on the [Web host](web-host.md), TypeScript for application logic, all on the same Kumihimo runtime. Native and Web applications share UI sources, and live reload, inspection, replay, Path-finder and agent editing and verification join one execution model through [transactional live reload](live-reload.md).

## Design principles

- The way UI is written never changes how it runs. C++, `.kumihimo`, visual editing and the Web all lower into the [common representation](../architecture/ui-model.md#common-representation) and use the same runtime, commands and semantic tree, keeping the existing contracts for determinism, host ownership, semantics, commands, replay, accepted generations, resource ownership and snapshot publication. No second UI runtime is built for either language.
- Core takes no OS, DOM, GPU SDK, JavaScript VM, file-watching or network dependency.
- The host owns application state, devices, external side effects and frame scheduling; runtime state handles carry the observations and edits the UI presents.
- A UI change passes the ordinary change, validation and acceptance path; a failed edit or resource preparation never damages the last accepted presentation.
- Types, identity, source locations and dependencies are explicit compiler information. Source maps, revisions and Replay records are designed in from the first slice that needs them rather than added later.
- Widget metadata is described once; the parser, compiler, language server and Inspector share it instead of each keeping a copy.
- No path parses source every frame. Incremental processing is added on measurement and on proven equivalence with full evaluation.
- Determinism assumes the same input, time, fonts, resources and settings; pixel identity across GPUs is not promised.
- The language does not become a general-purpose scripting language: no arbitrary code, I/O or implicit reads of time or randomness. Syntax keeps the `Kind { property: value }` form and is added in small steps once a real application shows the need.

## Authoring responsibilities

| Area | Owns |
| --- | --- |
| `.kumihimo` | UI structure, appearance, value references, bindings, command connections and motion declarations |
| `.slang` | Procedural fills, SDF shapes and other GPU visuals |
| C++ / TypeScript | Application state, logic, commands, external side effects and resource supply |
| AST / typed IR | Types, dependencies, identities and source locations |
| JSON / common IR | Structured exchange, validation and serialization; [JSON v1](../../formats/kumihimo-ui/README.md) stays the serialized document contract, and components and bindings are not forced into it |
| Kumihimo runtime | Reactive updates, input, change validation, layout, semantics, paint, inspection and replay |
| Native / Web host | Window or canvas, time, input, IME, clipboard, devices, I/O and frame control |
| Backend | Drawing resolved draw lists and the lifetime of GPU resources |
| Path-finder, language server, CLI | Editing, diagnostics, checks, preview and observation |

`.kumihimo` is the extension for UI sources, named after the project; the shorter `.himo` and the earlier working name `.kui` are not used. The extension of compiled artifacts is still open. A typical application:

```text
MyApplication/
  src/main.cpp
  src/settings.cpp
  ui/main.kumihimo
  ui/settings.kumihimo
  ui/components/settings_row.kumihimo
  ui/components/settings_row.style.kumihimo
  shaders/aurora.slang
  CMakeLists.txt
```

A component starts as one file. Splitting its styles into a file beside it, or its logic into C++, is the author's choice as it grows, never a requirement. `.style.kumihimo` is a naming convention for a file of styles and tokens, not another language or a different resolver.

## Shared pipeline

```text
C++ authoring API ────────────┐
.kumihimo → parser / compiler ├─→ common component / document IR
Path-finder / JSON ───────────┘               │
                                  reactive runtime / commands
                                              │
                                  style / layout / semantics
                                              │
                                      paint / draw list
                                              │
                                   CPU / Vulkan / later WebGPU
```

- Reuse the existing document, [component description](../architecture/ui-model.md#implemented-component-description-and-lowering), [style](../architecture/styling.md) and [reactive kernel](../architecture/reactive-runtime.md) representations first; extend only the shared contracts they lack.
- Keep source AST, typed component IR and runtime document separate. Bindings and component definitions that JSON v1 cannot express get their own IR rather than being forced into the existing schema.
- The IR carries types, stable identity, dependencies and source locations.
- `.kumihimo` sources, the [C++ facade](cpp-authoring.md) and visual editing share one normalized UI and command model.
- The host owns application state, devices, frame scheduling and external command execution, as the [architecture](../architecture/overview.md#ecosystem-ownership) states.

## Base syntax

The implemented slice fixes the base form, and extensions keep it: an element is `Kind { ... }` holding `property: value` lines and child elements, with no required semicolons or commas between properties. Element and component kinds are PascalCase; properties, states and commands are snake_case. A quoted string is a literal and a bare name is a reference.

```text
view Settings {
    Column {
        id: settings
        padding: 24
        gap: 12
        background: #18181C

        Text { text: summary }

        Checkbox {
            id: feature
            label: "Enable feature"
            checked: bind(enabled)
        }

        Button {
            label: "Apply"
            on activate: apply
        }
    }
}
```

- `summary` is a read reference, `bind(enabled)` a writable typed binding, and `on activate: apply` a reference to a registered command; none runs code. A view-local command name such as `apply` is bound by the host to a command whose ID follows the [command rules](../architecture/commands.md).
- One-line elements are allowed. A shorthand such as `Text("Hello")` is not introduced for now.
- A unitless number takes the property's type: a length is in logical points. `auto`, `ms` and other units join once their type and the layout or animation contract exist.
- Each property defines how many values it takes and what they mean, such as `padding: 8 16`. The grammar settles the boundary between a value, a line end, a block end and the next property, and an ambiguous input is diagnosed rather than guessed.
- Colors keep `#RRGGBB[AA]`, `rgb()` and `rgba()`; ranges and color space follow the shared type contract. Call arguments get their own separator rules.

## Priorities

Each unit is one or more independent pull requests, chosen by the reference application that needs it, and the table is not a release order. S+ is foundation, S a main capability, A practical improvement and B a candidate taken on demand.

| ID | Priority | Unit | Depends on |
| --- | --- | --- | --- |
| KUI-01 | S+ | [Widget schema and registry](#widget-schema-and-registry) | Shared authoring contract |
| KUI-02 | S+ | [Typed view interface](#typed-view-interface) | Existing states and commands, types |
| KUI-03 | S+ | [Writable props and scoped identity](#components-props-and-slots) | KUI-02, shared identity |
| KUI-04 | S | [Typed command arguments and structured types](#types-and-typed-commands) | KUI-02 |
| KUI-05 | S | [Named styles, theme tokens and parts](#styles-themes-and-parts), then [style modules and scopes](#style-modules-and-scopes) | Shared cascade, widget presentation |
| KUI-06 | S | [Resource and Slang imports](#slang-and-resources) | Host resolver, shader reflection |
| KUI-07 | S | [Declarative transitions and animation](#motion) | Shared motion and clock contract |
| KUI-08 | S | [CLI and language server](#cli) | KUI-01, compiler diagnostics |
| KUI-09 | A | [Import aliases and exports](#imports-and-name-resolution) | Name resolution |
| KUI-10 | A | [Shared watcher and transactional reload](#reload-and-incremental-evaluation) | Existing reload contract |
| KUI-11 | A | [Source maps, CST and structured patches](#path-finder-and-agents) | Compiler, reload |
| KUI-12 | A | [Reactive dependencies and incremental evaluation](#reload-and-incremental-evaluation) | Shared reactive runtime, measurement |
| KUI-13 | A | [Typed code generation and ahead-of-time compilation](#runtime-loading-ahead-of-time-compilation-and-code-generation) | Typed IR, KUI-02 |
| KUI-14 | A | [WASM and TypeScript connection](#web-and-other-frontends) | Host boundary, Web host |
| KUI-15 | B | Localization, responsive variants and module distribution | A concrete consumer |

### Reference phases

Consumers drive the order. Each slice first checks the implemented grammar, tests and documentation it touches and keeps them in step.

| Phase | Consumer | Slice | Exit criteria |
| --- | --- | --- | --- |
| 2 | Inspector | Writable props, scoped IDs, typed commands, structured types | Keyed collection editing with focus, undo and rejection |
| 3 | Settings and a HUD | Named styles, themes, parts, resource and Slang imports | One behavior in two presentations; shader bindings |
| 4 | Slang HUD | Transitions, then motion in steps | Host clock and Replay parity |
| 5 | Inspector and Path-finder | Language server, shared watcher, source maps, patches | Edit, acceptance and observation as one operation |
| 6 | Large views | Dependency tracking, ahead-of-time compilation, code generation | Full-evaluation parity; p50/p95 measurements |
| 7 | Web Settings and HUD | WASM, TypeScript, WebGPU | Host parity on the shared subset |

Phases are not a fixed sequence. CLI and language server groundwork, source spans, the reload contract and an independent [WASM spike](../roadmap/backlog.md#web-wasm-and-world-space-ui) can start early and in parallel.

## Proposed extensions

The candidates below extend the base syntax in the order the common IR supports them; each is validated by a reference application before it is fixed.

### Widget schema and registry

A widget's name, typed properties, defaults, required properties, which properties bind, event and command types, child and slot constraints, named parts and semantic metadata come from one shared description. The schema carries metadata and connects validation and lowering; C++ keeps its compile-time type safety, and nothing is reduced to strings for its sake. Registering or generating descriptors from the code that already owns each widget is compared with other options, and the one with the least duplication wins. Dynamic registration and a plugin ABI are separate questions.

```text
Widget owner / typed descriptor
    ├─ C++ authoring adapter
    ├─ .kumihimo resolver / lowering
    ├─ language server / CLI schema export
    └─ Inspector / Path-finder / agent metadata
```

Descriptors for every built-in kind, which the loader validates and lowers through, with LinePlot reading host data and the compound [ColorPicker](../guides/color-picker.md#write-it-in-a-view) composing its trigger and panel with C++ parity, are [implemented](../architecture/ui-model.md#implemented-kumihimo-views). Proposed: descriptors registered by the code that owns each widget rather than one table, then TreeView, DataGrid, GradientEditor and others, and Inspector, Path-finder and agent metadata read from the same descriptors. Done when a tool reads kinds, properties and types without a table of its own.

### Typed view interface

```text
view Settings {
    input title: string
    binding volume: number
    command apply

    Column {
        Text { text: title }
        Slider {
            value: bind(volume)
            min: 0
            max: 100
        }
        Button {
            label: "Apply"
            on activate: apply
        }
    }
}
```

A view that declares the read inputs, writable bindings, commands and command families it needs, checked before anything is composed, is [implemented](../architecture/ui-model.md#implemented-kumihimo-views); a view that declares nothing still resolves its names implicitly. Proposed: when, if ever, an interface becomes required, and interfaces for imported components; a command declared with parameters, `command settings.select(id: string)`, can stand in for a command family, as in the Settings starter.

### Components, props and slots

```text
component SettingsRow {
    prop label: string

    Row {
        gap: 12
        Text { text: label }
        Slot {}
    }
}
```

```text
SettingsRow {
    label: "Volume"
    Slider {
        value: bind(volume)
        min: 0
        max: 100
    }
}
```

Built-in elements and user components share one invocation shape. Prop types, whether a prop is required and its default, the count and type of children, and slot scope are checked. Components with `string`, `bool` and `number` props, defaults, command props, binding props, one default `Slot` and named slots are [implemented](../architecture/ui-model.md#implemented-kumihimo-views).

```text
component VolumeControl {
    prop label: string
    prop value: binding<number>
    Row {
        Text { text: label }
        Slider { value: bind(value) }
    }
}
```

Binding props, such as `value` above, which the Settings starter's `Level` uses, are [implemented](../architecture/ui-model.md#implemented-kumihimo-views): they keep the caller's state handle and its validation path and create no synchronizing state of their own; binding props, read values and command props have distinct types, and no implicit two-way binding crosses a component. Proposed: slot content resolves names in the caller's scope, and slot props that pass values back to it state their direction and type.

`id` names an author's target for observation and operation, and `key` the continuing identity within a repetition. IDs a component's body writes, qualified as `<owner>/<id>` by each enclosing invocation's ID or key, are [implemented](../architecture/ui-model.md#implemented-kumihimo-views) as ordinary author IDs, so semantics, inspection and Replay take them unchanged and state never moves by index. Component-local state is limited to transient UI state, with defined creation, disposal, recreation, reload compatibility and resource release; application state stays with the host. Done when several instances of one component never collide in IDs, state or commands, and reordering keeps focus and selection.

### Types and typed commands

The existing type representation and normalization rules come first. Integer and floating-point numbers, color spaces, units, ranges, finiteness and conversions are defined before type names are fixed.

- First: `string`, `bool`, numbers, `color`, `length`, `duration`, enums and vectors.
- Then: `record`, `list<T>`, `optional<T>`, `binding<T>` and `command<T>`.
- Resources: typed handles to textures, fonts and shaders; gradients and curves follow the shared value types.

```text
command remove_item(id: string)

for item in items {
    Button {
        key: item.id
        label: item.name
        on activate: remove_item(item.id)
    }
}
```

Requests with named arguments, `on activate: app.remove(id: item.id)`, checked against the host command's parameters and the interface's `command app.remove(id: string)`, and command props given them, are [implemented](../architecture/ui-model.md#implemented-kumihimo-views); the positional form above is not. `record` declarations, `list<Record>` inputs and record, `list<T>` and `optional<T>` command parameters, given a `for` item or a list the view reaches, are [implemented](../architecture/ui-model.md#implemented-kumihimo-views); `image` and `font` inputs, and `image` and `font` command parameters passed as the resource's identity, are implemented too; record and list literals and records in props are proposed. A typed command refers to a registered command with typed arguments, never to an arbitrary function. Argument serialization, eligibility, rejection of stale keys, undo/redo, semantic actions and Replay share the path the C++ [typed command arguments](../roadmap/backlog.md#api-facade-follow-ups) use. Done when a rejected binding keeps its earlier value, a rejected command has no side effects, an accepted one runs once, and Inspector collection operations use no shadow state and replay correctly.

### Imports and name resolution

```text
import "./components/settings_row.kumihimo"
import shader "./shaders/aurora.slang" as Aurora
```

Importing a file's components by a path relative to the importing file, resolved within one root through a host's sources, with cycles, colliding names, paths outside the root and missing files rejected, and import lists with aliases and `export component`, which the Settings starter uses for its two `Field` components, are [implemented](../architecture/ui-model.md#implemented-kumihimo-views). Proposed: namespaced imports, such as `Kit.Field`, if a consumer needs them, and [explicit sharing of styles](#style-modules-and-scopes); a style and a token name what the whole view shares today. Shader and resource imports are [below](#slang-and-resources).

### Conditionals, repetition and identity

```text
Column {
    if show_advanced {
        AdvancedSettings {}
    }
    for item in items {
        ItemRow {
            key: item.id
            label: item.name
        }
    }
}
```

`if`/`else if`/`else`, `for` over a list of distinct strings or of records whose fields `item.field` reads, `key` on the elements a `for` repeats, and expressions joining strings with `+`, comparing with `==` and `!=` and negating with `!` are [implemented](../architecture/ui-model.md#implemented-kumihimo-views); the runtime composes a view again for each replacement rather than tracking each condition's dependencies. IDs qualified by a repeated invocation's key are implemented; lists typed by a `record` are implemented, and lists inside records are proposed. Pure, bounded expressions are admitted step by step; arbitrary functions, I/O, unbounded loops and implicit reads of time or randomness are excluded. Conditions and collections join the reactive graph as dependencies once [incremental evaluation](#reload-and-incremental-evaluation) needs them.

The existing author ID uniqueness contract stays: repeated IDs are not allowed, and qualified IDs are ordinary author IDs under it, so the common IR, inspection and replay contracts are unchanged. Repeated keys are rejected, and reordering is checked not to move state by index.

### Styles, themes and parts

```text
style PrimaryButton {
    background: #4466FF
    padding: 8 16
    hover { background: #5577FF }
    active { background: #3355DD }
}

style GameSlider {
    part track { height: 6 }
    part fill { background: #44CCFF }
    part thumb { width: 24 }
}

view Toolbar {
    Button {
        style: PrimaryButton
        label: "Apply"
        on activate: apply
    }
}
```

Named styles with `hover`, `active`, `focus`, `disabled` and `selected` blocks, `style:` on an element, and `part` blocks for the parts of Checkbox, Switch, Accordion, Dropdown, ComboBox and Slider are [implemented](../architecture/ui-model.md#implemented-kumihimo-views): each lowers into class rules after the host's sheet. Typed theme tokens (`token accent: color = #4466FF`, read as `token(accent)`) of colors, numbers, edges, sizes, fonts and gradients are implemented too, as theme bindings with the token's default as their fallback. Widget variants are implemented too: `variant danger { }` blocks in a style, chosen with `variant: danger` on an element, lower to rules for the class `<style>.<variant>` after the style's own. The parts of other widgets with their states lower into the existing [style cascade](../architecture/styling.md#selectors-and-cascade) the same way; the language adds no cascade of its own and no CSS compatibility. The precedence of inline declarations, classes, named styles and pseudo-states, token types, reference cycles, theme switching and conflicting states are defined in the shared contract. Parts are designed with the C++ [behavior and presentation split](../roadmap/backlog.md#p1--custom-widgets-and-extensibility) and expose no internal node names or private structure. Done when Settings and a HUD use the same Slider behavior with different presentation and equal input results, semantic actions and rejections; a theme change passes the ordinary change path; and undefined tokens and type errors are diagnosed. An element's text font is already a [host-registered name](../architecture/ui-model.md#implemented-kumihimo-views) (`font: mono`), which [font roles](fonts.md#font-roles-and-themes) can later supply.

### Style modules and scopes

```text
// settings_row.style.kumihimo
token row_gap: number = 12

style RowSpacing {
    gap: token(row_gap)
    padding: 8 16
}
```

```text
// settings_row.kumihimo
import "settings_row.style.kumihimo"

component SettingsRow {
    prop label: string

    Row {
        style: RowSpacing
        Text { text: label }
        Slot {}
    }
}
```

A view can already import such a file, but the file cannot be loaded or checked by itself, and its names are shared by the whole view. Proposed:

- **One resolver.** Views, components, styles and themes load through the same imports, with the same relative paths, root limit, cycle and repeated-name checks and located diagnostics. The order files load in never changes what a source means.
- **Without a view.** A style module loads by itself into rules and token defaults, so a C++ UI gives its elements the same styles as a `.kumihimo` view, and `kumihimo_view check` checks it.
- **Scopes.** A style belongs to its file and is shared only explicitly, under the [style scope contract](../architecture/styling.md#proposed-style-scopes). How a file marks a style as shared follows `export component` and is open, as is whether a style kept beside its component is shared by default with the file importing it, as above.
- **Themes.** A theme file gives tokens values for one appearance, and switching replaces values, not rules.

The existing `style <Name>`, `style:` and `import` forms carry this; no CSS-like `.class { }` selectors are added. Selected slices and their exit criteria are in [current](../roadmap/current.md#component-and-style-foundation), themes in the [backlog](../roadmap/backlog.md#tokens-and-widget-looks).

### Slang and resources

```text
import shader "./shaders/aurora.slang" as Aurora

view MainMenu {
    Box {
        background: Aurora {
            intensity: intensity
            speed: 0.4
        }
    }
}
```

Procedural fills, custom shapes, their parameter animation and texture parameters are [implemented](../architecture/ui-model.md#implemented-kumihimo-views): `import shader` resolved by the host's resolver, and a procedural fill on an element's `background` whose number, point and color parameters read host values, with its time, rate, opacity and fallback, also given by a named style with written-out values, checked against the reflected declaration at every composition, and a custom shape on `shape`, with its stroke and glow, which a fill paints inside, host-time parameter animation in either, texture parameters sampling images `import image` names, gradients as a background or a fill's fallback, and fonts `import font` names. The [Win32 Vulkan menu](../architecture/rendering.md#implemented-menu-view-reload) is the reference Slang HUD: its [view](../../examples/vulkan-menu/menu.kumihimo) animates an aurora backdrop, a blob badge and a mosaic emblem that samples an imported image, and with `--hot-reload` it reloads both the view and its shaders, checking the view against each reloaded manifest at its location. A shader import goes through the host's resolver. Reflection or a manifest supplies parameter names, types, defaults, ranges, resource bindings and backend capabilities, and the source is checked against them. Shader parameters are read references: a shader never writes application state. A shader instance shares the element block shape but is a value, kept distinct from child elements in the AST. Layer effects follow. GPU-drawn shape and CPU hit testing are separate contracts.

Images, fonts and icons use the same resource identity, dependency graph, root limits and generation and lifetime management. Core reads no file, GPU in-flight resource retirement is kept, and reloading an incompatible shader keeps the earlier accepted paint. One shared paint contract is compiled to SPIR-V, WGSL and later MSL; target differences such as precision, resource binding and available instructions are handled through capabilities and diagnostics, and the same Slang source is not promised to run on every target unconditionally. Done when a Slang HUD composed in `.kumihimo` shows host value changes and shader reloads; unknown parameters, type errors and unavailable capabilities are rejected at their location; and a shader without a CPU path is an explicit, diagnosed limit rather than a requirement of CPU pixel identity.

### Motion

```text
style HoverButton {
    hover { scale: 1.05 }
    transition {
        scale: 150ms ease_out
    }
}

animation Pulse {
    duration: 1200ms
    repeat: infinite
    keyframe 0% { opacity: 1.0 }
    keyframe 50% { opacity: 0.6 }
    keyframe 100% { opacity: 1.0 }
}
```

The existing property transitions are exposed first, and a style's `transition { background: 150ms ease_out  opacity: 300ms }` block is [implemented](../architecture/ui-model.md#implemented-kumihimo-views) with per-field timing; geometry, enter and exit, keyframes, shader parameter animation, sequence and parallel composition and springs follow as the shared [animation](animation.md) runtime implements and verifies them. The host clock, easing, interpolation per type, start and stop, retargeting, competing animations, disposal, reduced motion and agreement with input and semantic geometry are shared. Infinite repetition is a bounded evaluation per frame, not a loop in the language. Done when the same input, time, settings and resources reproduce the same observations; continuing or restarting across reload and mid-animation state changes follows stated rules; and an unsupported interpolation is rejected rather than silently ignored.

## Compiler and tooling

```text
UTF-8 source → lexer → parser / CST → AST
             → name and type resolution → dependency validation
             → typed component IR → common UI model → runtime
```

- Diagnostics carry a source span, a diagnostic code, the expected type, related locations and suggested fixes, through the existing [source diagnostic boundary](../architecture/inspection.md#implemented-source-diagnostic-boundary). Unknown syntax and properties are never ignored silently.
- Source ranges are a file identity and UTF-8 byte offsets; conversion to editor lines and columns or UTF-16 positions is explicit.
- File size, depth, import count, expansion count and expression evaluation are bounded. Fuzz and negative tests show that untrusted sources are rejected safely.
- Each extension keeps the [formatter](../architecture/ui-model.md#implemented-kumihimo-views) idempotent and its output parsing to the same source.
- Grammar, IR and cache carry separate versions, and unknown constructs are diagnosed. Compatibility promises wait for usage evidence.

### CLI

`kumihimo_view format`, `check` and `schema`, with CI exit statuses, JSON diagnostics, a root option and shader instances checked against the build's parameter manifests, are [implemented](../architecture/ui-model.md#implemented-kumihimo-views). Proposed: a schema of a project's own components (props, slots, commands, parts, description and dependencies) beside the built-in kinds, `inspect` and `compile` commands, checking record fields and host data types once [structured types](#types-and-typed-commands) declare them, and a single `kumihimo` command name if more tools join. Preview, snapshots, comparison and code generation connect to the existing host, [inspection](../architecture/inspection.md) and [Replay](../architecture/replay.md) tools rather than reimplementing them.

### Language server

| Stage | Features |
| --- | --- |
| First | Diagnostics, widget, property and type completion, hover, formatting; highlighting stays in the editor |
| Next | Definition, references, rename, import completion, shader parameter completion |
| Later | Code actions, semantic tokens, color preview, component and live preview |

The language server uses the compiler's resolver and implements no second type checker. It converts UTF-8 byte offsets to the negotiated LSP position encoding explicitly, and handles document revisions, cancellation and suppression of stale diagnostics. Done when CI and an editor validate the same view and locate its errors alike.

## Reload and incremental evaluation

- A reusable file watcher is a host adapter that hosts other than the Settings starter use. It gathers saves of several files and reevaluates the dependency graph.
- Reload separates building, validating, preparing resources and publishing a candidate atomically, states whether state, focus, scroll and identity migrate, and keeps the earlier revision on failure, under the [live reload](live-reload.md) proposal.
- A replayed reload names source or IR revisions and resource identities, and never depends implicitly on a file's current content.
- Reactive dependency tracking joins `if`, `for`, pure expressions, bindings and styles to the shared graph of the [incremental evaluation](incremental-evaluation.md) proposal; full evaluation stays the reference.
- Partial updates of schemas or values never mix accepted generations. Invalidation of layout, semantics and paint stays with the shared runtime.

Done when the Inspector or a HUD reloads through the shared adapter; saves, rejections and retries across several files reproduce; and incremental evaluation shows equivalence with full evaluation and a measured gain.

## Runtime loading, ahead-of-time compilation and code generation

```text
Development: source → compiler → typed IR → runtime
Production:  source → build-time compiler → validated artifact → runtime
```

Development loads sources at runtime; products may ship prevalidated IR or generated code, chosen by comparison. Both use the same runtime contract and aim for the same semantic, layout and paint results from the same inputs. Ahead-of-time artifacts carry grammar, IR and artifact versions, dependencies, compatibility, validation and diagnostics for corrupt input; existing representations are reused first, and a binary ABI is not stabilized early. Caches and prevalidated data are validated again when they cross a trust boundary.

The typed view interface generates the C++ state and command connections, and later TypeScript ones from the same contract; generated code is never edited by hand. Product builds can leave out file watching, development connections and the runtime parser and compiler, ship prevalidated IR and shader artifacts, and keep the core-only build, as dependencies and measurements decide. Whether development-time shader compilation runs the build tool, as the [menu's shader hot reload](../architecture/rendering.md#implemented-shader-hot-reload) does, or links a compiler is a [dependency choice](../reference/dependencies.md) to record when adopted. Done when the same view loaded from source and from an ahead-of-time artifact compares equal.

## Path-finder and agents

Path-finder edits `.kumihimo` through its AST/IR and previews with the same runtime; it builds no separate layout or paint model.

```text
Source / CST → AST → typed IR → runtime UI
      ↑                            ↓
 revisioned patch ← Inspector / Path-finder / agent
```

- Source maps connect runtime nodes and properties to their origin and source location, including generated nodes and the reach of a shared style.
- A concrete syntax tree or structured patches keep comments and untouched ranges; regenerating a whole file is never the only way to edit.
- Edits come from the hierarchy, Inspector, theme, shader parameters and an animation timeline, with undo/redo, diagnostics, [semantic diff](../architecture/inspection.md) and capture.
- A patch names the revision it applies to, and its candidate is prepared, then accepted or rejected, under the [reload protocol](live-reload.md#development-connection), which returns the result to a running host.
- Agents use the same editing and verification contract and judge results by structure, semantics, command eligibility and snapshots, not by pixels alone.

Arbitrary C++ sources are not edited two-way by Path-finder in the initial scope. Done when one property in a file is changed from the GUI or an agent and reloads with its comments kept, a conflicting stale patch is rejected, and diagnostics and source maps point to real file locations.

## Web and other frontends

The language does not depend on C++ pointers or type representations. The [Web host](web-host.md) runs the same sources and IR in a WASM core with a WebGPU backend and a TypeScript host facade, without conversion to HTML/CSS; the facade binds names as the C++ runtime does, and resources, IME, clipboard, accessibility, DPI and time join through host adapters. Slang target differences are capabilities and diagnostics. Done when semantics, logical geometry and commands agree between native and Web hosts on their shared subset; pixel identity across GPUs is not promised.

## Verification

Start from the existing [Settings](../integrations/settings-app.md) and [first app](../guides/first-app.md), built both in C++ and in `.kumihimo`, then extend to the [Hierarchy / Inspector](../guides/inspector-hierarchy.md) and a Slang-painted HUD. Owner tests combine with the application's operation scenarios.

| Area | Checks |
| --- | --- |
| Grammar and formatter | Valid and invalid input, ambiguous syntax, formatter idempotence, reparse equivalence |
| Schema and types | Unknown names, type errors, required values, binding direction, ranges, defaults |
| Imports and resources | Cycles, paths outside the root, missing files, capabilities, earlier revisions, lifetime |
| Components | Repeated keys, ID collisions, slot scope, reordering, disposal and recreation |
| C++ parity | Equal geometry, style, semantics, commands and supported paint for the same input, time and settings |
| Reload | Acceptance, rejection and retry; state, focus and scroll migration; shader retirement |
| Replay | Command arguments, clock, revisions, deterministic observations, acceptance and rejection |
| Tooling | UTF-8 and UTF-16 positions, rename, stale diagnostics, kept comments, conflicting patches |
| Safety | Limits on size, depth, imports, expansion and evaluation; fuzz and negative tests |
| Performance | Load, edit-to-acceptance and steady-frame p50/p95, allocations, reevaluation counts |

A rejected value runs no side effects and an accepted one runs them once. Load and edit-to-acceptance time join the existing benchmarks with recorded conditions, and steady frames do no source parsing or unnecessary file I/O. Performance targets are set after current baselines are measured, and no speed-up or parity with C++ is promised before measurement. The [support matrix](../reference/support-matrix.md) records how far GPU and physical input checks reach. Owner checks join the [testing guide](../guides/testing.md) as the contracts are implemented; reload, Web and shader checks are owned by [live reload](live-reload.md#verification) and the [Web host](web-host.md#verification).

## Promotion criteria

Promote the language in the slice a reference operation needs, by the [priorities](#priorities) above. The first app's and the Settings starter's views, with the grammar, diagnostics, formatter, component imports, records and keys in repetition, named slots, command props and an explicit reload of a mounted view, are implemented, and the Settings starter's host reloads its view when a file of it is saved. The [backlog](../roadmap/backlog.md#kumihimo-language-candidates) keeps what follows. Each slice defines its grammar subset, IR, diagnostics and owner tests before it moves to an architecture page.

## Open questions and non-goals

Open: how the widget schema is expressed (static descriptions, generation, registration or a combination), type names and numeric conversions, when the typed view interface becomes required, ID qualification, style precedence, the exact shader import syntax, the ahead-of-time format, the shape and ABI of generated bindings, Web capabilities and how component-local state changes are expressed. The smallest slice of each consumer and its tests decide them.

Not goals: a JavaScript VM or general-purpose scripting language, file I/O of its own, implicit time or randomness, HTML/CSS compatibility, a package manager of its own, an execution model that bypasses the runtime, a Web-only runtime, every platform at once, hot-patching C++ binaries, pixel identity on every GPU and unmeasured performance guarantees.
