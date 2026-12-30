# Current

## v0.13.0 candidate: Text, typography and editing foundations

Make mixed Latin and Japanese text readable, reliably editable and observable on the existing text and rendering boundaries, with bounded GPU resources and reproducible real-font evidence. The [text](../architecture/text.md), [input](../architecture/input.md) and [rendering](../architecture/rendering.md) pages own the contracts and the [fonts proposal](../proposals/fonts.md) the design; this page names only outcomes. Each slice is its own pull request.

The [Hierarchy / Inspector](../guides/inspector-hierarchy.md) is the reference application, with its names, long paths, Notes and Japanese editing. The [UI Kit](../guides/ui-kit.md) is the reference for typography, and the [Win32 Vulkan menu](../architecture/rendering.md#implemented-win32-vulkan-example-host) or the [game UI](../integrations/game-ui.md#reference-application) shows GPU text and DPI changes. No slice adds a demo of its own.

| Outcome | Remaining scope | Done when |
| --- | --- | --- |
| Real-font reference screens | The Inspector and the UI Kit measure and draw placeholder or fixed-cell text; both on a pinned [font profile](../architecture/text.md#implemented-in-process-font-profile), beside the placeholder runs that need no font | Both screens are captured with real fonts, offline and without system fonts |
| Unicode boundaries and line breaking | Grapheme clusters and Unicode word boundaries in place of scalar steps and the [simple word classes](../guides/text-editor.md#words); line breaking and Japanese rules beyond the bounded [menu wrapping profile](../architecture/text.md#implemented-menu-wrapping-profile), for left-to-right text | Conformance tests of a named Unicode version and mixed-text fixtures pass; no caret, selection or deletion splits a combining or emoji sequence |
| Shaping and caret geometry | Combining-mark and ligature fixtures and metrics on the [font shaper](../architecture/text.md#implemented-font-shaper), fallback that keeps a grapheme cluster in one face, and [caret geometry](../architecture/text.md#implemented-caret-geometry) inside real-font clusters | Measurement, paint, hit testing and selection agree on combining marks, ligatures and mixed Latin and Japanese text |
| Spacing, truncation and baselines | Letter spacing, a single-line ellipsis, and units of different sizes in [RichText](../guides/rich-text.md) aligned on their baseline | Narrow labels and paths in both reference screens truncate alike in C++ and `.kumihimo`, and semantics keeps the full text |
| Shared editing | Double-click word selection, scrolling inside the editor and while drag-selecting, a caret that blinks on the host clock, undo inside a field that any host can use and that acts before the host's own history, and the operating system's clipboard in the [Settings starter](../guides/settings-starter.md)'s window too, with live exchange checked in both | Long Notes are selected, edited, undone, rejected and copied through the shared path; only accepted changes make history |
| Japanese IME | Sessions with a physical Windows IME, clause decoration and the candidate window's place, on the implemented [composition](../architecture/input.md#implemented-ime-composition-state) | Conversion, selection replacement, commit and cancel are validated with a physical IME, with the candidate window beside the caret after scrolling and a DPI change |
| Text evidence | Font backend, version and scale in snapshot manifests; editing presentation in Replay and snapshot bundles; resolved face, fallback, missing glyphs, and cache and atlas use in the Inspector; real fonts and mixed Japanese text in the [benchmark suite](../guides/development.md#performance-benchmark-suite) | A bundle names what drew its text, a recording shows its caret and selection again, and shaping, layout, rasterization and upload costs are observable |
| Text reuse and glyph atlas | Reuse of shaping and layout when only color or the caret changes, and a persistent [glyph atlas](../proposals/fonts.md#dynamic-font-atlas) with bounded pages, uploads of what is new and safe eviction | Recorded workloads show fewer shapings, rasterizations and uploads in a warm frame, and no region is overwritten while a frame in flight reads it, also through eviction and a font replacement |

The last row starts from recorded real-font measurements. A cache that does not lower a measured cost is left out, and its candidate returns to the backlog with this page's criteria changed to match.

### Exit criteria

- The Inspector and the UI Kit show the selected behavior with pinned real fonts, and C++ and `.kumihimo` give equal logical results where both express it.
- CPU and Vulkan frames of one font backend and profile agree within declared tolerances. No pixel equality is claimed between font backends.
- The [support matrix](../reference/support-matrix.md) records the physical IME and GPU sessions with their limits.
- Editing replays on the host clock from recorded input. Candidate windows and clipboard contents are never reproduced implicitly, and protected text stays out of inspection, recordings and diagnostics.
- Cold and warm text workloads have recorded costs that two builds can compare, and resource limits and lifetimes have tests.
- Core-only, builtin and Advanced builds and their [installed packages](../proposals/installed-sdk.md#package-components) still pass their consumer checks.

Bidirectional text, complex scripts, color glyphs, Markdown and code editing are not selected.

Unselected candidates: [backlog](backlog.md).
Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
