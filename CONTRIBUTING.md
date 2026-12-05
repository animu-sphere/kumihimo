# Contributing

Read [current work](docs/roadmap/current.md) and the code/docs near your change. [Architecture](docs/architecture/overview.md) owns the boundaries to keep.

Deliver a feature whole: the widget or API, its example wiring, its tests and the owning document in one pull request. [Update the owner](docs/README.md#update-the-owner) of each changed contract, usage, supported scope or plan, and link to it elsewhere rather than copying it.

## Verification

Select checks with the [testing guide](docs/guides/testing.md) and run them with the commands in the [development guide](docs/guides/development.md). Documentation-only changes run the [documentation checks](docs/guides/development.md#documentation-checks).

## C/C++ formatting

Use clang-format **23.1.1** (`python -m pip install clang-format==23.1.1`).
From the repository root, run `.\scripts\format-cpp.ps1` to format tracked changes
against HEAD, or add `-Check` to check without writing. Stage new files first.
`-Base origin/main` selects branch changes; `-All` selects all tracked C/C++ files.
Checks cover each selected file in full, not only changed lines.

Third-party/vendor/external code, generated directories and build outputs are
excluded. PR CI checks changed files only; integration builds keep their existing scope.
