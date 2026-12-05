# Command palette

> Partly implemented: declared-command search and ranking, the CommandPalette composition and its Inspector consumer are described under [commands](../architecture/commands.md#implemented-command-palette). Argument prompts, recent-command history and filtered reuse are still proposed. Active scope is in [current work](../roadmap/current.md).

## Proposed command palette

The [implemented palette](../architecture/commands.md#implemented-command-palette) composes ordinary components and ranks declared commands. Still proposed: argument prompts generated from the argument schema, recently used commands and command history, and reuse with a filtered command set, such as a [graph editor's](../integrations/graph-editor.md#proposed-interaction-and-editing) node-creation search. Search ranking and history storage stay application- or library-owned policies.

## Promotion criteria

Promote each remaining part only when the active consumer needs it, such as argument prompts for a command that takes arguments or a filtered palette for node creation. The implemented palette and direct command invocation are sufficient until a fixture demonstrates that requirement.
