# Default fonts

These font files are copied unmodified from their upstream releases. Inter and JetBrains Mono are compiled into [modules/default_fonts](../../modules/default_fonts) as the [default fonts](../../docs/architecture/text.md#implemented-default-fonts); Noto Sans JP is the optional [Japanese pack](../../docs/architecture/text.md#implemented-japanese-font-pack), whose files an application ships itself. The [dependency record](../../docs/reference/dependencies.md#adopted-text-choices) owns their adoption; [third-party notices](../../THIRD_PARTY_NOTICES.md#default-fonts) carry their copyright notices.

[manifest.json](manifest.json) is the one record of each file: its family, declared weight, release, size, SHA-256, license and license file, and the release archive, archive SHA-256 and path it came from; `"pack": "japanese"` marks a pack file. The build reads it, embeds each other file and fails when a file's size or SHA-256 differs from its entry; for a pack file it compiles in the size and SHA-256 that `register_japanese_fonts` checks. It installs as `share/kumihimo/fonts/manifest.json`, and each license file under `share/kumihimo/licenses/fonts/<family directory>/`.

| Directory | Family | Release | License |
| --- | --- | --- | --- |
| `inter/` | Inter: Regular (400), SemiBold (600) | [4.1](https://github.com/rsms/inter/releases/tag/v4.1), static TTFs from `extras/ttf/` | OFL-1.1, no Reserved Font Name; `OFL.txt` is the release's `LICENSE.txt` |
| `jetbrains-mono/` | JetBrains Mono: Regular (400), Bold (700) | [2.304](https://github.com/JetBrains/JetBrainsMono/releases/tag/v2.304), static TTFs from `fonts/ttf/` | OFL-1.1, no Reserved Font Name; `OFL.txt` as released |
| `noto-sans-jp/` | Noto Sans JP, the Japanese pack: Regular (400), Bold (700) | [Sans2.004](https://github.com/notofonts/noto-cjk/releases/tag/Sans2.004), subset OTFs from `16_NotoSansJP.zip` | OFL-1.1, no Reserved Font Name; `OFL.txt` is the archive's `LICENSE` |

## Updating

1. Download the release archive into an empty directory outside the repository, record its SHA-256, and read the license file for copyright, Reserved Font Names and terms.
2. Copy the files here without edits and update their `manifest.json` entries: size, `sha256`, `version`, `source`, `source_sha256` and `source_path`. A new file also needs a `DefaultFont` enumerator in the manifest's order, or, for a pack file, a `JapaneseFont` enumerator and a `JapaneseFontFiles` member.
3. Build and run `default_fonts`; with `KUMIHIMO_BUILD_FONTS` also run `font_backend_parity`, which compares both backends on these fonts. A changed result needs reviewing and a new dependency record.
