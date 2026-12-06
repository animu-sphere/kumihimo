# `.kumihimo` source language

> Partly implemented: the first slice, a `view` of Column, Row, Text, Button and Checkbox with style properties, bindings and commands whose names the host binds or a runtime resolves to its own, and that presents what the first app's C++ composition presents, is [Implemented `.kumihimo` views](../architecture/ui-model.md#implemented-kumihimo-views). The rest of this page is proposed; its syntax and names are illustrative, not a grammar or API contract. Unscheduled work is in the [backlog](../roadmap/backlog.md#unscheduled--authoring-and-tooling), active scope in [current work](../roadmap/current.md).

## Goal

Let application developers write, edit and verify UI without hand-building documents: a typed [C++ authoring API](cpp-authoring.md), human-readable `.kumihimo` sources for UI structure, styles, value references and animation, and `.slang` sources for custom paint, procedural fills and SDF shapes, all editable while the application runs through [transactional live reload](live-reload.md). Path-finder, agents, tests and native applications use the same UI model, and nothing here may block later Web/Wasm hosts or other language frontends.

The overriding rule is that the way UI is written never changes how it runs. Every source lowers into the [common representation](../architecture/ui-model.md#common-representation) and keeps the existing contracts for determinism, host ownership, semantics, commands, replay and snapshot publication.

## Authoring responsibilities

| Area | Owns |
| --- | --- |
| C++ | Application state, external work, command execution, dynamic UI, custom widgets, host integration |
| `.kumihimo` | Human-readable declarative UI: components, styles, value references, animation |
| `.slang` | GPU paint logic: SDF shapes, procedural fills, shader parameters |
| JSON / common IR | Structured exchange, validation and serialization; [JSON v1](../../formats/kumihimo-ui/README.md) stays the serialized document contract |
| Path-finder | Visual editing, Inspector, preview, source editing, development-time connection |
| Kumihimo runtime | Reactive updates, identity, layout, semantics, input, paint, publication, replay |

`.kumihimo` is the extension for UI sources, named after the project; the shorter `.himo` and the earlier working name `.kui` are not used. The language's name, grammar and the extension of compiled artifacts are still open. A typical application:

```text
MyApplication/
  src/main.cpp
  src/settings.cpp
  ui/main.kumihimo
  ui/settings.kumihimo
  ui/components/asset_card.kumihimo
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
- Core takes no file-watching, OS SDK, GPU SDK, editor or network dependency.
- `.kumihimo` sources and the [C++ facade](cpp-authoring.md) share one normalized UI and command model.
- The host owns application state, devices, frame scheduling and external command execution, as the [architecture](../architecture/overview.md#ecosystem-ownership) states.

## Initial language scope

- Component definitions with typed props and defaults, children and stable IDs.
- Use of primitives and registered C++ components.
- Typed styles, units, colors, theme tokens and command references.
- Imports with dependency resolution, bounded pure expressions and reactive value references.
- Conditionals, keyed repetition, Slang references and animation definitions, added in the order the common IR supports them.

Arbitrary C++, general-purpose scripting, external I/O, unbounded loops and implicit reads of time or randomness are outside the language. External work is delegated to C++.

Illustrative syntax, written before any grammar exists:

```text
component Settings {
    prop enabled: bool = false
    prop intensity: float = 0.8
    command toggle
    command apply

    Column {
        id: settings
        padding: 24
        gap: 12

        Text {
            text: "Settings"
            fontSize: 24
        }
        Box {
            id: preview
            height: 180
            background: procedural("../shaders/aurora.slang") {
                intensity: intensity
                speed: 0.4
            }
        }
        Checkbox {
            id: enabledToggle
            label: "Enable feature"
            checked: enabled
            on activate: toggle
        }
        Button {
            id: applyButton
            text: "Apply"
            on activate: apply
        }
    }
}
```

References and assignment have defined meanings, and an input widget's change is never an implicit two-way assignment: the host accepts a value through a command and publishes the updated observation, as the [controlled host-state boundary](../architecture/ui-model.md#implemented-controlled-host-state-boundary) requires. String-named bindings are type-checked at load; generated typed C++ bindings can follow.

## Compiler and tooling

```text
UTF-8 source → lexer → parser → AST → name/type resolution
             → dependency resolution → validation → component IR
```

- Diagnostics carry a source span, a diagnostic code, the expected type and related locations, through the existing [source diagnostic boundary](../architecture/inspection.md#implemented-source-diagnostic-boundary).
- Imports resolve from explicit roots by stated rules; cycles and references outside a root are rejected.
- File size, AST depth and expansion count are bounded.
- Grammar and IR carry explicit versions, and unknown constructs are diagnosed. Compatibility promises wait for usage evidence.
- A formatter, syntax highlighting, completion and a language server follow once grammar and type resolution are stable.
- Two-way editing from Path-finder aims to preserve comments, formatting and untouched text, with a lossless concrete syntax tree if needed.

## Runtime loading and ahead-of-time compilation

Development favors loading sources at runtime; products may compile ahead of time, choosing between validated IR and generated C++ by comparison. No path parses source every frame. Both use the same runtime contract and aim for the same semantic, layout and paint results from the same inputs. The ABI and cache format of ahead-of-time artifacts are open.

Product builds can leave out file watching, development connections and the runtime compiler, ship prevalidated IR and shader artifacts, and keep the core-only build. Whether development-time shader compilation runs the build tool, as the [menu's shader hot reload](../architecture/rendering.md#implemented-shader-hot-reload) does, or links a compiler is a [dependency choice](../reference/dependencies.md) to record when adopted.

## Path-finder and agents

Path-finder edits `.kumihimo` through its AST/IR and previews with the same runtime; it builds no separate layout or paint model.

- Edits from the hierarchy, Inspector, theme, shader parameters and an animation timeline.
- Source locations connect source text and rendered targets.
- Structured patches, undo/redo, diagnostics, [semantic diff](../architecture/inspection.md) and capture.
- Revisioned reload requests to a running host return acceptance or rejection with diagnostics, under the [reload protocol](live-reload.md#development-connection).
- Agents use the same editing and verification contract and judge results by the semantic model and command eligibility, not by pixels alone.

Arbitrary C++ sources are not edited two-way by Path-finder in the initial scope.

## Web and other frontends

Native C++ is the first consumer, but the language does not depend on C++ pointers or type representations. A later Wasm runtime with a WebGPU backend uses the same IR under the [Web host](web-host.md) direction, without requiring conversion to HTML/CSS; browser IME, clipboard and accessibility join through host adapters. Web support and shader portability need their own validation.

## Verification

Start from the existing [Settings](../integrations/settings-app.md) and [first app](../guides/first-app.md), built both in C++ and in `.kumihimo`, then extend to the [Hierarchy / Inspector](../guides/inspector-hierarchy.md) and a Slang-painted HUD.

- Parser and compiler: valid input, type errors, unknown properties, duplicate IDs or keys, import cycles, out-of-root references and diagnostic locations.
- Parity: with the same input, time and resources, the C++ and `.kumihimo` versions produce equal semantic, geometry and paint observations.
- Security: escaping an import root and oversized input are rejected.
- Performance: load and compile time join the existing benchmarks with p50/p95 and recorded conditions; steady frames do no source parsing or unnecessary file I/O. No fixed millisecond target or parity with C++ is promised before measurement.

Owner checks join the [testing guide](../guides/testing.md) as the contracts are implemented.

## Promotion criteria

Promote the language in the slice a reference operation needs. The first app's view is the first slice; next the same Settings screen as C++ with equal observations, then live loading of it. Each slice defines its grammar subset, IR, diagnostics and owner tests before it moves to an architecture page.

## Open questions

The language's name, grammar details, compiled-artifact extension, component schema, ahead-of-time format, versioning and the shape of generated C++ bindings are settled through validation. A stable ABI, full Web support and identical results across shader backends are not promised by this direction.
