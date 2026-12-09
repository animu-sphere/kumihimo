# `.kumihimo` source language

> Partly implemented: a `view` and its `component`s, of the Settings starter's widgets with style properties, bindings, commands, `if`, `for` over lists of strings and bounded expressions, with components imported from other files, whose names the host binds or a runtime resolves to its own, and that presents what the first app's and the Settings starter's C++ compositions present, with its grammar and canonical formatter, is [Implemented `.kumihimo` views](../architecture/ui-model.md#implemented-kumihimo-views). The rest of this page is proposed: its extended syntax and names are candidates, not a grammar or API contract. Unscheduled work is in the [backlog](../roadmap/backlog.md#unscheduled--authoring-and-tooling), active scope in [current work](../roadmap/current.md).

## Goal

Let application developers write, edit and verify UI without hand-building documents: human-readable `.kumihimo` sources for UI structure, styles, value references, bindings and animation, `.slang` sources for custom paint, procedural fills and SDF shapes, and C++ or, on the [Web host](web-host.md), TypeScript for application logic, all on the same Kumihimo runtime. Native and Web applications share UI sources, and live reload, inspection, replay, Path-finder and agent editing and verification join one execution model through [transactional live reload](live-reload.md).

## Design principles

- The way UI is written never changes how it runs. C++, `.kumihimo`, visual editing and the Web all lower into the [common representation](../architecture/ui-model.md#common-representation) and use the same runtime, commands and semantic tree, keeping the existing contracts for determinism, host ownership, semantics, commands, replay and snapshot publication.
- Core takes no OS, DOM, GPU SDK, JavaScript VM, file-watching or network dependency.
- The host owns application state, devices, external side effects and frame scheduling; runtime state handles carry the observations and edits the UI presents.
- A UI change passes the ordinary change, validation and acceptance path; a failed candidate never damages the accepted presentation.
- Determinism assumes the same input, time, fonts, resources and settings; pixel identity across GPUs is not promised.
- The language does not become a general-purpose scripting language: syntax is added in small steps as real applications need it.

## Authoring responsibilities

| Area | Owns |
| --- | --- |
| `.kumihimo` | UI structure, styles, value references, bindings and animation declarations |
| `.slang` | Procedural fills, SDF shapes and other GPU visuals |
| C++ / TypeScript | Application logic, commands and external services |
| AST / typed IR | Types, dependencies, identities and source locations |
| JSON / common IR | Structured exchange, validation and serialization; [JSON v1](../../formats/kumihimo-ui/README.md) stays the serialized document contract |
| Kumihimo runtime | Reactive updates, input, layout, semantics, paint, inspection and replay |
| Native / Web host | Window or canvas, time, input, IME, clipboard and devices |
| Backend | Drawing resolved draw lists and the lifetime of GPU resources |
| Path-finder | Visual editing, Inspector, preview, source editing, development-time connection |

`.kumihimo` is the extension for UI sources, named after the project; the shorter `.himo` and the earlier working name `.kui` are not used. The extension of compiled artifacts is still open. A typical application:

```text
MyApplication/
  src/main.cpp
  src/settings.cpp
  ui/main.kumihimo
  ui/settings.kumihimo
  ui/components/settings_row.kumihimo
  shaders/aurora.slang
  CMakeLists.txt
```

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
- `.kumihimo` sources and the [C++ facade](cpp-authoring.md) share one normalized UI and command model.
- The host owns application state, devices, frame scheduling and external command execution, as the [architecture](../architecture/overview.md#ecosystem-ownership) states.

## Base syntax

The implemented first slice fixes the base form, and extensions keep it: an element is `Kind { ... }` holding `property: value` lines and child elements, with no required semicolons or commas between properties. Element and component kinds are PascalCase; properties, states and commands are snake_case. A quoted string is a literal and a bare name is a reference.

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
- A unitless number takes the property's type: a length is in logical points. `%`, `auto`, `ms` and other units join once their type and the layout or animation contract exist.
- Each property defines how many values it takes and what they mean, such as `padding: 8 16`. The grammar settles the boundary between a value, a line end, a block end and the next property, and an ambiguous input is diagnosed rather than guessed.
- Colors keep `#RRGGBB[AA]`, `rgb()` and `rgba()`; ranges and color space follow the shared type contract. Call arguments get their own separator rules.

## Proposed extensions

The candidates below extend the base syntax in the order the common IR supports them; each is validated by a reference application before it is fixed.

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

Built-in elements and user components share one invocation shape. Prop types, whether a prop is required and its default, the count and type of children, and slot scope are checked. Components with `string`, `bool` and `number` props, defaults, command props, one default `Slot` and named slots are [implemented](../architecture/ui-model.md#implemented-kumihimo-views); writable props and slot props that pass values back to the caller are proposed. Writable props, read values and command props have distinct types. Slot content resolves names in the caller's scope, and no implicit two-way binding crosses a component.

### Imports and name resolution

```text
import "./components/settings_row.kumihimo"
import shader "./shaders/aurora.slang" as Aurora
```

Importing a file's components by a path relative to the importing file, resolved within one root through a host's sources, with cycles, colliding names, paths outside the root and missing files rejected, is [implemented](../architecture/ui-model.md#implemented-kumihimo-views). Imports of shaders, aliases, selective imports and export rules are decided from multi-file examples.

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

`if`/`else if`/`else`, `for` over a list of distinct strings or of records whose fields `item.field` reads, `key` on the elements a `for` repeats, and expressions joining strings with `+`, comparing with `==` and `!=` and negating with `!` are [implemented](../architecture/ui-model.md#implemented-kumihimo-views); the runtime composes a view again for each replacement rather than tracking each condition's dependencies. Lists inside records and scoped IDs derived from keys are proposed. Pure, bounded expressions are admitted step by step, starting with name and field references; arbitrary functions, I/O, unbounded loops and implicit reads of time or randomness are excluded. Conditions and collections join the reactive graph as dependencies.

`id` identifies an author's target for observation and operation; `key` is the continuing identity among siblings and within a repetition scope. A runtime target resolves by owner path plus key or ID. The existing author ID uniqueness contract stays: repeated IDs are not allowed, and scoped IDs, if needed, extend the common IR, inspection and replay contracts together. Repeated keys are rejected, and reordering is checked not to move state by index.

### Styles and animation

```text
style PrimaryButton {
    background: #4466FF
    color: #FFFFFF
    padding: 8 16
    hover { background: #5577FF }
    pressed { background: #3355DD }
    transition {
        background: 150ms ease_out
    }
}

view Toolbar {
    Button {
        label: "Apply"
        style: PrimaryButton
        on activate: apply
    }
}
```

Styles lower into the existing [style cascade](../architecture/styling.md#selectors-and-cascade); the language adds no cascade of its own. The precedence of inline declarations, classes, named styles and pseudo-states is defined in the shared contract. A transition states its interpolation per type, interruption, time source and reduced motion, and an unsupported combination is rejected. Declarative animation stays separate from the host clock.

### Slang

```text
import shader "./shaders/aurora.slang" as Aurora

view Preview {
    Column {
        background: Aurora {
            intensity: intensity
            speed: 0.4
        }
        Text { text: "Preview" }
    }
}
```

Shader parameters are read references: a shader never writes application state. Reflection or a manifest supplies parameter types, defaults, ranges and editor metadata, and names, types and resource bindings are checked against it. A shader instance shares the element block shape but is a value, kept distinct from child elements in the AST. One shared paint contract is compiled to SPIR-V, WGSL and later MSL; target differences such as precision, resource binding and available instructions are handled through capabilities and diagnostics, and the same Slang source is not promised to run on every target unconditionally.

## Compiler and tooling

```text
UTF-8 source → lexer → parser / CST → AST
             → name and type resolution → dependency validation
             → typed component IR → common UI model → runtime
```

- Diagnostics carry a source span, a diagnostic code, the expected type, related locations and suggested fixes, through the existing [source diagnostic boundary](../architecture/inspection.md#implemented-source-diagnostic-boundary). Unknown syntax and properties are never ignored silently.
- Source ranges are a file identity and UTF-8 byte offsets; conversion to editor lines and columns or UTF-16 positions is explicit.
- File size, depth, import count, expansion count and expression evaluation are bounded. Fuzz and negative tests show that untrusted sources are rejected safely.
- Each extension keeps the [formatter](../architecture/ui-model.md#implemented-kumihimo-views) idempotent and its output parsing to the same source. Syntax highlighting, completion and a language server use the same schema and resolver.
- Grammar, IR and cache carry separate versions, and unknown constructs are diagnosed. Compatibility promises wait for usage evidence.
- Two-way editing from Path-finder keeps comments and untouched ranges through a concrete syntax tree or structured patches; regenerating a whole file is never the only way to edit.

## Runtime loading and ahead-of-time compilation

Development loads sources at runtime; products may ship prevalidated IR or generated code, chosen by comparison. No path parses source every frame. Both use the same runtime contract and aim for the same semantic, layout and paint results from the same inputs. The ABI and cache format of ahead-of-time artifacts are open.

Product builds can leave out file watching, development connections and the runtime parser and compiler, ship prevalidated IR and shader artifacts, and keep the core-only build. Whether development-time shader compilation runs the build tool, as the [menu's shader hot reload](../architecture/rendering.md#implemented-shader-hot-reload) does, or links a compiler is a [dependency choice](../reference/dependencies.md) to record when adopted.

## Path-finder and agents

Path-finder edits `.kumihimo` through its AST/IR and previews with the same runtime; it builds no separate layout or paint model.

- Edits from the hierarchy, Inspector, theme, shader parameters and an animation timeline.
- Source locations connect source text and rendered targets.
- Structured patches, undo/redo, diagnostics, [semantic diff](../architecture/inspection.md) and capture.
- Revisioned patches go through reload, diagnostics and inspection or snapshot under the [reload protocol](live-reload.md#development-connection), which returns acceptance or rejection to a running host.
- Agents use the same editing and verification contract and judge results by the semantic model and command eligibility, not by pixels alone.

Arbitrary C++ sources are not edited two-way by Path-finder in the initial scope.

## Web and other frontends

The language does not depend on C++ pointers or type representations. The [Web host](web-host.md) runs the same sources and IR in a WASM runtime with a WebGPU backend, without conversion to HTML/CSS; a TypeScript facade binds names as the C++ runtime does, and browser IME, clipboard and accessibility join through host adapters.

## Verification

Start from the existing [Settings](../integrations/settings-app.md) and [first app](../guides/first-app.md), built both in C++ and in `.kumihimo`, then extend to the [Hierarchy / Inspector](../guides/inspector-hierarchy.md) and a Slang-painted HUD.

- Language: valid input, unknown properties, type mismatches, repeated IDs or keys, import cycles, references outside a root, oversized input, diagnostic locations and formatter idempotence.
- Parity: with the same input, time and state, the C++ and `.kumihimo` versions produce equal semantic, geometry, style, paint and command-order observations; a rejected value runs no side effects and an accepted one runs them once.
- Performance: load and edit-to-acceptance time join the existing benchmarks with p50/p95 and recorded conditions; steady frames do no source parsing or unnecessary file I/O. No fixed millisecond target or parity with C++ is promised before measurement.

Owner checks join the [testing guide](../guides/testing.md) as the contracts are implemented; reload, Web and shader checks are owned by [live reload](live-reload.md#verification) and the [Web host](web-host.md#verification).

## Promotion criteria

Promote the language in the slice a reference operation needs. The first app's and the Settings starter's views, with the grammar, diagnostics and formatter, are implemented. Component imports, records and keys in repetition, named slots, command props and an explicit reload of a mounted view are implemented too. The Settings starter's host reloads its view when a file of it is saved. The [backlog](../roadmap/backlog.md#unscheduled--authoring-and-tooling) keeps what follows. Each slice defines its grammar subset, IR, diagnostics and owner tests before it moves to an architecture page.

## Open questions and non-goals

Open: the exact grammar, prop types, slot scope and ID qualification, style composition, shader binding syntax, the IR distribution format and the shape of generated C++ bindings. Small reference applications and measurements decide them.

Not goals: a general-purpose scripting language, HTML/CSS compatibility, a Web-only runtime, every platform at once, hot-patching C++ binaries, pixel identity on every GPU and unmeasured performance guarantees.
