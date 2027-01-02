# Third-party notices

Kumihimo does not vendor or redistribute these dependencies, except stb_truetype, the Unicode data tables, the default fonts and fixture fonts listed last and the static HarfBuzz and FreeType libraries of the `-fonts` binary SDK archive. The optional Vulkan module consumes a locally installed SDK and system loader, and the optional fonts module consumes locally installed libraries. The `-fonts` archive carries the full license texts of the libraries it bundles under `share/kumihimo/licenses`; retain them, and the notices below, when distributing those binaries. Dependency constraints and acquisition are owned by [dependencies](docs/reference/dependencies.md).

- Vulkan SDK 1.4.350.0 C headers used by the optional backend carry Khronos Group copyright 2015-2026 and SPDX `Apache-2.0`. See [Vulkan-Headers license](https://github.com/KhronosGroup/Vulkan-Headers/blob/main/LICENSE.md) and the notices in the installed headers. Other header versions may offer different licensing choices; consult that version's files.
- Vulkan loader: [Apache-2.0 license and notices](https://github.com/KhronosGroup/Vulkan-Loader/blob/main/LICENSE.txt). The host uses the installed system loader/driver; Kumihimo ships no loader or driver binary.
- Slang compiler: [Apache-2.0 WITH LLVM-exception](https://github.com/shader-slang/slang/blob/master/LICENSE). Build-time tool only. Compiler binaries and their bundled dependencies are not distributed by Kumihimo.
- Khronos Vulkan Validation Layers: [Apache-2.0](https://github.com/KhronosGroup/Vulkan-ValidationLayers/blob/main/LICENSE.txt). SPIR-V Tools: [Apache-2.0](https://github.com/KhronosGroup/SPIRV-Tools/blob/main/LICENSE). Development tools only, obtained with the installed SDK.
- Windows SDK/Win32 is provided by the installed Microsoft toolchain under its SDK terms; no SDK code/binary is copied into this repository.
- stb_truetype 1.28 by Sean Barrett (`third_party/stb/stb_truetype.h`, vendored unmodified and compiled into `kumihimo::fonts_builtin`): used under the MIT alternative of its MIT-or-public-domain license, whose text is at the end of the header. Copyright (c) 2017 Sean Barrett. Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to the following conditions: The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
- Unicode Character Database 18.0.0: `kumihimo::core` contains tables generated from its data files, and `third_party/unicode` its grapheme cluster, word and line break conformance tests. Copyright © 1991-2026 Unicode, Inc., under the Unicode License V3; retain the notice in [third_party/unicode/LICENSE.txt](third_party/unicode/LICENSE.txt), installed as `share/kumihimo/licenses/unicode.txt`, when distributing the library or a program that contains it.
- HarfBuzz 10.2.0 (optional fonts module): [Old MIT license](https://github.com/harfbuzz/harfbuzz/blob/10.2.0/COPYING), copyright Google, Red Hat, Behdad Esfahbod, and the other holders listed there. Distributed binaries must include that copyright and permission notice.
- FreeType 2.13.3 (linked directly by the optional fonts module and by the installed HarfBuzz library): used under the [FreeType License](https://gitlab.freedesktop.org/freetype/freetype/-/blob/VER-2-13-3/docs/FTL.TXT), one of its `FTL OR GPL-2.0-or-later` choices. Documentation of distributed binaries must state: "Portions of this software are copyright © 2024 The FreeType Project (www.freetype.org). All rights reserved."

The primitive shader and procedural 2x2 pixel fixture are Kumihimo source/test data. No external icon, texture, or image asset is introduced except in the [README screenshot](#readme-screenshot).

## README screenshot

[docs/assets/readme/kumi-usd.png](docs/assets/readme/kumi-usd.png) is a resized screenshot of [KumiUSD](https://github.com/animu-sphere/kumi-usd) and shows:

- The Open Chess Set, by Moeen Sayed and Mujtaba Sayed, contributed to the MaterialX project by SideFX, with a glTF and MaterialX conversion by Chris Rydalch and Jonathan Stone and USD refinements by Pablo Delgado. Licensed under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) by the Academy Software Foundation. [Source](https://github.com/usd-wg/assets/tree/92aa79e8a81ed05d89003b70df0e7daec7cb16b5/full_assets/OpenChessSet). Changes: a camera and a sky were added, and a piece is highlighted by the selection.
- San Giuseppe Bridge, an environment image from [Poly Haven](https://polyhaven.com/a/san_giuseppe_bridge), [CC0](https://polyhaven.com/license).

## Default fonts

These fonts are redistributed unmodified in [third_party/fonts](third_party/fonts/README.md) and compiled into `kumihimo::default_fonts`, which also carries each license text and installs it under `share/kumihimo/licenses/fonts`. Retain these notices and license texts when distributing a binary that contains them. Provenance and hashes are recorded in the [font manifest](third_party/fonts/manifest.json).

- Inter 4.1, Regular and SemiBold (`Inter-Regular.ttf`, `Inter-SemiBold.ttf`): Copyright (c) 2016 The Inter Project Authors (https://github.com/rsms/inter). Licensed under the SIL Open Font License, Version 1.1; see `inter/OFL.txt`.
- JetBrains Mono 2.304, Regular and Bold (`JetBrainsMono-Regular.ttf`, `JetBrainsMono-Bold.ttf`): Copyright 2020 The JetBrains Mono Project Authors (https://github.com/JetBrains/JetBrainsMono). Licensed under the SIL Open Font License, Version 1.1; see `jetbrains-mono/OFL.txt`.

The optional Japanese pack is redistributed unmodified in the same directory but not compiled in; `KUMIHIMO_INSTALL_JAPANESE_FONTS` installs the files with their license under `share/kumihimo/font-packs/japanese`, and an application that ships them ships that license.

- Noto Sans JP 2.004, Regular and Bold (`NotoSansJP-Regular.otf`, `NotoSansJP-Bold.otf`): © 2014-2021 Adobe (http://www.adobe.com/). Licensed under the SIL Open Font License, Version 1.1; see `noto-sans-jp/OFL.txt`. Noto is a trademark of Google Inc.

## Fixture fonts

These fonts are redistributed unmodified in [tests/fixtures/fonts](tests/fixtures/fonts) for tests only, each with its license file. They are not bundled defaults. Provenance and hashes are recorded in [dependencies](docs/reference/dependencies.md#adopted-text-choices).

- Noto Sans Regular 2.015 (`NotoSans-Regular.ttf`): Copyright 2022 The Noto Project Authors (https://github.com/notofonts/latin-greek-cyrillic). Licensed under the SIL Open Font License, Version 1.1; see `NotoSans-OFL.txt`.
- Noto Sans JP Regular 2.004 (`NotoSansJP-Regular.otf`): © 2014-2021 Adobe (http://www.adobe.com/). Licensed under the SIL Open Font License, Version 1.1; see `NotoSansJP-OFL.txt`. Noto is a trademark of Google Inc.
