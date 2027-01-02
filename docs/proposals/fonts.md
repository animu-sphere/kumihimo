# Fonts and default typography

> Proposed design; the [installed fonts archive](../guides/development.md#bundled-font-dependencies), the [builtin font shaper](../architecture/text.md#implemented-builtin-font-shaper), the [default fonts](../architecture/text.md#implemented-default-fonts) [font roles](../architecture/text.md#implemented-font-roles) and the [Japanese pack](../architecture/text.md#implemented-japanese-font-pack) are implemented. Other type, target and option names below are candidates, not current APIs; each slice checks them against the existing ones when it starts. [Current](../roadmap/current.md) and the [backlog](../roadmap/backlog.md#p1--typography-and-text-editing) select the work; [text](../architecture/text.md) owns the implemented contracts this page builds on.

## Goal

Make text work without asking the application for anything, as Dear ImGui does, while keeping the HarfBuzz and FreeType path for products that need complex shaping and high-quality rasterization. An external SDK consumer should not have to resolve font dependencies or load a font before the first label appears. The first priority is that existing behavior keeps working and an external application can consume it; rendering quality, Unicode coverage and dynamic caching then grow in stages.

## Design rules

- **Core stays font-library free.** `kumihimo::core` sees no FreeType or HarfBuzz header, link dependency or type, as the [text invariants](../architecture/text.md#core-invariants) already require.
- **Separate responsibilities.** Font lookup, shaping, rasterization and atlas management stay behind separate interfaces.
- **One path.** C++ widgets, `.kumihimo` documents and the Inspector resolve fonts and lay out text through the same services and get the same metrics.
- **Offline by default.** The default configuration works without network access, and nothing fetches a font or library implicitly, at build time or at run time.
- **Self-contained advanced SDK.** A consumer that needs advanced text gets an SDK that already carries its dependencies.
- **Explicit invalidation.** A font, DPI or theme change states which layout and glyph caches it invalidates.
- **Reproducible.** Headless, snapshot and replay runs never depend implicitly on the operating system's fonts.

## Starting point

Most of the stack this direction describes already exists. Each slice reuses it and only adds what is missing.

| Responsibility | Today | Missing |
| --- | --- | --- |
| Shaper interface | [`TextShaper`](../architecture/text.md#implemented-boundary) in core | — |
| Headless shaping | [`PlaceholderTextShaper`](../architecture/text.md#implemented-boundary), no font data | A real-font headless profile is the [font profile](../architecture/text.md#implemented-in-process-font-profile) |
| Advanced shaping and rasterization | [`FontShaper`](../architecture/text.md#implemented-font-shaper): HarfBuzz 10.2.0 and FreeType 2.13.3 together in optional `kumihimo::fonts` | Complex-script fixtures and distribution |
| Basic shaping and rasterization without external libraries | [`BuiltinFontShaper`](../architecture/text.md#implemented-builtin-font-shaper) in `kumihimo::fonts_builtin`, over vendored stb_truetype, with the same families and aliases | — |
| Registry and resolver | Faces, fallback stacks, [families and logical aliases](../architecture/text.md#implemented-family-and-logical-alias-selection) in one registry both shapers share through `FontRegistrar`; [font roles](../architecture/text.md#implemented-font-roles) as theme variables; sealed [profiles](../architecture/text.md#implemented-in-process-font-profile) | — |
| Glyph cache | [`GlyphCache`](../architecture/text.md#implemented-grayscale-raster-and-cache-contract) in core | Variation, hinting and render-mode keys when those policies become configurable |
| Atlas | [Frame-local glyph atlas](../architecture/rendering.md#implemented-frame-local-glyph-atlas) | Persistent pages, the [dynamic font atlas](#dynamic-font-atlas) |
| Determinism | [Font profile JSON](../architecture/text.md#implemented-font-profile-json), identified by digest in [Replay](../architecture/replay.md#implemented-replay-json-v1) | Backend identity, now that two backends exist |
| Installed package | The `fonts` and `fonts_builtin` [package components](installed-sdk.md#package-components); the core archive carries `fonts_builtin`, and a second archive [bundles HarfBuzz and FreeType](../guides/development.md#bundled-font-dependencies) with `fonts` | The remaining [binary SDK](#binary-sdk) items |
| Bundled fonts | Inter and JetBrains Mono compiled into the [`default_fonts`](../architecture/text.md#implemented-default-fonts) library with a manifest and license texts, registered with their roles by `register_default_fonts`; the optional [Japanese pack](../architecture/text.md#implemented-japanese-font-pack) of Noto Sans JP files registered on top; Noto Sans and Noto Sans JP are also [test fixtures](../reference/dependencies.md#adopted-text-choices) | — |

## Components

```text
C++ widgets / .kumihimo / Inspector
                 |
          Text layout service
                 |
     Font resolver / font registry
                 |
        Text shaper (interface)
         |                 |
    Basic shaper       HarfBuzz shaper
         |                 |
          Positioned glyph runs
                 |
       Glyph rasterizer (interface)
         |                 |
    stb_truetype         FreeType
                 |
           Glyph cache
                 |
          Font atlas manager
                 |
       Draw list / GPU backend
```

| Responsibility | Content |
| --- | --- |
| Font registry | Owns font data, face IDs, styles and revisions |
| Font resolver | Family, weight and style; explicit fallback chains |
| Text shaper | Glyph IDs, advances, offsets and clusters from Unicode text |
| Text layout | Line breaking, measurement, wrapping, alignment and hit testing |
| Glyph rasterizer | Bitmap and metrics from a face and glyph ID |
| Glyph cache | Reuse of rasterized glyphs under a capacity limit |
| Font atlas | Packing, pages, dirty regions and texture updates |
| Renderer | Draws atlas references; never reads font files |

FreeType rasterizes and HarfBuzz shapes. HarfBuzz alone gives no bidirectional reordering, line-break rules, font fallback or editing behavior.

## Backend profiles

| Profile | Rasterizer | Shaper | Use |
| --- | --- | --- | --- |
| Headless | Placeholder, or a fixed real font through a profile | Fixed | CI and Replay |
| Minimal | stb_truetype | Basic | Debug UI, lightweight tools |
| Standard | FreeType | Basic | Good-quality simple text |
| Advanced | FreeType | HarfBuzz | Multilingual UI, editors |

Standard and Advanced are product choices, not necessarily separate libraries. Today's `kumihimo::fonts` is Advanced; Standard becomes its own target only when a consumer needs FreeType without HarfBuzz. The existing component keeps working and its internals separate behind the interfaces.

### Builtin backend

Minimal is the [builtin font shaper](../architecture/text.md#implemented-builtin-font-shaper): vendored stb_truetype behind the existing `TextShaper` and `GlyphRasterizer` contracts, so layout, paint and the glyph cache do not change. Its basic shaper maps scalars to glyphs, applies advances and pair kerning, keeps combining marks in their base's cluster and wraps under the menu profile; it promises no complex-script support. Displaying basic Japanese and bundling a Japanese font are separate questions. stb_truetype is not a sandbox, so the builtin backend serves fonts the application trusts; untrusted fonts need input size limits and error handling on every backend.

## Default fonts

The default configuration mixes **Inter**, **JetBrains Mono** and **Noto Sans JP**. Font choice stays independent of the backend, so Minimal, Standard and Advanced resolve the same logical roles.

| Font | Initial weights | Distribution | Use |
| --- | --- | --- | --- |
| Inter | Regular (400), SemiBold (600) | [Embedded](../architecture/text.md#implemented-default-fonts), release 4.1 | Buttons, menus, tabs, body text, headings |
| JetBrains Mono | Regular (400), Bold (700) | [Embedded](../architecture/text.md#implemented-default-fonts), release 2.304 | Code, logs, numbers, profiler, Inspector |
| Noto Sans JP | Regular (400), Bold (700); the CJK release has no SemiBold | Optional [Japanese pack](../architecture/text.md#implemented-japanese-font-pack) of files, release 2.004 | Japanese and mixed Latin/Japanese text |

Both Latin families ship static TTFs at these weights, and the embedded files are those. UI text defaults to 14 logical px and monospaced text to 13; themes change sizes, and glyphs rasterize for the current DPI.

### Font roles and themes

| Role / token | Initial face | Size (logical px) |
| --- | --- | ---: |
| Default / `font.ui` | Inter Regular | 14 |
| Heading / `font.heading` | Inter SemiBold | 18 |
| Caption / `font.caption` | Inter Regular | 12 |
| Monospace / `font.mono` | JetBrains Mono Regular | 13 |
| Numeric / `font.numeric` | JetBrains Mono Regular | 13 |
| Icon / `font.icon` | Icon face registered by the application | Theme-defined |

Widgets name theme tokens, never physical fonts. A role resolves through the existing [logical aliases](../architecture/text.md#implemented-family-and-logical-alias-selection) plus a size and weight, using [theme variables](../architecture/styling.md); [text](../architecture/text.md#implemented-font-roles) owns the implemented contract, which C++ and `.kumihimo` share. Numeric columns keep fixed-width digits. Noto Sans JP is not monospaced, so Japanese inside a code column does not keep a cell grid; an editor that needs exact cells designs its own CJK monospace policy. The basic shaper does not apply JetBrains Mono's code ligatures, and Advanced disables them by default in code editing with an explicit opt-in.

The standard theme uses the mixed set. An all-monospace developer theme is a later option, not part of the first implementation.

### Fallback and Japanese

- Default: Inter, then Noto Sans JP when registered, then the missing glyph.
- Monospace and numeric: JetBrains Mono, then Noto Sans JP when registered, then the missing glyph.
- Heading and other weights choose a fallback face of the matching weight where one exists.
- Without the pack, Latin UI still works and missing Japanese glyphs are diagnosable. A Japanese application ships the pack explicitly.
- Fallback respects clusters and resolves in a fixed order. OS font lookup is an explicit opt-in and is off in verification environments.
- Noto Sans JP does not cover all of CJK. Chinese, Korean and emoji are later, separate packs.

### Distribution and licensing

```text
Kumihimo SDK
  core                      # no font data required
  default_fonts             # Inter and JetBrains Mono compiled in (implemented)
  font-packs/japanese       # Noto Sans JP files, optional application asset (implemented)
  licenses/fonts/           # license and copyright notices of the adopted files (implemented)
  fonts/manifest.json       # version, source, SHA-256, face, weight (implemented)
```

The standard fonts work offline immediately. The Japanese pack ships as application assets: the library records its files' sizes and hashes, `KUMIHIMO_INSTALL_JAPANESE_FONTS` installs the files, and nothing downloads them at run time. A separate SDK archive for it is not built. A configuration that disables the embedded fonts and registers its own stays available.

All three families are under SIL OFL 1.1, with no Reserved Font Name in the adopted files; their licenses stay separate from Kumihimo's Apache-2.0, as [font licensing](../reference/dependencies.md#font-licensing) requires. The [manifest](../../third_party/fonts/manifest.json) pins upstream URL, version and SHA-256, so the embedded data is reproducible. The four Latin files are 1,383,112 bytes raw and 656,874 bytes deflated, and the Debug library holding them is 1.46 MB; the data is read-only and is not copied until a host registers a face. The two Japanese files are 9,189,476 bytes and stay outside the library. No size limit is set.

### Acceptance

- Without external fonts and offline, Latin UI text and fixed-width numbers display.
- With the Japanese pack, `日本語 UI / GPU 16.67 ms` displays without missing glyphs.
- C++ and `.kumihimo` font roles resolve to the same faces and metrics.
- Without the pack, missing glyphs and their diagnostics are stable.
- A font change invalidates layout and glyph caches correctly.
- The adopted files' licenses, hashes and sizes match the SDK manifest.
- Headless logical tests and real-font visual tests stay separate; visual tests pin backend, version, DPI and features.

## CMake and SDK

### Targets

| Target | Dependencies |
| --- | --- |
| `kumihimo::core` | No font library |
| `kumihimo::fonts_builtin` | Vendored stb_truetype, compiled in |
| `kumihimo::fonts` | HarfBuzz and FreeType, as today |

The existing `fonts` component and target stay; further targets follow the naming and granularity of the existing [package components](installed-sdk.md#package-components). `kumihimo::fonts` splits into FreeType and HarfBuzz targets only for the Standard profile.

```cmake
find_package(kumihimo CONFIG REQUIRED COMPONENTS fonts_builtin)
target_link_libraries(my_app PRIVATE kumihimo::core kumihimo::fonts_builtin)
```

### Source builds

- The builtin backend builds from repository sources alone.
- Advanced dependencies keep the [existing acquisition](../reference/dependencies.md#adopted-text-choices) (`find_package`, vcpkg); Conan or a vendored build is a separate decision.
- If FetchContent is ever offered, it is opt-in, pins versions and hashes, builds offline and reuses existing targets.
- An installed package configuration never fetches from the network.
- FreeType and HarfBuzz features stay limited to what is needed, avoiding cyclic dependencies; zlib, PNG, Brotli or ICU are managed only when an enabled feature needs them.

### Binary SDK

The Advanced archive [bundles](../guides/development.md#bundled-font-dependencies) static HarfBuzz and FreeType with the `fonts` component. Remaining:

- Architectures, compilers and a static MSVC runtime (`/MT`) beyond the one `/MD` Windows x64 MSVC archive.
- A shared-library configuration, if offered, also manages DLL placement, runtime search paths and redistribution terms.
- SDK size is measured and published, with font data, libraries and debug symbols measured separately.

## Text API and caches

Public types stay backend-neutral. Candidates such as a face ID, font instance, glyph ID, glyph run, text metrics and text cluster extend the [existing boundary](../architecture/text.md#implemented-boundary); FreeType's `FT_Face` and HarfBuzz's `hb_font_t` never appear in public APIs.

Shaper and rasterizer use the same font data, face index and variation axes. UTF-8 byte offsets and clusters stay linked for selection, caret and hit testing; a glyph ID is never a code point.

Caches distinguish at least:

- **Shape cache:** text, face and fallback revisions, size, direction, script, language, features.
- **Layout cache:** shape result, width constraint, line breaks, line height, alignment.
- **Glyph cache:** face, glyph ID, pixel size, DPI, variation, hinting, render mode and, where needed, subpixel phase.

Font addition, DPI change, theme change and font reload each define their invalidation. A changed string never rebuilds the whole atlas. Shape and layout reuse follow [incremental text invalidation](incremental-evaluation.md#proposed-incremental-text-invalidation).

## Dynamic font atlas

Following Dear ImGui's dynamic atlas, glyphs are generated on demand:

1. Shape the text into glyph runs.
2. Look up the glyph cache.
3. Rasterize only misses and place them in the atlas.
4. Upload the dirty regions.
5. The draw list refers to a drawable atlas generation.

Multiple pages, a capacity limit, eviction and optional prewarming follow. Regions or textures the GPU still reads are never overwritten or destroyed; relocation synchronizes with the Vulkan backend's frames in flight and protects old references with fences. Generation can stay synchronous at first; asynchronous generation follows measurements. The [glyph raster strategy](../architecture/text.md#proposed-glyph-raster-strategy) owns the page and placement rules this must keep.

## Unicode and text editing

| Feature | Direction |
| --- | --- |
| UTF-8 validation | Document how invalid sequences are handled |
| Grapheme segmentation | [Implemented](../architecture/text.md#implemented-grapheme-clusters) for the caret, deletion, selection and wrapping |
| Word boundaries | [Implemented](../architecture/text.md#implemented-word-boundaries) from UAX #29 with a Japanese tailoring; a dictionary is not planned |
| Bidirectional text | UAX #9 as a separate work item |
| Line breaking | [Implemented](../architecture/text.md#implemented-line-breaking) from UAX #14; looser Japanese rules, hanging punctuation and hyphenation stay open |
| Font fallback | [Implemented](../architecture/text.md#implemented-font-shaper) for clusters: one face draws a letter and its marks; choosing faces by script stays open |
| IME | Composition range, candidate position, commit and cancel integrated with host input |
| Emoji and color glyphs | A limited set of formats; unsupported formats are stated |

Segmentation and line breaking use tables generated for only what is needed and rules written in core, where logical editing lives; [dependencies](../reference/dependencies.md#adopted-text-choices) records the data and why no library was adopted. A library for bidirectional text, such as FriBidi, is a separate comparison and stays out of the public API. Conformance is claimed only for a named Unicode version and the tests that ran, with Japanese tailoring stated separately. Adopting HarfBuzz does not solve these. [International text layout](../architecture/text.md#proposed-international-text-layout) and the [editing boundary](../architecture/input.md#proposed-editing-ime-and-clipboard-boundary) own the contracts.

## `.kumihimo`, themes and Inspector

Declarative UI names logical families or tokens, never a font file path or a backend: a `.kumihimo` element already selects a [host-registered font name](../architecture/ui-model.md#implemented-kumihimo-views) with `font: <name>` and a theme [font role](../architecture/text.md#implemented-font-roles) with `font_role: <role>`, which resolve with the same faces and metrics as the C++ API. Hot reload advancing the registry revision remains proposed.

The Inspector already [names the faces](../architecture/inspection.md#implemented-font-observation) of the shown text, their fallback glyphs and missing characters, and [counts](../guides/performance-panel.md#parts) glyph cache hits and misses and atlas usage. It is to show shape, rasterize and upload times, reusing the [Performance Inspector](performance-inspector.md) measurements.

## Deterministic fonts

A snapshot manifest records its [font backend, version and device scale](../architecture/inspection.md#implemented-snapshot-bundle-tooling). It would also record font file hashes, hinting, shaping features and fallback order, extending the [deterministic font profile](../architecture/text.md#proposed-deterministic-font-profile). OS and backend differences are never accepted implicitly.

- Layout and semantic snapshots stay separate from pixel snapshots.
- Reproducibility is checked under the same fixed conditions. Pixel identity across GPUs, operating systems and backends is not promised.
- Each backend has its own reviewed golden images.
- Test fonts are redistributable and pinned.

## Verification

- Build, install and consumer tests for core-only, builtin and Advanced configurations.
- Move the installed directory, then configure, build and run a clean external project.
- Consumer tests of the bundled profile do not preinstall dependency development packages.
- Latin, Japanese, combining marks, Arabic, mixed direction and missing glyphs, each within its declared support.
- High DPI, varied font sizes, atlas overflow, font release, hot reload and several frames in flight.
- CPU time of shaping, rasterization and upload, atlas usage, cache hit rate, first frame and warm frames.
- Windows x64 MSVC remains the baseline, Linux is an added CI target, and macOS follows its support status, recorded in the [support matrix](../reference/support-matrix.md).

## Slices

[Current](../roadmap/current.md) and the [backlog](../roadmap/backlog.md#p1--typography-and-text-editing) own which parts are selected, their remaining scope and when they are done. This table only maps the slice numbers those pages use to the design here. A slice takes one or more pull requests. Where FreeType or HarfBuzz already provides something, a slice separates, distributes and verifies it instead of reimplementing it.

| Slice | Content | Design |
| --- | --- | --- |
| F4 | Dynamic atlas and caches | [Text API and caches](#text-api-and-caches), [dynamic font atlas](#dynamic-font-atlas) |
| F5 | FreeType and HarfBuzz hardening | [Backend profiles](#backend-profiles), [verification](#verification) |
| F6 | Snapshot and Inspector | [Deterministic fonts](#deterministic-fonts), [Inspector](#kumihimo-themes-and-inspector) |
| F7 | Unicode editing, BiDi, IME | [Unicode and text editing](#unicode-and-text-editing) |
| F8 | Color glyphs, variable fonts, SDF/MSDF | [Glyph raster strategy](../architecture/text.md#proposed-glyph-raster-strategy) |

## Open questions

- Whether the 14 px role default replaces the current 16-unit [default text style](../architecture/styling.md), which would change existing layouts and fixtures.

## Non-goals and risks

Not in the first stages: complete typesetting, an own OpenType engine, managing every OS font, all of Unicode, and pixel parity across backends.

Risks to manage: double maintenance of builtin and Advanced backends, licenses, ABI, parsing untrusted fonts and GPU atlas synchronization. Untrusted fonts require input size limits, error handling and dependency updates on every backend.

## References

- [Dear ImGui fonts](https://github.com/ocornut/imgui/blob/master/docs/FONTS.md) and its [FreeType integration](https://github.com/ocornut/imgui/tree/master/misc/freetype)
- [FreeType](https://freetype.org/), [HarfBuzz](https://harfbuzz.github.io/)
- [UAX #29 segmentation](https://www.unicode.org/reports/tr29/), [UAX #9 bidi](https://www.unicode.org/reports/tr9/), [UAX #14 line breaking](https://www.unicode.org/reports/tr14/)
- Upstream fonts: [Inter](https://github.com/rsms/inter), [JetBrains Mono](https://github.com/JetBrains/JetBrainsMono), [Noto Sans JP](https://github.com/notofonts/noto-cjk)
