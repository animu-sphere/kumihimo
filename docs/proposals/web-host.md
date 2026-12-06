# Web host and browser integration

> Proposed design, not yet implemented. The API shapes below are candidates, not current APIs. Active scope is in [current work](../roadmap/current.md); the [backlog](../roadmap/backlog.md#later--webgpu-wasm-and-world-space-ui) orders the work.

## Proposed shared runtime

Native and Web applications should share the same component model, backend-neutral document/IR, layout, style, semantic projection, and action rules. Web is an intended application host with WASM runtime and WebGPU canvas rendering; the Web path never changes runtime semantics. This is architectural direction, not a selected toolchain, supported browser configuration, or delivery commitment; [support](../reference/support-matrix.md) owns those claims.

The intended workload is dense application UI: inspectors, timelines, node graphs, CAD/DCC tools, HUDs, playgrounds, dashboards, and UI composed with a 3D viewport. Content sites, SEO, HTML/CSS compatibility, and a React-compatible API are outside the target. Host-owned viewport resources can compose with UI through [rendering boundaries](../architecture/rendering.md); the world scene remains external to the UI tree under [architecture](../architecture/overview.md#ecosystem-ownership).

```text
Authoring frontends / C++ construction -> common UI model -> WASM runtime
                                                           /        \
                                                   UiDrawList    SemanticTree
                                                       |              |
                                                 WebGPU canvas   semantic DOM adapter
                                                                      |
                                                           accessibility / focus
Browser input / editing adapter -> normalized input and declared actions
```

The WebGPU backend consumes resolved draw data; WASM itself is not a drawing API. The browser host owns the canvas, device/queue, resize and device pixel ratio, time, input, resource loading, and lifecycle. SDK/DOM types stay outside core. WASM packaging, native WebGPU, and browser WebGPU are separate validation targets.

## Proposed WASM build

The first build candidate is Emscripten with CMake. A small experiment compares the WebGPU bridges, a direct JS bridge or a supported C/C++ WebGPU API, before one is chosen and its toolchain pinned; the choice is recorded in [dependencies](../reference/dependencies.md) when adopted. Windows-specific dependencies leave core first. Running the CPU reference path headless in WASM checks core portability before any browser rendering: the first app's semantic, layout and paint observations should equal native ones, and its size is measured.

A host may build its C++ application to WASM directly; TypeScript is never required.

## Proposed semantic DOM bridge

DOM supplies browser accessibility and integration alongside GPU visuals. It projects the common [SemanticTree](../architecture/semantics.md), not a second component model or visual renderer. Map roles/names/state/actions and semantic order from the settled generation. Bounds and visibility derive from shared logical geometry; the bridge must account for canvas placement and device scale.

Synchronize browser focus with Kumihimo focus through [input](../architecture/input.md#focus-and-navigation). Browser and runtime changes must not produce duplicate activation, recursive focus updates, or stale targets after reload. Removal, disabled/hidden content, modal scopes, and virtualized items require defined projection and focus recovery. Screen-reader behavior and browser navigation each need adapter evidence; creating DOM nodes alone proves neither.

## Proposed text editing adapter

A TextInput may use a browser input/textarea or an evaluated EditContext adapter for platform editing while Kumihimo paints its visuals. The authoring model exposes the shared editing contract, not a browser-specific widget. Choice, capability detection, and fallback require browser evidence; no particular API is assumed universally available.

The adapter maps committed text, composition, replacement ranges, selection, and caret geometry through the [editing boundary](../architecture/input.md#proposed-editing-ime-and-clipboard-boundary). Translate browser index units explicitly into the runtime's declared units. Synchronize Japanese IME, focus loss/cancellation, clipboard, asynchronous paste, and readonly/disabled behavior against a document revision. Deliver each edit once, even when keyboard, composition, and input events overlap.

Mobile keyboard, autofill, and password-manager integration are separate requirements to evaluate with a consumer. Password/private field values must not leak into semantic inspection, state exports, or snapshots. A semantic DOM projection does not by itself provide working text input.

## Proposed TypeScript facade

A thin TypeScript facade over the same runtime, in the shape of the [C++ runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade). A candidate shape:

```typescript
import { createRuntime } from "@kumihimo/web";
import source from "./App.kumihimo?raw";

const app = await createRuntime({ canvas, backend: "webgpu" });
const count = app.state("count", 0);
const label = app.computed("count_label", () => `Count: ${count.read()}`);
const increment = app.command("counter.increment", change => {
    change.set(count, count.read() + 1);
});
await app.mount(source, {
    values: { count_label: label },
    commands: { increment }
});
app.run();
// The lifecycle owner calls app.dispose() on teardown.
```

```text
view App {
    Column {
        Text {
            id: counter
            text: count_label
        }
        Button {
            id: increment_button
            label: "+"
            on activate: increment
        }
    }
}
```

The view's names bind as a [loaded view's names](../architecture/ui-model.md#implemented-kumihimo-views) do in C++: entries given at mount first, then the runtime's own states, computed values and commands. JS keeps no second reactive graph or virtual DOM, and no reconciliation engine. Application logic and browser services remain host-owned; the core needs no JavaScript VM.

## Proposed JavaScript host bridge

A public C ABI, or an equivalent explicit handle protocol, sits under the TypeScript wrapper; no C++ object or raw pointer reaches JS. Before an API is frozen, specify ownership, copying and borrowing across WASM memory, UTF-8 strings, views invalidated when memory grows, typed input validation, state-schema versions, generations, stale action rejection, and disposal. Inputs, state changes and observations cross in batches, never one node at a time.

A command callback runs synchronously at the permitted execution boundary after traversal; reentry is rejected or explicitly queued. No Promise is kept inside a change: an asynchronous result is applied later as a new host update carrying a revision and cancellation. A JS computed callback must be checked for purity and dependency tracking; a first implementation may instead have the host supply derived values together. Network fetch, filesystem access, and clipboard operations are explicit host services. Authoring frontend choice does not change this boundary.

## Proposed browser services

| Area | Direction |
| --- | --- |
| Frames | requestAnimationFrame becomes the host clock; hiding, resuming and resizing are explicit |
| Input | Pointer, keyboard, wheel and gamepad events become the common input, with coordinates and device pixel ratio normalized |
| IME and clipboard | The [text editing adapter](#proposed-text-editing-adapter) |
| Accessibility | The settled semantic tree projected through the [semantic DOM bridge](#proposed-semantic-dom-bridge) |
| Assets and fonts | Fetched through a host resolver, ready at an update boundary; fonts, licenses and CORS are explicit |
| Device loss | Backend resources are recreated or the host stops explicitly; accepted core state is not lost needlessly |
| No WebGPU | A diagnostic and a clear alternative display; whether a CPU fallback ships for products is evaluated separately |

Working on every browser, OS and GPU is not an initial requirement.

## Proposed shader and asset distribution

Initially a host-side build tool compiles Slang to WGSL ahead of time and ships it with its reflection manifest, from the same sources and parameter contract as the Vulkan SPIR-V; WebGPU pipeline validation checks it. Shipping the whole Slang compiler to the browser is not required. The development parser and reload transport can be left out of product builds.

Measure core-only, text-enabled and development-compiler builds separately: raw WASM and compressed transfer size, JS glue, shader, font and asset size, startup and first display time, memory, and frame time. Size and time budgets follow a measured baseline.

## Proposed worker split

Begin with a correct single-thread host. A Worker/OffscreenCanvas arrangement is a later measured option: browser input, semantic DOM, editing and accessibility remain on the main thread, while runtime/layout/paint/render work may move to a worker.

Before moving work, define ordered messages, generation-tagged geometry/semantics, coherent viewport/scale changes, input-to-frame synchronization, transferred-resource ownership, backpressure, and shutdown. A worker must not create competing clocks or action paths. Feature availability and main-thread fallback need separate evidence; this design does not promise a multithreaded core API.

## Verification

Replay the same controlled fixtures through native and Web hosts. Compare document/state semantics, geometry, supported actions, paint output, and selective GPU images under declared tolerances. Test headless parity, fractional scale, resize, focus round trips, Japanese composition without duplicated input, semantic DOM cleanup, invalid bridge input, teardown, and device/resource failure. Check that WGSL and SPIR-V artifacts agree with their reflection, that parameter errors and pipeline validation are reported, and the supported feature range. Record fonts, toolchain, browser/version, backend/device, and threading mode in support.

Measure application workloads, input-to-frame time, bridge calls per frame, memory, WASM transfer size and edit-to-snapshot latency through [inspection tooling](../architecture/inspection.md#proposed-diagnostics-and-comparisons). Large/high-frequency UI and 60/120 Hz consumers motivate budgets; visual-element counts and DOM-framework speedup ratios are not support claims or universal targets. Scheduling and parity exit criteria belong in [backlog](../roadmap/backlog.md#later--webgpu-wasm-and-world-space-ui).


## Promotion criteria

Promote a specific Web host or adapter only for a concrete consumer with document/text/lifecycle prerequisites and declared native/Web parity fixtures. WASM packaging, native WebGPU, browser WebGPU, semantic DOM, editing and worker execution need separate scope and evidence; do not infer support from a shader target or backend name.
