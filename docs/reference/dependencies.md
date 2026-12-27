# Dependency policy

## Adopted foundation choices

- Core language: C++20, including defaulted equality, heterogeneous string lookup, and floating-point `std::from_chars`/`std::to_chars`. Toolchain compatibility evidence belongs in [support](support-matrix.md).
- Build: CMake 3.20 declared minimum, `kumihimo::core` library target, CTest for standalone checks. Declared requirements are distinct from configurations actually exercised in support. The optional [development presets](../guides/development.md#core-build-workflow) need CMake 3.21; their Ninja presets and `measure-core-ci.ps1 -Generator ninja` use the Ninja build tool with MSVC, found on PATH after the x64 developer environment is imported (Visual Studio's C++ CMake tools install one). Their sccache presets and `-CompilerCache sccache` additionally use [sccache](../guides/development.md#compiler-cache) as an opt-in compiler cache, found through `SCCACHE_PATH` or PATH and installed by the developer; manual Integration dispatches install sccache 0.20.1 with the `mozilla-actions/sccache-action` pinned to a full commit SHA. None of these is required to build the core.
- Serialization: a bounded in-repository JSON reader/writer in `src/ui/serialization.cpp`, no parser dependency or runtime filesystem access. Encoding policy is in [JSON v1](../../formats/kumihimo-ui/README.md).
- Acquisition: no automatic network fetches. The only vendored library is [stb_truetype](#adopted-text-choices), a single header committed under `third_party/stb`. Core-only builds are offline once the host C++ toolchain/CMake are installed, without graphics SDKs or external fonts. CMake/CTest and compiler tools are build/development requirements, not runtime dependencies.
- Release automation: GitHub-hosted runners with `actions/checkout`, `actions/upload-artifact` and `actions/download-artifact` pinned to full commit SHAs in the [release workflow](../../.github/workflows/release.yml); the GitHub CLI preinstalled on hosted runners publishes releases. These are repository infrastructure, not build or runtime dependencies. The runner's toolchain is whatever its image provides; it is not a validated configuration until its results are recorded in support.

Optional Vulkan and text tools/libraries are adopted below. [Third-party notices](../../THIRD_PARTY_NOTICES.md) records their upstream licenses. No SDK or library binaries, compiler, or external image assets are vendored; the stb_truetype header and the [text fixture fonts](#adopted-text-choices) are the only third-party files in the repository. The only redistributed binaries are the static HarfBuzz and FreeType libraries of the [fonts archive](#adopted-text-choices).

## Adopted Vulkan choices

| Dependency | Owner and purpose | Constraint and acquisition | License and runtime use |
| --- | --- | --- | --- |
| Vulkan headers and loader import library | Optional `kumihimo::vulkan`, explicit C API device/command integration | Installed Vulkan SDK, CMake `find_package(Vulkan 1.3 REQUIRED)`; explicit include/library cache overrides permitted; the platform thread library through `find_package(Threads)`; runtime device API >= 1.1 | Selected SDK 1.4.350.0 headers and upstream loader are Apache-2.0; host provides its system Vulkan loader/driver at runtime |
| Slang `slangc` | Vulkan shader build only | Pinned compiler 2026.8, found locally or via `KUMIHIMO_SLANGC`; configure rejects a different version; emits SPIR-V 1.3 | Apache-2.0 WITH LLVM-exception; no Slang runtime link or compiler distribution |
| Khronos validation layer / SPIR-V Tools | GPU fixture diagnostics and artifact verification only | Installed SDK tooling, validation layer required by GPU fixture; tools are not linked into core | Apache-2.0; development-only, not a backend runtime requirement |
| Windows SDK / Win32 | `kumihimo_vulkan_menu` example host, window/pointer/keyboard/DPI/surface ownership and XInput/DirectInput gamepad polling | Existing host toolchain SDK; per-monitor-v2 DPI APIs (Windows 10 1703 or newer); XInput 1.4 through the SDK's `xinput` import library; DirectInput 8 through `dinput8` and `dxguid` for the bounded DualSense adapter; built only with the Vulkan option and examples on Windows; no GLFW/SDL or new window framework selected | Microsoft SDK terms apply; platform APIs remain in the example host |

The backend option defaults OFF and performs no Vulkan/Slang discovery then. With it ON, installed tools are used without downloads. This optional module requires CMake >= 3.23 for [SDK version discovery](https://cmake.org/cmake/help/v3.23/module/FindVulkan.html); the core retains its declared 3.20 floor. [Rendering](../architecture/rendering.md#implemented-vulkan-primitive-boundary) owns target, color, image, synchronization and lifetime rules; [development](../guides/development.md#optional-vulkan-workflow) owns shader output paths and commands. Actual SDK/compiler/GPU/layer combinations are recorded only in [support](https://github.com/animu-sphere/kumihimo/blob/cf86d0992d0f81f606b557e46ad0ddcba758eaf7/docs/reference/support-matrix.md#vulkan-primitive-evidence--2026-10-05). Win32 is an example-host choice, not a core platform requirement or a native-host support claim.

## Adopted text choices

| Dependency | Owner and purpose | Constraint and acquisition | License and runtime use |
| --- | --- | --- | --- |
| HarfBuzz | Optional `kumihimo::fonts`, [font shaper](../architecture/text.md#implemented-font-shaper) shaping and face parsing | Exactly 10.2.0: configure reads `hb-version.h` and rejects another version, because shaping fixtures are exact. Found with `find_package(harfbuzz CONFIG)` from an existing installation; the build fetches nothing. Recorded acquisition: vcpkg classic mode, `harfbuzz[core]` port `10.2.0#3`, consumed through the vcpkg toolchain file | MIT ("Old MIT"); runtime library of the optional module (a DLL with dynamic vcpkg triplets) |
| FreeType | Optional `kumihimo::fonts`, shared face admission and [grayscale glyph rasterization](../architecture/text.md#implemented-grayscale-raster-and-cache-contract) | Exactly 2.13.3 through `find_package(Freetype 2.13.3 EXACT)` and a runtime version check; `freetype[core]` (no brotli/bzip2/png/zlib) from the same existing acquisition. Direct private link of the fonts module, with no core discovery | FreeType License, selected from `FTL OR GPL-2.0-or-later`; distributed binaries must credit the FreeType Project in their documentation |
| stb_truetype 1.28 | `kumihimo::fonts_builtin`, the [builtin font shaper](../architecture/text.md#implemented-builtin-font-shaper)'s face parsing, glyph mapping, kerning and rasterization | The unmodified `stb_truetype.h` of upstream commit `9f755b604db3492df2cbeb39bf84b81e3e3932e3` (`nothings/stb`), SHA-256 `428cfe93520f2aed5e413a220b0db5bba5b17e2ebe5a64e4a8efa9eeeb67ec5f`, committed under [third_party/stb](../../third_party/stb/README.md) with its update procedure. Compiled into the library with `STBTT_STATIC`, so it exports no symbol; no discovery or download | MIT or public domain (Unlicense), at the user's choice; Kumihimo uses it under MIT. Compiled into distributed libraries, so binary distributions carry its notice |
| Inter 4.1 | `kumihimo::default_fonts`, the [default fonts](../architecture/text.md#implemented-default-fonts)' proportional face: Regular (400) and SemiBold (600) | Unmodified static TTFs `extras/ttf/Inter-Regular.ttf` and `extras/ttf/Inter-SemiBold.ttf` of the `v4.1` release archive of `rsms/inter`, committed under [third_party/fonts](../../third_party/fonts/README.md), whose [manifest](../../third_party/fonts/manifest.json) records each file's size and SHA-256 and the archive's; the build checks both and compiles the files in | OFL-1.1 with no Reserved Font Name; the first fonts Kumihimo redistributes outside test fixtures, under [font licensing](#font-licensing). Compiled into distributed libraries with their license text, which installs beside them |
| JetBrains Mono 2.304 | `kumihimo::default_fonts`, the default monospaced face: Regular (400) and Bold (700) | Unmodified static TTFs `fonts/ttf/JetBrainsMono-Regular.ttf` and `fonts/ttf/JetBrainsMono-Bold.ttf` of the `v2.304` release archive of `JetBrains/JetBrainsMono`, recorded and checked through the same manifest | OFL-1.1 with no Reserved Font Name; distributed like Inter |
| Noto Sans JP 2.004 pack | `kumihimo::default_fonts`' optional [Japanese pack](../architecture/text.md#implemented-japanese-font-pack): Regular (400) and Bold (700); the CJK release has no SemiBold | Unmodified `NotoSansJP-Regular.otf` and `NotoSansJP-Bold.otf` (CFF outlines, Japanese subset) of the `Sans2.004` release asset `16_NotoSansJP.zip` of `notofonts/noto-cjk`, committed under [third_party/fonts](../../third_party/fonts/README.md) and recorded in the same manifest with `"pack": "japanese"`; not compiled in: the library carries their sizes and SHA-256, which registration checks | OFL-1.1 with no Reserved Font Name; copyright Adobe, "Noto" a Google trademark. Redistributed as application assets, installed with `KUMIHIMO_INSTALL_JAPANESE_FONTS` beside their license text |
| Noto Sans 2.015 | Latin [fixture font](../../tests/fixtures/fonts) (TrueType outlines) | Unmodified `NotoSans/unhinted/ttf/NotoSans-Regular.ttf` from release `NotoSans-v2.015` of `notofonts/latin-greek-cyrillic`, SHA-256 `f3961a9cde016d41a4879aecda1474d3a36d6bf54fa0e4643de029cc2248b0e8` | OFL-1.1 with no Reserved Font Name; license text beside the font; test data, not a bundled default |
| Noto Sans JP 2.004 | Japanese fixture font (CFF outlines, Japanese subset) | Unmodified `Sans/SubsetOTF/JP/NotoSansJP-Regular.otf` at tag `Sans2.004` of `notofonts/noto-cjk`, SHA-256 `dff723ba59d57d136764a04b9b2d03205544f7cd785a711442d6d2d085ac5073` | OFL-1.1 with no Reserved Font Name; license text beside the font; test data, not a bundled default |

The release workflow's fonts archive [bundles](../guides/development.md#bundled-font-dependencies) static builds of both: `freetype[core]` and `harfbuzz[core]` for the `x64-windows-static-md` triplet (dynamic MSVC runtime), in vcpkg classic mode. Their ports come from vcpkg commit `41c447cc210dc39aa85d4a5f58b4a1b9e573b3dc`, whose ports are the versions above, as overlay ports of vcpkg commit `db20020a4860fff83f4345c0f67f24eba553b7d7`: the older commit's MSYS2 packages, which `vcpkg_fixup_pkgconfig` downloads, are no longer served, while the later commit's helper ports and package list are. The [release workflow](../../.github/workflows/release.yml) pins both commits. The archive carries their license texts under `share/kumihimo/licenses`, which satisfies HarfBuzz's notice condition for binary copies, and its installed notices state FreeType's credit; an application that ships them states that credit in its own documentation. A consumer of the other archive or of a source build still supplies both itself.

The `KUMIHIMO_BUILD_FONTS` option defaults OFF and performs no HarfBuzz or FreeType discovery then. Classic-mode vcpkg installs nothing during configure while the repository has no vcpkg manifest; adding one would make configuration fetch dependencies and requires a new decision. Other acquisitions are acceptable when they provide the pinned versions, a `harfbuzz::harfbuzz` CMake package, and `Freetype::Freetype`; their runtime libraries must be locatable by the tests. Fixture and default fonts are committed byte-identical to upstream and marked binary in `.gitattributes`. Changing HarfBuzz, FreeType, or a fixture font requires reviewing/re-deriving the affected [font shaper checks](../../tests/text/font_shaper_tests.cpp) and [small raster references](../../tests/fixtures/glyphs/README.md), and a new record here. [Development](../guides/development.md#optional-fonts-workflow) owns the commands; validated combinations are recorded only in [support](https://github.com/animu-sphere/kumihimo/blob/cf86d0992d0f81f606b557e46ad0ddcba758eaf7/docs/reference/support-matrix.md#font-shaper-evidence--2026-10-06).

## Module boundaries

| Module | Candidate requirements | Boundary |
| --- | --- | --- |
| Core UI/style/layout/input and common contracts | C++ standard library; optional fmt if justified | No GPU SDK, browser, engine/editor SDK, or font implementation dependency |
| Text implementation | Adopted HarfBuzz/FreeType above; ICU/equivalent only if needed | Public text/layout contracts hide implementation types |
| Shader build | Adopted Slang compiler above | Build tool below the rendering boundary; not an authoring/runtime language requirement |
| Vulkan backend | Adopted Vulkan SDK/toolchain above | SDK types remain within the concrete backend and host integration |
| CPU reference backend | C++ standard library; ISA-specific SIMD paths optional beside the scalar reference | No GPU SDK, window, or image encoder; presentation and encoding stay in hosts and tooling |
| WebGPU backend | Implementation/toolchain to evaluate | Later module; no current WGSL, browser, or WASM claim |
| Web host / WASM bridge | Compiler/packager and browser facilities to evaluate under [Web host](../proposals/web-host.md) | DOM, browser editing, JS bindings and worker APIs stay in optional host adapters |
| Inspection/testing/agent tooling | In-repository PNG encoder and `kumihimo_snapshot` CLI in the [`kumihimo::snapshot` tooling library](../architecture/inspection.md#implemented-snapshot-bundle-tooling), C++ standard library only, behind `KUMIHIMO_BUILD_TOOLS`; the optional [`kumihimo::agent_rpc`](../architecture/agent-api.md#implemented-json-rpc-adapter) uses the core's own JSON reader and no RPC library | No agent SDK, transport server or image encoder required by core; production can exclude development facilities |
| Example host | Win32 [Vulkan menu host](../architecture/rendering.md#implemented-win32-vulkan-example-host) | Window ownership remains outside the UI core and the backend library |
| Additional authoring frontends | Compiler/parser to evaluate after IR stabilization | Runtime IR remains independent of source syntax; JSON v1 uses the adopted in-repository parser |

OpenUSD, Chromium/WebView, a JavaScript VM, Qt, and large application frameworks are not foundational dependencies. Optional adapters must not introduce them transitively into core-only consumption.

## Proposed localization choices

[MessageFormat 2](https://www.unicode.org/reports/tr35/tr35-messageFormat.html) is the structured-message design reference under [localization](../architecture/localization.md#proposed-semantic-message-values); selecting an implementation and catalog container is a separate adoption decision. [ICU4X](https://github.com/unicode-org/icu4x) is a candidate for modular locale/formatting/Unicode data services, with ICU or equivalent implementations evaluated against the same boundary. ICU4X's modular code and pluggable locale data suit an evaluation of bounded data subsets; this does not select a Kumihimo dependency or establish coverage.

Evaluate C++ integration/FFI and build acquisition, code/data size, required locale/Unicode/formatting features, fallback/missing-data diagnostics, data generation and version identity, licensing, and reproducibility with fixed fixtures. Message formatting and text Unicode services may share data without sharing widget APIs or importing implementation types into core. Declare code and data requirements separately; require no automatic fetch or mandatory Rust/locale SDK for core-only builds. Adopt versions and acquisition only through the process below, with configuration evidence in [support](support-matrix.md).

## Adoption requirements

For each adopted dependency, record the owner module, purpose, pinned or constrained version, license/redistribution terms, acquisition method, and tested toolchain/platform combinations. Explain whether it is needed at build time, application runtime, or only for development.

Prefer independently selectable modules. A core-only build must configure, build, and test without GPU or text implementation SDKs. Do not silently fetch large dependencies as a side effect of unrelated targets.

Fonts, icons, and example images also need provenance and redistributable license records. Add third-party notices when actual assets or libraries are introduced; candidate names here do not imply redistribution.

## Font licensing

Kumihimo provides the mechanism for using fonts, not rights to them. The font engine and font licenses stay separate:

- Kumihimo guarantees only technical handling of supported formats: loading, shaping, layout, rasterization, glyph caching, and GPU drawing.
- Kumihimo grants no right to redistribute, embed in applications or games, serve as webfonts, use on servers or cloud rendering, convert, or subset a third-party font. Licenses often treat these as separate rights; Kumihimo does not infer them.
- The repository and any Kumihimo distribution contain only fonts whose licenses permit redistribution with Kumihimo, such as OFL, with provenance recorded in [third-party notices](../../THIRD_PARTY_NOTICES.md). These serve examples, CI, and snapshot fixtures.
- Commercial fonts and fonts with unclear terms are never bundled. They enter only as [application or user fonts](../architecture/text.md#proposed-font-sources-and-selection); the application developer or user verifies the applicable license.

User-facing documentation for font loading should carry a notice equivalent to:

> Kumihimo can load supported third-party font files, including commercial fonts. Kumihimo does not grant any rights to redistribute, embed, serve, convert, subset, or otherwise distribute those fonts. Developers are responsible for complying with the applicable font license.

A later packaging step may record font asset metadata (source, family, license identifier, attribution, redistribution status) and warn when a font marked non-redistributable is packaged. Such metadata assists developers; it does not certify license compliance.

## Decisions still required

- Additional compiler/toolchain validation and optional-module dependency acquisition.
- Text: an emoji fixture font, further fixture faces needed by fallback/weight tests, and an MSDF generation implementation (library or in-repository) when MSDF glyphs are scheduled. HarfBuzz/FreeType for other platforms or triplets need their own records.
- Deployment/redistribution policy for packaged native hosts and future SDK/compiler upgrades.
- Explicit JSON version migrations and expanded property schemas, when a consumer requires them.

Record final choices here and validated combinations in the [support matrix](support-matrix.md). Hydra-merlin's pins are reference-project choices and must not be copied as Kumihimo validation evidence.
