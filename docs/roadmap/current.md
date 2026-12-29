# Current

## v0.12.0 candidate: Graphics, Slang and GPU foundations

Make richer paint and reusable shader assets practical on the same runtime, with bounded GPU resources, observable cost and safe replacement. The [Look proposal](../proposals/look.md) owns the design rules and the [Performance Inspector proposal](../proposals/performance-inspector.md) the measurement rules; this page names only outcomes. Each slice is its own pull request.

The [UI Kit](../guides/ui-kit.md) is the visual reference and the [Win32 Vulkan menu](../architecture/rendering.md#implemented-win32-vulkan-example-host) shows shaders and effects on screen. The [game UI](../integrations/game-ui.md#reference-application)'s HUD and the [Inspector](../guides/inspector-hierarchy.md) are the workloads. No slice adds a demo of its own. A slice that changes drawing compares its cost with the [recorded one](../architecture/rendering.md#recorded-frame-cost).

The outcomes selected for this milestone are in place and its exit criteria are met. What remains is the release.

Unselected candidates: [backlog](backlog.md).
Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
