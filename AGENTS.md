# Repository agent instructions

## Where to start

- `docs/roadmap/current.md` names the active milestone and what the reference application must do. Build whatever that application needs, including new widgets, host integration and runtime changes.
- `docs/architecture/overview.md` owns the dependency boundaries to keep.
- `docs/guides/development.md` has the build and test commands; `docs/guides/testing.md` maps guarantees to their owner tests.

## Documentation

[Documentation ownership](docs/README.md#update-the-owner) says which page owns each kind of information and what a change updates.

- Find the canonical owner before changing documentation.
- Update the owner in the same PR as the contract change.
- Link to the owner instead of maintaining another copy.
- Do not claim validation without evidence.
- Remove completed work from active planning documents.
- Run the lightweight documentation checks for doc changes.

## Observing UI changes

Build Release and observe a change without a window through the Inspector's named scenarios, each under a second:

- `kumihimo_inspector_hierarchy --snapshot <scenario> <directory>` writes a snapshot bundle. Read `g<n>/tree.txt` first, then `g<n>/frame.png`.
- `--capabilities <scenario> <file>` writes the commands and controls an agent can use; `--semantic-diff <scenario> <file>` writes what the scenario changed in meaning.
- `--snapshot <scenario> <directory> --explain-layout` also records why each box has its size; `kumihimo_snapshot explain <directory> <id>` prints it.
- `kumihimo_snapshot diff <before> <after>` compares bundles written before and after a change; `semantic-diff` compares two `g<n>/semantics.json` files; `capture` bundles a placeholder-text Replay JSON recording.

- `kumihimo_ui_kit --snapshot baseline <directory>` writes every widget in the default look; compare it before and after a change to a widget's appearance ([UI Kit](docs/guides/ui-kit.md)).

Write bundles outside the repository or under `build/`. Scenarios and examples are in `docs/guides/inspector-hierarchy.md#snapshot-bundles`, `#capability-manifest` and `#semantic-diff`; options and exit statuses are in each tool's `--help`.

## Git workflow

- Never commit or push directly to `main` unless the user explicitly requests it.
- Start from `origin/main`, work on a `codex/*` branch, push it and open a pull request targeting `main`.
- Before pushing, verify the branch and upstream with `git status -sb`.
