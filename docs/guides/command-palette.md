# Command palette

A command palette lets a person find and run a command by typing part of its name, and lets an agent find and run the same commands through the same rows. It has two parts that work without each other:

- [`search_palette`](../../include/kumihimo/commands/palette.hpp) lists and ranks the commands a host declares, from a published `CommandSnapshot`. It is a pure function: the same snapshot, declarations and query always give the same entries, with each command's label, category, description, enabled state, disabled reason and shortcut text.
- [`authoring::CommandPalette`](../../include/kumihimo/ui/authoring.hpp) presents those entries as a Modal holding a [SearchBox](search-box.md) and a [ListView](tree-list.md). Each row requests its command as an ordinary action, so it runs through the same eligibility, resolution and execution as a button or a shortcut.

The [Hierarchy / Inspector application](inspector-hierarchy.md#command-palette) uses both. [Commands](../architecture/commands.md#implemented-command-palette) owns the contract.

## Declare and rank commands

Declare the commands the palette offers, in the order an empty query lists them, with the shortcut text to show. The text is presentation only: your shortcut routing, or [`CommandShortcuts`](../architecture/commands.md#implemented-keyboard-shortcut-boundary), still decides what a key does.

```cpp
const std::vector<kumihimo::PaletteCommand> palette_commands{
    {"edit.undo", "Ctrl+Z"}, {"edit.redo", "Ctrl+Y"}, {"item.rename"}, {"item.reset"}};
auto entries = kumihimo::search_palette(snapshot, palette_commands, query.text);
```

Give the descriptors a label, a category and a description; the palette shows the label after its category, and the description and disabled reason are what a detail line or an agent can report. A declared command the snapshot cannot discover, because it is unknown or development-only in a production snapshot, is left out, as `discover()` leaves it out. Check in your owner test that every declared command appears.

Matching ignores the query's leading and trailing ASCII whitespace and compares ASCII letters case-insensitively and every other byte exactly. Each entry records why it matched, and entries are ordered by that, strongest first, then by declaration order:

| `PaletteMatch` | The query is found |
| --- | --- |
| `all` | Empty query: every entry |
| `label_prefix` | At the start of the label |
| `word_prefix` | At the start of a later word of the label |
| `label` | Anywhere in the label |
| `category` | In `<category> <label>` |
| `description` | In the description or the command ID |
| `fuzzy` | As its characters, in order, in the label (`tgrd` finds Toggle grid) |

Disabled commands keep their place, so the list does not jump when a command becomes available. To put recently used commands first, reorder the declarations; the palette keeps no history. `needs_arguments` marks a command with a required parameter that has no default: the palette cannot collect arguments, so show it disabled or leave it out. More than 1024 declarations, malformed or repeated IDs, shortcut text that is not valid UTF-8 within 128 bytes and a query that is not valid UTF-8 within 4096 bytes reject with located diagnostics.

## Compose the palette

```cpp
namespace ui = kumihimo::authoring;
std::vector<ui::CommandPaletteItem> items;
for (const auto& entry : entries) {
    const auto& command = entry.command.descriptor;
    items.push_back({command.id, command.label, command.category, entry.shortcut, command.id,
                     !entry.command.state.enabled || entry.needs_arguments});
}
auto palette = ui::CommandPalette("Command palette", query, "palette.search", std::move(items), active,
                                  {.node = {.id = "palette"}, .open = open, .detail = detail});
```

Compose it anywhere below the root, like any [Modal](modal-dialog.md), which presents above every other layer. It generates:

| ID | Part |
| --- | --- |
| `<id>` | The Modal layer, a `dialog` named by the display-none `<id>-title` |
| `<id>-panel` | A 480-unit Column centered 24 units below the Modal's top edge, with 8 units of padding, carrying the panel [look](../architecture/styling.md#implemented-widget-looks), a `surface` card with a `border` border, `surface_radius` corners and a soft shadow; `CommandPaletteProps::panel` adds classes and overrides |
| `<id>-search` | The SearchBox holding the query, named by the title, with the placeholder `Type a command`; `CommandPaletteProps::search` adds classes and styles |
| `<id>-list` | A ListView named by the display-none `<id>-list-title` (`Commands`), scrolling beyond `list_height` (220 units) |
| `<id>-list-item-<key>` | A row requesting its item's action; it takes no focus |
| `<id>-list-category-<key>` | The `<category>:` Text before the label, in `text_muted`, when the category is not empty |
| `<id>-list-label-<key>` | The label Text naming the row |
| `<id>-list-shortcut-<key>` | The shortcut Text at the row's end, in `text_muted`, when not empty |
| `<id>-empty` | `No matching commands.` while there are no items |
| `<id>-detail` | The `detail` Text below the list, when not empty |

Rows take no focus, so focus stays in the search box while the active row moves. The active row is the list's selected item and takes the selectable row [look](../architecture/styling.md#implemented-widget-looks), which fills it with `selection`; rows draw no divider, fill with `control` under the pointer, and a disabled row's text is `text_disabled`. `CommandPaletteProps::active` is an instance style after the row's generated layout, empty by default; set it, or a sheet rule for the row's ID, to replace the look. A disabled item's row is disabled and offers no action. The row category and shortcut Texts are presentational, so they have no semantic entry of their own: an agent reads them from `search_palette` or the command's descriptor. Lowering rejects a missing ID with `palette_id`, repeated keys with `collection_keys` and an active key that names no item with `collection_selection`.

## On the runtime facade

On the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) the runtime routes a palette given `CommandPaletteProps::actions`, both a close and an active command; register them, or the presentation is rejected with `runtime_palette`, and a palette with only one is rejected with `palette_actions`:

```cpp
ui::CommandPalette("Command palette", state.query, "palette.search", std::move(items), state.active,
                   {.node = {.id = "palette"}, .open = state.open,
                    .actions = {.close = "palette.close", .active = "palette.active"}});
```

The close command clears the open state, query and active key; the active command sets `Change::active()` as the active key. The runtime focuses the search box on opening and returns focus to the opener on closing, requests the close command for Escape and `Cancel`, the active command for Up/Down and `Navigate`, wrapping, and the active row's command for Enter and `Activate` while the row is enabled. Still open it through your own node-free command and shortcut, as in step 1 below but without a dispatcher, close it in the same candidate as a command run from it (step 5) and keep the active row visible (step 6).

## Wire the host

The host owns the open flag, the query, the active key and the order of the items.

1. Open the palette through a node-free command, such as `palette.open`, so agents can discover it. Before publishing the open view, refresh a `ModalDispatcher` for the palette with the current focus; it then focuses `<id>-search` and remembers the opener.
2. Route committed text and editing keys to the search box as for any SearchBox, through its own action. When the query changes, make the first enabled match active again.
3. Before ordinary routing, map Up/Down (and gamepad `Navigate`) to moving the active key, wrapping, and Enter (and `Activate`) to requesting the active row's `activate` action with `request_semantic_action`, then resolving and executing it as usual. A disabled active row runs nothing; show why in `detail`. A pointer click on a row requests the same action through `PointerDispatcher`.
4. Dispatch the Modal before ordinary input. Escape and `Cancel` dismiss: close without running a command. Closing publishes the closed view, and the dispatcher's refresh returns focus to the opener.
5. Close the palette when a command from it succeeds, in the same candidate, so a rejected command keeps the palette open.
6. While the palette is open, ignore your other global shortcuts, and keep the active row visible with `scroll_into_view` on `<id>-list-item-<key>`.

An agent that runs a command "through the palette" opens it, requests the command's row by its ID and closes it, so it meets exactly the eligibility a person meets.

## Verify

The [palette owner test](../../tests/commands/palette_tests.cpp) checks listing, every match tier, ordering, UTF-8 handling and rejection. The [CommandPalette owner test](../../tests/input/command_palette_tests.cpp) checks the generated parts and geometry, the active style, the empty and closed states, the dialog/search/list semantics, rows without focus, Tab staying in the search box, disabled rows, semantic and pointer activation and lowering diagnostics. The Inspector's window-free smoke and its `palette` [snapshot scenario](inspector-hierarchy.md#snapshot-bundles) exercise the host wiring.

There are no argument prompts, persisted recent commands, nested palettes, multi-key shortcut display, Unicode case folding or match highlighting.
