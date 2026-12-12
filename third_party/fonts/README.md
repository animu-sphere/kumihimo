# Default fonts

These font files are copied unmodified from their upstream releases and compiled into [modules/default_fonts](../../modules/default_fonts) as the [default fonts](../../docs/architecture/text.md#implemented-default-fonts). The [dependency record](../../docs/reference/dependencies.md#adopted-text-choices) owns their adoption; [third-party notices](../../THIRD_PARTY_NOTICES.md#default-fonts) carry their copyright notices.

[manifest.json](manifest.json) is the one record of each file: its family, declared weight, release, size, SHA-256, license and license file, and the release archive, archive SHA-256 and path it came from. The build reads it, embeds each file and fails when a file's size or SHA-256 differs from its entry. It installs as `share/kumihimo/fonts/manifest.json`, and each license file under `share/kumihimo/licenses/fonts/<family directory>/`.

| Directory | Family | Release | License |
| --- | --- | --- | --- |
| `inter/` | Inter: Regular (400), SemiBold (600) | [4.1](https://github.com/rsms/inter/releases/tag/v4.1), static TTFs from `extras/ttf/` | OFL-1.1, no Reserved Font Name; `OFL.txt` is the release's `LICENSE.txt` |
| `jetbrains-mono/` | JetBrains Mono: Regular (400), Bold (700) | [2.304](https://github.com/JetBrains/JetBrainsMono/releases/tag/v2.304), static TTFs from `fonts/ttf/` | OFL-1.1, no Reserved Font Name; `OFL.txt` as released |

## Updating

1. Download the release archive into an empty directory outside the repository, record its SHA-256, and read the license file for copyright, Reserved Font Names and terms.
2. Copy the files here without edits and update their `manifest.json` entries: size, `sha256`, `version`, `source`, `source_sha256` and `source_path`. A new file also needs a `DefaultFont` enumerator in the manifest's order.
3. Build and run `default_fonts`; with `KUMIHIMO_BUILD_FONTS` also run `font_backend_parity`, which compares both backends on these fonts. A changed result needs reviewing and a new dependency record.
