# Current

## v0.12.0 candidate: Graphics, Slang and GPU foundations

Make richer paint and reusable shader assets practical on the same runtime, with bounded GPU resources, observable cost and safe replacement. The [Look proposal](../proposals/look.md) owns the design rules and the [Performance Inspector proposal](../proposals/performance-inspector.md) the measurement rules; this page names only outcomes. Each slice is its own pull request.

The [UI Kit](../guides/ui-kit.md) is the visual reference and the [Win32 Vulkan menu](../architecture/rendering.md#implemented-win32-vulkan-example-host) shows shaders and effects on screen. The [game UI](../integrations/game-ui.md#reference-application)'s HUD and the [Inspector](../guides/inspector-hierarchy.md) are the workloads. No slice adds a demo of its own. A slice that changes drawing compares its cost with the [recorded one](../architecture/rendering.md#recorded-frame-cost).

- **Replace safely.** The [game UI](../integrations/game-ui.md#reference-application) as the second application of [shader hot reload](../architecture/rendering.md#implemented-shader-hot-reload), beside the menu: its HUD drawn through Vulkan in a window, keeping the accepted paint when an edited shader is rejected.
- **Improve coverage.** Thin strokes, small curves and fractional scales against the [4x4 reference](../proposals/look.md#smooth-edges), with derivative-based coverage only where its quality and GPU cost measure better. Outlines keep their distance to a [snapped box](../architecture/rendering.md#implemented-edge-snapping), and content leaves no gap inside a border.
- **Improve paint.** Arcs and rings the UI Kit or the HUD needs, gradient borders and outlines, and explicit samplers for [texture-enabled fills](../architecture/rendering.md#implemented-texture-enabled-procedural-fills).
- **Extend layers.** After the measurements and budgets: alpha masks, a bounded foreground blur and color matrix, then one custom Slang effect on a subtree with declared inputs, output bounds and fallback.

### Exit criteria

- Standard paint agrees between the CPU reference and Vulkan within declared tolerances. Custom shaders have an explicit fallback and GPU output checked against an independent expectation.
- What both C++ and `.kumihimo` expose gives equal semantics, layout and draw requests in both, and what follows host time reproduces in Replay.
- A rejected shader and an exhausted budget keep the accepted presentation, and no resource is retired while a frame in flight uses it.
- The reference workloads have recorded CPU and GPU measurements and resource counts that two builds can compare. Times stay outside replay equality, and a missing GPU sample is never zero.

Unselected candidates: [backlog](backlog.md).
Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
