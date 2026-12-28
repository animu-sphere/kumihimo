# Getting Started

Build a small C++ application with Kumihimo's form API, then follow [your first app](first-app.md) to understand its composition and host boundary. The [complete source](../../examples/first-app/main.cpp) and [CMake project](../../examples/first-app/CMakeLists.txt) are the copyable starting point. The larger [Settings example](../../examples/settings/main.cpp) adds editing, selection, scrolling and reusable styles.

## Prerequisites

Use CMake 3.20 or newer and a C++20 compiler. The PowerShell commands below use Visual Studio 18 2026 with its x64 C++ tools and Windows SDK. See [dependencies](../reference/dependencies.md) for dependency policy and [support](https://github.com/animu-sphere/kumihimo/blob/cf86d0992d0f81f606b557e46ad0ddcba758eaf7/docs/reference/support-matrix.md#first-app-onboarding-evidence--2026-10-17) for the exact checked configuration. This core-only example needs no Vulkan SDK, font libraries, package manager or network fetch during configuration.

## Run from the checkout

From the repository root:

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 `
    -DKUMIHIMO_BUILD_FONTS=OFF -DKUMIHIMO_BUILD_VULKAN=OFF
cmake --build build --config Debug --target kumihimo_first_app --parallel 4 -- /nodeReuse:false
& .\build\Debug\kumihimo_first_app.exe
ctest --test-dir build -C Debug -R '^first_app$' --output-on-failure --no-tests=error
```

The program prints:

```text
Feature disabled
Feature enabled
Feature disabled
2 commands; 480x180 RGBA8 capture in memory (placeholder text, synthetic glyphs; no window)
first-app.kumihimo presents the same captures, then reloads an edit and rejects a mistake
```

It runs the session once on the C++ composition and once on the same view loaded from `first-app.kumihimo`, which it then reloads after an edit and after a mistake. It supplies logical keyboard/gamepad events itself, inspects accepted semantic text, and captures CPU pixels in memory. It exits with a nonzero code and a diagnostic if an operation fails. It opens no window and writes no image file. Placeholder text metrics and synthetic glyph marks make this a deterministic host example rather than a real-font UI.

## Copy into your own project

Copy just `examples/first-app/main.cpp`, `examples/first-app/first-app.kumihimo` and `examples/first-app/CMakeLists.txt` together. For a reproducible copy from the repository root:

```powershell
New-Item -ItemType Directory -Path build-first-app-source -Force | Out-Null
Copy-Item examples/first-app/main.cpp, examples/first-app/first-app.kumihimo, examples/first-app/CMakeLists.txt `
    -Destination build-first-app-source
cmake -S build-first-app-source -B build-first-app -G "Visual Studio 18 2026" -A x64 `
    -DKUMIHIMO_SOURCE_DIR=C:/dev/kumihimo
cmake --build build-first-app --config Debug --parallel 4 -- /nodeReuse:false
& .\build-first-app\Debug\first_app.exe
ctest --test-dir build-first-app -C Debug --output-on-failure --no-tests=error
cmake --build build-first-app --config Release --parallel 4 -- /nodeReuse:false
& .\build-first-app\Release\first_app.exe
ctest --test-dir build-first-app -C Release --output-on-failure --no-tests=error
```

Replace `C:/dev/kumihimo` with the absolute path of your checkout. The copy and build directories may live outside it; `main.cpp` reads only the view beside it, whose path the copied `CMakeLists.txt` passes in. With `KUMIHIMO_SOURCE_DIR` set, the project imports the local source, links only `kumihimo::core`, and receives C++20 and public include/link requirements from that target. Kumihimo's embedded defaults exclude its own tests/examples. The host's `first_app` check belongs to the copied project.

The project also accepts `-DKUMIHIMO_IMPORT_MODE=FetchContent` in a separate build directory; it uses the same local checkout without fetching from a network. See [source consumption](development.md#source-consumption-workflow) for both import forms and embedded options. Automatic independent checks copy these same three files and build/run add_subdirectory in the selected configuration; FetchContent verification is manual.

## Use an installed Kumihimo

The same project finds an installed Kumihimo when `KUMIHIMO_SOURCE_DIR` is left unset. A GitHub Release attaches the core and tools for Windows x64 MSVC, Debug and Release, as `kumihimo-<version>-windows-x64-msvc.zip`: extract it anywhere and use its one top-level directory as the prefix. To build the prefix yourself instead, install the core once, in each configuration you build, into one prefix outside your project:

```powershell
cmake -S C:/dev/kumihimo -B build-kumihimo -G "Visual Studio 18 2026" -A x64 `
    -DBUILD_TESTING=OFF -DKUMIHIMO_BUILD_EXAMPLES=OFF -DKUMIHIMO_BUILD_TOOLS=OFF
cmake --build build-kumihimo --config Debug --target kumihimo_core --parallel 4 -- /nodeReuse:false
cmake --build build-kumihimo --config Release --target kumihimo_core --parallel 4 -- /nodeReuse:false
cmake --install build-kumihimo --config Debug --prefix C:/sdk/kumihimo
cmake --install build-kumihimo --config Release --prefix C:/sdk/kumihimo
```

Then configure the copied project with the prefix instead of the checkout, and build and run it as above:

```powershell
cmake -S build-first-app-source -B build-first-app-installed -G "Visual Studio 18 2026" -A x64 `
    -DCMAKE_PREFIX_PATH=C:/sdk/kumihimo
cmake --build build-first-app-installed --config Debug --parallel 4 -- /nodeReuse:false
ctest --test-dir build-first-app-installed -C Debug --output-on-failure --no-tests=error
```

The prefix holds headers, the static library for each installed configuration, the CMake package and the license files, and keeps working after it is moved; the checkout and its build directory are no longer needed. The project's `find_package(kumihimo CONFIG REQUIRED)` accepts any installed version; ask for one with `find_package(kumihimo 0.11.10 EXACT CONFIG REQUIRED)`. Link the configurations your project builds: an MSVC Debug build needs the Debug library. [Install workflow](development.md#install-workflow) has the package's components and diagnostics; automatic checks build this copied project against a moved prefix.

## Migration from Tessera

The repository is now `animu-sphere/kumihimo`. Update the remote in an existing checkout with `git remote set-url origin https://github.com/animu-sphere/kumihimo.git`.

| In existing code or scripts | Use with Kumihimo |
| --- | --- |
| `#include <tessera/...>`, `tessera::` | `#include <kumihimo/...>`, `kumihimo::` |
| CMake targets such as `tessera::core` | `kumihimo::core` and the corresponding `kumihimo::` targets |
| CMake options, environment variables and shader macros beginning with `TESSERA_` | The corresponding `KUMIHIMO_` names |
| Executables such as `tessera_snapshot` | The corresponding `kumihimo_` names |
| Generated `tessera-…` JSON format identifiers | The corresponding `kumihimo-…` identifiers |

Configure in a fresh build directory so CMake picks up the new option names. The new snapshot tool verifies and compares version 1 bundles from either name, and the shader parameter loader accepts version 1 manifests from either name. Published release notes document the names used by their respective tagged sources.

## Continue with the source

Read [your first app](first-app.md) for runtime lifetime, state, composition, modifiers, commands and presentation replacement. Extend it with the copyable [Settings edit/Apply starter](settings-starter.md), then run the larger [Settings workflow](development.md#settings-form-fixture), whose [consumer contract](../integrations/settings-app.md) explains its application operations and replay limits. Build/runtime troubleshooting starts with the emitted diagnostic code and path, the actual installed compiler/SDK, and the [development workflow](development.md); configuration evidence belongs in [support](../reference/support-matrix.md).
