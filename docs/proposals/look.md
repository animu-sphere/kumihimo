# Look and visual rendering

> Partly implemented. The [rendering contract](../architecture/rendering.md) owns the implemented slices named below, and the [support matrix](../reference/support-matrix.md#rendering) their validated scope; this page keeps remaining directions and the rules for choosing them. [Current work](../roadmap/current.md) owns scheduled work; this proposal adds no release gates.

## Goal and scope

Make ordinary Inspector and Settings screens attractive while allowing distinctive GPU-native visuals through SDF techniques and Slang. Authors should be able to combine built-in looks and custom effects in the same declarative UI without learning renderer internals.

Treat Look as the combination of shape, paint/material, effects and motion, rather than only theme colors. These are responsibilities, not a commitment to a new `Look` type, material framework or shader graph. Extend the existing authoring, style, paint and backend boundaries where they fit. Authors reach these through the [shape, Slang and animation facade](cpp-authoring.md#proposed-shape-slang-and-animation-facade).

The slices below are useful starting points, not a fixed sequence or capability ceiling. A consumer can justify textures, additional passes, other shapes or a broader material/composition API without first completing every earlier slice. Choose a coherent user-visible result; a small first gradient PR is a suggested starting point, not a permanent PR-size or feature-selection rule.

## Responsibilities

| Concern | Responsibility | Starting examples |
| --- | --- | --- |
| Shape | Geometry and coverage, separate from layout allocation | Rounded rectangles, circles/ellipses, custom SDF |
| Paint / material | Color or other appearance inside coverage | Solid, linear/radial/conic gradient, procedural Slang fill |
| Effect | Decoration or processing of drawing results | Stroke, shadow, local glow |
| Motion | Explicit changes over host-controlled time | Color, fill parameters, shape transitions |
| Composition | Relationships between drawing layers | Paint order, clips, offscreen layers with group opacity, later masks and effects |

SDF is a shape/coverage technique, not a required replacement for image sampling, ordinary glyph rendering or other efficient paths. Distinguish an exact signed distance from an inside/outside function or a distance estimate: smooth unions and deformations may change distance accuracy. Boundary-distance glow is an approximation, not the same operation as a blurred box shadow or backdrop blur.

## Rendering boundary

Preserve the [rendering contract](../architecture/rendering.md): retained nodes resolve through style and layout to owned, ordered, backend-neutral draw data. Backends do not evaluate UI state, layout, focus or input. Core interfaces remain free of Slang compiler, Vulkan and other SDK types.

At submission, bounds, shape, paint and parameters belong to one coherent frame snapshot. Prefer extending existing commands when their semantics fit; introduce commands such as a resolved shape or procedural fill when they express genuinely different drawing behavior. Names and authoring syntax remain open.

Each selected feature defines:

- Local and logical coordinates, transforms, bounds/overflow, clipping and fractional device-scale behavior.
- Shape coverage, antialiasing and stroke placement, including existing per-edge inside-border semantics where applicable.
- Color inputs, gradient interpolation space, shader calculation/output space and alpha/blending conversion. Current input colors are sRGB-encoded with straight alpha; inherited opacity attenuates individual commands unless a node composes as an offscreen layer.
- Validation, capability discovery and observable unsupported/failure behavior for the participating backends.
- Referenced resource ownership, replacement and completion-safe retirement.

These are extension points, not a requirement to redesign current `DrawRect` or the scalar CPU renderer before shipping a feature. Existing draw lists retain their documented behavior unless an explicit contract change says otherwise.

## Smooth edges

Rounded corners, circles and thin borders should look smooth in every widget without a widget asking for it. This is a contract of the shared primitives, not a change to any widget.

### Where edges are hard today

| Drawing | Edge today |
| --- | --- |
| Outlines and focus rings, vector paths, [shape clips](../architecture/rendering.md#implemented-shape-clipping) | Smooth, from the 4x4 sample coverage |
| Fills | Smooth only with [`background_antialias`](../architecture/rendering.md#implemented-analytic-fills), which is off by default, so the default look's rounded fills are hard and only a few parts, such as a Switch's thumb, turn it on |
| Borders | Always hard: `DrawBorder` tests the pixel center on both its outer and inner edge and has no smooth form |
| Shadows without softness or blur, and the rounded box that bounds an inset shadow | Hard |

The stair steps in a Button's corners therefore come from missing coverage, not from polygon approximation, a scaled-up target or wrong blending: shapes are already evaluated analytically at device resolution and blended in linear light. The work extends the coverage that exists instead of adding a second way to draw shapes.

### Decisions

- **Keep the 4x4 sample grid as the reference.** The CPU and Vulkan renderers already agree on it within declared tolerances. Derivative-width distance coverage (`fwidth`) approximates it, differs between devices and has no CPU equivalent, so it stays an [optional optimization](../roadmap/backlog.md#shape-and-vector-graphics) measured against the reference.
- **Apply coverage once where shapes meet.** A border is painted over its own box's fill. If each attenuates the same edge pixel separately, the fill shows as a fringe outside the border and the pixel is covered too much. The fill, border and inset shadow of one box need one declared rule for their shared edge, which holds for translucent borders and keeps the fill visible beneath them as it is now.
- **Keep geometry continuous.** Layout, hit testing, curves, transforms, scrolling and motion are never rounded to pixels, under the [continuous-coordinate policy](../architecture/rendering.md#implemented-continuous-coordinate-policy). Snapping, if chosen, is limited to straight axis-aligned edges at paint time.
- **Spend samples only at edges.** Smooth fills become ordinary, so pixels wholly inside or outside a shape skip the grid with an exact test that leaves the result unchanged.
- **No full-screen method.** FXAA blurs text and thin lines; supersampling the whole frame is only for making comparison images. Hardware MSAA waits for a mesh or path consumer that the sample grid cannot serve. Glyph rasterization does not change.

### Open questions

- **How smooth becomes the default.** Either the resolved default of `background_antialias` changes, or the widget looks set it. The first also smooths application boxes, but recordings omit the flag when it is false, so an older recording would play back with different pixels unless the encoding tells the two apart. Borders need the same answer, and preferably the same switch.
- **Straight edges at fractional positions.** With coverage, a 1-unit border at scale 1.25 or on a half pixel spreads over two lighter pixels; with the pixel-center rule it stays crisp but its width varies. Compare coverage, the current rule and paint-time snapping in the edge scenarios before choosing. A snap needs a contract that says how painted edges relate to hit geometry and how neighboring boxes keep meeting.

### Slices

| Slice | Result |
| --- | --- |
| 1. Edge scenarios and baseline | [UI Kit](../guides/ui-kit.md) snapshot scenarios of rounded boxes and ordinary widgets at scales 1, 1.25, 1.5, 2 and 3, on light and dark, with before images and before timings from the [benchmark suite](../guides/development.md#performance-benchmark-suite) |
| 2. Smooth fills | Rounded and elliptical fills are smooth by default, with the edge-only sampling that keeps their cost bounded |
| 3. Smooth borders | Borders, their shared edge with the fill, inset shadows and shadows without softness; the rule for straight edges at fractional positions |

The edge scenarios cover radii 0, 2, 4, 8, 16, a pill and a circle; borders of 0.5, 1, 2 and 4 units, unequal widths, and a border wider than the radius or the box; integer and fractional positions; translucent fills and borders; a focus ring; overlapping boxes; and nested rounded clips whose edges coincide.

Continuous corners, gradient borders and other shapes are separate design choices in the [backlog](../roadmap/backlog.md#p0--styling-and-visual-quality) and do not wait for, or hold up, these slices.

## Candidate implementation slices

### A. Visual basics

Implemented: [linear](../architecture/rendering.md#implemented-linear-gradients), [radial](../architecture/rendering.md#implemented-radial-gradients) and [conic gradients](../architecture/rendering.md#implemented-conic-gradients), [distance-based outer and inset shadows](../architecture/rendering.md#implemented-box-shadows) and [smooth solid/dashed outlines](../architecture/rendering.md#implemented-outlines-and-dashed-strokes). Remaining candidates are in the [backlog](../roadmap/backlog.md#p0--styling-and-visual-quality).

Define stop ordering/ranges, degenerate geometry, interpolation and alpha before implementation. Preserve rounded-corner clipping, existing border widths, paint order and continuous coordinates. Check transparent stops and fractional scales. A first consumer can be one card rather than a new application.

Provide a CPU reference for the built-in behavior or an explicitly declared capability/fallback path. Do not silently substitute a solid fill and call it gradient validation.

### B. Built-in analytic and SDF shapes

Implemented: [analytic rectangle and ellipse fills](../architecture/rendering.md#implemented-analytic-fills). The ellipse equation supplies inside/outside coverage, not an exact Euclidean signed distance.

When a consumer selects [further shapes](../roadmap/backlog.md#shape-and-vector-graphics), exercise thin strokes, small dimensions, clamped radii and transformed/fractional-scale edges.

GPU analytic/SDF evaluation and a small CPU reference should express the same visual semantics, with declared tolerances rather than mandatory identical algorithms or bitwise pixels. Keep the existing layout-box hit test by default; shape-aware input is an explicit choice with its own CPU geometry contract, not implicit execution of a GPU shader during input dispatch.

### C. Slang procedural fill

Implemented: [fill-v1](../architecture/rendering.md#implemented-procedural-fills) and [fill-texture-v1](../architecture/rendering.md#implemented-texture-enabled-procedural-fills) procedural fills with typed theme tokens, [shader parameter reflection](../architecture/rendering.md#implemented-shader-parameter-reflection), [named parameters](../architecture/rendering.md#implemented-named-shader-parameters), [editor metadata](../architecture/rendering.md#implemented-shader-parameter-editor-metadata), [procedural parameter animation](../architecture/rendering.md#implemented-procedural-parameter-animation) and development-only [hot reload](../architecture/rendering.md#implemented-shader-hot-reload). The guidance below applies to the [remaining Slang candidates](../roadmap/backlog.md#slang-and-gpu-resources).

Candidate resolved data carries a logical shader identity, typed parameters, bounds, clip and opacity. Source loading, compilation, reflection and pipeline caching belong to backend/asset integration; draw lists do not carry compiler services, source code or GPU objects. Declare the shader ABI's local position, element size, optional device scale, host time, uniform layout, color space and output alpha.

Compilation, ABI validation and unsupported-capability failures produce diagnostics. The author/host chooses a declared solid fallback or explicit omission of the failed fill; neither is reported as successful execution of the requested shader. Failure must not corrupt accepted UI state.

Arbitrary Slang execution on CPU is not a prerequisite. Backend capability and fallback declarations distinguish a genuine implementation from a substitute.

### D. Custom SDF and motion

Implemented: [sdf-v1 custom shapes](../architecture/rendering.md#implemented-custom-shapes), [shaped fills](../architecture/rendering.md#implemented-shaped-fills) from build-time pair artifacts, and [SDF stroke and glow](../architecture/rendering.md#implemented-sdf-stroke-and-glow). Remaining candidates are under [Slang and GPU resources](../roadmap/backlog.md#slang-and-gpu-resources) and [shape and vector graphics](../roadmap/backlog.md#shape-and-vector-graphics).

Use the [animation proposal](animation.md) for injected host time, replay evaluation and invalidation. Procedural uniforms can change with time without introducing a general animation framework first. Define easing, interruption and geometry effects for the properties actually exposed.

### E. Layer and offscreen effects

Implemented: [offscreen layers](../architecture/rendering.md#implemented-offscreen-layers) with group opacity and [backdrop blur](../architecture/rendering.md#implemented-backdrop-blur) on the CPU and Vulkan renderers.

The [remaining effect and composition candidates](../roadmap/backlog.md#effects-and-composition) build on those surfaces. Choose them when they deliver useful visuals, defining surfaces, composition order, clip/transform interaction, alpha, resource budgets and completion-safe lifetime.

A render graph or broader material system is available when it simplifies those needs, rather than a prerequisite.

Static SVG icons are [implemented](../architecture/rendering.md#implemented-vector-paths) as `DrawPath` commands. Format compatibility, such as complete Lottie playback, and complete effect catalogs are not implicit release requirements.

## Shader ownership and execution policy

Logical asset identities and typed frame data cross the core boundary. Backend/host integration owns compiled artifacts and caches, identified by shader revision, entry point, target and ABI. In-flight pipelines, descriptors and referenced images obey the existing completion/`retire` boundary.

Declare the execution profile and trust model. Texture access, storage writes, atomics, loops and multipass work need appropriate validation and resource/work bounds when exposed; successful Slang compilation alone does not establish safety. A host may select trusted assets or a narrower profile. This is not a claim that user-supplied GPU code is sandboxed.

Time-dependent looks request frames through host scheduling. Visibility and actual changes should guide redraw requests rather than adding an unconditional busy loop. Measure batch/pipeline switches, overdraw, draw calls, GPU time and resource memory on representative screens before adding caches or mandatory offscreen passes.

## Representative showcase

Grow one useful screen rather than a separate demo for every effect:

- An Inspector/Hierarchy-style control area demonstrates ordinary interaction.
- A card/dashboard area demonstrates gradient, shadow and border.
- An effect preview demonstrates analytic/SDF shapes and procedural fill as those capabilities land.

Capture a static frame and specified host-time frames; exercise parameter updates, resize and device scale. Make selected fallbacks visible and identifiable when a backend lacks a capability.

An existing application can supply the first card. A dedicated showcase is optional, and neither an Inspector dependency nor completion of the whole showcase blocks an independently useful Look feature. Samples demonstrate usability; contracts and the support matrix remain the sources of specification and implementation evidence.

## Verification and promotion

Follow [verification ownership](../guides/testing.md#look-and-effect-verification): affected contract tests, a small reference/image set and one representative consumer. Test built-in coverage numerically, shader failures explicitly and GPU behavior with actual rendering. Fix time, seed, uniforms, shader/asset identity and capture conditions for reproducible observations.

Use CPU comparisons where a corresponding implementation exists; declare tolerances and explicit fallbacks elsewhere. GPU-only effects do not require arbitrary CPU shader execution or universal pixel identity. Select visual/GPU checks under the existing CI tiers; expand coverage or introduce performance gates from measured regression risk, not an unbounded snapshot catalog.

Promote a slice by its visible result, affected contract and relevant evidence. Gradient, shadow, SDF, Slang and motion may be reordered or combined when that better serves an application. [Backlog](../roadmap/backlog.md#p0--styling-and-visual-quality) tracks candidates; [current work](../roadmap/current.md) changes only when work is selected.

Rendering details belong to [rendering](../architecture/rendering.md), time behavior to [animation](animation.md), implemented capabilities/limits to [support](../reference/support-matrix.md), and execution results to PR/CI. This proposal is not a second implementation-status inventory.
