# Fonts and default typography

> Proposed design, not yet implemented. Type, target and option names below are candidates, not current APIs; each slice checks them against the existing ones when it starts. The [backlog](../roadmap/backlog.md#unscheduled--fonts-and-default-typography) orders the work; [text](../architecture/text.md) owns the implemented contracts this page builds on.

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
| Basic shaping and rasterization without external libraries | None | The [builtin backend](#builtin-backend) |
| Registry and resolver | Faces, fallback stacks, [families and logical aliases](../architecture/text.md#implemented-family-and-logical-alias-selection) inside `FontShaper`; sealed [profiles](../architecture/text.md#implemented-in-process-font-profile) | A registry shared by every backend, and [font roles](#font-roles-and-themes) that carry a size |
| Glyph cache | [`GlyphCache`](../architecture/text.md#implemented-grayscale-raster-and-cache-contract) in core | Variation, hinting and render-mode keys when those policies become configurable |
| Atlas | [Frame-local glyph atlas](../architecture/rendering.md#implemented-frame-local-glyph-atlas) | Persistent pages, the [performance candidate](../roadmap/backlog.md#render-preparation-and-gpu-resources) |
| Determinism | [Font profile JSON v1](../architecture/text.md#implemented-font-profile-json-v1), identified by digest in [Replay](../architecture/replay.md#implemented-replay-json-v1) | Backend identity once a second backend exists |
| Installed package | The `fonts` [package component](installed-sdk.md#package-components); the consumer supplies HarfBuzz and FreeType | A [self-contained archive](#binary-sdk) |
| Bundled fonts | None; Noto Sans and Noto Sans JP are [test fixtures](../reference/dependencies.md#adopted-text-choices) | The [default fonts](#default-fonts) |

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

Minimal needs no external font library. stb_truetype is vendored at a pinned version with its license and an update procedure; this would be the repository's first vendored library and needs a [dependency decision](../reference/dependencies.md#proposed-font-choices). It implements the existing `TextShaper` and `GlyphRasterizer` contracts, so layout, paint and the glyph cache do not change.

The basic shaper maps characters to glyphs and applies advances; it does not promise complete support for complex scripts. Displaying basic Japanese and bundling a Japanese font are separate questions. stb_truetype is not a sandbox: untrusted fonts need input size limits and error handling on every backend.

## Default fonts

The default configuration mixes **Inter**, **JetBrains Mono** and **Noto Sans JP**. Font choice stays independent of the backend, so Minimal, Standard and Advanced resolve the same logical roles.

| Font | Initial weights | Distribution | Use |
| --- | --- | --- | --- |
| Inter | Regular (400), SemiBold (600) | Embedded in the standard fonts | Buttons, menus, tabs, body text, headings |
| JetBrains Mono | Regular (400), Bold (700) | Embedded in the standard fonts | Code, logs, numbers, profiler, Inspector |
| Noto Sans JP | Regular (400), SemiBold (600) | Optional Japanese font pack | Japanese and mixed Latin/Japanese text |

Prefer static TTF files for the Latin fonts at first. If only a variable font is available, generate fixed instances or validate variable-font support in the backend first. UI text defaults to 14 logical px and monospaced text to 13; themes change sizes, and glyphs rasterize for the current DPI.

### Font roles and themes

| Role / token | Initial face | Size (logical px) |
| --- | --- | ---: |
| Default / `font.ui` | Inter Regular | 14 |
| Heading / `font.heading` | Inter SemiBold | 18 |
| Caption / `font.caption` | Inter Regular | 12 |
| Monospace / `font.mono` | JetBrains Mono Regular | 13 |
| Numeric / `font.numeric` | JetBrains Mono Regular | 13 |
| Icon / `font.icon` | Icon face registered by the application | Theme-defined |

Widgets name theme tokens, never physical fonts. A role resolves through the existing [logical aliases](../architecture/text.md#implemented-family-and-logical-alias-selection) plus a size, using [theme variables](../architecture/styling.md); the roles replace the candidate alias names under [font sources](../architecture/text.md#proposed-font-sources-and-selection). Numeric columns keep fixed-width digits. Noto Sans JP is not monospaced, so Japanese inside a code column does not keep a cell grid; an editor that needs exact cells designs its own CJK monospace policy. The basic shaper does not apply JetBrains Mono's code ligatures, and Advanced disables them by default in code editing with an explicit opt-in.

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
  fonts                     # embedded Inter and JetBrains Mono
  font-packs/japanese       # Noto Sans JP, optional external asset
  licenses/fonts/           # license and copyright notices of the adopted files
  font-manifest             # version, source, SHA-256, face, weight
```

The standard fonts work offline immediately. The Japanese pack ships as a separate SDK archive or as an application asset; nothing downloads it at run time. A configuration that disables the embedded fonts and registers its own stays available.

All three families are candidates under SIL OFL 1.1. Before adoption, check each selected file's license text, copyright notice, Reserved Font Names and modification and subsetting terms, and keep the fonts' licenses separate from Kumihimo's Apache-2.0, as [font licensing](../reference/dependencies.md#font-licensing) requires. Pin upstream URL, version and SHA-256 so the generated data is reproducible. Measure raw, compressed-SDK and runtime-memory sizes once the files are chosen; no size limit is set yet.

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
| `kumihimo::fonts_builtin` | Vendored stb_truetype |
| `kumihimo::fonts` | HarfBuzz and FreeType, as today |

The existing `fonts` component and target stay; further targets follow the naming and granularity of the existing [package components](installed-sdk.md#package-components). `kumihimo::fonts` splits into FreeType and HarfBuzz targets only for the Standard profile.

```cmake
# Candidate usage, not a current API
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

Ship a core and builtin SDK first, then an Advanced SDK. The Advanced SDK's first candidate carries static FreeType and HarfBuzz libraries and resolves them through CMake imported targets. This reverses the installed SDK's current [non-goal](installed-sdk.md#non-goals) of bundling external dependencies, and answers its open question about the `fonts` component in archives.

Linking a static library `PRIVATE` to another does not merge their objects into one archive: the SDK provides every library the final link needs and the export metadata for them.

- Bundled and external (`find_dependency()`) resolution are distinct, and one consumer never mixes them.
- The package uses relative paths and exports no absolute path of the build machine.
- Debug and Release, MSVC runtime (`/MD`, `/MT`), architecture and compiler ABI compatibility are stated.
- A shared-library configuration, if offered, also manages DLL placement, runtime search paths and redistribution terms.
- The SDK carries third-party licenses, notices, dependency versions and build settings.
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
| Grapheme segmentation | Caret, deletion and selection based on UAX #29 |
| Bidirectional text | UAX #9 as a separate work item |
| Line breaking | UAX #14 and Japanese line-break rules in stages, beyond the [menu wrapping profile](../architecture/text.md#implemented-menu-wrapping-profile) |
| Font fallback | Respects clusters and scripts; never splits combining sequences |
| IME | Composition range, candidate position, commit and cancel integrated with host input |
| Emoji and color glyphs | A limited set of formats; unsupported formats are stated |

Choose a Unicode library by comparing the needed features with distribution size. Adopting HarfBuzz does not solve these. [International text layout](../architecture/text.md#proposed-international-text-layout) and the [editing boundary](../architecture/input.md#proposed-editing-ime-and-clipboard-boundary) own the contracts.

## `.kumihimo`, themes and Inspector

Declarative UI names logical families or tokens, never a font file path or a backend. Themes and the font registry resolve them with the same metrics as the C++ API, and hot reload advances the registry revision.

The Inspector shows the resolved face, fallback, missing glyphs, glyph cache hits and misses, atlas usage, and shape, rasterize and upload times, reusing the [Performance Inspector](performance-inspector.md) measurements.

## Deterministic fonts

A snapshot manifest records font file hashes, backend and version, size and DPI, hinting, shaping features and fallback order, extending the [deterministic font profile](../architecture/text.md#proposed-deterministic-font-profile). OS and backend differences are never accepted implicitly.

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

Each slice is an independent pull request; the [backlog](../roadmap/backlog.md#unscheduled--fonts-and-default-typography) orders them. Where FreeType or HarfBuzz already provides something, a slice separates, distributes and verifies it instead of reimplementing it. SDK dependency resolution goes first, and adding the builtin backend must not delay the Advanced SDK.

| Slice | Priority | Content | Done when |
| --- | --- | --- | --- |
| F1 | P0 | SDK dependency resolution | An external project builds each offered profile from the extracted SDK alone |
| F2 | P0 | Builtin backend | Basic UI draws without FreeType or HarfBuzz; existing `fonts` behavior does not regress |
| F3 | P1 | Font registry, roles, Inter and JetBrains Mono, Japanese pack | The [acceptance](#acceptance) criteria and ownership tests pass |
| F4 | P1 | Dynamic atlas and caches | First-miss generation, reuse and GPU lifetime are verified |
| F5 | P1 | FreeType and HarfBuzz hardening | Complex shaping fixtures and metrics are verified on the existing implementation |
| F6 | P1 | Snapshot and Inspector | Backend metadata, pinned fonts and measurements are observable |
| F7 | P2 | Unicode editing, BiDi, IME | Cluster operations, mixed direction and composition have tests |
| F8 | P2 | Advanced rendering | Color glyphs, variable fonts and SDF/MSDF where needed |

## Open questions

- How much the basic shaper does beyond character mapping and advances: `kern` pairs, the menu wrapping profile, combining marks.
- Whether the embedded fonts compile into the library as data or install as asset files under the [runtime asset](installed-sdk.md#runtime-assets) rule.
- Whether the 14 px role default replaces the current 16-unit [default text style](../architecture/styling.md), which would change existing layouts and fixtures.
- Whether Inter and JetBrains Mono releases provide static TTF files at the selected weights.
- The Japanese pack's format: a separate SDK archive, an application asset, or both.

## Non-goals and risks

Not in the first stages: complete typesetting, an own OpenType engine, managing every OS font, all of Unicode, and pixel parity across backends.

Risks to manage: double maintenance of builtin and Advanced backends, licenses, ABI, parsing untrusted fonts and GPU atlas synchronization. Untrusted fonts require input size limits, error handling and dependency updates on every backend.

## References

- [Dear ImGui fonts](https://github.com/ocornut/imgui/blob/master/docs/FONTS.md) and its [FreeType integration](https://github.com/ocornut/imgui/tree/master/misc/freetype)
- [FreeType](https://freetype.org/), [HarfBuzz](https://harfbuzz.github.io/)
- [UAX #29 segmentation](https://www.unicode.org/reports/tr29/), [UAX #9 bidi](https://www.unicode.org/reports/tr9/), [UAX #14 line breaking](https://www.unicode.org/reports/tr14/)
- Upstream fonts (versions not selected): [Inter](https://github.com/rsms/inter), [JetBrains Mono](https://github.com/JetBrains/JetBrainsMono), [Noto Sans JP](https://github.com/notofonts/noto-cjk)
