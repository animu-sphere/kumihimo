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

Implemented in the shared primitives, so no widget asks for it: [fills](../architecture/rendering.md#implemented-analytic-fills), [borders and the edge they share with what lies beneath](../architecture/rendering.md#implemented-smooth-borders), [hard and inset shadows](../architecture/rendering.md#implemented-box-shadows) and [edge snapping](../architecture/rendering.md#implemented-edge-snapping). Further changes to edges keep these decisions:

- **Keep the 4x4 sample grid as the reference.** The CPU and Vulkan renderers agree on it within declared tolerances. Derivative-width distance coverage (`fwidth`) differs between devices and has no CPU equivalent, so it is not a candidate. Another method replaces the grid only where its quality and GPU cost measure better.
  - *Candidate.* Exact edge coverage takes the area that a straight edge cuts from the pixel square, from the distance to the edge and the known transform. It needs no `fwidth`, so the CPU can evaluate the same formula. A box multiplies the shares of its two axes, a rounded corner uses the distance to its arc, and a border or solid stroke subtracts its hole.
  - *Quality.* Measured offline on 60 random boxes per case, against a 32x32 grid. The candidate's RMS error is 0.003 to 0.024 of a pixel against the 4x4 grid's 0.025 to 0.081, and its worst pixel is off by 0.11 against 0.17. A plain distance ramp was off by up to 0.25 at sharp corners; there the candidate stays within 0.02. The total ink of a stroke 0.35 pixels wide is off by up to 2.5% against 30%. Only dots of 2 to 6 pixels lose: up to 8% of their ink against 5%.
  - *GPU cost.* One submission in turn per shader, as a share of the 4x4 grid's time (median of paired frames of bee76a1e's renderer, Release, placeholder text). The optimized grid tests once whether a pixel lies wholly inside and steps its samples from the center; its images are identical to today's.

    | Scene | RTX A5000: optimized grid | RTX A5000: candidate | Ryzen 7950X graphics: optimized grid | Ryzen 7950X graphics: candidate |
    | --- | --- | --- | --- | --- |
    | UI Kit launch screen at 1x, 1.5x, 2x | 0.96, 0.95, 0.94 | 0.58, 0.60, 0.62 | 0.93, 0.89, 0.88 | 0.60, 0.64, 0.67 |
    | Bordered 28-unit boxes, upright and turned | 0.99, 0.97 | 0.30, 0.25 | 0.98, 0.97 | 0.25, 0.22 |
    | Rings 1.5 and 12 units wide | 0.99, 0.96 | 0.23, 0.29 | 0.98, 0.97 | 0.22, 0.30 |
    | 230-unit fills | 0.86 | 0.65 | 0.68 | 0.58 |

    On the integrated GPU the launch screen at 2x drops from 18.9 ms to about 12.7 ms.
  - *Not adopted yet.* Adopting it changes the CPU reference and every recorded image with a smooth edge. Dashes, ellipses, paths, hard shadows and layer masks were not tried and would keep the grid.
- **Keep geometry continuous.** Layout, hit testing, curves, transforms, scrolling and motion are never rounded to pixels. Snapping is limited to straight axis-aligned edges at paint time.
- **Spend samples only at edges.** Pixels wholly inside a shape skip the grid with an exact test that leaves the result unchanged.
- **No full-screen method.** FXAA blurs text and thin lines; supersampling the whole frame is only for making comparison images. Hardware MSAA waits for a mesh or path consumer that the sample grid cannot serve. Glyph rasterization does not change.

A change is judged on the UI Kit's [edge board](../guides/ui-kit.md#edge-board), on light and dark and at every scale it records, and by timings of the [benchmark suite](../guides/development.md#performance-benchmark-suite) before and after.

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

Proposed: an effect on a subtree declares its input textures, its output bounds and its fallback, and draws within the budget of the layers it uses. Standard masks and filters have a CPU reference. A custom effect is one pass over the rendered subtree; several passes, history and compute need their own contract for dependencies and synchronization first.

The [remaining effect and composition candidates](../roadmap/backlog.md#effects-and-composition) build on those surfaces. Choose them when they deliver useful visuals, defining surfaces, composition order, clip/transform interaction, alpha, resource budgets and completion-safe lifetime.

A render graph or broader material system is available when it simplifies those needs, rather than a prerequisite.

Static SVG icons are [implemented](../architecture/rendering.md#implemented-vector-paths) as `DrawPath` commands. Format compatibility, such as complete Lottie playback, and complete effect catalogs are not implicit release requirements.

## Shader ownership and execution policy

Logical asset identities and typed frame data cross the core boundary. Backend/host integration owns compiled artifacts and caches. In-flight pipelines, descriptors and referenced images obey the existing completion/`retire` boundary.

Proposed for reusable shaders, extending the digest checks and in-flight replacement that exist:

- **Shape, fill and effect stay separate contracts.** Combining a shape with a fill changes neither one's parameters, diagnostics or fallback.
- **A material instance is not an artifact.** An instance owns parameter values and resource bindings; instances of one compatible artifact share it and its pipelines, and changing one instance's values changes no other.
- **A cache key names everything that shapes the code**: the revisions of the source and its dependencies, entry point, target, compiler and its options, specialization, profile and ABI. The [artifact digest](../architecture/rendering.md#implemented-shader-parameter-reflection) and reflected declaration are checked before use, so a stale artifact is refused rather than drawn.
- **Compilation stays out of the render loop.** Core and the renderer need no Slang compiler. A host that composes shaders at runtime supplies one through an optional adapter, and a host without one uses artifacts built ahead or the declared fallback.
- **A failed candidate changes nothing.** A compile error, an incompatible declaration or a failed allocation is diagnosed and the accepted artifact keeps drawing.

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
