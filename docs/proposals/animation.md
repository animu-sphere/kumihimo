# Animation system

> Partly implemented: [property transitions](../architecture/styling.md#implemented-property-transitions) ease paint-only fields through a host clock, and [procedural parameter tracks](../architecture/rendering.md#implemented-procedural-parameter-animation) animate named shader uniforms on that clock. The remaining scope is proposed. Active scope is in [current work](../roadmap/current.md).

## Proposed animation

Animate resolved opacity, transforms, color, size, scroll offset and [Look parameters](look.md) through an injected host clock. No hidden wall clock or CSS animation compatibility is required. Geometry changes invalidate layout; paint-only changes need not. Complex game animation remains host-owned.

The implemented slice settles interruption (retarget from the presented value and restart the duration), easing (fixed presets) and precedence (the accepted target is authoritative for every consumer except paint) for paint-only fields. Still open: geometry and transform animation, whose intermediate values must reach layout, hit testing and semantic bounds coherently; enter and exit transitions for added and removed nodes; scroll interaction; per-field timing, delays and custom curves; and capturing a live host's presentation time into a recording. [Replay evaluation](../architecture/replay.md#implemented-prototype-playback) is implemented behind an explicit `clock` declaration, so recordings without it keep their frames.

Opacity/transform and other paint-only changes may avoid layout, but compositor-only execution needs a concrete retained-render contract and evidence. Color can require repaint/upload; clip/transform changes may also affect input or semantic bounds. Do not classify all visual animations as GPU-only or skip those consumers.

Procedural fills and custom SDF shapes can consume explicit host time and typed uniforms without first implementing a general animation framework. [Procedural fills](../architecture/rendering.md#implemented-procedural-fills) now do: a style's phase and rate evaluate against `PaintInput::host_time`, and `time_dependent` reports that a draw list requests frames; the host owns its clock, pausing and scheduling. [Custom shapes](../architecture/rendering.md#implemented-custom-shapes) follow the same phase/rate evaluation. [Procedural parameter tracks](../architecture/rendering.md#implemented-procedural-parameter-animation) also interpolate named number, point and color uniforms in paint, with optional repeat. Replay samples phase, rate and tracks at its recorded animation clock when a recording declares `clock`. Define time units/origin, evaluation and pause/resume behavior for the selected feature; expose the time, seed and parameters needed to reproduce it. Host adapters supply those inputs explicitly; a live host's own clock is not yet captured into a recording.

Changing shape coverage or fill parameters need not change layout allocation. Geometry transitions that do affect layout, input or semantic bounds update those consumers coherently. Visibility-aware redraw requests go through host scheduling rather than an unconditional animation loop.

## Promotion criteria

Select a useful interaction or visual result, such as a control transition, animated fill or morphing badge. Declare time, interruption and affected outputs for that slice. Generalized easing, retained composition and broader animation APIs can follow or accompany it where they simplify a demonstrated consumer need; they are not prerequisites for a time-driven fill.
