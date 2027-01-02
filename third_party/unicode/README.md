# Unicode data

Data of the [Unicode Character Database](https://www.unicode.org/ucd/) 18.0.0 for the [grapheme clusters](../../docs/architecture/text.md#implemented-grapheme-clusters), [word boundaries](../../docs/architecture/text.md#implemented-word-boundaries) and [line breaking](../../docs/architecture/text.md#implemented-line-breaking) of core. The [dependency record](../../docs/reference/dependencies.md#adopted-text-choices) owns its adoption. Files here are unmodified copies:

| File | Source | SHA-256 |
| --- | --- | --- |
| `GraphemeBreakTest.txt` | <https://www.unicode.org/Public/18.0.0/ucd/auxiliary/GraphemeBreakTest.txt> | `b0cf047ee94485bbdc846de2b902f5f8a815f6b674f9d04223cddadd91c9df31` |
| `WordBreakTest.txt` | <https://www.unicode.org/Public/18.0.0/ucd/auxiliary/WordBreakTest.txt> | `3dd70c071781276067c680d87303f60434adce7b067bd063194af374edad86a5` |
| `LineBreakTest.txt` | <https://www.unicode.org/Public/18.0.0/ucd/auxiliary/LineBreakTest.txt> | `fd9ff9eca411080085b41471bba79ae19d9db2e16924f9770b8509f1affd3f95` |
| `LICENSE.txt` | <https://www.unicode.org/license.txt> | `e7a93b009565cfce55919a381437ac4db883e9da2126fa28b91d12732bc53d96` |

[generate-unicode-tables.py](../../scripts/generate-unicode-tables.py) writes `src/text/generated` from eight more files, which are not committed: `ucd/auxiliary/GraphemeBreakProperty.txt`, `ucd/auxiliary/WordBreakProperty.txt`, `ucd/emoji/emoji-data.txt`, `ucd/DerivedCoreProperties.txt`, `ucd/Scripts.txt`, `ucd/LineBreak.txt`, `ucd/EastAsianWidth.txt` and `ucd/extracted/DerivedGeneralCategory.txt` of the same version. It records their SHA-256 and refuses other bytes. Only an update needs Python; the build uses the committed tables.

## Updating

1. Download the eight data files of the new version into an empty directory outside the repository, and the conformance tests and license here.
2. Change the version and hashes in the script, the hashes above, `text_unicode_version` and the version in the dependency record and [third-party notices](../../THIRD_PARTY_NOTICES.md).
3. Read the modifications sections of [UAX #29](https://www.unicode.org/reports/tr29/) and [UAX #14](https://www.unicode.org/reports/tr14/) for changed rules, which are in [grapheme_breaks.hpp](../../src/detail/grapheme_breaks.hpp), [word_breaks.hpp](../../src/detail/word_breaks.hpp) and [line_breaks.cpp](../../src/text/line_breaks.cpp).
4. Run `python scripts/generate-unicode-tables.py <directory>`, build and run the `text_boundary` test.
