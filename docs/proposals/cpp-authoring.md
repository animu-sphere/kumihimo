# C++ authoring and widget composition

> Partly implemented: the bounded form vocabulary, session state, lowering and [Element modifiers](../architecture/ui-model.md#implemented-c-form-authoring) are Implemented C++ form authoring, and the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) joins commands, interaction styles, sheet and theme replacement and the presentation stages for the [first app](../guides/first-app.md), the [Settings starter](../guides/settings-starter.md) and the Settings fixture's interaction feedback and Appearance switching. Each widget's scope is in the [support matrix](../reference/support-matrix.md#widgets-and-authoring). The remaining surface below is proposed, alongside the [`.himo` source language](himo-language.md) that lowers to the same model. Active scope is in [current work](../roadmap/current.md).

## Proposed public authoring surface

Ordinary application authors construct UI through a small typed C++ surface and a component/widget library. The surface should minimize boilerplate, support ordinary C++ composition and predictable ownership, and lower into the [common representation](../architecture/ui-model.md#common-representation). It must not introduce an execution, reconciliation or styling model of its own.

| Layer | Owns |
| --- | --- |
| Authoring | Text, Button, Column, Row, modifiers, styles |
| Component | Typed props, slots, state, computed values, `If`, `ForEach`, context |
| Runtime / host | Session, command registry, updates, candidate validation, frame retrieval, reload requests |
| Core / backend | Document, layout, semantics, paint, resources, renderer contracts |

Ordinary applications need not touch core's internal graph or mounting records; the low-level API stays for advanced host integration.

Functions with child lists, typed props and modifiers that compose the element again are implemented, with no macros or component base class. Still proposed: a `.command()` modifier taking a typed command handle instead of an action string, binding deduction from a model field, and length units such as `Fill`. Illustrative syntax, not a public API contract:

```cpp
Element SettingsView(const SettingsModel& model) {
    return Column({
        Text("Settings").fontSize(24),
        Checkbox("Enable feature", model.enabled)
            .id("enabled")
            .command(commands::toggle),
        Button("Apply")
            .id("apply")
            .command(commands::apply)
            .width(Fill)
    }).gap(12).padding(24);
}
```

Operations whose order matters, such as transforms and filters, should compose in an explicit order rather than through last-value modifiers. Each value documents its unit, type, range and ownership.

The minimum conceptual coverage is primitive nodes, ordered children, typed props and defaults, state and computed values, event/command bindings, conditional and repeated UI, reusable components, style attachment and stable identity where required. Exact names, fluent syntax, builder representation and binding deduction are open decisions to test against the [Settings consumer](../integrations/settings-app.md).

## Proposed state and component authoring

A small public mental model such as `state()`, `computed()` and `bind()` should wrap ordinary [sources, calculations and settled reads](../architecture/reactive-runtime.md). State ownership, equality, batch/publication timing and stale-owner rejection follow that contract. Application data, external execution and edit history remain host-owned.

`If`, `ForEach` and, if needed, `Match` connect to reactive structural change on top of the existing session, state, computed and value types. Lists require explicit stable keys and diagnose duplicates. Ordinary C++ `if` and `for` build a structure once and stay distinct from these reactive declarations. Component context, slots and local state arrive with the use that needs them and never own host state implicitly.

Component authors should define typed props/defaults, children or named slots where needed, local and derived state, commands/events, style and optional async observations through composition. Stable identity, testability and source/inspection visibility are requirements. Graph node classes, owner registration, explicit binding objects, mounting records, cleanup wiring, effect tables and async detachment plumbing belong behind the normal authoring path; lower-level APIs can expose deliberate advanced control.

Conveniences must retain weak lifetime checks and once-only cleanup rather than concealing unsafe captures; closure lifetime, weak handles, owner disposal and the UI-thread rule follow the existing contracts. Conditional removal, keyed reorder and incompatible replacement use the [UI model's identity rules](../architecture/ui-model.md#state-and-reconciliation). The facade does not grant arbitrary callback execution during traversal or bypass host-controlled publication.

## Proposed widgets and styles

Widgets normally compose ordinary runtime primitives and components. Promote a capability into core only when several widgets need the same low-level behavior and ordinary composition cannot express it correctly. A public widget name does not imply a new stored node kind. Candidate inventories and scheduling belong in [backlog](../roadmap/backlog.md).

Style objects/classes, theme variables and interaction styles lower into the [shared style model](../architecture/styling.md). Convenient typography, spacing, borders, backgrounds, dimensions and alignment must preserve its validation, cascade and affected-stage rules. A public pressed style maps to the existing active interaction concept; a second widget-specific style resolver is excluded. CSS syntax or compatibility is not required.

Animation uses the existing explicit clock, never implicit system time. A material/fill API lets authors set a Slang shader's [named parameters](../architecture/rendering.md#implemented-shader-parameter-reflection) and editor metadata directly; generated typed shader-parameter code waits until the reflection contract is stable.

## Proposed runtime facade

The [implemented facade](../architecture/ui-model.md#implemented-c-runtime-facade) prepares, accepts and observes presentations, runs commands from focus, pointer, semantic and node-free requests, edits the focused text field from key and text input, captures Slider, SplitPane and Scrollbar drags, lets a command focus a control in its replacement, restyles for hover, press, focus and disabled state and replaces the sheet and theme with a change. Still proposed, each when an application operation needs it: loading `.himo` or JSON document views and binding their names to state and commands, IME routing, frame time for paint, replay recording and reload requests. Illustrative syntax:

```cpp
ui::Runtime runtime({.text = textService, .resources = resources});
auto view = runtime.load("ui/main.himo");
view.bind("enabled", model.enabled);
view.command("toggle", commands::toggle);
runtime.mount(view);

while (host.running()) {
    runtime.update({.events = host.events(),
                    .viewport = host.viewport(),
                    .time = host.frameTime()});
    renderer.submit(runtime.frame());
}
```

The facade creates no window or GPU device on its own. Commands run at the host boundary after dispatch, never as external callbacks during a core traversal, and accepting a UI candidate is a separate transaction from the command's external side effects.

## Verification

Verify application authoring without manual graph/mounting records, typed prop/default rejection, reusable children, command eligibility, coherent derived state, keyed reorder/removal/re-add with correct identity and once-only owner cleanup. Compare accepted semantic, geometry and paint observations with the ordinary full-tree path and with the same screen written in [`.himo`](himo-language.md#verification). Preserve source-located diagnostics and reject invalid candidates before publication under the [testing strategy](../guides/testing.md).

## Promotion criteria

Promote only the facade or widget behavior needed by a named reference-application operation, with its ownership, lowering, input and observable acceptance defined first. The first app, the Settings starter and the Settings fixture's interaction feedback and Appearance switching run through the facade; the Settings fixture's replayed variants keep their lower-level hosts until the facade exposes what replay needs. The next operation is running the [Win32 Vulkan menu](../architecture/rendering.md#implemented-win32-vulkan-example-host) through it: frame time for its animated paint and sheet replacement for its shader reload first, then loading its JSON document and reloading it with focus, presses and scroll kept by author ID. Stop when that operation and the affected existing contracts pass. Syntax stabilization, new lifecycle abstractions, language bindings and generalized widget frameworks need separate consumer evidence.
