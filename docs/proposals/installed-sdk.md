# Installed SDK (CMake package)

> Proposed design; nothing on this page is implemented. Kumihimo is consumed from source today through the [source-consumption workflow](../guides/development.md#source-consumption-workflow), and [support](../reference/support-matrix.md) records distribution as source only. The initial milestone is in [current work](../roadmap/current.md#installed-sdk); later slices are in the [backlog](../roadmap/backlog.md#unscheduled--installed-sdk).

## Goal

Let an independent C++ project use an installed Kumihimo through `cmake --install` and `find_package(kumihimo CONFIG REQUIRED)`, with the same public target names as `add_subdirectory` and FetchContent, without reaching Kumihimo's source or build tree and without knowing its internal structure. Source consumption stays supported and unchanged.

## Design rules

- **One target vocabulary.** `add_subdirectory`, FetchContent and `find_package` give the same `kumihimo::` names. Source builds select features with the existing `KUMIHIMO_BUILD_*` options; installed packages select them with `COMPONENTS`.
- **Backend neutral.** Finding or linking `kumihimo::core` searches for no Vulkan, Slang, HarfBuzz or FreeType, as the source consumer already checks.
- **Relocatable.** An installed prefix works after it is moved; nothing it contains names the source tree, the build tree or the machine it was built on.
- **Target based.** Usage requirements travel on targets. No global include directories, definitions or flags, and the host's `BUILD_TESTING`, `BUILD_SHARED_LIBS` and project ownership are never changed.
- **Minimal public surface.** Internal targets are not exported; transitive dependencies a static link needs are.
- **Explicit compatibility.** The minimum CMake, C++ standard, platforms, compilers and ABI conditions are stated where [support](../reference/support-matrix.md) and [dependencies](../reference/dependencies.md) own them; an install claims no binary compatibility beyond them.
- **No implicit acquisition.** Package configuration never downloads; a missing dependency is a diagnostic.

## Consumer interface

```cmake
find_package(kumihimo CONFIG REQUIRED)
add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE kumihimo::core)
```

```cmake
find_package(kumihimo CONFIG REQUIRED COMPONENTS vulkan fonts)
target_link_libraries(my_app PRIVATE kumihimo::vulkan kumihimo::fonts)
```

A component that requires core links it through its own interface, as the source targets already do.

| Target | Role | Package component |
| --- | --- | --- |
| `kumihimo::core` | Runtime, UI model, layout, style, input, commands, CPU renderer, inspection | Always loaded |
| `kumihimo::vulkan` | Vulkan backend | `vulkan` |
| `kumihimo::fonts` | HarfBuzz/FreeType text services | `fonts` |
| `kumihimo::snapshot` | Snapshot bundle tooling library | `tools` (later) |
| `kumihimo::snapshot_cli`, `kumihimo::view_cli` | The `kumihimo_snapshot` and `kumihimo_view` executables as imported targets | `tools` (later) |

Executables stay executables: they are imported executable targets, never libraries. `kumihimo::snapshot` already names the tooling library, so the CLIs take the `_cli` names of their build targets.

## Starting point

What an installed package has to account for, read from the build files and public headers.

### Targets

| Build target | Kind and option | Public include root | Link interface | Install concern |
| --- | --- | --- | --- | --- |
| `kumihimo_core` (`kumihimo::core`) | Library, always built; type follows `BUILD_SHARED_LIBS` | `include/` | None; `cxx_std_20`; `/utf-8` public under MSVC | Include directory is a plain source path; no install rules |
| `kumihimo_vulkan` (`kumihimo::vulkan`) | Library, `KUMIHIMO_BUILD_VULKAN`; needs CMake 3.23 | `backends/vulkan/include/` (includes `vulkan/vulkan.h`) | core and `Vulkan::Vulkan`, public | `find_dependency(Vulkan 1.3)`; primitive SPIR-V exists only in the build tree |
| `kumihimo_fonts` (`kumihimo::fonts`) | Library, `KUMIHIMO_BUILD_FONTS` | `modules/fonts/include/` | core public; `harfbuzz::harfbuzz`, `Freetype::Freetype` private | A static link exports both as link-only dependencies at their pinned versions; their runtime DLLs stay the host's |
| `kumihimo_snapshot` (`kumihimo::snapshot`) | Library, `KUMIHIMO_BUILD_TOOLS` | `tools/snapshot/include/` | core | Development tooling |
| `kumihimo_snapshot_cli`, `kumihimo_view` | Executables, `KUMIHIMO_BUILD_TOOLS` | — | core, snapshot | Tools, not link dependencies |
| `kumihimo_shader_parameter_manifest` | Build tool, Vulkan only, excluded from all | — | core | Run by the host shader functions below |
| `kumihimo_pch` | Object library for `KUMIHIMO_PRECOMPILE_HEADERS=std` | — | — | Never exported |

### Findings

- **Public headers.** Every header under `include/kumihimo` (and each module's `include/kumihimo/<module>`) is public; internal headers live beside the sources in `src/` and module directories. Public headers include only the standard library, other Kumihimo headers and, in the Vulkan module, `vulkan/vulkan.h`. No header is generated. Installing the include trees whole therefore matches the public surface.
- **Library type.** No symbol carries an export annotation, so a shared core is not a supported product: on Windows it would have no import library. The installed package is static until a shared library and ABI policy exists.
- **Compile requirements.** `cxx_std_20` is a public compile feature and `/utf-8` a public MSVC option, needed by consumers compiling headers with UTF-8 literals. Warning levels and `CXX_EXTENSIONS OFF` stay private to Kumihimo.
- **Configurations.** The MSVC runtime library follows CMake's default (`/MD`, `/MDd` for Debug), so a consumer must link the configuration that matches its own; Debug and Release installed into one prefix need distinct file names.
- **Version.** `VERSION` is the only version source and already becomes the project version; the package version file reads it from there.
- **Runtime assets of core.** None. Documents, `.kumihimo` views and replays are text or files the host names; `kumihimo_view schema` prints its schema from code.
- **Vulkan assets.** The renderer takes SPIR-V words from the host. The primitive shaders are compiled to `<build>/backends/vulkan/shaders/primitive.*.spv`, and the Vulkan menu reads them from that build path. The host shader functions `kumihimo_add_procedural_fill`, `kumihimo_add_custom_shape`, `kumihimo_add_shaped_fill` and `kumihimo_add_fragment_artifact` need `slangc`, the ABI `.slang` headers in `backends/vulkan/shaders`, `backends/vulkan/cmake/shader_parameters.cmake` and the manifest tool, all found through source-tree cache variables.
- **Text assets.** The Noto fonts are test fixtures, not a bundled default, and are not installed.
- **Licenses.** `LICENSE` and `THIRD_PARTY_NOTICES.md` are at the repository root.
- **Embedding.** Embedded configures already default tests, examples and tools OFF, and the [source consumer](../../tests/cmake/consumer/CMakeLists.txt) checks that core-only inclusion performs no Vulkan or Slang discovery and leaves the host's testing and project ownership alone.

## Design

### Install option

`KUMIHIMO_INSTALL` defaults ON for a standalone configure and OFF when embedded; a host can set it before inclusion. Install rules, `GNUInstallDirs` and `CMakePackageConfigHelpers` are used only when it is ON, in a dedicated `cmake/KumihimoInstall.cmake` included after the targets it installs. With it ON, configure rejects a shared core.

### Export and layout

Each library gets `$<BUILD_INTERFACE:...>`/`$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>` include directories and an `EXPORT_NAME` equal to its alias suffix, so the exported name and the source alias agree. Libraries take a Debug postfix. Each package component has its own export set and targets file.

```text
<prefix>/
  include/kumihimo/...
  lib/
    kumihimo_core.lib, kumihimo_cored.lib     (libkumihimo_core.a elsewhere)
    cmake/kumihimo/
      kumihimoConfig.cmake
      kumihimoConfigVersion.cmake
      kumihimoCoreTargets.cmake, kumihimoCoreTargets-<config>.cmake
      kumihimoVulkanTargets*.cmake, kumihimoFontsTargets*.cmake   (later)
  bin/                                        (tools, later)
  share/kumihimo/
    LICENSE, THIRD_PARTY_NOTICES.md
    shaders/, schemas/                        (when installed; later)
```

Directory names follow `GNUInstallDirs`.

### Package configuration and components

`kumihimoConfig.cmake` always loads core and then each requested component. For a component it checks that the component's targets file was installed, resolves its dependencies with `find_dependency` (required) or `find_package(... QUIET)` (optional components), includes the targets file and sets `kumihimo_<component>_FOUND`. Unknown and uninstalled components set `FOUND` false with a `kumihimo_NOT_FOUND_MESSAGE`, and `check_required_components` fails a required one; a missing optional component never fails the package. Repeated `find_package` calls in one configure are safe. Core-only consumers trigger no optional dependency search.

The version file starts with `ExactVersion`: 0.x releases make no compatibility promise. A versionless `find_package` implies no ABI guarantee.

### Dependencies

| Dependency | Installed package |
| --- | --- |
| Vulkan headers and loader | `find_dependency(Vulkan 1.3)` in the `vulkan` component |
| HarfBuzz, FreeType | `find_dependency(harfbuzz CONFIG)` and `find_dependency(Freetype 2.13.3 EXACT)` in the `fonts` component, for the static link |
| Slang | Build-time only for the backend's own shaders; host shader functions need it only when a host compiles shaders |
| CMake, compiler | The consumer's own; not recorded in the package |

Exported files name dependencies by imported target, never by absolute path, FetchContent directory or local SDK location.

### Runtime assets

The backend's primitive shaders are compiled at build time; the installed `vulkan` component either embeds their SPIR-V words in the library or installs them under `share/kumihimo/shaders` with a lookup the host gives a root to. Neither depends on the current directory or a build path. Compiling host shaders stays an opt-in feature of the package, and schemas, documents and fonts follow the same rule when one of them becomes an installed asset.

## Verification

Tests inside the source tree cannot show that an install works, so an independent consumer project checks it: build Kumihimo, install to a staging prefix, move the prefix, configure an isolated consumer against it alone, build it and run a smoke test. Each run uses fresh build directories and disables the user package registry so no other Kumihimo is found, and the installed export files are scanned for source and build paths.

| Check | Milestone |
| --- | --- |
| Core-only install, `find_package`, link and run | Initial |
| Consumer build with the source and build trees unreachable, after moving the prefix | Initial |
| Existing `add_subdirectory` and FetchContent consumers unchanged | Initial |
| Required, optional and unknown component behavior; version mismatch; repeated `find_package` | Initial |
| Debug and Release installed into one prefix, consumed with a multi-config generator | Initial |
| Vulkan and fonts, alone and together; configure and link without a GPU | Later |
| Shaders, schemas and CLIs used from a moved prefix | Later |
| Binary SDK archive extraction | Later |

## Slices

Each slice is an independent pull request. Slices 1 to 3 are the initial milestone; the rest follow demand.

| Slice | Content | Done when |
| --- | --- | --- |
| 1 | `KUMIHIMO_INSTALL`, `GNUInstallDirs`, core export, headers, licenses, Debug postfix, static-only guard | `cmake --install` writes the core library, headers and targets files, and the installed files name no source or build path |
| 2 | Package configuration, version file and component resolution with diagnostics | An isolated consumer finds and links `kumihimo::core` from a staging prefix |
| 3 | Relocation, both configurations in one prefix, component and version checks, CI and consumer guide | The initial checks above pass in CI and the guide documents installed consumption |
| 4 | `vulkan` and `fonts` components | Each installs and is found alone or together |
| 5 | Shaders, schemas, tools and license distribution | Nothing at run time needs the original tree |
| 6 | Binary SDK archives (CPack or equivalent) | Archives per supported environment with their verification |
| 7 | `.kumihimo` CMake integration | Documents compile incrementally at build time, with host tools separate from the target |
| 8 | vcpkg and Conan recipes | The same public targets through the package managers |
| 9 | Shared library and ABI contract | Exported symbols and a compatibility policy exist |

### `.kumihimo` CMake integration

```cmake
find_package(kumihimo CONFIG REQUIRED COMPONENTS vulkan tools)
target_link_libraries(my_game PRIVATE kumihimo::vulkan)
kumihimo_add_documents(my_game FILES ui/hud.kumihimo ui/inventory.kumihimo)
```

An illustrative shape, not an API: checks documents and their imports, compiles or packages them at build time through `add_custom_command(OUTPUT ...)` with imports tracked as dependencies, writes into the consumer's binary directory, and under cross compilation runs host tools only, never a target executable on the host.

## Open questions

- Whether the `vulkan` component embeds its primitive SPIR-V or installs it with a root lookup.
- When `ExactVersion` relaxes to `SameMinorVersion` or `SameMajorVersion`, after a compatibility policy exists.
- The supported environments a binary archive names: OS, architecture, compiler, C++ runtime and configuration.

## Non-goals

Replacing the build system, registering with package managers in the initial milestone, a new document compiler, bundling external dependencies into the prefix, and binary compatibility across arbitrary environments.

## References

[Importing and exporting guide](https://cmake.org/cmake/help/latest/guide/importing-exporting/index.html) · [CMakePackageConfigHelpers](https://cmake.org/cmake/help/latest/module/CMakePackageConfigHelpers.html) · [CMakeFindDependencyMacro](https://cmake.org/cmake/help/latest/module/CMakeFindDependencyMacro.html) · [GNUInstallDirs](https://cmake.org/cmake/help/latest/module/GNUInstallDirs.html)
