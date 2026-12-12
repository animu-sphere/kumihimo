# stb_truetype

`stb_truetype.h` is copied unmodified from [nothings/stb](https://github.com/nothings/stb) for the builtin text services in [modules/fonts_builtin](../../modules/fonts_builtin). The [dependency record](../../docs/reference/dependencies.md#adopted-text-choices) owns its adoption.

| Field | Value |
| --- | --- |
| Version | 1.28 |
| Upstream commit | `9f755b604db3492df2cbeb39bf84b81e3e3932e3` |
| SHA-256 | `428cfe93520f2aed5e413a220b0db5bba5b17e2ebe5a64e4a8efa9eeeb67ec5f` |
| License | MIT or public domain (Unlicense), at the user's choice; the text is at the end of the header |

The header warns that it does no range checking inside font tables. Use the builtin backend only for fonts the application trusts.

## Updating

1. Download `stb_truetype.h` at a full upstream commit SHA into an empty directory outside the repository, check its version line and license block, and record its SHA-256.
2. Replace the file here without edits, and update the table above and the dependency record.
3. Build with `KUMIHIMO_BUILD_FONTS_BUILTIN` and run `builtin_font_shaper`; with `KUMIHIMO_BUILD_FONTS` also run `font_backend_parity`, which compares the two backends on the fixture fonts. A changed result needs reviewing and a new record.
