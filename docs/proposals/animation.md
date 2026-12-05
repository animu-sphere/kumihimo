# Animation system

> Partly implemented. [Property transitions](../architecture/styling.md#implemented-property-transitions), [enter and exit fades](../architecture/styling.md#implemented-enter-and-exit-animation) and [procedural parameter tracks](../architecture/rendering.md#implemented-procedural-parameter-animation) share an explicit host clock. Active scope is in [current work](../roadmap/current.md).

## Proposed animation

Animate resolved opacity, transforms, color, size, scroll offset and [Look parameters](look.md) through an injected host clock. No hidden wall clock or CSS animation compatibility is required. Geometry changes invalidate layout; paint-only changes need not. Complex game animation remains host-owned.

[Property transitions](../architecture/styling.md#implemented-property-transitions) cover paint, numeric layout fields and [box translation and scale](../architecture/layout.md#implemented-box-transforms). Each interruption retargets from the sampled value. Geometry samples feed layout, hit testing and semantic bounds together, including in [clocked Replay](../architecture/replay.md#implemented-prototype-playback). Open work includes scroll-offset animation, rotation and skew, per-field timing, delays and custom curves.

Opacity/transform and other paint-only changes may avoid layout, but compositor-only execution needs a concrete retained-render contract and evidence. Color can require repaint/upload; clip/transform changes may also affect input or semantic bounds. Do not classify all visual animations as GPU-only or skip those consumers.

Procedural fills and custom SDF shapes can consume explicit host time and typed uniforms without first implementing a general animation framework. [Procedural fills](../architecture/rendering.md#implemented-procedural-fills) now do: a style's phase and rate evaluate against `PaintInput::host_time`, and `time_dependent` reports that a draw list requests frames; the host owns its clock, pausing and scheduling. [Custom shapes](../architecture/rendering.md#implemented-custom-shapes) follow the same phase/rate evaluation. [Procedural parameter tracks](../architecture/rendering.md#implemented-procedural-parameter-animation) also interpolate named number, point and color uniforms in paint, with optional repeat. Replay samples phase, rate and tracks at its recorded animation clock when a recording declares `clock`. Define time units/origin, evaluation and pause/resume behavior for the selected feature; expose the time, seed and parameters needed to reproduce it. The [Win32 Vulkan menu](../architecture/replay.md#implemented-live-animation-clock-recording) records the clock values it uses for presented frames.

Changing shape coverage or fill parameters need not change layout allocation. Geometry transitions that do affect layout, input or semantic bounds update those consumers coherently. Visibility-aware redraw requests go through host scheduling rather than an unconditional animation loop: [`time_dependent` with a visible rectangle](../architecture/rendering.md#implemented-visibility-aware-frame-requests) ignores offscreen, clipped and fully faded shader motion, and the Win32 Vulkan menu stops presenting while its window is hidden. Style transitions and enter/exit fades do not yet use visibility.

## Promotion criteria

Select a useful interaction or visual result, such as a control transition, animated fill or morphing badge. Declare time, interruption and affected outputs for that slice. Generalized easing, retained composition and broader animation APIs can follow or accompany it where they simplify a demonstrated consumer need; they are not prerequisites for a time-driven fill.
