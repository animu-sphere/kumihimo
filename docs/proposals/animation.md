# Animation system

> Partly implemented. [Property transitions](../architecture/styling.md#implemented-property-transitions), [enter and exit fades](../architecture/styling.md#implemented-enter-and-exit-animation) and [procedural parameter tracks](../architecture/rendering.md#implemented-procedural-parameter-animation) share an explicit host clock. Active scope is in [current work](../roadmap/current.md).

## Proposed animation

Animate resolved opacity, transforms, color, size, scroll offset and [Look parameters](look.md) through an injected host clock. No hidden wall clock or CSS animation compatibility is required. Geometry changes invalidate layout; paint-only changes need not. Complex game animation remains host-owned. Animated values are presentation: by default an animation does not write its interpolated values back into domain state every frame, and each animated property defines interruption, retargeting and what happens when its element disappears.

[Property transitions](../architecture/styling.md#implemented-property-transitions), [box transforms](../architecture/layout.md#implemented-box-transforms), [enter and exit fades](../architecture/styling.md#implemented-enter-and-exit-animation) and [scroll transitions](../architecture/layout.md#implemented-scroll-transitions) own the implemented scope. Open: clipping and scrolling inside a rotated or skewed box.

Opacity/transform and other paint-only changes may avoid layout, but compositor-only execution needs a concrete retained-render contract and evidence. Color can require repaint/upload; clip/transform changes may also affect input or semantic bounds. Do not classify all visual animations as GPU-only or skip those consumers.

[Procedural fills](../architecture/rendering.md#implemented-procedural-fills), [custom shapes](../architecture/rendering.md#implemented-custom-shapes) and [procedural parameter tracks](../architecture/rendering.md#implemented-procedural-parameter-animation) consume explicit host time and typed uniforms without a general animation framework, and [clocked Replay](../architecture/replay.md#implemented-live-animation-clock-recording) reproduces them. A new time-driven feature defines its time units and origin, evaluation and pause/resume behavior, and exposes the time, seed and parameters needed to reproduce it.

Changing shape coverage or fill parameters need not change layout allocation; geometry that affects layout, input or semantic bounds updates those consumers coherently. Redraw requests go through host scheduling and [visibility](../architecture/rendering.md#implemented-visibility-aware-frame-requests) rather than an unconditional loop. Open: visibility for style transitions and enter/exit fades.

### Time domains

`Runtime::advance` takes one host time for everything the runtime presents. A game that pauses needs two: the HUD holds still on game time while the pause menu moves on unscaled time. Options, in the order to try them:

1. **One runtime per clock.** The [game UI](../integrations/game-ui.md#time) does this. The host mounts the HUD and the menus in separate runtimes, advances each with its own time and paints one above the other. Nothing new enters core; the host routes input to the upper one first, and focus, semantics and recordings are per runtime.
2. **A named time domain on a subtree.** The host supplies a time for each name, and transitions, fades and shader time below that box read it. Layers keep the domain of their declaration, and recordings carry every domain's time.

Adopt the second only if a consumer shows that separate runtimes cost it something concrete, such as an animation or focus move across both. Either way core reads no clock, and a paused domain requests no frames.

## Promotion criteria

Select a useful interaction or visual result, such as a control transition, animated fill or morphing badge. Declare time, interruption and affected outputs for that slice. Generalized easing, retained composition and broader animation APIs can follow or accompany it where they simplify a demonstrated consumer need; they are not prerequisites for a time-driven fill.
