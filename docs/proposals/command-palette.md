# Command palette

> Partly implemented: declared-command search and ranking, the CommandPalette composition and its Inspector consumer are described under [commands](../architecture/commands.md#implemented-command-palette). Argument prompts, recent-command history and filtered reuse are still proposed. Active scope is in [current work](../roadmap/current.md).

## Proposed command palette

The command palette is the reference consumer of the registry and is composed from ordinary components, list virtualization, and text input; it is not a special runtime case. It provides fuzzy search over labels, categories, and descriptions; category grouping; shortcut display; recently used commands and command history; disabled reasons; and argument prompts generated from the argument schema. Search ranking and history storage are application- or library-owned policies. A [graph editor's](../integrations/graph-editor.md#proposed-interaction-and-editing) node-creation search can reuse the same component with a filtered command set.

## Promotion criteria

Promote a palette only when the active consumer needs searchable command discovery. A toolbar or direct command invocation is sufficient until a fixture demonstrates that requirement.
