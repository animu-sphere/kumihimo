# C++ authoring and widget composition

> Partly implemented: the bounded form vocabulary, session state, lowering, [Element modifiers](../architecture/ui-model.md#implemented-c-form-authoring) and `bind()` for the states a Checkbox, Switch, text field, integer or decimal Slider, SplitPane, Tabs, RadioGroup, Dropdown or ComboBox presents are Implemented C++ form authoring, command handles for Buttons and scrollbars and state rules that validate a bound value and act on it once accepted are part of the runtime facade, and the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) joins commands, interaction styles, sheet and theme replacement, host time, loaded JSON documents and the presentation stages for the [first app](../guides/first-app.md), the [Settings starter](../guides/settings-starter.md), every Settings fixture scenario and the [Win32 Vulkan menu](../architecture/rendering.md#implemented-win32-vulkan-example-host). Each widget's scope is in the [support matrix](../reference/support-matrix.md#widgets-and-authoring). The remaining surface below is proposed, alongside the [`.kumihimo` source language](kumihimo-language.md) that lowers to the same model. Active scope is in [current work](../roadmap/current.md).

## Direction

Ordinary UI should be buildable from few concepts and natural C++ while keeping Kumihimo's rendering, semantic runtime and command/change capabilities. The facade is a thin high-level API connected to the existing canonical paths; it replaces none of them.

- **Simple by default, explicit when needed.** Ordinary UI stays short; advanced control remains expressible.
- Compose with C++ functions, values and types. A DSL or macros are never required.
- One recommended form per meaning. Internal props and public modifiers share one normalization path.
- Brevity never costs coherence between state, commands, semantic identity and presentation.
- The host keeps ownership of windows, GPU devices, the event loop and application state.
- Low-level APIs stay for advanced use, but ordinary applications never name internal types.

| Layer | Owns |
| --- | --- |
| Authoring | Text, Button, Column, Row, modifiers, styles, shapes and fills |
| Component | Typed props, slots, state, computed values, bindings, `When`, `ForEach`, context |
| Runtime / host | Session, command registry, updates, candidate validation, frame retrieval, reload requests |
| Core / backend | Document, layout, semantics, paint, resources, renderer contracts |

The facade must not introduce an execution, reconciliation or styling model of its own; everything lowers into the [common representation](../architecture/ui-model.md#common-representation).

## Proposed public authoring surface

Functions with child lists, typed props and modifiers that compose the element again are implemented, with no macros or component base class. The target shape below is illustrative, not a public API contract; names, types and overlap with existing APIs are settled when each piece is implemented.

```cpp
Element Settings(SettingsModel& model) {
    return Column({
        Text("Rendering"),
        Checkbox("Shadows", bind(model.shadows)),
        Slider(bind(model.roughness), 0.0f, 1.0f),
        When(model.advanced, [&] {
            return AdvancedSettings(model);
        }),
        Button("Apply", model.apply)
            .style("primary")
    }).gap(12).padding(24);
}
```

`SettingsModel` is an application struct holding typed state and command handles; their ownership and lifetime must stay valid whenever the composition function runs again. The short forms must not bypass the runtime's validation, state updates or semantic operations. A [`CommandHandle`](../architecture/ui-model.md#implemented-c-runtime-facade) from `Runtime::command` already stands in for the action name of a Button or scrollbar, as `Button("Apply", apply)` shows. Still proposed against today's API: handles for the other controls and item lists that take an action name, a named reusable style (which must not collide with the existing `style` declarations modifier), and length units such as `Fill`.

The minimum conceptual coverage is primitive nodes, ordered children, typed props and defaults, state and computed values, event/command bindings, conditional and repeated UI, reusable components, style attachment and stable identity where required. Test names, fluent syntax and binding deduction against the [Settings consumer](../integrations/settings-app.md) and the [representative applications](#verification).

## Proposed props and modifier rules

| Setting | Recommended API |
| --- | --- |
| A widget's meaning, value and operation | Constructor arguments, typed props |
| Size, spacing, alignment | Modifiers |
| Shape, fill, stroke, effect | Modifiers or a reusable style |
| ID and semantic metadata | Modifiers |
| Advanced widget-specific settings | Typed props |
| Appearance that depends on state | Interaction styles |

```cpp
Button("Apply", apply)
    .id("apply")
    .padding(12)
    .style("primary");
```

Modifiers keep the implemented model, where a modifier composes the element again with changed props, and normalize into the same internal props a caller could pass directly. Setting the same attribute again replaces it (last wins); accumulating operations, such as adding several effects, get explicit APIs of their own. Where order has meaning, as for layout, clipping, transforms and filters, the application order is specified rather than left to last-value modifiers. Changing a composite widget's ID updates its generated part IDs consistently. A modifier that does not apply to a widget is diagnosed, never silently ignored. Each value documents its unit, type, range and ownership.

Accepted when equivalent props and modifiers produce equal normalized elements and semantic trees, and recomposition never changes an ID, focus or operation target unexpectedly.

## Proposed typed binding

[`bind(state)`](../architecture/ui-model.md#implemented-c-form-authoring) binds a Checkbox, Switch, text field, integer or decimal Slider, SplitPane, Tabs, RadioGroup, Dropdown or ComboBox to its state through [generated commands](../architecture/ui-model.md#implemented-c-runtime-facade), which toggle the state, set it to the runtime's edit, stop or size, or select a Dropdown or ComboBox option, tab or radio option; the first app and the Settings starter use it. [State rules](../architecture/ui-model.md#implemented-c-runtime-facade) validate and normalize a bound value and run host work once it is accepted, without a hand-written command. Still proposed, each when an application operation needs it:

```cpp
ListView("Assets", bind(selected_asset), items);
```

- Bindings for other widgets such as SearchableComboBox and collections. Slider dragging stays distinct from committing, and TextField editing from committing; an uncommitted IME composition never becomes persistent state.

Accepted when mouse, keyboard and semantic actions produce the same value updates, and rejection, continuous operation and IME commit are tested for each new binding.

## Proposed state, identity scopes and structural composition

A small public mental model such as `state()`, `computed()` and `bind()` wraps ordinary [sources, calculations and settled reads](../architecture/reactive-runtime.md). State ownership, equality, batch/publication timing and stale-owner rejection follow that contract. Application data, external execution and edit history remain host-owned.

```cpp
When(advanced, [&] { return AdvancedSettings(model); });

ForEach(objects,
    [](const auto& object) { return object.id; },
    [](const auto& object) { return ObjectRow(object); });
```

`When` and `ForEach` (and `Match` if needed) do not replace ordinary C++ `if` and `for`; they help recomposition manage identity. Where an existing composition function suffices, as with the runtime facade's `mount(compose)` choosing a branch, no new API is added.

- Each component instance keeps its state, element and command names from colliding with other instances. The ID namespaces stay semantically distinct.
- Changing a key or an element's kind resets the state under it; nothing else does implicitly.
- Keys are stable domain identifiers, not list indices. Duplicate keys are diagnosed.
- Reordering keeps focus, editing state, animation and semantic identity wherever possible.
- Whether state survives an element that a condition removes is an explicit rule.
- Deferred composition never outlives its reference captures; use value captures or owning handles where needed. Conveniences keep weak lifetime checks and once-only cleanup rather than concealing unsafe captures.

Conditional removal, keyed reorder and incompatible replacement use the [UI model's identity rules](../architecture/ui-model.md#state-and-reconciliation). Component context, slots and local state arrive with the use that needs them and never own host state implicitly. Graph node classes, owner registration, binding objects, mounting records, cleanup wiring, effect tables and async detachment plumbing stay behind the normal authoring path. The facade does not grant arbitrary callback execution during traversal or bypass host-controlled publication.

Accepted when addition, removal, reordering, several instances of one component and conditions toggled back and forth are tested.

## Proposed shape, Slang and animation facade

Kumihimo's own rendering should be usable without exposing GPU resources or shader registration in ordinary UI code. The [fill and shape modifiers](../architecture/ui-model.md#implemented-c-form-authoring) and the runtime's [checks against declared parameters](../architecture/ui-model.md#implemented-c-runtime-facade) are implemented, and the runtime eases paint-field [transitions](../architecture/ui-model.md#implemented-c-runtime-facade) that a `transition` modifier declares; typed parameter handles and eased geometry remain proposed.

```cpp
Box()
    .size(240, 160)
    .shape(Sdf("organic_blob"))
    .fill(Shader("aurora")
        .param("intensity", 0.8f)
        .param("color", cyan));

Box()
    .shape(RoundedRect(12))
    .fill(Solid(cyan))
    .animate(/* property, transition */);
```

| Concept | Responsibility |
| --- | --- |
| Shape | Geometry and outline; its relation to paint, clipping and hit testing |
| Fill | Interior color, gradient, image or procedural fill |
| Stroke | Outline |
| Effect | Additional effects such as shadow or glow |
| Animation | Values and paint attributes that change with time |

These follow the [Look](look.md) responsibilities and the [rendering contract](../architecture/rendering.md):

- Built-in shapes and [Slang SDF shapes](../architecture/rendering.md#implemented-custom-shapes) share one shape API where possible. Where a GPU SDF has no CPU hit test, the fallback, such as the layout rectangle, is stated.
- Solid, gradient and procedural fills are one fill concept. Shaders with different purposes are not forced into one type.
- Shader parameters connect to [reflection and metadata](../architecture/rendering.md#implemented-shader-parameter-reflection): unknown names and type mismatches are diagnosed, and typed handles are offered where parameters can be typed statically, once the reflection contract is stable.
- Shader resolution, compilation, caching and GPU resource lifetime belong to the host or runtime under the [shader ownership policy](look.md#shader-ownership-and-execution-policy); a modifier never triggers recompilation.
- Backend-specific limits and unsupported features are stated. The facade does not grow per-backend branches.
- Animation joins the existing [time and state model](animation.md), uses its explicit clock rather than system time, and does not write interpolated values back into domain state every frame by default.

Accepted when switching a standard fill to a procedural fill leaves the UI structure unchanged, and type errors, unsupported backends, cache reuse across recomposition and interrupted animation are verified.

## Proposed widgets, interaction styles and themes

Widgets normally compose ordinary runtime primitives and components. Promote a capability into core only when several widgets need the same low-level behavior and ordinary composition cannot express it correctly. A public widget name does not imply a new stored node kind. Candidate inventories and scheduling belong in [backlog](../roadmap/backlog.md).

Style objects/classes, theme variables and interaction styles lower into the [shared style model](../architecture/styling.md), preserving its validation, cascade and affected-stage rules. A public pressed style maps to the existing active interaction concept; a second widget-specific style resolver is excluded. CSS syntax or compatibility is not required.

`Button("Apply", apply).style("primary")` should be enough: authors never track hover, pressed, focused, disabled or selected state by hand, as the runtime facade already provides for its [interaction styles](../architecture/ui-model.md#implemented-c-runtime-facade). Styles are declarative values. Document the precedence between theme, widget defaults and individual modifiers in the [cascade](../architecture/styling.md#selectors-and-cascade). Interaction styles agree with command eligibility and accessibility state: disabled is never only a visual change. Define how combined states (focused and hovered) and their transition animations resolve.

## Proposed runtime facade

The [implemented facade](../architecture/ui-model.md#implemented-c-runtime-facade) prepares, accepts and observes presentations, runs commands from focus, pointer, semantic and node-free requests, edits the focused text field from key, text and IME input, captures Slider, SplitPane and Scrollbar drags, lets a command focus a control in its replacement, restyles for hover, press, focus and disabled state, replaces the sheet and theme with a change, paints at the host's time composes a loaded JSON document that a change can replace and mounts a loaded `.kumihimo` view with its names bound. The facade alone should be enough to build settings screens, forms, lists, inspectors and dialogs:

| Area | Direction |
| --- | --- |
| Text editing | Clipboard requests and pointer caret placement on the same path as the implemented IME routing, under the [editing boundary](../architecture/input.md#proposed-editing-ime-and-clipboard-boundary) |
| Overlay and modal | Shared opening, closing, focus restoration, input blocking and semantic tree connection, under [overlays](overlays-and-portals.md) |
| Scroll and SplitPane | Join the existing operation state with bindings without exposing more state than needed |
| Component slots | Only where ordinary element arguments and functions fall short |
| `.kumihimo` sources | Share the C++ facade's normalized UI and command model |
| IDE and diagnostics | Report type errors, ID collisions and shader parameter mismatches at the use site |

A runtime [loads a `.kumihimo` view and binds its names](../architecture/ui-model.md#implemented-kumihimo-views) to its own states, computed texts and commands, or to what the host binds on the view. Still proposed, each when an application operation needs it: reading view files and reload requests for a mounted view. The hot reload details are not decided here. Illustrative syntax:

```cpp
ui::Runtime runtime({.text = textService, .resources = resources});
auto view = runtime.load_view(source, "ui/main.kumihimo");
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

The facade creates no window or GPU device on its own; runtime-managed logical overlays stay distinct from host-managed native windows. Commands run at the host boundary after dispatch, never as external callbacks during a core traversal, and accepting a UI candidate is a separate transaction from the command's external side effects.

## Priorities

These guide selection; they are not a fixed roadmap, and version or tag plans are not attached.

| Priority | Scope | Why |
| --- | --- | --- |
| First | Props and modifier rules, typed binding | They shape how every widget is written |
| First | State and ID identity, interaction styles, IME | Correctness and operability of practical UI |
| High | Shape, Slang and animation facade | Makes Kumihimo's distinctive rendering directly usable |
| High | `When` / `ForEach`, overlay and modal | Simplifies writing complex applications |
| When needed | Slots, IDE extensions | Designed after real use shows what is missing |

Agree on the props and identity rules first, since every other area depends on them. The rendering and input facades can proceed in parallel when they can be verified independently. An already implemented item is checked and improved for consistency rather than built again. Sharing widget descriptions, types and identity with `.kumihimo` follows the [language priorities](kumihimo-language.md#priorities).

## Verification

Start by inventorying the public headers, the [first app](../guides/first-app.md), examples and facade tests to find what is hard to write today. Add no abstraction where the existing API already achieves the use.

The representative applications are a Settings form, a material inspector with shader parameters, a keyed object list and a screen with a modal. Each change compares the same application before and after:

| Measure | Check |
| --- | --- |
| Code size | Total code including state and command registration, not only the UI body |
| Concepts | Types and concepts a first-time author must learn |
| Consistency | The same operation has the same shape across widgets |
| Correctness | No regression in rejection, recomposition, focus, semantic actions or Replay |
| Performance | No worse recomposition time, allocations, paint caching or compile time |
| Diagnostics | Misuse points to its cause and where to fix it |
| Embedding | The host keeps ownership and control of its event loop |

Numeric targets follow baseline measurements. Add public-API compile tests and representative usage examples; internal unit tests alone do not complete a change. Examples compile in CI where possible. A change that breaks existing API compatibility checks its uses and migration and is decided separately.

Verify application authoring without manual graph/mounting records, typed prop/default rejection, reusable children, command eligibility, coherent derived state, keyed reorder/removal/re-add with correct identity and once-only owner cleanup. Compare accepted semantic, geometry and paint observations with the ordinary full-tree path and with the same screen written in [`.kumihimo`](kumihimo-language.md#verification). Preserve source-located diagnostics and reject invalid candidates before publication under the [testing strategy](../guides/testing.md).

## Non-goals

A new state runtime, bypassing commands, turning authoring wholesale into a custom DSL, a facade over every internal API, a rendering engine redesign and moving ownership away from the host.

## Promotion criteria

Promote only the facade or widget behavior needed by a named reference-application operation, with its ownership, lowering, input and observable acceptance defined first. The first app, the Settings starter, every Settings fixture scenario, each recorded as Replay, and the Win32 Vulkan menu, with its animated paint, shader reload and UI document reload, run through the facade; the Inspector runs on the facade without input dispatchers of its own. Syntax stabilization, new lifecycle abstractions, language bindings and generalized widget frameworks need separate consumer evidence.

The facade is done when authors build correct UI without knowing the internal structure, write everything from standard widgets to Slang-backed custom UI in one vocabulary, and descend to the low level only when they need to: strict at the low level, intuitive at the high level.
