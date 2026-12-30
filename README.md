<p align="center"><img src="docs/assets/logo/kumihimo-mark.svg" width="144" alt="The Kumihimo mark: three violet loops woven over and under each other"></p>

# Kumihimo

[![Release](https://img.shields.io/github/v/release/animu-sphere/kumihimo)](https://github.com/animu-sphere/kumihimo/releases)
[![Integration](https://github.com/animu-sphere/kumihimo/actions/workflows/integration.yml/badge.svg?branch=main)](https://github.com/animu-sphere/kumihimo/actions/workflows/integration.yml)
[![License](https://img.shields.io/badge/License-Apache%202.0-blue.svg)](LICENSE)

**A GPU-native declarative UI runtime for real-time C++ applications.**

Build tools, editors and game UI in C++ or in `.kumihimo` files. Your application keeps its state, window, GPU device and frame loop. People, tests and agents inspect and operate the same UI, and a recorded session can be replayed.

The name comes from *kumihimo* (組紐), the Japanese craft of braiding threads into cords. Here, layout, input, meaning and drawing are braided into one runtime. The logo shows three loops woven so that all three hold together, though no two of them are linked.

## In action

![KumiUSD showing a chess set with the white king selected: a prim tree on the left, the king's properties and composition arcs below, and a timeline at the bottom](docs/assets/readme/kumi-usd.png)

*[KumiUSD](https://github.com/animu-sphere/kumi-usd), an OpenUSD workbench, draws its whole interface with Kumihimo around a Hydra viewport. [Credits](THIRD_PARTY_NOTICES.md#readme-screenshot)*

These examples are in this repository:

| [Vulkan menu](docs/guides/development.md#win32-vulkan-menu-host) | [UI Kit](docs/guides/ui-kit.md) | [Hierarchy / Inspector](docs/guides/inspector-hierarchy.md) |
| --- | --- | --- |
| ![A menu over an animated green aurora, beside live charts of CPU and GPU time](docs/assets/readme/vulkan-menu.png) | ![Cards of buttons, inputs, trees, tables, sliders and plots in a dark theme](docs/assets/readme/ui-kit.png) | ![A scene tree beside a performance panel with charts and a table of frames](docs/assets/readme/inspector.png) |
| Animated Slang shaders and backdrop blur, with their cost measured live | Standard widgets in the default dark theme | Docking, a tree, editing with undo, and a performance panel |

## Why Kumihimo?

- **Fits into your renderer.** Kumihimo produces draw data for the frame you are already building. It does not take over the window, the device or the loop.
- **Ordinary UI stays short.** Compose widgets in typed C++, or write views in `.kumihimo` and reload them while the application runs. Both use the same runtime.
- **Custom looks use shaders.** Fill or shape an element with your own Slang shader, next to standard widgets.
- **The UI can be inspected.** Every screen has a semantic tree with roles, names, states and actions. Tests and agents use it instead of guessing from pixels.
- **The UI can be verified without a window.** Capture frames on the CPU, compare snapshots, and replay recorded input against a controlled clock.
- **You link what you need.** The core has no external runtime dependencies. Vulkan and fonts are optional modules.

"Agents" means programs that use this inspection and command interface. Kumihimo contains no AI model.

## Quick start

You need Windows x64, CMake 3.20 or newer, and Visual Studio 18 2026 with the x64 C++ tools and a Windows SDK. In PowerShell:

```powershell
git clone https://github.com/animu-sphere/kumihimo.git
cd kumihimo
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 -DKUMIHIMO_BUILD_FONTS=OFF -DKUMIHIMO_BUILD_VULKAN=OFF
cmake --build build --config Debug --target kumihimo_first_app --parallel 4 -- /nodeReuse:false
& .\build\Debug\kumihimo_first_app.exe
ctest --test-dir build -C Debug -R '^first_app$' --output-on-failure --no-tests=error
```

This example opens no window. It toggles a checkbox by scripted input, checks the result, captures frames in memory and reloads an edited view. [Getting Started](docs/guides/getting-started.md) shows the expected output and how to copy the example into a project of your own.

### See it on the GPU

The Vulkan menu also needs a Vulkan device, CMake 3.23 or newer and Vulkan SDK 1.4.350.0, which includes the Slang compiler. Use a separate build directory:

```powershell
$env:VULKAN_SDK = "C:\VulkanSDK\1.4.350.0"
cmake -S . -B build-vulkan -G "Visual Studio 18 2026" -A x64 -DKUMIHIMO_BUILD_VULKAN=ON
cmake --build build-vulkan --config Release --target kumihimo_vulkan_menu --parallel 4 -- /nodeReuse:false
& .\build-vulkan\backends\vulkan\Release\kumihimo_vulkan_menu.exe --performance
```

If CMake finds another SDK or Slang version, set the paths as in the [Vulkan workflow](docs/guides/development.md#optional-vulkan-workflow).

## A small example

A checkbox and a text that follows it, from the [first app's view](examples/first-app/first-app.kumihimo):

```text
Checkbox {
    id: toggle
    label: "Enable feature"
    checked: bind(enabled)
    padding: 4 8
    background: rgb(0.8, 0.9, 1)
}
```

```text
Text {
    id: summary
    text: summary
}
```

The [C++ host](examples/first-app/main.cpp) owns the state behind those names:

```cpp
const auto enabled = app.state("enabled", false);
const auto summary = app.computed("summary", [enabled] {
    return enabled.read() ? std::string("Feature enabled") : std::string("Feature disabled");
});
```

The same file also composes this form in C++ and checks that both give identical captures. [Your first app](docs/guides/first-app.md) explains it step by step.

## Architecture

```mermaid
flowchart TD
    subgraph HOST["Your application"]
        State["State and commands"]
        Loop["Input and frame loop"]
        Device["Window and GPU device"]
    end
    subgraph CORE["Kumihimo core"]
        Author["C++ or .kumihimo UI"]
        Layout["Style and layout"]
        Sem["Semantic tree"]
        Draw["Draw list"]
        Author --> Layout
        Layout --> Sem
        Layout --> Draw
    end
    subgraph RENDER["Renderers"]
        VK["Vulkan, optional"]
        CPU["CPU reference"]
    end
    Tools["Tests, tools and agents"]
    State -->|values| Author
    Loop -->|events and time| Author
    Author -->|requested commands| State
    Sem <-->|inspect and operate| Tools
    Draw --> VK
    Draw --> CPU
    VK -->|recorded drawing| Device
    CPU -->|images| Tools
```

The arrows show how data and requests flow, not link dependencies. The application owns state, devices and scheduling. The core turns the UI into a semantic tree and a draw list, and a renderer only reads the finished draw list. The [architecture overview](docs/architecture/overview.md) defines these boundaries.

## Use it in your project

Download `kumihimo-<version>-windows-x64-msvc.zip` from the [releases](https://github.com/animu-sphere/kumihimo/releases), extract it, and pass the extracted directory to CMake as `CMAKE_PREFIX_PATH`. With `my_app` as your own target:

```cmake
find_package(kumihimo CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE kumihimo::core)
```

To build from source instead, replace `find_package` with `add_subdirectory(<path to kumihimo> kumihimo)`. The archive has Debug and Release libraries, but not the Vulkan backend, which you build from source. The [install workflow](docs/guides/development.md#install-workflow) lists the components and options.

## Built with Kumihimo

- **[KumiUSD](https://github.com/animu-sphere/kumi-usd)** is a native OpenUSD workbench with scene inspection, a Hydra viewport and a timeline. It is in early development. What it needs from the UI runtime is reported and fixed here.
- **[Kumi Klondike](https://github.com/snkmcb/kumi-klondike)** is a playable Klondike solitaire game for Windows. The game owns the cards and rules, and Kumihimo draws its HUD and dialogs on the same Vulkan device.
- **[Hydra Toon](https://github.com/animu-sphere/hydra-toon)** is a toon renderer for avatars. Its optional example hosts draw a Kumihimo inspector beside a live avatar.

## Status

Kumihimo is at version 0.x, and releases can contain breaking changes, which the [changelog](CHANGELOG.md) marks. It is validated on Windows x64 with MSVC. The Vulkan backend is checked on one NVIDIA GPU, outside hosted CI. Linux and macOS are unvalidated, and there is no WebGPU or browser host. The [support matrix](docs/reference/support-matrix.md) has the details.

## Documentation

- **Build an application:** [Getting Started](docs/guides/getting-started.md), [your first app](docs/guides/first-app.md), the [Settings starter](docs/guides/settings-starter.md) and the [renderer telemetry](docs/guides/renderer-diagnostics.md) panel.
- **Find a widget or a contract:** the [documentation index](docs/README.md).
- **Understand the direction:** [vision](docs/product/vision.md), [principles](docs/product/principles.md), [use cases](docs/product/use-cases.md), [non-goals](docs/product/non-goals.md), [active work](docs/roadmap/current.md) and [future candidates](docs/roadmap/backlog.md).
- **Work on Kumihimo:** [contributing](CONTRIBUTING.md), [development](docs/guides/development.md) and [testing](docs/guides/testing.md).

Follow the [code of conduct](CODE_OF_CONDUCT.md), and report vulnerabilities privately as the [security policy](SECURITY.md) describes.

## License

Kumihimo is licensed under the [Apache License 2.0](LICENSE). [Third-party notices](THIRD_PARTY_NOTICES.md) list the tools, SDKs, fonts and images it uses. Kumihimo grants no rights to third-party fonts that applications load; see [font licensing](docs/reference/dependencies.md#font-licensing).
