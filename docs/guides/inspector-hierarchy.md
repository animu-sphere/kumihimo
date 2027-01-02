# Select and edit an Inspector item

The [reference application](../../examples/inspector-hierarchy/main.cpp) combines ordinary public C++ widgets in one desktop editing application. It edits host-owned scene-like items without an engine, OpenUSD, source editor or second runtime.

## Build and run

Use the prerequisites and core configuration from [development](development.md):

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 -DKUMIHIMO_TEST_NATIVE_HOST=ON
cmake --build build --config Debug --target kumihimo_inspector_hierarchy
ctest --test-dir build -C Debug -R '^inspector_hierarchy(\..+|_smoke_cases)$' --output-on-failure --no-tests=error
& .\build\Debug\kumihimo_inspector_hierarchy.exe --native
ctest --test-dir build -C Debug -R '^inspector_hierarchy_native$' --output-on-failure --no-tests=error
```

Use `Release` for the other configuration. Without arguments the executable runs every window-free smoke case in one process; `--smoke <case>` runs one, and CTest registers each as `inspector_hierarchy.<case>` so the cases run in parallel and report their own time. `inspector_hierarchy_smoke_cases` fails when the CTest list and the application's case table disagree. Windows `--native` opens the interactive CPU-rendered application; `--native-smoke` exercises the same window procedure with injected messages and exits. The opt-in native CTest requires a desktop session.

## Operate

- Press Control+Shift+P or F1 to open the command palette, type part of a command's name and press Enter to run it. See [Command palette](#command-palette).
- Reset and Display color drops show a green notice in the bottom-right corner with Undo; it leaves after 5 seconds. See [Notices](#notices).
- Read the status bar along the bottom of the window: the selection and a running item check at the left, the edits done and undone and the item count, or how many items a search matches, at the right. See [Status bar](#status-bar).
- Read the shown item's path at the top of the property card, such as `Scene › Cube`. Press Scene, or Tab to it and press Enter, to select Scene. See [Item path](#item-path).
- Run Check items from the command palette to check every item for likely mistakes. Its progress shows below the Hierarchy while the rest of the window stays usable; Cancel stops it, and each finding selects its item. See [Check items](#check-items).
- Type in the search box above the Hierarchy, or press Control+F, to show only matching rows; Escape or its clear part shows every row again. See [Search the Hierarchy](#search-the-hierarchy).
- Drag a Hierarchy row other than Scene up or down to reorder Scene's children; a blue line marks the insertion point, the row's name follows the pointer and Escape cancels. With a row focused, Alt+Up/Down moves it one place. See [Reorder the Hierarchy](#reorder-the-hierarchy).
- Select Cube or another row in the [TreeView](tree-list.md). Arrows move focus, Enter/Space selects, and Left/Right collapses/expands Scene. Disclosure never changes controlled selection. The selected row casts a small shadow onto the next row, even while that row is hovered; see [Selection elevation](#selection-elevation).
- Control+click, Shift+click or Shift+arrows to select several rows; Enabled and Reset then apply to all of them. See [Multiple selection](#multiple-selection).
- Tab to the [tabs](tabs-toolbar.md) above the properties and use Left/Right to switch sections. General holds Display name, Enabled, Amount, Scale, Position and Notes. Display holds Visibility, Cast shadows, Purpose, Color and Material. Use Items to [edit several items from one table](#edit-items-in-a-table).
- Tab into the General [Grid Inspector](grid.md). Edit Display name with committed text, exact Ctrl+A, arrows, Shift selection, Home/End and Backspace/Delete; Control+arrows and Control+Backspace/Delete work by word. Click to place the caret, Shift+click to extend and drag to select; the focused editor paints its caret and selection. Text editing consumes supported keys before tree navigation.
- Click a property caption, such as Display name or Scale, to focus the control beside it without changing it; see [Property captions](#property-captions).
- With Display name focused, exact non-repeating Ctrl+C copies the selected committed bytes, Ctrl+X copies and then deletes the selection, and Ctrl+V replaces the selection through the ordinary name-edit command. Windows interactive mode exchanges Unicode text with the OS clipboard. Empty selection copy/cut and empty text paste do nothing. Paste rejects CR/LF, embedded NUL, malformed Unicode and results above 4096 UTF-8 bytes, preserving the accepted name and selection; diagnostics print to stderr and the window remains usable.
- With Display name focused, type Japanese through the Windows IME. Preedit appears inline in the editor, the candidate window opens at the preedit caret, Enter commits and Escape cancels; see [Japanese IME composition](#japanese-ime-composition).
- Rejected name input, including typing beyond the 4096-byte limit, keeps the accepted text, selection and focus. Name-edit and clipboard failures show as a red error notice in the window's bottom-right corner, with a short reason for text validation failures; see [Notices](#notices). A successful name edit or clipboard operation clears the notice; navigation alone retains it. Stderr records the operation, original target item and located diagnostics. Presentation rejection also preserves the accepted inspection and view, so retry can use the retained revision.
- Activate Enabled or adjust Amount with Left/Down, Right/Up, Home/End or a pointer drag. Amount has integer stops from 0 to 100 in steps of 5.
- Tab to Scale, a [NumberInput](text-number-input.md) from 0 to 10. Type a decimal and press Enter to apply it, or Escape to restore the accepted value; Up/Down or the `-`/`+` parts step by 0.1. Drag its label or field sideways to scrub; see [Scrub numeric fields](#scrub-numeric-fields).
- Tab on to Position, a [VectorInput](vector-input.md) whose X, Y and Z are separate Tab stops from -1000 to 1000. Each edits, applies, reverts, steps by 0.1 and scrubs like Scale. See [Position vector input](#position-vector-input).
- Tab on to Notes, a multiple-line [TextEditor](text-editor.md). Enter starts a line, Up/Down move by row, Home/End move within the row and Control+Home/End to the ends; copy, cut, paste and the IME work as for Display name. See [Notes text editor](#notes-text-editor).
- On the Display tab, Tab to Visibility, which enters at the checked choice. Arrows move between Inherited, Visible and Hidden, wrapping, and select the focused choice; a pointer press selects directly. See [Visibility choice](#visibility-choice).
- Tab to Cast shadows and press Enter/Space, or click its track, thumb or label, to toggle the [Switch](checkbox-switch.md). See [Shadows switch](#shadows-switch).
- Tab to Purpose, a [ComboBox](combobox.md). Enter/Space, Alt+Down or a click opens its list at the current choice; Up/Down/Home/End move, Enter or a click chooses, and Escape, Alt+Up, Tab or an outside press closes without choosing. See [Purpose ComboBox](#purpose-combobox).
- Tab to Color, a [ColorPicker](color-picker.md) showing a swatch and `#RRGGBB`. Enter/Space, Alt+Down or a click opens its panel at the saturation/value area; arrows adjust saturation and value, Tab moves to the hue strip, whose arrows and Home/End adjust hue, and a press or drag on either applies the color under the pointer. Enter, Escape, Tab past the strip or an outside press closes the panel and keeps the applied color. See [Display color picker](#display-color-picker).
- Tab on to Material, a [SearchableComboBox](searchable-combobox.md) showing the item's material. Type part of a name, such as `metal`, to open its list of matching materials; Up/Down move the highlighted one and Enter or a click chooses it. Down, Alt+Down or the arrow opens every material, and Escape, Tab or an outside press closes without choosing. See [Material searchable combobox](#material-searchable-combobox).
- Tab on to Texture, a [FilePathInput](file-path-input.md). Type an image path, or press Browse… or run Choose texture file from the command palette to pick one in the Windows file chooser; a red line below the field says when the path is not an image file or the file is missing. See [Texture file path](#texture-file-path).
- Drag the closed Color swatch onto a Hierarchy row to copy the shown item's Display color to that item; every row it can be dropped on shows a light blue border, a dashed ring marks the row under the pointer and a small swatch follows the pointer. See [Copy a Display color by dragging](#copy-a-display-color-by-dragging).
- Change any property and a blue Modified badge appears on the property card's top edge; Reset, or a property returning to its reset value, removes it. See [Scale hint and Modified badge](#scale-hint-and-modified-badge).
- Select another item and return. Every item retains its own name and notes owners, revisions, UTF-8 byte selections, enabled flag, amount, accepted scale and pending scale draft, visibility, shadows value, purpose, display color and material. The edited display name also appears in the Hierarchy.
- Wheel either panel or drag the handle between them. Focus navigation reveals controls; scrolling and panel/window resizing do not change item values. Side-by-side panels keep at least 140 (first) and 320 (second) logical units, stacked ones 120 each, plus the 8-unit handle; smaller windows clip overflowing minima.
- Drag the Inspector or Hierarchy tab to dock that panel below, above or beside the other one, or into its tabs; a blue rectangle shows where it will go and the panel's title follows the pointer. Press the × beside a panel's tab, or Delete on the tab, to close the panel, and View > Panels to open it where it was. Reset panel layout in the palette puts them back. The window opens again with the arrangement it was closed with. See [Dock panels](#dock-panels).
- Use the [menu bar](#menu-bar) along the top of the window: click Edit, Item, View or Help, or press F10 and use the arrow keys, to run a command the palette also offers. A command returns focus to where it was.
- Use the header [toolbar](tabs-toolbar.md): Tab enters at Item actions, and Left/Right/Home/End move to Rename and Reset without running them. Reset restores every selected item's properties except its name. See [Item tools](#item-tools).
- Press Ctrl+Z to undo the last edit and Ctrl+Y or Ctrl+Shift+Z to redo it, or use the toolbar's Undo and Redo. Typing into one field undoes as a whole, and so does a drag. Undo shows the item and tab the edit was made on. See [Undo and Redo](#undo-and-redo).
- Open Item actions, or right-click the selected-item button at the top of the Inspector. Shift+F10 opens the same context actions from that button. Rename, from the menu or the toolbar, shows General and focuses the retained name editor; Toggle enabled shares the Checkbox command. Escape/Cancel or an outside press dismisses the menu. The runtime routes both menus: closing runs `menu.close` and opening the context actions runs `menu.context` at the requested point. These operations need no destructive confirmation, so no Dialog is added.

The context target is the selected-item button, not arbitrary unselected hierarchy rows. No command silently selects a different item on right-click.

## Multiple selection

The Hierarchy is a [multiselectable TreeView](tree-list.md#select-several-items). The application keeps a `CollectionSelection` (the selected keys and the anchor) and the shown item, the one the Inspector edits, which is always one of the selected keys. Every row still requests its own `select.<key>` command; the host attaches a gesture and applies it with `select_items` over `selectable_keys` of the Hierarchy items.

| Input on a Hierarchy row | Selection | Shown item |
| --- | --- | --- |
| Click, Enter, Space | Only the row | The row |
| Control+click, Control+Space | Row added or removed; it becomes the anchor | The row if added; otherwise unchanged, or the first remaining key if it was the row |
| Shift+click, Shift+Space | The rows from the anchor to the row | The row |
| Control+Shift+click | The rows from the anchor to the row, added | The row |
| Shift+Up/Down/Home/End | Focus moves as without Shift, then the rows from the anchor to the new row | The new row |
| Control+A | Every visible row added (`hierarchy.select_all`) | Unchanged |

Plain arrows still move focus without selecting. A click takes its modifiers from the release, which is when the row activates. Removing the only selected row with Control does nothing, because the Inspector always shows an item. Semantic activation and Replay use the plain gesture. Collapsing Scene keeps selected children, and Control+A keeps them too; a plain selection drops them.

Every selected row has the [raised selection appearance](#selection-elevation); a following selected row covers the previous one's shadow. The Selected button reads `Selected: <id> +<n>` when n other items are selected. It now requests `selection.show`, which changes nothing, so activating it keeps the selection. The property card, Rename, clipboard and the name and number editors work on the shown item only. Two commands apply to every selected item, each as one [history](#undo-and-redo) entry:

- `item.enabled` (the Enabled checkbox and Toggle enabled) sets every selected item to the opposite of the shown item's value, so a mixed selection becomes uniform.
- `item.reset` (the Reset tool) restores every selected item as Reset restores one.

A history entry also records the selection it applied to, and Undo and Redo restore that selection with the shown item. Dragging moves only the dragged row.

The window-free smoke checks the `multiselectable` tree, every row of the table above, the selected rows' shared appearance and the Selected label, bulk Enabled and Reset with one entry each, Undo restoring both items and selection, the Selected button keeping the selection, the kept last row, and collapsed children kept by Control+A and dropped by a plain selection. The [`multi-select` snapshot](#snapshot-bundles) shows a Shift range plus a Control+click row. The sample Windows host sends Control+Space and Shift+Space outside editors. The injected native smoke does not cover multiple selection, because the host reads modifiers from the keyboard state rather than from the injected messages.

## Reorder the Hierarchy

The Hierarchy's order is host data: Scene is the root and every other item is its child, in the order of the application's item list. The runtime routes the Hierarchy's [row drags](tree-list.md#drag-items-to-reorder) through its `CollectionReorder` and stages each on a `row_drag` state, after the Inspector's popup and other drag dispatchers and before the splitters. That state's check refuses Scene as a source and clears a target that would leave the order unchanged, and brings the sheet that dims the source and marks the target. Every move goes through one node-free typed command, `item.move`, resolved with `CommandSnapshot::resolve`:

| Argument | Type | Meaning |
| --- | --- | --- |
| `item` | object ID | The moved Scene child |
| `target` | object ID | The row it lands next to |
| `placement` | enumeration `before` / `after` | Which side of `target` |

The host publishes every item ID as a command object, so stale or unknown IDs fail resolution. Execution moves the item in the candidate state; Scene, a target before Scene and drops that leave the order unchanged reject with `item_move`. After the Scene row means the first child position. Moving keeps each item's data, the selection and the focused row.

- A press on a row still focuses it, and a release without 4 units of travel still selects it. Dragging Scene does nothing special: its release selects Scene as a click would.
- While dragging, the source row is dimmed to 45% opacity as one [offscreen layer](../architecture/rendering.md#implemented-offscreen-layers), so its fill hides its own elevation shadow and label underneath instead of each fading separately, and a valid target shows a two-unit blue inset band on its top (`before`) or bottom (`after`) edge. Positions that would not move the item show no band. Wheel scrolling moves the band with the rows under the pointer.
- While dragging, a [drag preview](drag-preview.md) chip naming the dragged item follows 14 units below and right of the pointer, or above or left of it near the window's edges. It takes no pointer input and has no semantic entry, so the band under it stays reachable.
- Releasing over a valid target runs `item.move` once, and the moved row glides over 0.16 seconds from where it was shown to its new place. Releasing elsewhere, Escape, `PointerCancel` and Tab cancel without a command or selection.
- With a Scene child focused, Alt+Up and Alt+Down run the same command one place up or down, keeping focus on the row; at the ends they do nothing.

The window-free smoke checks the typed descriptor and published IDs, the threshold, dimming and insertion bands without a command, the name chip's position, text, pointer transparency and missing semantic entry, the dragged row's single layer and its pixels against the row without its shadow and against per-command alpha, no-op positions, one command per drop with data, the dropped row's glide from where it was shown with the hit on it halfway, selection and feedback retained or cleared, the first-child position below Scene, Escape and `PointerCancel` removing the chip, the immovable Scene, click selection, Alt+Up/Down with retained focus and an empty move at the top, and direct rejection of moving Scene. The injected native smoke drags Light below Camera with Windows mouse messages under OS capture. The [`row-drag` snapshot](#snapshot-bundles) holds Cube over the Light row. Automatic scrolling while dragging, reparenting and dragging between panes are not included.

## Search the Hierarchy

A [SearchBox](search-box.md) (`search`) sits above the Hierarchy tree in the left pane, with the placeholder `Filter items`. Its query is view state shared by every item: it is not recorded in [history](#undo-and-redo) and Undo does not change it. While the committed query is not empty, the tree shows only the rows whose names contain it, ignoring ASCII case, together with Scene. Typing filters at once; an IME preedit shows in the box but filters only when committed. A query that matches nothing leaves an empty tree with the text `No items match.`.

- Tab reaches the search box after the header toolbar and the Hierarchy panel tab, and before the Hierarchy. Control+F focuses it from anywhere outside a popup and selects the query, so typing replaces it.
- In the search box, Escape clears the query and Down moves focus to the first matching row. Copy, cut, paste, the IME, pointer caret placement and the editing keys work as in Display name.
- A press on the `×` clear part, shown while the query is not empty, focuses the box and clears the query.
- Starting a search expands Scene so its matching children show. Scene can still be collapsed and expanded while searching.
- Selection is kept: hidden selected items stay selected, and the Inspector keeps showing the shown item even when its row is hidden. Bulk commands still apply to every selected item. Shift ranges and Control+A use the visible rows.
- Reordering waits for the search to be cleared, because the filtered tree hides rows between the visible ones. Dragging a row selects it as a click does, Alt+Up/Down do nothing, and `item.move` is disabled with the reason "Clear the search to reorder items.". Dropping a Display color onto a visible row still works.

Typing runs `hierarchy.search` with each edit request. Clearing runs the node-free `hierarchy.clear_search` command, labelled Clear search, which is disabled with "The search is empty." when there is nothing to clear; an agent can find it in the [capability manifest](#capability-manifest).

The window-free smoke checks the empty box with its placeholder and the pane geometry, Control+F, case-insensitive filtering without history entries, Down to the first match, selection of a filtered row, the disabled reorder by Alt+Down and by dragging, collapsing and expanding Scene, Control+F replacing the query, Control+A over the visible rows with hidden selections kept, the empty result and Down staying in the box, Escape and a repeated Escape, the clear part, Scene expanded by a new search, Undo keeping the query, a preedit that does not filter until committed, and paste. The [`search` snapshot](#snapshot-bundles) shows a filtered tree. The injected native smoke types into the box after Control+F and clears it with Escape.

## Check items

Check items (`check.start`, in the palette's Hierarchy category) looks for item settings that are probably mistakes: an item that casts shadows while hidden, and an item with zero scale. It is host-run work with a [Spinner](spinner.md) and then a [ProgressBar](progress-bar.md): a white `check-status` box appears below the Hierarchy tree, which gives it room. For 0.8 seconds, one turn, `check-progress` is a Spinner named Collecting items whose head moves one dot every 0.1 seconds, with Cancel on the row below. Then a ProgressBar with the same ID, named Checking items, takes its place and one item is checked every 0.08 seconds, in the Hierarchy order the check started with; the bar shows the percentage and `check-count` reads, for example, `8 of 17 items`. Other controls keep working meanwhile; for example, selecting a row does not stop the check.

When every item is checked, the box shows a summary such as `Checked 17 items: 2 issues` (`check-result`) with Close (`check-close`), and up to three `check-issue-<n>` buttons, such as `Cube casts shadows while hidden`, then a `+<n> more` line. A finding's button requests `select.<item>`, so the Inspector shows the setting to fix. Cancel (`check.cancel`) stops the check and shows `Cancelled after <n> of 17 items`. Close (`check.close`) hides the results. The commands are disabled with reasons when they do not apply: `Items are being checked.`, `No item check is running.` and `No item check results are shown.`. If Cancel had focus when the check stops, Close takes it, and closing the results focuses the shown item's row. The check is view state: it never changes item data or records history.

Kumihimo reads no clock. `App::advance(now)` does the work due by host time `now`, starting the check's clock on its first call, and replaces the view only when the presented progress or the Spinner's step changes; `App::working()` reports whether work remains. The Windows host calls `advance` before each frame and keeps its frame timer running while `working()` is true, even with Windows animation effects switched off. A real application would run the work on a worker and report progress the same way.

The window-free smoke checks the commands' states and reasons, collecting with a Spinner and no count, its label on one line above Cancel, a step that turns the head without changing semantics, Cancel keeping focus through the switch to `0%`, `47%` after eight items with the fill covering 8/17 of the track, no publication between steps, selection during the check, the summary and findings, a finding selecting Light, Close and its focus, Cancel after three items, focus moving to Close when the check finishes and no history. The injected native smoke runs a check on the frame timer until its results show.

## Notices

Operation results and errors show as [toasts](toast.md) in a `notices` ToastStack 16 units inside the window's right edge and 16 units above the [status bar](#status-bar), above the workspace and below the menus, popups and palette. The application keeps at most two, newest last:

| Notice | Role | Shows | Buttons |
| --- | --- | --- | --- |
| `notices-result` | `status` | What an accepted Reset or Display color drop changed, such as `Reset Cube's properties.`, `Reset 3 items' properties.` or `Copied Cube's Display color to Light.` | Undo (`edit.undo`), Dismiss (`notice.dismiss.result`) |
| `notices-feedback` | `alert` | Why the last name, notes, number, clipboard, composition, Undo or Redo operation could not finish, such as `Scale could not finish. Enter a number from 0 to 10.` | Dismiss (`notice.dismiss.feedback`) |

- A result notice offers Undo only while the edit it reports is the last one done. Undo from the notice, a later edit, or Undo and Redo from elsewhere remove it. It leaves 5 seconds (`toast_seconds`) after the first frame that shows it; while focus is on one of its buttons, its time starts again.
- The error notice stays until the operation succeeds, such as a corrected edit or Escape in Scale, or until Dismiss clears the feedback. A newer rejection replaces it.
- Notices never take focus. Their buttons are Tab stops after the workspace. When a pressed notice button leaves with its notice, focus moves to the shown item's Hierarchy row.
- The notices are view state: they change no item data and record no history. Both dismiss commands are disabled with `No such notice is shown.` while their notice is absent, so agents see which are available.

The host keeps the notices in `State::notices`. A rejection publishes the accepted state again with the error notice, which advances the view generation but runs no command. If even the accepted state cannot be presented, such as while text measurement fails, the view stays as it was and the Windows host shows the feedback in the window title instead. `App::advance(now)` expires result notices, and `App::waiting()` keeps the Windows frame timer running while one waits to expire.

Notices fade in over 180 ms and out over 150 ms with [child presence](../architecture/styling.md#implemented-enter-and-exit-animation). Dismissal and expiry remove the notice and its buttons from input and semantics immediately. The outgoing pixels remain beneath live notices and popups until the fade finishes. Windows Animation effects controls whether the host samples fades.

The window-free smoke checks: no notice at launch and disabled dismissal; Reset showing a `status` notice with Undo and Dismiss while focus stays on Reset; the corner placement; Undo pressed in the notice restoring the edit and moving focus to the row; a later edit removing the notice; expiry after 5 seconds; a focused notice not expiring; Dismiss keeping history; a rejected Scale draft showing an `alert` below the result and keeping focus; the result expiring while the error stays; Dismiss and Escape clearing the error; the Display color drop message; the palette covering the notices; and the narrow window. The [`notices` snapshot](#snapshot-bundles) shows both. The injected native smoke checks the error notice for an invalid Scale draft and paste, and presses Undo in a Reset notice.

## Status bar

A [StatusBar](status-bar.md) with stable ID `status`, named Status, spans the bottom of the window below the workspace, 24 units tall. The workspace grows and shrinks between the menu bar and the status bar, so the bar keeps the window's bottom edge at every size. Its items are muted 12-unit text:

| Item | End | Shows |
| --- | --- | --- |
| `status-selection` | Leading | The shown item's current name, such as `Cube selected`, or the count, such as `3 items selected` |
| `status-check` | Leading | While an [item check](#check-items) runs or its results show: `Collecting items`, `Checking items: 8 of 17`, then the same summary as the results, such as `Checked 17 items: 2 issues` or `Cancelled after 3 of 17 items`. Absent otherwise |
| `status-history` | Trailing | The edits done and undone in [history](#undo-and-redo): `No edits`, `1 edit`, `3 edits, 1 undone` |
| `status-items` | Trailing | `17 items`, or while [searching](#search-the-hierarchy), how many item names match, such as `3 of 17 items match` |

The check item keeps a running check in view when the Hierarchy panel is behind the Inspector's tab. The bar is view: it has no focus, actions or commands and records no history. Agents find it as the `status_bar` entry named Status and read its items as `text` entries; a [semantic diff](#semantic-diff) reports an item's change as a name change of its ID.

The window opens at 960×412, so the workspace between the menu bar and the status bar keeps its 960×360 size. [Notices](#notices) sit 16 units above the bar.

The window-free smoke checks the role and name, the launch items, the bar across the bottom edge below a workspace of the earlier size, the history count through two edits, Undo and Redo, the selection count and a renamed item, a search count without history, a check reported while the Hierarchy panel is behind the Inspector's tab with its count, cancellation, Close and a finished summary matching the results, and the narrow window, where the trailing items keep the right edge. Every [snapshot scenario](#snapshot-bundles) shows the bar.

## Item path

A [Breadcrumb](breadcrumb.md) with stable ID `path`, named Item path, is the first line of the property card, above the Selected button. It shows the path from Scene to the shown item, the one the Inspector edits, by the items' current display names: The Selected button below it has a [`fit_content`](../architecture/layout.md#implemented-intrinsic-sizing) width: it is as wide as its label instead of the card, and wraps only in a pane narrower than that; the `breadcrumb` smoke checks that it starts at the card's edge and takes less than half its width.

| Shown item | Steps |
| --- | --- |
| Scene | `path-scene`, the current location: `Scene` |
| Any other item, such as Cube | `path-scene`, a button requesting `select.scene`, then `›` and `path-cube`, the current location: `Cube` |

Every item other than Scene is Scene's child, so a path has at most these two steps. A name that does not fit beside Scene ends with an [ellipsis](../architecture/text.md#implemented-ellipsis), as it does in its Hierarchy row, and semantics keeps all of it; an item whose name was erased shows its ID, as the Selected button does.

- The Scene step is a Tab stop after the Inspector's panel tab and before the Selected button. Enter, Space, gamepad Activate or a click runs `select.scene`, which selects Scene alone, as a plain click on its row does, and shows it. It records no [history](#undo-and-redo).
- The Scene step then becomes the current location, which takes no focus, so focus moves to Scene's Hierarchy row. While the Hierarchy panel is behind the Inspector's tab, nothing takes focus.
- The current location and the `›` separator take no focus or presses.

Agents find the path as the `breadcrumb` entry named Item path. Its last entry is the shown item; a `button` before it goes to Scene. A [semantic diff](#semantic-diff) reports another shown item as a removed and an added step, such as `path-cube` and `path-sphere`.

The window-free smoke checks the role and name, the launch steps, the path above the Selected button across the card, the Tab order, the shown item of a multiple selection, activation by keyboard and by a click selecting Scene alone through one command without history and focusing its row, Scene's own path, renamed, shortened and erased names, Scene renamed, activation while the Hierarchy panel is hidden, and the narrow window. Every [snapshot scenario](#snapshot-bundles) shows the path. The injected native smoke does not press it.

## Command palette

Control+Shift+P or F1 opens a [CommandPalette](command-palette.md) (`palette`) over the window, unless a popup is open or a pointer is pressed. It lists 21 commands, ranked by [`search_palette`](command-palette.md#declare-and-rank-commands) from the current command snapshot. An empty query lists them in this order:

| Category | Commands |
| --- | --- |
| Edit | Undo (`edit.undo`, Ctrl+Z), Redo (`edit.redo`, Ctrl+Y) |
| Item | Rename, Toggle enabled, Toggle cast shadows, Reset properties |
| Hierarchy | Select all (Ctrl+A), Clear search, Expand or collapse Scene |
| View | Show General, Show Display, Reset panel layout, and Show and Close for each [panel](#dock-panels) |
| Visibility | Inherited, Visible, Hidden |
| Purpose | Default, Render, Proxy, Guide |
| Help | Toggle Items help, Toggle Text editing help |

These descriptors now carry these labels, categories and descriptions, so the [capability manifest](#capability-manifest) names them too. Commands that need a gesture or a typed value, such as `item.move`, `item.color`, `dock.move` and the text and number fields, are not listed.

- Focus moves to the palette's search box, which starts empty. Typing filters and ranks the rows; the first enabled match is active, shown with a light blue fill, and the line below the list describes it.
- Up and Down move the active row, wrapping; gamepad Navigate does the same. Enter or gamepad Activate runs it, and so does a click on a row. The palette then closes and focus returns to the control that had it, except that Rename focuses the name editor.
- A disabled command stays listed but dimmed; the line below the list gives its reason, such as `Nothing to undo.` or `The search is empty.`, and Enter or a click runs nothing.
- Escape closes the palette through `palette.close` without running a listed command. The `×` part empties the query. With no match the list reads `No matching commands.`
- While it is open, the rest of the window ignores the pointer, Tab stays in the search box, and Control+F and Control+Z do nothing; Undo and Redo are available as rows.

Opening, typing and moving the active row are view state, so they record no [history](#undo-and-redo); a command run from the palette records its entry as usual. Opening runs the node-free `palette.open` command (Show all commands), disabled with "The command palette is open." while it is. Typing runs `palette.search`, Up and Down run `palette.active` and Escape runs `palette.close`, all routed by the runtime. Each row requests its own command as an ordinary action, so a disabled command disables its row in the same generation.

The translucent panel applies a 12-unit [backdrop blur](../architecture/rendering.md#implemented-backdrop-blur) to the workspace visible behind it and casts a [Gaussian shadow](../architecture/rendering.md#implemented-box-shadows) 8 units down with a blur of 24 and a spread of -4, so it shows below the panel more than around it. Beneath it, an `extra_shadows` entry adds a tight contact shadow, 1 unit down with a blur of 3, that keeps the panel's edge crisp. The search field, rows and labels stay sharp. The `palette` snapshot captures the effect.

An agent runs the same rows. `--invoke <scenario> <command> <directory>` runs a [snapshot scenario](#snapshot-bundles), opens the palette, requests the row for `<command>` with the agent source, closes the palette and writes the resulting screen as a bundle:

```powershell
& .\build\Release\kumihimo_inspector_hierarchy.exe --invoke edit-name edit.undo build\snapshots\edit-name-undo
```

A command the palette does not list, or lists as disabled, prints why, such as `command_disabled at /palette: The search is empty.`, writes nothing and exits with status 1. An unknown scenario exits with status 2.

The window-free smoke checks the closed palette and the `palette.open` descriptor, opening with focus on the search box, every declared command in order with Rename active, row names, actions, shortcut and category parts, rows without focus, a blocked Hierarchy press, Control+F and Tab, ranking and wrapping Up/Down, Enter with focus restored and one history entry, F1 with Undo, a disabled row with its reason that neither Enter nor a press runs, the empty message, the clear part, Escape through `palette.close` alone, a click, Rename, gamepad Navigate and Activate, and an agent running, and refusing, commands. The [`palette` snapshot](#snapshot-bundles) shows a filtered list. The injected native smoke opens it with F1, types, moves with Down, runs with Return and closes with Escape.

## Dock panels

The Hierarchy and the Inspector are panels of a [DockSpace](docking.md) (`dock`). Each sits in a panel group with a tab naming it; by default the Hierarchy group (`left`) is beside the Inspector group (`right`), split 220 units from the left (`main`). The arrangement is view state, like the search query: moving and resizing panels records no [history](#undo-and-redo), and Undo leaves it alone.

- Drag a panel's tab at least 4 units to move the panel. Over the other group, near an edge, a blue rectangle covers the half the panel would take; over the middle or the group's tabs it covers the whole group, meaning the panel joins its tabs. A [drag preview](drag-preview.md) chip with the panel's title follows the pointer and flips above or left of it near the window's edges. Release to move the panel there. Releasing elsewhere, Escape and `PointerCancel` cancel without a command.
- A panel can also leave its own group when that group holds both panels: drag its tab to an edge of the group.
- In a group with both panels, click a tab, or focus it and press Left/Right/Home/End, to show that panel. Only the shown panel's controls exist, so the hidden one's Tab stops are gone until it is shown again.
- Drag a handle between stacked groups up or down, or focus it and press Up/Down, to resize them. The native window shows the vertical resize cursor over it.
- Close the shown panel with the × at the end of its group's tabs, a focused tab's panel with Delete, or any panel with `dock.close.<panel>` (Close Hierarchy panel, and so on) in the palette. Its place is kept: View > Panels and the palette's Show commands (`dock.show.<panel>`) open it in the same group, tab position and size. A group whose panels are all closed leaves its space to the others. Every panel can be closed. Closing from the tab or the × focuses the tab of a panel still shown, or else the View menu.
- Reset panel layout (`dock.reset`, View) in the palette restores the default arrangement, which closes the [Performance panel](#performance-panel). It is disabled with "The panels are in their default layout." when there is nothing to reset.

The window stores the arrangement as it closes, if it changed, and opens with it the next time. The file is `%LOCALAPPDATA%\Kumihimo\inspector-layout.json`, or the one that `--native --layout <file>` names; `--native-smoke` and the window-free runs read and write none. The [rules for a stored layout](docking.md#store-the-layout) apply: a panel this version does not have is left out, and a damaged or newer file leaves the default layout with a notice that says so. Such a file stays as it is until the panels are arranged differently. The new file replaces the old one only once it is written whole.

Every move goes through one node-free typed command, `dock.move` (Move panel):

| Argument | Type | Meaning |
| --- | --- | --- |
| `panel` | enumeration `hierarchy` / `inspector` / `performance` | The moved panel |
| `target` | string | The key of the group it lands on, such as `left`, `right` or a generated `stack-<n>` |
| `placement` | enumeration `center` / `left` / `right` / `top` / `bottom` | Join the group's tabs, or split the group and take that side |

The runtime routes the tab drags through the DockSpace's `DockRearrange` and stages each on a `tab_drag` state, which the composition reads for the blue rectangle and the title chip, after the Inspector's popup and other drag dispatchers and before the Hierarchy row drags; a drop clears it and requests `dock.move`. The host computes a new split's size as half of the target group's accepted extent, so a drop and an agent's request with the same arguments give the same layout. A missing group, a `center` move into the panel's own group and an edge of a group holding only the moved panel reject with `dock_move`. Each tab requests `dock.show.<panel>` (Show Hierarchy panel, Show Inspector panel), and every split handle requests `dock.resize`, which carries the size from that split's dispatcher.

The window-free smoke checks the default layout, names and the typed descriptor, a tab click without a move, the center and bottom previews and the indicator's geometry and pointer transparency, the title chip's position, text, pointer transparency and missing semantic entry, its flip above the pointer near the window's bottom edge and its removal on drop and Escape, one `dock.move` per drop with edits, selection and history kept, the stacked groups' shared width and resolved size, keyboard and pointer resizing with the vertical cursor, Escape and an outside release, rejected agent moves, joining tabs and switching them by click and arrow keys, splitting a panel out of its own group, Reset panel layout, and Undo leaving the layout alone. The [`dock-drag`, `docked` and `tabbed` snapshots](#snapshot-bundles) show a preview and both kinds of result. The injected native smoke drags the Inspector tab below the Hierarchy under OS capture, checks the vertical cursor and resets the layout.

The window-free `panels` smoke checks the named close buttons, a click that gives the whole workspace to the other group, opening a panel at its old place and size, Delete on tabs with a neighbor, a modifier and a held key, every panel closed and opened again in another order, no history, and a second application that opens with the arrangement the first one stored, also with an unknown panel in the file, and with the default after an empty, a cut off and a newer file. The [`panel-closed` snapshot](#snapshot-bundles) shows the Hierarchy alone.

## Performance panel

Show Performance panel (`dock.show.performance`, View > Panels and the palette) opens a [PerformancePanel](performance-panel.md) as a tab beside the Inspector, or shows its tab when it is already open. It observes the Inspector's own runtime through its `FrameProfiler`, so its figures include the panel's own updates and say so. The native window starts capture at launch and shows a new snapshot of the newest 120 frames every 100 ms while the panel is shown and live, through its poll timer; a hidden or paused panel takes no snapshot. Window-free runs keep capture off until a scenario starts it.

- Capture (`performance.capture`, Toggle profiling capture) starts or stops recording. Pause display (`performance.pause`) holds the shown frames while recording continues; resuming shows the newest frames at once. Clear (`performance.clear`, Clear frame history) drops the history and the selection.
- Older, Newer and Latest (`performance.older`, `performance.newer`, `performance.latest`) select a frame, which the plot marks and the detail tables show with its stages and work counters.
- Glyphs, above the frames, shows what each update took from the glyph cache or had to rasterize, and how full its atlas is. It is there when the host prepares glyphs inside its updates: in the native window and with `--fonts`.
- Fonts, below the frames, names the faces that supply the text on screen, with the glyphs of each and how many of them are fallback for a character that the text's first face lacks. Its summary counts the characters no face has and names the first by code point and element, such as `U+2603 in hierarchy-item-cube`. It refreshes and pauses with the frames, also while capture is stopped, and [observes](../architecture/inspection.md#implemented-font-observation) outside the recorded updates, so its shaping is in none of the figures. Without `--fonts` the only face is `Fixed cells`.
- The panel's state stays out of the items' state: its commands make no [history](#undo-and-redo) entries, and Reset panel layout closes it.

The window-free `performance` smoke records with a clock that advances 0.25 ms at every reading, so every duration is repeatable. It checks that the panel starts closed and opens beside the Inspector, that a refresh shows the recorded frames labelled inclusive and the face of the shown text and a second one within 100 ms changes nothing, that fallback glyphs and a missing character are counted and named, the glyph cache and atlas figures, that a paused display holds its frames while an item edit is recorded and resuming shows them, Latest and Older selection with the plot's summary and the stage table, stopped capture recording nothing, Clear, no history entries and Reset panel layout closing the panel. The [`performance` snapshot](#snapshot-bundles) shows the panel with a selected frame, and `fonts` its faces.

## Undo and Redo

The application keeps its own edit history; Kumihimo stores none. An entry holds the accepted data of every item before and after one edit. That data is the Hierarchy order, name and notes text with their selections, and Enabled, Amount, Scale, Position, Visibility, Cast shadows, Purpose and Display color. Selection, the shown tab, help topics, Scene disclosure, popups, the pane split, scroll offsets and pending numeric drafts are view state and are never recorded.

The host does not mark commands as edits. After a command runs, the host compares the candidate's item data with the accepted data, and only a change records an entry. Selecting, Rename, a Reset that changes nothing and draft-only typing record nothing. An entry is joined by the next edit only when both have the same merge key: the command, the selected item and the input that caused it.

- Typed text (committed characters, Backspace/Delete, Enter in Notes and a committed IME composition) uses one key per field and item. Typing stays in one entry until focus moves to another control, another edit is recorded, or Undo/Redo runs. Paste and cut are always their own entries.
- Any other edit uses the input gesture that caused it. A pointer press starts a new gesture. Moves, the release and keys pressed while a pointer is down continue it, and any other event starts a new one. A Scale/Position scrub, an Amount drag or a Display color drag is therefore one entry. A gesture that returns to its start value, such as a scrub cancelled with Escape, removes its entry.
- A new entry after Undo discards the redo branch. History keeps the latest 100 entries.

`edit.undo` and `edit.redo` are ordinary commands. Their enabled state comes from the candidate's history, published with each generation as `CommandState` with "Nothing to undo." / "Nothing to redo." reasons. They are shown as Undo (`tool-undo`) and Redo (`tool-redo`) in the header toolbar, after a second VerticalSeparator (`history-separator`). Disabled tools are skipped by toolbar arrows. Windows narrower than 720 units leave out the `heading` text, which the window title repeats, so the whole toolbar fits the 492-unit minimum. Before this change, Reset was partly clipped at that width. When Undo runs out of entries while focused, focus moves to Redo, and Redo hands focus back the same way. Ctrl+Z, Ctrl+Y and Ctrl+Shift+Z resolve the same node-free commands and repeat while held. They are routed before text editing, whose own [undo](text-editor.md#undo-and-redo) the Inspector turns off, so they also work inside Display name, Notes and the numeric fields. While a pointer is pressed they do nothing, so an open gesture is never split.

Undo and Redo first check that the accepted data still equals the entry's expected side, and reject with `history_mismatch` if it does not. They then reapply the Hierarchy order and each changed value, restore the entry's selection and shown item, show its tab, close any popup and close the open merge. Restored text gets a new revision with the recorded selection, so requests against the replaced revision reject. A restored number replaces that field's draft with its canonical text. A field whose value is unchanged keeps its pending draft. A presentation rejection keeps the accepted data and history position and reports `Undo could not finish. Try again.` (or `Redo ...`). A later success clears the notice.

The window-free smoke checks: disabled tools and no-op shortcuts at the start; the tools inside the header at 960 and 492 units; one entry for typing, with the caret, Hierarchy label and stale-revision rejection restored; Ctrl+Y and Ctrl+Shift+Z; new entries after Redo and after a focus change; paste between typed text; no entries from navigation or presentation; returning to the item and Display tab; Reset as one entry with a pending draft kept; replaced drafts for applied numbers; scrub, cancelled scrub and Slider drags; shortcuts waiting for a pressed pointer; reorder; toolbar keyboard and pointer activation with focus hand-off; rejected presentation; and the 100-entry limit. The injected native smoke reaches Undo with Right after Reset and traverses with Control+Y/Control+Z. History is in memory only; it is not persisted, shown as a list, labelled per entry or shared between windows.

## Application appearance

The ordinary form now uses a larger heading, a white rounded Hierarchy panel, muted property labels and compact multiline help. Hierarchy rows have a 30-unit minimum height; the controlled selection has a blue fill and white text, while keyboard focus has a separate inside border and smooth outside outline. Buttons, name editing, the enabled value, rounded Slider parts and padded item menus share the blue-gray palette. The property card retains its radial highlight and outer shadow; the name input has a subtle inset shadow.

The application-local stylesheet targets public author IDs and classes, including the documented generated TreeView, Slider and Menu IDs. Hover, active and focus rules change paint only: their borders already reserve space in the base styles. The host resolves feedback against the accepted tree and layout, then prepares paint and inspection together before replacing either. Stationary hover survives ordinary view replacements through the existing compatible pointer policy; pointer release/cancellation clears active feedback, including the custom Slider drag. Hover never edits item data or publishes a command generation.

The Inspector uses a 72-unit label column and a control column with a 202-unit minimum. The 200-unit Slider track has no extra horizontal padding, so its full travel fits the existing 320-unit pane minimum, including card borders and pane/card padding. Both pane minima fit a 492-unit window including the application padding; smaller windows still clip the overflowing minima. Focus reveal and wheel scrolling retain their ordinary behavior.

The window-free smoke checks distinct hover/press/selection/focus pixels at scales 1, 1.25, 1.5 and 2, inherited selected-label color, stable row geometry, cancellation and once-only selection, stationary Slider feedback, minimum-width track containment and retained item data. Pixel comparisons omit glyph commands to isolate the changed decorations; the injected Windows smoke still presents the complete form with the existing GDI glyph adapter. Base appearance remains application styling, not a new widget skin API or text shaper; the focus decoration uses the built-in stroke below.

## Feedback motion

Feedback fades instead of flipping. The stylesheet declares [property transitions](../architecture/styling.md#implemented-property-transitions) on base rules, so every state rule for the same node shares their timing:

```cpp
constexpr Transition control_motion{{.background = true, .border_color = true, .outline = true}, .12f,
                                    Easing::ease_out};
constexpr Transition row_motion{
    {.opacity = true, .background = true, .border_color = true, .color = true, .box_shadow = true, .outline = true,
     .layout = true},
    .16f, Easing::ease_out};
constexpr Transition toggle_motion{{.background = true}, .18f, Easing::ease_in_out};
```

Controls, the menu button, Position components and the splitter handle use `control_motion` for hover, press and focus. Hierarchy, menu, Purpose and help rows, Visibility choices and section tabs use `row_motion`, so selection fades its fill and text color and raises its elevation shadow from transparent, a focus ring fades in, a dragged row fades to its drag opacity and back as one layer, and a row or tab that a change moves glides to its new place. The Cast shadows track fades using `toggle_motion` while its thumb moves through an absolute inset transition. The Enabled status dot fades and scales about its center over the same 0.18 seconds.

`App::present(now)` takes the accepted view's styles as targets on each frame and returns its own paint list unless a transition is running, otherwise a list painted from `StyleTransitions::present(now)`. A [`LayoutTransitions`](../architecture/layout.md#implemented-layout-transitions) member takes the accepted layout on the same frames and adds the moving rows' presentation transforms. A geometry track or a moving row rebuilds layout and editing geometry from that sample for paint, input and inspection. `App::animating(now)` reports whether more frames are needed. The Windows host passes seconds since the window opened, presents each paint through `present`, and requests frames through the shared window's optional `animating` callback: a 16 ms timer repaints while it holds, stops when it settles or the window is minimized, and the next ordinary paint presents the frame for its time. With Windows animation effects switched off (`SPI_GETCLIENTAREAANIMATION`), the host resolves styles with [`Motion::none`](../architecture/styling.md#implemented-motion-preference), so each change shows its accepted frame at once; it reads the setting at start and when Windows reports a change.

The window-free smoke drives an explicit clock: a hovered row presents its resting fill on the first frame, an ease-out fade passing halfway early with the hover hue rather than black, and a CPU pixel between the resting and hover pixels; layout, semantics and the hit stay on the accepted view. Leaving mid-fade reverses from the presented fill and restarts the duration. Selection fades its shadow in while `z_index` follows at once; the Display tab's Switch track eases over 0.18 seconds; settling presents the accepted frame. The injected native smoke hovers a row, requires a running transition, pumps the frame timer until it settles and requires at least three presentations. Ordinary Inspector snapshot scenarios use fixed Replay. The `shadows-motion` scenario records the transition and a 90 ms tick for the intermediate frame.

## Property sections

The Inspector uses an ordinary [Tabs](tabs-toolbar.md) element with stable ID `sections`, named Property sections. General and Display compose their [reflected properties](#reflected-properties) in the card's `properties` Grid. While that Grid is narrower than 360 units, in the narrow window or after the docked Inspector pane is dragged narrow, a [width layout](../architecture/layout.md#implemented-width-layouts) arranges it as a column, so each caption sits above its control; widening it restores the caption column. The `placement` smoke checks both, and that the selection and its values are unchanged. Items fills the pane with the [TreeTable](#edit-items-in-a-table) below the tabs. The host stores the shown section once for the application, so it survives item selection. Each tab requests its own `section.<key>` command. Left/Right and pointer presses share that path, and the host composes only the active tab's controls. Tabs show the generated blue bottom indicator. The stylesheet adds muted text, a blue selected label, hover/press backgrounds and a solid focus outline. The tab list `sections-list` is [sticky](../architecture/layout.md#implemented-sticky-positioning) at the Inspector's top edge on a pale, raised strip, so while the property card scrolls the tabs stay in view until the sections leave.

Rename, from the item menus or the toolbar, first shows General and then focuses the name editor. Host checks that compare focus with the name or Scale editor treat an absent control as unfocused, so the Display section disables text, clipboard and IME routing rather than matching a missing node. The window-free `workflow` smoke scrolls the short Inspector past the tabs and checks that they hold at its top edge and still take a press. The window-free smoke checks the `tab_list`/`tab` roles, names and selected state, Tab entry at the selected tab and on into the panel, Shift+Tab return, one command per Right/Left with wrapping and panel replacement, the indicator, Down into the panel without selecting, pointer selection, retention across item selection and Rename returning to General. The injected native smoke selects Display with a Right arrow message before reaching Visibility, and checks that context Rename shows General again.

## Menu bar

A [MenuBar](menu-bar.md) with stable ID `menubar`, named Application menu, spans the top of the window above the header, 28 units tall with a white fill and a bottom border. With the [status bar](#status-bar) below the workspace, the window opens at 960×412, so the workspace keeps its earlier 960×360 size. Its four menus list commands the [command palette](#command-palette) also offers, labelled as there:

| Menu | Trigger | Commands |
| --- | --- | --- |
| Edit | `menubar-edit` | Undo, Redo, Select all, Clear search |
| Item | `menubar-item` | Rename, Toggle enabled, Toggle cast shadows, Reset properties, Check items |
| View | `menubar-view` | Show General, Show Display, Panels (Show Hierarchy panel, Show Inspector panel), Reset panel layout |
| Help | `menubar-help` | Toggle Items help, Toggle Text editing help |

- A click on a trigger opens its menu at its first enabled command. While a menu is open, hovering another trigger opens that one instead, and a click on the open trigger or outside the bar and the menu closes it without clicking through.
- F10 focuses Edit without opening it, and F10 again returns focus to where it was. Left/Right move between the triggers; Down, Enter or Space opens the focused one. Tab enters the bar at Edit, as one stop before the header toolbar.
- In an open menu, Up/Down move between the enabled commands, wrapping, and Left/Right open the previous or next menu. Escape closes the menu back to its trigger; Escape again returns to where focus was. Tab closes the menu and continues after the bar.
- View > Panels is a submenu item ending in `>`. Hovering it shows the Panels submenu beside it, keeping focus on the item; hovering another View row, including the disabled Reset panel layout, closes it. Right, Enter or Space on Panels opens the submenu at Show Hierarchy panel; Left or Escape closes it back to Panels.
- Running a command closes the menu, and any open submenu, and returns focus to where it was, except that Rename focuses the name editor. Disabled commands, such as Undo with nothing to undo or Clear search with an empty search, are dimmed and run nothing.

Each trigger requests its `menubar.<key>` command, labelled Edit menu, Item menu, View menu or Help menu in the [capability manifest](#capability-manifest), which opens its menu, closing any other popup, or closes it while it is open; it records no history. Panels requests `submenu.panels`, labelled Panels menu, which opens the submenu, or closes it while it is open; run from elsewhere, it also opens View. Every command row requests the command itself, so command state disables rows in the same generation, and the host closes the menu after an accepted command. The runtime routes F10, switching and dismissal before the other popups, and closing the open menu runs its `menubar.<key>` command. While the command palette is open, its Modal blocks the bar.

The window-free smoke checks the `menu_bar` role and name, collapsed triggers under it, the bar's geometry across the window's top edge, F10 entry, Left/Right between triggers, Down opening Edit at its first enabled command with Undo disabled, switching and wrapping with Left/Right, Down skipping a disabled command, Escape to the trigger and back to the Hierarchy row, Toggle enabled through one command returning focus, Edit > Undo, Tab leaving the bar, a trigger click, hover switching and command focus, a command click, closing through the trigger's command by pressing the open trigger and outside without clicking through, the palette's Modal over the bar, Item > Rename focusing the name editor, View > Panels opening beside its item on hover and closing on hover over the disabled Reset panel layout, Right, Left, Activate and Escape on the submenu, a submenu command running once and returning focus, and every trigger reachable in the 492-unit window. The injected native smoke enters the bar from the name editor with a `WM_SYSKEYDOWN` F10, opens Item with Right and Down, and returns to the name editor with two Escapes. The [`menu-bar` snapshot](#snapshot-bundles) shows the open Item menu, and the `submenu` snapshot shows View > Panels open.

## Item tools

The header's Item actions button now belongs to an ordinary [Toolbar](tabs-toolbar.md) with stable ID `item-tools`, named Item tools, followed by Rename (`tool-rename`) and Reset (`tool-reset`) buttons and then [Undo and Redo](#undo-and-redo) in the `control` class. The toolbar is one Tab stop at Item actions, so the existing sequential order is unchanged; Left/Right/Home/End move among the enabled tools without running a command, and Enter/Space or a press activates the focused tool. Item actions still opens its Menu. Rename shares the menu's `item.rename` command. Reset requests the new `item.reset` command, which restores the selected item's Enabled, Amount (50), Scale (1, replacing any pending draft with a new revision), Visibility (Inherited), Cast shadows, Purpose (Default) and Display color (50% gray) values while keeping its name; other items are unchanged.

The window-free smoke checks the toolbar role and name, single-stop entry/exit, wrapping movement without commands, Home/End, Reset through one command after changing every property, pointer Reset limited to the selected item, toolbar Rename and the retained menu trigger. The injected native smoke reaches the toolbar with Tab, moves to Reset with Right arrow messages without changing the item and resets with Space.

An ordinary [Spacer](../architecture/ui-model.md#implemented-c-form-authoring) with ID `header-space` sits between the title and the toolbar, so the tools stay at the trailing edge of the header as the window widens. It is transparent to the pointer and adds no Tab stop or semantic entry. The header row uses [baseline alignment](../architecture/layout.md#implemented-baseline-alignment), so the 20-unit heading's text sits on the same line as the Item actions label, the toolbar's first baseline.

A [VerticalSeparator](../architecture/ui-model.md#implemented-c-form-authoring) with ID `tools-separator` divides the Item actions menu trigger from the Rename and Reset commands. The toolbar keeps its default `center` alignment; the 1-unit line spans the tools' height through the separator's own [`align_self: stretch`](../architecture/layout.md#implemented-child-alignment). Below the property card, a HorizontalSeparator with ID `help-separator` divides the card from the help text across the Inspector column. Both expose an unnamed `separator` entry without actions or focus and pass presses through, so toolbar movement, Tab order and the help's content are unchanged. The window-free smoke checks their geometry, roles, toolbar parentage, pointer transparency and the absence of `missing_name` warnings.

## Hierarchy and toolbar icons

Hierarchy rows show a line icon for their kind before the name: layers for Scene, a cube, a sphere, a light bulb, a camera, and a rounded square for the extra items. Rename, Reset, Undo and Redo show a pencil, a circular arrow and two curved arrows. The icons are original 24-unit SVG strokes in `currentColor`, given through [`TreeItem::icon` and `ButtonProps::icon`](vector-image.md#icons-in-buttons-and-collections), so they follow the row and button colors: white on the selected row and grey on disabled tools. They are decorative, so names, semantics, focus and commands are unchanged. The wider tools raised the width below which the header leaves out its heading from 640 to 720 units. The window-free smoke checks at 960, 720, 719 and 492 units that the heading never overlaps the tools and the tools stay inside the header.

## Help topics

Below the help Separator, the help text is an [Accordion](accordion.md) with stable ID `help` and two topics: Items (`items`: per-item edits and reordering) and Text editing (`editing`: clipboard and caret keys), each line a muted [RichText](rich-text.md) paragraph `help-<key>-<n>`. Key names are bold, and the Items topic's last line, "Edit every item in the Items table.", links to the Items tab: the `help-items-3-link-items` link requests `section.items`, the same command as the Items tab. The host stores the open topics once for the application in a set that starts with Items, so they survive item selection, and each header requests its own `help.<key>` command, which opens or closes only that topic. Headers reuse the Hierarchy row feedback through application rules on their generated IDs, with muted markers and an 8-unit indent for open topics. They are ordinary Tab stops after the property card, with the open Items topic's link between them; a press focuses the header and toggles it, and Enter/Space toggle the focused one.

The window-free smoke checks the headers' `button` role, names and `expanded` state, the help lines' `paragraph` names, a bold key name, the `link` entry and its action, Tab from the Items header through the link to the next header, a press on the link that shows the Items tab through one command, panels composed only while open, keyboard and pointer toggling through one command each with focus kept on the header, independent topics and retention across item selection.

## Reflected properties

The property card is generated from one [property schema](property-reflection.md), `item_schema`, instead of rows written out per property. It declares the General and Display sections and twelve properties in order, each with the ID its editor keeps:

| ID | Caption | Editor | Base command | Range, choices or components | Reset |
| --- | --- | --- | --- | --- | --- |
| `name` | Display name (named Name) | text | `item.name` | | none |
| `enabled` | Enabled | checkbox | `item.enabled` | | on |
| `amount` | Amount | slider | `item.amount` | 0–100, step 5 | 50 |
| `scale` | Scale | number | `item.scale` | 0–10, step 0.1 | 1 |
| `position` | Position | vector | `item.position` | X, Y, Z; -1000–1000, step 0.1 | 0, 0, 0 |
| `notes` | Notes | multiline | `item.notes` | | none |
| `visibility` | Visibility | choice | `visibility` | Inherited, Visible, Hidden | Inherited |
| `shadows` | Shadows (named Cast shadows) | toggle | `item.shadows` | | on |
| `purpose` | Purpose | combo | `purpose` | Default, Render, Proxy, Guide | Default |
| `display-color` | Color (named Display color) | color | `color` | | 50% gray |
| `material` | Material | searchable combo | `material` | sixteen materials | None |
| `texture` | Texture | file path | `item.texture` | Images: png, jpg, jpeg, tga, exr, hdr | empty |

Each frame, `observe(item)` reads the shown item's values and drafts, and `PropertyFields` composes the shown section's rows with the `control` class, the `popup` class on the Purpose list and Color panel, the open popup and the `muted` hint class. Only the Enabled caption is authored, because it carries a status mark; the Amount padding and the Visibility row layout are editor instance styles. Position's hint becomes the wide `position-hint` row. The schema also supplies the property actions in the validation context and command registry, the values Reset restores and the [Modified badge](#scale-hint-and-modified-badge) test. Editing still goes through the host commands described in the sections below.

The generated card has the same document as the hand-written one it replaces, apart from two IDs that now follow the generated pattern: the Display color caption is `display-color-caption` (was `color-caption`) and the hint is `position-hint` (was `scale-hint`). Snapshot bundles of every scenario differ from the earlier ones only in those two IDs, with the same geometry, actions, paint and pixels, and capability manifests are unchanged.

## Property captions

Each property caption in the label column is a [Label](../architecture/ui-model.md#implemented-c-form-authoring) naming the control beside it: `name-caption`, `enabled-caption`, `amount-caption`, `scale-caption`, `position-caption`, `notes-caption` on General and `visibility-caption`, `shadows-caption`, `purpose-caption`, `display-color-caption` on Display. A primary press on a caption focuses its control through [label press focus](../architecture/input.md#implemented-label-press-focus), as a press on the control's own field would, without running a command, opening a popup or revealing it. Position's caption names its X component, since the group itself takes no focus, and Visibility's names the checked choice, where Tab also enters. The captions keep their muted style and `text` role, and the controls keep their own names.

Both sections compose the `properties` Grid with a [PropertyGrid](grid.md#compose-property-rows) of the [reflected](#reflected-properties) InspectorRows: a 72-unit-maximum caption column, a control column with a 202-unit minimum, a 12-unit row gap and the `muted` caption class. Generated captions are `<id>-caption`, Enabled passes its status-mark Row as an authored caption and the Position hint is a wide row.

The window-free smoke checks the header Spacer's geometry against the application content box and its pointer transparency, focus after a press on every caption in both sections, no command or item change and unchanged control names.

## Scale hint and Modified badge

Below Scale and Position, the General section's `properties` Grid has a sixth row holding the `position-hint` text, "Enter applies, Esc reverts, Up/Down or drag step.", with `grid_column_span` 2. It starts in the label column and ends with the control column, so it uses the full card width instead of wrapping inside the 72-unit label column, and its row keeps the shared 12-unit row gap. The bottom help no longer repeats it.

When the selected item differs from the values Reset restores, which the [schema](#reflected-properties) declares (Enabled on, Amount 50, Scale 1 and Position 0, 0, 0 with no pending drafts, Visibility Inherited, Cast shadows on, Purpose Default, Display color 50% gray), the card's last child is a `modified-badge` Text with `position: absolute`, `top: -9` and `right: 12`. It straddles the card's top border against the card's padding box, painted after and therefore above the card's own content, without changing the card's size or moving Selected, the tabs or the Grid. It is static text: it requests no command and carries no focus stop. The badge follows the selected item's own values and survives section changes.

The window-free smoke checks the spanning hint's bounds against the label and control columns at the 960 and 492-unit windows, the badge's absence at reset values, its exact padding-box offsets, unchanged card/Selected/tab geometry, CPU pixels where it covers the card border, hit testing to the badge, per-item retention across selection and removal by Reset.

## Scale number input

The fourth General row is an ordinary [NumberInput](text-number-input.md) with stable ID `scale`, initially `1` for every item. Each item keeps an accepted `scale` number and a separate `scale_draft` `TextEditState`; its owner differs from every name owner. Everything goes through the one `item.scale` command, carrying a host request:

- Committed text, Ctrl+A, Left/Right/Home/End with optional Shift and Backspace/Delete edit only the draft.
- Unmodified Enter parses the draft with `parse_number` over [0, 10] and accepts it. Escape restores the accepted text.
- Up/Down and primary presses on `scale-decrease`/`scale-increase` parse the draft, step by 0.1 with `step_number` and accept the result. A press on a step part focuses Scale; a click on the field only focuses it.
- Accepting replaces the draft with `format_number` text, places the caret at its end and advances its revision.

An invalid draft, such as `2,5` or `12`, rejects apply and step without running a command. The draft keeps its text, the accepted number is unchanged and the [error notice](#notices) reads `Scale could not finish. Enter a number from 0 to 10.` While the draft differs from the accepted text, the muted grid label reads `Scale *`. Focus traversal and item selection keep the pending draft without applying it. Scale is application data only, like Visibility.

The window-free smoke checks the `number_input` role, name and value, Tab arrival after Amount, steps without binary noise, draft editing, apply/revert, rejected syntax and range for both apply and step, step-part presses, field focus without a command, clamping and per-item retention of the accepted value and pending draft. The injected native smoke types characters, applies with Return, steps with Up, rejects an invalid draft with an error notice, reverts with Escape and presses a step part. On Windows the field takes committed `WM_CHAR` text and Return like the name editor, but the IME attaches only to the name editor.

## Scrub numeric fields

Scale and each Position component can be [scrubbed with the pointer](text-number-input.md#scrub-with-the-pointer); the runtime routes the scrub after the Inspector's popup dispatchers and before the splitter. While it holds a field, or the Display color drag holds the pointer, the Inspector sends Escape and Cancel to the runtime first, and ends the scrub with its last value or cancels the drag before routing any other key. A primary press on an input's label (`Scale`, `X`, `Y`, `Z`), field or padding focuses it without a command, as a click did before; the Scale step parts keep stepping once per press.

Once the pointer has moved 3 units sideways, every 4 units from the press is one 0.1 step. Whenever the step count reaches a new value, the runtime runs the field's own `item.scale` or `item.position.<axis>` command with the draft the scrub started from, which the command parses, accepting `step_number(range, start, steps)` and replacing the draft with canonical text. Clamped steps that repeat the accepted value run nothing. The pressed input keeps the `control` active background while captured, and Windows shows the horizontal resize cursor over scrubbable inputs and during the scrub.

- Escape while scrubbing restores the start value through one more command; release, `PointerCancel` and Tab keep the last value. Tab and other keys then continue with their usual meaning.
- A valid pending draft, such as typed `2.5`, is the start value. An invalid draft, such as `2,5`, rejects the scrub with the usual `Scale could not finish...` feedback and stays as typed; Escape still reverts it.
- Each changed value is a separate accepted command, like the Display color drag; [history](#undo-and-redo) merges the whole scrub into one entry.

The window-free smoke checks the cursor targets, focus and active feedback without a command, the threshold, one command per changed step, clamping without repeated commands, return through the start value, Escape restoration without a later release command, release steps, a click, a pending draft as the start, `PointerCancel`, invalid-draft rejection, a Position component through its own command, Tab ending the scrub, unchanged step parts and per-item retention. The injected native smoke drags the X label with Windows mouse messages under OS capture and checks the cursor request.

## Position vector input

The fifth General row is an ordinary [VectorInput](vector-input.md) with stable ID `position` and components `position-x`, `position-y` and `position-z`, initially `0` for every item. Each item keeps an accepted `position` array and one `TextEditState` draft per component; draft owners differ from every name and Scale owner. The host treats Scale and the three components as one table of numeric fields, each with its own `item.scale` or `item.position.<axis>` command, range and reset value, and the runtime routes committed text and editing keys as `Change::edited()` and Enter, Escape and Up/Down as `Change::adjust()` to whichever field holds focus. Position uses the range -1000 to 1000 with step 0.1 and has no step parts.

The stylesheet hides the generated `position-label` because the muted grid label already names the row, and gives each component the white rounded control decoration with hover, press and focus feedback and a muted axis label. The components share the 202-unit minimum control column equally. While any component draft differs from its accepted text, the grid label reads `Position *`. Rejection feedback names the field and its own bounds, such as `Position could not finish. Enter a number from -1000 to 1000.` Reset restores 0, 0, 0 and replaces each draft with a new revision; the Modified badge follows Position too.

The window-free smoke checks the `group` role and name, three `number_input` components named X, Y and Z inside it, Tab and Shift+Tab through the components after Scale, per-component steps and apply through one command each, pending captions, rejected syntax with Position feedback, Escape, pointer focus without a command, equal widths at 960 and 492 units, per-item retention, the badge and Reset. The injected native smoke types into Y, applies with Return and steps with Down.

## Notes text editor

The last General row is an ordinary [TextEditor](text-editor.md) with stable ID `notes`, after the scale hint and labelled by the muted `notes-caption`. Each item keeps a `TextLines::multiple` `TextEditState` whose owner differs from every name and numeric draft owner; Cube and Scene start with short documentation and the other items start empty. The editor uses the `control` decoration, wraps to the control column and grows with its rows up to 160 units; longer notes [scroll inside the field](text-editor.md#limit-its-height), which follows the caret. Notes are documentation like the display name: Reset keeps them and they never show the Modified badge.

Everything goes through the `item.notes` command, carrying a host request:

- Committed text, Ctrl+A, Left/Right, Backspace/Delete and their Control word forms map as for Display name, and Enter or Shift+Enter inserts LF. Tab moves focus.
- A primary press on the editor focuses it and places the caret at the nearest stop of the presented rows; Shift+press extends, and dragging selects across rows. A double click selects the word under the pointer, and dragging on selects whole words. Held above or below the field, a drag scrolls it and selects on. Each changed selection is one `item.notes` request, and the Windows host shows an I-beam over both text editors.
- While focused, the editor paints its selection under the text and its caret above it; during composition the preedit is underlined instead. In the window the caret of every text field [blinks](text-editor.md#paint-the-caret-and-selection) at the rate of the Windows setting, is shown at once after each edit or move, and stops, shown, when nothing is typed for the time Windows sets. `App::present` leaves a hidden caret out of the frame, and the shared window's optional `changes_in` callback sets one timer for the next change.
- Home/End move to the start or end of the caret's visual row, and Control+Home/End to the buffer ends; Shift extends.
- Up/Down move to the nearest stop on the adjacent row, computed with `layout_text_carets` from the accepted `notes-value` layout, and keep the column where vertical movement began until another edit. Up on the first row and Down on the last stay on that row.
- Copy, cut and paste share the name editor's synchronous clipboard path. Paste normalizes CRLF and CR to LF before inserting; the Windows adapter writes LF as CRLF.
- The Windows IME attaches to Notes like Display name, and the candidate window follows the caret's row.

Rejected input, such as typing beyond 4096 bytes, keeps the accepted text and shows `Notes edit could not finish. Text must fit within 4096 UTF-8 bytes.` as an [error notice](#notices).

The window-free smoke checks the `text_editor` role, name, value and command, Tab arrival after Position, typing with Enter and Shift+Enter, one row per line, Up/Down with a retained column, Home/End, Control+Home/End, deletion across lines, word moves and erasure, press placement, drag, Shift+press and double-click selection with one command per change, painted selection and caret only while focused, the caret's blinking, restart and rest on an explicit clock, the I-beam targets, wrapped rows in the 492-unit window, copy and normalized paste, composition with candidate placement on the second row and Tab cancellation, Enter leaving the single-line name unchanged, rejection feedback, per-item retention and Reset. The injected native smoke reaches Notes with Tab, checks that the IME attaches, and inserts a line with Return, characters and Up; it also checks that the window requests the I-beam over Display name and not over a scrubbable field.

## Visibility choice

The first Display row is an ordinary [RadioGroup](radio-group.md) with stable ID `visibility` and keys `inherited`, `visible` and `hidden`, initially `inherited` for every item. Each option requests its own `visibility.<key>` command; the host stores the accepted key on the selected item, so selection-follows-focus arrows and pointer presses share one command path. The muted grid label names the row visually; the stylesheet hides the generated `visibility-title`, which still names the semantic `radio_group`. Options use the same rounded hover/press/focus decoration as other rows, and the checked option's label is blue. The group is a `flex_wrap: wrap` row with a 4-unit gap: the three choices share one line in a wide Inspector and stay inside the narrow control column of a 492-unit window, wrapping when the column is too narrow for them, with the Shadows row below their lines.

The value is host-owned application data only: it does not hide Hierarchy rows or affect other properties. The window-free smoke selects Display, then checks semantic roles and checked state, Tab entry from the Display tab at the checked option, wrapping arrows with one command per move, Shift+Tab exit back to the tab, pointer selection, the checked-label emphasis and independent per-item retention. It also checks one line at the default width, and at 492 units the choices inside the control column, Shadows below them, a pointer press on the Hidden choice and unchanged declared arrow order. The Purpose smoke checks outside dismissal with a press on a Hierarchy row, which neither selects it nor clicks through. The injected native smoke reaches the group with Tab after selecting Display and selects with arrow messages. Because the card is now taller, the native smoke wheels the Inspector back to its top before pressing the selected-item button.

## Shadows switch

The second Display row is an ordinary [Switch](checkbox-switch.md) with stable ID `shadows`, labeled Cast shadows and initially on for every item. It requests the `item.shadows` command, which inverts the selected item's host-owned value; Enter/Space, gamepad Activate and a pointer press on any part share that command. The row uses the `control` class like Enabled; its generated track is blue with the thumb at the end while on, and gray with the thumb at the start while off.

Enabled remains a [Checkbox](checkbox-switch.md) and Display name a [TextInput](text-number-input.md), which projects a `text_input` named Name with the edited text as its value. The toggles project `checkbox`/`switch` roles named by their labels, with checked state in `selected`, instead of buttons whose names include `[x]`. Like Visibility, the shadows value is application data only: nothing in this example renders shadows from it.

The window-free smoke selects Display, then checks the switch role, name and state, Tab arrival after Visibility, Activate through one command, thumb/track presentation relative to the unchanged track size, that arrows do not toggle, track pointer activation and independent per-item retention. The injected native smoke reaches the switch with Tab and toggles it with Space.

## Purpose ComboBox

The third Display row is an ordinary [ComboBox](combobox.md) with stable ID `purpose`, choosing the item's USD-style imageable purpose: `default`, `render`, `proxy` or `guide`, initially `default` for every item. The trigger uses the `control` class with a muted chevron marker; the `purpose-list` popup reuses the menus' `popup` class, is at least as wide as the trigger and is composed under the root only while the Display tab is shown. Options use the rounded row decoration and the selected option's label is blue.

`purpose.toggle` opens or closes the list. The host keeps one open popup at a time, so the list shares `State::menu` with the item menus and the Display color panel. Each option requests `purpose.<key>`, which stores the key on the selected item, closes the list and returns focus to the trigger. The runtime routes the list: Alt+Down on the focused trigger runs the same toggle command, and Escape, Alt+Up and outside presses close it through that command without choosing or clicking through; Tab closes and continues from the trigger. Purpose is application data only: nothing in this example filters rendering by it.

The window-free smoke selects Display, then checks the closed `combobox` role, name, value and collapsed state, Tab arrival after Cast shadows, that plain Down neither opens nor changes the value, Alt+Down opening through one command at the selected option, the list's placement and width, arrow movement without commands, Enter choosing and returning focus, the Modified badge, reopening at the new choice, Escape and Tab dismissal, pointer open/hover/choice, an outside press without click-through, the selected-label emphasis, per-item retention and Reset. The injected native smoke reaches Purpose with Tab, opens it with Space and chooses Render with Down and Return.

## Display color picker

The fourth Display row is an ordinary [ColorPicker](color-picker.md) with stable ID `display-color`, labelled Display color. Each item keeps an accepted `HsvColor`, initially USD's fallback display color, 50% gray (`#808080`, hue 0). Keeping HSV rather than an sRGB color retains the hue while the color is gray or black. The trigger uses the `control` class; the `display-color-panel` popup reuses the `popup` class, whose padding holds the thumbs, and is composed under the root only while the Display tab is shown. The area and hue strip take the solid focus outline.

`color.toggle` opens or closes the panel, which shares `State::menu` with the item menus and the Purpose list. The runtime routes its panel after the Purpose list, and closing, also by an outside press, runs `color.toggle` too. A requested color runs `color.area` or `color.hue` with `Change::color()`, which stores it on the selected item and keeps the panel open; plain activation of either control, such as a semantic action, carries no color and does nothing. Each accepted adjustment is a separate command; closing does not revert. Display color is application data only: nothing in this example renders items with it.

The window-free smoke selects Display, then checks the closed `color_picker` role, name, `#808080` value and collapsed state, Tab arrival after Purpose, Alt+Down opening at the area, the panel's placement, area arrows adjusting saturation and value through one command each without closing, the swatch fill, hex value and Modified badge, Tab to the strip and its hue step, Tab closing and continuing past the trigger, pointer opening, a press and drag on the area with one command per changed color, an unchanged release, thumb placement, a hue press, an outside press closing through `color.toggle` without click-through, Escape and Enter closing while keeping the color, per-item retention and Reset. The injected native smoke reaches Color with Tab, opens it with Space, adjusts saturation and value with Right and Up, moves to the strip with Tab, steps hue with Right and closes with Return.

## Material searchable combobox

The fifth Display row is an ordinary [SearchableComboBox](searchable-combobox.md) with stable ID `material`, generated from the schema's `searchable_combo` property. It binds one of sixteen materials, from `none` (None, the reset value) through Brick, Brushed metal, Glass, Painted metal and Wood, initially `none` for every item. The field uses the `control` class with a muted chevron arrow; the `material-list` popup reuses the `popup` class, is at least as wide as the field, scrolls beyond 200 units and is composed under the root only while the Display tab is shown. Options use the rounded row decoration, the active option has a light blue fill and the chosen material's label is blue.

The query is view state shared by every item, like the Hierarchy search, so typing records no history. Before every presentation the Inspector applies one rule: while the list is closed, the field shows the shown item's material, selected so that typing replaces it, with a new revision whenever the text changes; while it is open, the active option stays among the matches. `material.search` edits the query through the ordinary text routing, so copy, paste and the IME work as in Display name, also while the list is open. A changed query opens the list at its first match and closes any other popup. `material.toggle` opens the list at the chosen material, with every material shown, or closes it; the runtime routes the list, and closing, also by Escape, Tab or an outside press, runs it too. Up/Down and hover run `material.active` with `Change::active()`, which moves the highlighted material and records nothing; without one, such as from the palette, it does nothing. Each option requests `material.<key>`, which stores the key on the selected item, closes the list and records one history entry. The list shares `State::menu` with the item menus, Purpose and the Display color panel. Material is application data only: nothing in this example renders it.

The window-free smoke selects Display, then checks the `combobox` role, name, `None` value, collapsed state and `activate`/`expand` actions, Tab arrival after Display color with the label selected, Down opening every material at the chosen one with focus kept in the field, the list's placement and width, Escape, typing `metal` that opens the list at Brushed metal with only the two metals shown and no history, non-wrapping Down, Enter choosing Painted metal with the Modified badge and an undo entry, Alt+Down reopening at the choice, the empty text and Enter without a match, Tab closing and restoring the shown material, the arrow opening and closing the list, hover and a click choosing Glass, a caret press that does not open, an outside press closing through `material.toggle` without click-through, the chosen-label emphasis, IME preedit and commit filtering the open list, the semantic `expand` action and option activation, Undo, per-item retention and Reset. The injected native smoke reaches Material with Tab, checks that the IME attaches, types `gl` and chooses Glass with Return.

## Material swatches

Below the Display rows, a [Grid](grid.md#fit-columns-to-the-width) `material-swatches` spanning both property columns shows every material as a `control` Button `material-chip-<key>`. Its `grid_fill_columns` repeats a fractional column with a 112-unit minimum and 4-unit gaps, so the chips take as many columns as the Inspector panel's width allows and reflow when the docked panels are resized or the window changes size. The shown item's material has a pale blue chip with a blue border, two columns wide when the panel has two; the Grid's [dense placement](grid.md#backfill-holes) moves the next chip into a row end the wide chip leaves empty, so the rows stay full. A chip requests the same `material.<key>` command as the Material list's option, so it records one history entry and Undo restores the previous material.

The Brushed metal chip shows a steel sheen in place of its fill: an ordinary [conic gradient](../architecture/rendering.md#implemented-conic-gradients) whose light and darker grays alternate every eighth of a turn from 20 degrees, ending on the color it starts with so no seam shows. Its hover rule brightens the sheen, as hover lightens the plain chips' fill; its border, label, span and command are those of any chip.

```cpp
ConicGradient{.start_angle = 20, .stops = {{0, light}, {.125f, dark}, /* ... */ {1, light}}}
```

The window-free `metal-sheen` smoke checks that the chip paints the sheen with matching first and last stops, light at the start angle and a quarter turn later and darker between them at scales 1, 1.25, 1.5 and 2, transparent rounded corners, pixels unlike a linear substitute, and a brighter sheen at the same angle on hover. The window-free `material` smoke checks that the chips fill as many 112-unit columns as the Grid's width holds in the default window, fewer in the narrow 492-unit window and again more after widening, that a chip chooses its material and updates the Material field, and Undo. Choosing the chip that ends the first row widens it to two columns on the next row, with the following chip backfilling the first row's end, and Undo narrows it again. The [`texture` snapshot](#snapshot-bundles) shows the chips below Texture.

## Texture file path

The last Display row is an ordinary [FilePathInput](file-path-input.md) with stable ID `texture`, generated from the schema's `file_path` property. Each item keeps its own single-line texture path, initially empty. The path field `texture-path` and the Browse button `texture-browse` take the `control` class; the host's status line `texture-status` is small red text. Texture is application data only: nothing in this example loads or renders it.

Typing edits the path through `item.texture` and the ordinary text routing, so copy, paste, the IME, Undo and the Modified badge work as for Display name, and typing into the field undoes as a whole. Reset empties the path.

Browse requests `item.texture.browse`, which changes nothing itself. Once its generation is published, the application records a `FileDialogRequest` from the shown item's path with the schema's chooser options: open one file, titled `Choose texture`, with an Images filter. After dispatch returns, `open_file_dialog()` calls the application's `file_dialog` service:

- The Windows host's [file chooser adapter](../../examples/inspector-hierarchy/file_dialog_win32.hpp) opens the Common Item Dialog modal to the window, starting in the current path's folder, and returns the chosen file system path, or nothing when the person cancels.
- A chosen path is applied with `apply_file_dialog_choice` against the request. If the path changed while the chooser was open, the error notice says so and the path stays as edited. Otherwise the application runs the typed `item.texture.choose` command with the item and the path, which records one history entry. Focus stays on Browse.
- A chooser that cannot open, or a host without one, shows the error notice and keeps the path.

`item.texture.choose` is a node-free command with `item` (object ID) and `path` (string) parameters, so an agent can set any item's texture without a chooser; it rejects a path the field would reject. Choose texture file is also in the command palette.

Before every presentation the application checks the shown item's path: an empty path shows nothing, a path that `file_type_accepts` rejects shows `Not an image file.`, and a path for which the `file_exists` service answers no shows `File not found.`. The Windows host checks the disk; window-free runs answer from three fixture files, `textures/brick.png`, `textures/marble.jpg` and `textures/wood.png`.

The window-free smoke selects Display and checks the group, `text_input` and button semantics, the caption's target, Tab order after Material, the type and missing-file statuses, one history entry for typing, a Browse request that changes nothing until the host answers, a chosen file applied with the caret at its end and focus kept on Browse, Cancel, a failed and a missing chooser, a stale answer after an edit, Undo and Redo, the palette command, the typed command on another item and its rejection, per-item retention and Reset. The [`texture` snapshot](#snapshot-bundles) shows a chosen file and then a missing one. The injected native smoke does not open the chooser, which needs a person to answer it.

## Copy a Display color by dragging

The Display color swatch is a [typed drag source](../architecture/input.md#implemented-typed-drag-and-drop) and every Hierarchy row a drop would change is a drop target. The runtime routes it through a `DragDropRoute`, after the Inspector's Display color dispatcher and before scrubbing, with a scope computed from the presented state: one source and one target per item other than the shown one whose color differs from the shown item's, all with payload type `application/x-hsv-color` and the copy operation. The swatch is a source only while the Display tab is shown and its panel is closed. The payload value is the shown item's accepted `HsvColor`, which the host keeps. The runtime stages the drag on a `color_drag` state, whose check keeps only targets a drop would recolor; the composition reads it for the preview and the host's marks for the borders and ring. A drop runs one node-free typed command, `item.color`, whose arguments the route makes from the drag:

| Argument | Type | Meaning |
| --- | --- | --- |
| `item` | object ID | The item whose Display color is replaced |
| `from` | object ID | The item whose Display color is copied, the shown item for a drop |

Stale or unknown IDs fail resolution, and copying an item onto itself rejects with `item_color`. The command changes only Display color, so the selection, shown item, focus and other values stay as they were.

- A press on the swatch still focuses it, and a release without 4 units of travel still opens the panel.
- While dragging, a 20-unit swatch of the dragged color, a [drag preview](drag-preview.md), follows 14 units below and right of the pointer, or above or left of it near the window's edges, without taking pointer input. [Drop target feedback](drop-target-feedback.md) shows where the color can go: every visible row the drag state lists in `targets` shows a light blue border through the `drop_target` style state, and the accepting row under the pointer adds a two-unit dashed blue ring through `drop_over`. The shown item's own row and rows whose color already matches show neither. Shift requests a move and Control+Shift a link, which this drop does not offer, so no row shows either mark; Control requests the copy it does offer.
- Releasing over a ringed row runs `item.color` once, which records one [history](#undo-and-redo) entry. Releasing elsewhere, Escape, `PointerCancel` and Tab cancel without a command, and the release does not open the panel.

The window-free smoke checks the typed descriptor and published IDs, the threshold, the preview's color, position and pointer transparency, the ring without a command, the droppable borders on every visible row a drop would change and not on the shown row, rows already holding the color or rows scrolled out of view, their removal under Shift, on a drop and on Escape, unchanged and outside positions, Shift and Control, one command per drop with selection kept and the panel closed, Undo and Redo, Escape, `PointerCancel`, an unchanged drop, Scene as a target, a release outside, click opening the panel, no source on the General tab and direct rejection of copying onto itself. The [`color-drag` snapshot](#snapshot-bundles) holds a tinted color over the Light row. Keyboard and semantic operation, drag scrolling, a Windows drop cursor and native injected coverage are not included.

## Analytic backgrounds

The Enabled label includes an eight-unit circular status mark, green when the selected item is enabled and gray otherwise. It is an ordinary borderless Column, not an image or special widget:

```cpp
.width = Dimension::points(8),
.aspect_ratio = 1.f,
.background_shape = FillShape::ellipse
```

Its 8-unit width and an [`aspect_ratio`](../architecture/layout.md#implemented-aspect-ratio) of 1 make a circle; another ratio would make an ellipse. The mark and the property card's rounded radial gradient are smooth without asking for it. Both use the [analytic fill contract](../architecture/rendering.md#implemented-analytic-fills) on CPU and Vulkan. Background shape does not change borders, shadows, outlines, descendant clips, rectangular input or pane allocation; the status mark has no action and Enabled retains its existing Checkbox command.

The window-free smoke compares actual smooth/hard decoration pixels at scales 1, 1.25, 1.5 and 2, checks that the indicator follows an accepted enabled edit and keeps its geometry, and retains the existing edit/selection/scroll/resize checks. The injected native smoke presents the complete CPU-rendered form. GPU owner checks validate the built-in shapes, not this application's glyphs.

## Focus outlines

Focused controls use a solid 1.5-unit blue outside outline with a one-unit gap. Focused Hierarchy and menu rows use the same rounded geometry with four-unit dashes and two-unit gaps:

```cpp
.outline = Outline{1.5f, 1.f, {.2f, .4f, .85f, 1}, 4.f, 2.f}
```

This ordinary optional style emits the [smooth stroke command](../architecture/rendering.md#implemented-outlines-and-dashed-strokes); CPU and Vulkan reference/batch share the built-in behavior. Dash phase continues around the corners, rather than restarting per edge. The existing inside focus border and selected fill remain, so selection and focus are still distinct. Blur removes the old outline through ordinary style resolution.

Outlines occupy existing outside space without changing control geometry, input bounds, editing, selection, scrolling or pane minima. Ancestor clips trim them; focus reveal still follows the layout box rather than expanding scroll allocation for decoration. The window-free smoke checks resolved solid/dashed styles, actual partially covered edge and opaque interior pixels at scales 1, 1.25, 1.5 and 2, stable geometry/data and removal on focus movement. The injected native smoke presents the full CPU-rendered form; GPU owner comparisons cover the primitive, not this application's glyphs.

## Selection elevation

Each selected Hierarchy row is raised with ordinary styles:

```cpp
{.background = Color{.2f, .34f, .67f, 1}, .color = Color{1, 1, 1, 1}, .z_index = 1,
 .box_shadow = BoxShadow{{0, 2}, 6, {.12f, .22f, .46f, .35f}}}
```

The shadow reaches four units past the 4-unit row gap into the next row. Without stacking, the next row paints later, so its hover fill would hide that part of the shadow. With [`z_index`](../architecture/layout.md#implemented-stacking-order) 1, the selected row paints after its siblings and the shadow stays visible over the hover fill. The focus rule shared by Hierarchy and menu rows adds `z_index` 2, so a focused row below the selection draws its dashed ring over the shadow in the gap. Rows keep their layout, Tab/arrow order and semantics. Pointer input still reaches the hovered row under the shadow, because only border boxes hit.

The window-free smoke checks the resolved values and the 4-unit gap. It compares actual CPU pixels with the same view painted with every `z_index` cleared. While Sphere is hovered under Cube's shadow, the overlap band differs and Sphere's interior does not; the hit still reaches Sphere and the layout is unchanged. With Sphere focused, its ring differs in the gap. Selecting Sphere moves the elevation to it.

## Gradient property card

The selected-item button and property Grid share a padded, rounded card with an off-center pale-blue/cyan-to-lilac radial highlight and an inside border. The form uses the ordinary optional `StyleDeclarations::background_gradient` with a nonuniform interior stop:

```cpp
ui::Column(children, {
    .id = "item-card",
    .style = {
        .corner_radius = 12.f,
        .background_gradient = RadialGradient{
            .center = {.25f, .2f}, .radius = {.85f, .95f},
            .stops = {{0, {.96f, .99f, 1, 1}},
                      {.42f, {.84f, .92f, 1, 1}},
                      {1, {.98f, .9f, .98f, 1}}}}
    }
});
```

Center and positive ellipse radii are normalized to the card's border box. The stops interpolate in premultiplied linear light, keep rounded corners and precede the existing inside border; CPU and Vulkan implement the same [radial fill contract](../architecture/rendering.md#implemented-radial-gradients). An empty `stops` vector selects `start_color` at the center and `end_color` at/outside the ellipse. Explicit positions must be nondecreasing in [0, 1]; duplicate positions make hard color transitions. The same property also accepts the existing `LinearGradient`; either replaces the other, while an explicit empty `optional<Gradient>` clears the fill.

The native app uses the CPU implementation. This adds no special widget, authored image resource or interaction path. The window-free smoke checks that the authored radial card changes actual pixels compared with both its two-color endpoints and a linear substitute, with rounded coverage at scales 1, 1.25, 1.5 and 2; ordinary application Replay preserves the resolved geometry and stops while edits, scrolling and resizing retain their existing behavior.

## Card shadow

The same card now casts a subtle blue-gray shadow below its radial highlight:

```cpp
.box_shadow = BoxShadow{{0, 4}, 8, {.18f, .22f, .38f, .18f}}
```

The offset and softness are logical units. This single [distance-based outer shadow](../architecture/rendering.md#implemented-box-shadows) has finite smooth falloff, not a Gaussian blur. It follows the card's 12-unit corner radius, paints before the fill/border and uses the ordinary pane/window clip. The existing layout and hit-test/scroll bounds stay unchanged, so the pane edges trim the halo and its lower portion occupies the existing gap beneath the card.

An explicit empty `optional<BoxShadow>` clears the style or theme effect. CPU and Vulkan reference/batch render the same contract without an image or offscreen pass. The window-free smoke compares actual shadow/no-shadow pixels at scales 1, 1.25, 1.5 and 2 and checks that the opaque radial interior stays unchanged; ordinary Replay reproduces the shadow together with retained edits, scrolling and resizing.

## Name input inset shadow

Display name uses the same ordinary shadow property with `inset` enabled:

```cpp
.box_shadow = BoxShadow{{0, 1}, 4, {.18f, .22f, .38f, .2f}, true}
```

The one-unit downward cutout offset emphasizes the top edge; four-unit finite falloff gives the white input a recessed appearance. The [distance-based inset contract](../architecture/rendering.md#implemented-box-shadows) clips the shadow to the input's six-unit rounded border box and paints it above the fill, below the focus border and text. It is not Gaussian blur or CSS padding-box shadow placement. It does not change padding, layout, hit testing, caret/selection, editing or pane minima, and hover/focus retain the effect.

The window-free smoke checks actual interior darkening at scales 1, 1.25, 1.5 and 2 with unchanged outside and center pixels, plus paint order, authored parameters and stable focus/hover geometry. Existing edit/select/return, scroll/resize, rejection, clipboard and Replay checks remain in the same consumer; the injected Windows smoke presents the full CPU-rendered form. GPU owner fixtures validate the built-in effect, not this application's white-filled pixels or glyphs.

## Japanese IME composition

Display name and Notes accept Windows IME composition. While either is focused and eligible, the host attaches the IME and hides the default composition window; elsewhere the IME is detached, so keys keep their navigation meaning. Each platform session becomes ordinary revision-addressed [composition steps](../architecture/input.md#implemented-ime-composition-state) through the focused editor's `item.name` or `item.notes` command:

1. Start captures the current selection; typing with a selection replaces it on commit.
2. Updates change only the presented preedit, its caret and its clauses. While the IME converts, each clause is underlined by itself and the one being converted more strongly. The Hierarchy and committed name keep the accepted bytes, and the field's third line reads `Composition <begin>:<end> caret <caret>`.
3. The IME result commits once; Escape, or ending without a result, cancels and keeps the selection.

Keys and characters during a session stay with the IME, so Tab, Enter and arrows do not navigate. Pressing elsewhere first asks the IME to complete, then moves focus; Tab, selection changes and window deactivation cancel instead. A late step for a closed or replaced composition, or for another item, is rejected without editing. A commit beyond the 4096-byte limit closes the composition, keeps the committed text and shows caption feedback.

The application text service gives common wide East Asian scalars two 0.5 em placeholder cells, and the native GDI adapter draws them with MS Gothic (Segoe UI Emoji for emoji) so Japanese names and preedit stay legible. This is an [application-local cell policy](../../examples/inspector-hierarchy/cell_text.hpp), not Unicode width conformance or real shaping. The candidate window opens below the clause being converted, or below the caret before a conversion, and follows it when the Inspector scrolls or the window changes its size or DPI.

The window-free smoke covers inline preedit, interior carets across two-cell glyphs, commit/selection replacement/cancel, late steps, Tab and pointer cancellation without redirecting to the new item, sessions outside the editor, an over-limit commit and presentation rejection/retry. The injected native smoke substitutes composition strings for an IME and checks UTF-16 conversion, a cursor inside a surrogate pair, malformed results, key suppression during a session, clauses and ones that do not fit, candidate placement beside the target and after scrolling, end/focus-loss cancellation, press completion and IME attachment following focus.

### Check a physical IME

Injected strings say nothing about what an IME really sends or where it puts its window. To check one, run `kumihimo_inspector_hierarchy --native` in Release, press Tab to Display name and turn the Japanese IME on:

| Step | Do | Expect |
| --- | --- | --- |
| Conversion | Type `kyouhaiitenkidesu`, then press Space | The reading shows inline with one underline, then the clauses each with their own, the converted one stronger |
| Clauses | Press Right and Left, then Shift+Right | The strong underline moves to the next clause and back, then the clause grows |
| Candidates | Press Space until the list opens | It opens below the strongly underlined clause and covers no part of it |
| Commit | Press Enter | The text appears once, without underlines, and the Hierarchy shows the name |
| Selection | Press Control+A, type `neko`, Space, Enter | The result replaces the whole name |
| Cancel | Type `inu`, then press Escape until the underline is gone | The name is as it was |
| Scrolling | In Notes, type and convert, then turn the wheel over the Inspector with the list open | The list follows the clause, at the latest when Space is pressed again |
| DPI | Convert in Display name, then move the window to a monitor with another scale, or change the scale in Windows | The next list opens below the clause at the new scale |

Record the Windows version, the IME and its version, the scales and every difference. The [support matrix](../reference/support-matrix.md) names what was validated.

## Edit items in a table

Open **Items** beside General and Display to see Scene and its children as a [TreeTable](tree-table.md), with **Name**, **Enabled**, **Purpose** and **Scale** columns. Rows share the Hierarchy's selection and Scene's disclosure: click a row, or focus it and press Enter, to select its item; Control and Shift clicks change the selection as in the Hierarchy. Left collapses Scene and Right expands it, or enters its first child, in both views.

Click a **Name** cell, or focus it and press Enter, to edit in place. Name changes apply as you type and appear in the Hierarchy. Press Enter to finish and return focus to the cell. Click an **Enabled** checkbox to edit that row independently. **Purpose** and **Scale** show accepted values and can be edited in Display and General. The same Undo and Redo commands apply to edits made in either view.

Tab visits each row, then its name cell and checkbox. The table scrolls within the Inspector and reveals the focused control. The [TreeTable guide](tree-table.md) describes how the example composes the rows.

## Snapshot bundles

`--snapshot <scenario> <directory>` runs one named scenario without a window and writes a [snapshot bundle](../architecture/inspection.md#implemented-snapshot-bundle-tooling) of the final screen. Use it to see a change without the full smoke or a desktop session:

```powershell
cmake --build build --config Release --target kumihimo_inspector_hierarchy
& .\build\Release\kumihimo_inspector_hierarchy.exe --snapshot edit-name build\snapshots\edit-name
```

An unknown name prints the scenario list. The scenarios are:

| Scenario | Final screen |
| --- | --- |
| `initial` | Launch state |
| `edit-name` | Sphere selected from the Hierarchy and renamed `Edited sphere`, with the name editor focused |
| `ime` | Japanese preedit `にほんご` open at the end of the name editor |
| `multi-select` | In a 960×624 window, Cube through Light selected with Shift+click, then Extra 1 added with Control+click and shown as `Selected: extra1 +3` |
| `search` | `extra 1` typed after Control+F, leaving Scene, Extra 1, Extra 10 and Extra 11 in the Hierarchy |
| `palette` | The command palette opened with Control+Shift+P and filtered by `toggle`, with Toggle cast shadows active |
| `menu-bar` | The menu bar entered with F10, moved to Item with Right and opened with Down, with Toggle enabled focused |
| `submenu` | View opened from the bar with F10, Right, Right and Down, then Down twice to Panels and Right, with the Panels submenu beside it and Show Hierarchy panel focused |
| `display` | Display tab with the Visibility choices |
| `shadows-motion` | Cast shadows Switch halfway through turning off at the recorded 90 ms tick |
| `notice-motion` | Reset notice entering at 90 ms, fading out at 275 ms after Dismiss removed its controls, and settled at 360 ms |
| `long-names` | In the 492×384 window, Camera renamed to a long Japanese and Latin name, which ends with an ellipsis in its Hierarchy row and in the path |
| `items-grid` | Items tab with Cube's inline name editor focused and Sphere's Enabled checkbox turned off |
| `material` | The Display tab in a 960×624 window, with `metal` typed into Material: its list shows Brushed metal and Painted metal, with Painted metal active |
| `texture` | The Display tab in a 960×624 window: Browse answered with `textures/brick.png`, then the path edited to `textures/brick.jpg`, with `File not found.` below the field |
| `row-drag` | Cube's row dragged and held over the lower half of the Light row, with the insertion band and the name chip |
| `color-drag` | Cube's tinted Display color dragged from its swatch and held over the Light row, with the droppable rows' borders, the ring and preview |
| `dock-drag` | The Inspector tab dragged near the bottom of the Hierarchy, with the blue rectangle over its lower half and the title chip flipped above the pointer |
| `docked` | The Inspector dropped below the Hierarchy, with its tab focused |
| `tabbed` | The Hierarchy dropped onto the Inspector's tabs, so one group shows both tabs and the Hierarchy |
| `panel-closed` | The Inspector closed with Delete on its tab, so the Hierarchy fills the workspace with its tab focused |
| `check-collecting` | Check items run from the palette while it collects its items, with the `Collecting items` Spinner on its fourth step above Cancel |
| `check` | Check items run from the palette and advanced to 8 of 17 items, with the progress bar at `47%` below the Hierarchy |
| `check-done` | Cube hidden from the palette, then a finished check listing `Cube casts shadows while hidden` |
| `notices` | Cube turned off and reset from the palette, then `2,5` applied in Scale: the `Reset Cube's properties.` notice with Undo above the Scale error notice |
| `narrow` | The 492×384 minimum window: header tools without the heading and the narrow Inspector pane |
| `performance` | In a 960×864 window, capture started with a clock that advances 0.25 ms at every reading, Sphere and Cube clicked, the Performance panel opened from the palette and refreshed, then Latest and Older: the frame before the newest selected and detailed |
| `fonts` | Camera renamed to `屋上カメラ`, then the Performance panel without recorded frames: the faces of the shown text, which with `--fonts` are Inter and, as fallback, Noto Sans JP |

Start with `g<n>/tree.txt` for roles, IDs, names, geometry and state, then open `g<n>/frame.png` for the pixels; `manifest.json` says which generation `<n>` is.

To see what a change does to a scenario, write its bundle before and after the change and [compare them](../architecture/inspection.md#implemented-snapshot-bundle-tooling):

```powershell
cmake --build build --config Release --target kumihimo_inspector_hierarchy kumihimo_snapshot_cli
& .\build\Release\kumihimo_inspector_hierarchy.exe --snapshot edit-name build\snapshots\before\edit-name
# Make the change and rebuild, then:
& .\build\Release\kumihimo_inspector_hierarchy.exe --snapshot edit-name build\snapshots\after\edit-name
& .\build\Release\kumihimo_snapshot.exe diff build\snapshots\before\edit-name build\snapshots\after\edit-name --out build\snapshots\edit-name.diff.json
```

The exit status is 0 when nothing changed and 1 when something did. The one-line summary names the first level that changed, and the report lists the changes. Semantic changes come first, such as names, values, selection, focus and actions. Layout changes come next, as border boxes, clips and scroll geometry by author ID, followed by requested actions, paint counts and the pixel count with its bounds. Different scenarios, such as `initial` and `narrow`, usually differ in viewport, so `diff` reports `incompatible` (exit status 3) instead of judging them. `kumihimo_snapshot verify <directory>` checks a single bundle. Each scenario drives the ordinary `App`, then records its accepted host view and host focus through a `ReplaySession`. The bundle's offscreen run therefore plays the same document and styles with the application's cell text service, declared as `inspector-cell-text`. On Windows, frames use the native host's GDI fixed-cell glyphs (`win32-gdi-fixed-cell`), so text is readable but depends on the installed Consolas and MS Gothic fonts. Other platforms use synthetic marks. The bundle shows the focused field's caret, without its blink, and its selection or preedit. Scroll offsets and pointer state reach the bundle only through the recorded document and styles. A Release scenario takes under a second. CTest writes every scenario's bundle through the [shared export](#shared-export).

Add `--fonts builtin` or `--fonts profile` to `--snapshot`, `--export`, `--invoke` or `--native` to measure and draw text with pinned real fonts instead of fixed cells, including the Japanese preedit of `ime`. The [UI Kit guide](ui-kit.md#real-fonts) describes the fonts and the two backends:

```powershell
& .\build\Release\kumihimo_inspector_hierarchy.exe --snapshot ime build\snapshots\ime-fonts --fonts builtin
```

### Layout explanations

To see why a box has its size, add `--explain-layout`. The bundle's `layout.json` then also records each box's [layout explanation](../architecture/layout.md#implemented-layout-explanations), and `kumihimo_snapshot explain` prints it for one author ID, or `#` and a preorder index:

```powershell
& .\build\Release\kumihimo_inspector_hierarchy.exe --snapshot initial build\snapshots\initial --explain-layout
& .\build\Release\kumihimo_snapshot.exe explain build\snapshots\initial selected
```

```text
g1 node 141 "selected" (box): border box 120 x 32
  width 120: fit-content: the available 670 kept between 29 and 120 (available 670, natural 120, min 29, max 120)
  height 32: its content, 31.5; its minimum 32 raised 31.5 (available 502, natural 31.5, min 32, max none)
  text measurements: 0
```

Each axis names what decided its size: the declaration, or the parent stretching, growing or shrinking it. It also says when a limit moved the request. A box that overflows, does not get the size it declares, or has a percentage against a content-sized parent ends with a `warning <code> at <path>` line for each [layout diagnostic](../architecture/layout.md#implemented-layout-diagnostics). Explanations leave every other member unchanged. A diff of two explained bundles reports changed explanations as layout changes.

## Capability manifest

`--capabilities <scenario> <file>` runs the same scenario and writes a [capability manifest](../architecture/inspection.md#implemented-capability-manifest) of its final generation as `kumihimo-capabilities` JSON. Use it to find which commands the Inspector has, whether each is enabled and what arguments it takes, and which controls an agent could focus or activate, without reading `main.cpp`:

```powershell
& .\build\Release\kumihimo_inspector_hierarchy.exe --capabilities edit-name build\snapshots\edit-name.capabilities.json
```

- `operations` lists every operation. `inspect_tree` and `capture_frame` are supported through `--snapshot`, `invoke_command` through [`--invoke`](#command-palette), which runs a palette command after a scenario, and `compare_snapshots` through `kumihimo_snapshot diff`. The others, including `semantic_action`, are `not_declared`: this window-free adapter only runs the named scenarios and palette commands.
- `commands` lists every production command, such as `edit.undo` with `"enabled": false` and `"disabled_reason": "Nothing to undo."` at launch, the typed `item.move` with its `item` and `target` object IDs and `before`/`after` placement, and the typed `dock.move` with its `panel`, `target` and `placement`. `objects` lists the item IDs those arguments accept.
- `targets` lists each control that can be focused or activated, with its preorder node, ID, role, name and the command its action requests, for example `hierarchy-item-sphere` selecting with `select.sphere`. Disabled controls, such as Redo with no history, are not targets.

The manifest's `generation` is the Inspector's command generation, not a bundle generation index. CTest writes every scenario's manifest through the [shared export](#shared-export).

## Semantic diff

`--semantic-diff <scenario> <file>` captures the launch state and the scenario's final generation and writes what the scenario changed in meaning as a [semantic diff](../architecture/inspection.md#implemented-semantic-diff) (`kumihimo-semantic-diff` JSON). It also prints one line per change. Use it to check what an interaction did without comparing screenshots or whole trees:

```powershell
& .\build\Release\kumihimo_inspector_hierarchy.exe --semantic-diff edit-name build\snapshots\edit-name.semantic-diff.json
```

For `edit-name` it reports fourteen changes from generation 2 to 7. Focus moves to `name`. `tool-undo` becomes enabled and focusable and gains its `edit.undo` action. `hierarchy-item-cube` is deselected and `hierarchy-item-sphere` is selected and renamed `Edited sphere`. The [item path](#item-path) replaces its `path-cube` step with `path-sphere`. The `selected` caption, the `name` value, the `notes` value and the [status bar's](#status-bar) `status-selection` and `status-history` items change. Position, Enabled and the other fields report nothing, so an unintended side effect would show up as an extra change. `initial` reports no changes. `display` reports the tab selection, then the Display section's fields as added and the General section's as removed. `narrow` reports the split handle's new name and the heading that the narrow header leaves out. Generations are the Inspector's command generations. CTest writes every scenario's diff through the [shared export](#shared-export).

To compare two bundles semantically, pass their `semantics.json` members to `kumihimo_snapshot semantic-diff`. Each bundle names its generation directory in `manifest.json`, for example `g1` for `edit-name` and `g2` for `narrow`. Add `--scope <id>` to compare one subtree, such as `hierarchy`, and `--kind value_changed,enabled_changed` to keep only those kinds:

```powershell
& .\build\Release\kumihimo_snapshot.exe semantic-diff build\snapshots\initial\g1\semantics.json build\snapshots\edit-name\g1\semantics.json --scope hierarchy
```

This reports the Cube and Sphere selection changes and the Sphere rename. It exits 0 when nothing changed and 1 when something did. Unlike `diff`, it does not need equal viewports, so `initial` and `narrow` can be compared. Bundle semantics carry Replay generation indices, so both sides of this example are generation 1.

## Shared export

`--export <scenario> <directory>` runs a scenario once and writes all three files: the bundle in `<directory>/snapshot`, the capability manifest in `<directory>/capabilities.json` and the semantic diff in `<directory>/semantic-diff.json`. Each is byte for byte what `--snapshot`, `--capabilities` and `--semantic-diff` write, because capturing the launch and final semantics changes no application state. It takes about half the time of the three separate runs:

```powershell
& .\build\Release\kumihimo_inspector_hierarchy.exe --export edit-name build\snapshots\edit-name
```

CTest runs it once per scenario as `inspector_hierarchy_export.<scenario>`. `inspector_hierarchy_snapshot_scenarios` fails unless those names match the scenario table, so a new scenario cannot go unchecked. `inspector_hierarchy_snapshot.edit-name`, `inspector_hierarchy_capabilities.edit-name` and `inspector_hierarchy_semantic_diff.edit-name` keep the three single modes covered, and `inspector_hierarchy_export_equivalence` fails unless their files equal the `edit-name` export.

## Host and observation boundary

The application runs on the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade). The host owns all item data and order, selection, disclosure and history in its `State`; the runtime presents a copy of it from one state signal and registers every Inspector command, so each command starts its candidate from the accepted state and the runtime composes, lowers, applies eligibility, resolves styles, lays out, paints and inspects it. Only an accepted presentation becomes the host's state. The runtime routes focus and pointers, wheel scrolling, text editing with the clipboard and IME, caret placement, the command palette, the menu bar, the Purpose ComboBox, the Display ColorPicker and color drag, the Material SearchableComboBox, the item menus, the amount Slider, numeric scrubbing, keys and step parts, the dock splitters, the panel tab drags and the Hierarchy row drags, and Notes' row-wise Home, End, Up and Down. The Inspector keeps only its own pointer shortcuts and application keys, which read the accepted presentation and answer through runtime updates and commands. A stale/foreign text owner or rejected text measurement leaves the accepted values and inspection unchanged; retry uses the retained edit revision.

The window-free smoke covers select/edit/select-another/return, Visibility choice, Purpose choice, Display color, Material, independent item edits, foreign-owner rejection, presentation rejection/retry, collapse, actual wheel offsets, keyboard/pointer pane resizing, panel docking, Menu/ContextMenu, and shared selection/property observations. It records accepted host-built view replacements and a selection action through ordinary [Replay](../architecture/replay.md), round-trips Replay JSON, compares playback and checks the final selected name, enabled flag and amount. This reproduces the observed views and action, not application command execution, raw text keys or native messages.

The application's synchronous `clipboard_read` and `clipboard_write` callbacks supply owned UTF-8 read results and located failure diagnostics outside core traversal. Copy preserves owner/revision/selection and publishes no UI update. The runtime routes the clipboard keys: cut and paste capture the focused field and its edit state before calling the host, recheck afterward that the same field keeps focus with that state, then stage the focused editor's `item.name` or `item.notes` command, and otherwise report `stale_clipboard_target`. Cut deletes only after a write returns no diagnostics. Reentrant host changes cannot redirect the result to another item, selection or focused control. A failed clipboard service, invalid replacement or failed presentation retains the accepted state; presentation errors are bounded to the command result limit while retaining their original diagnostic codes. Clipboard writes and UI publication are separate: if cut copies successfully but its target changes or presentation fails, the clipboard keeps the copied bytes while no deletion is accepted. Retrying uses the retained selection and revision. No asynchronous clipboard protocol or clipboard-result replay encoding is introduced. The `file_dialog` and `file_exists` services follow the same boundary: the chooser opens after dispatch returns, and its answer applies only to the path state it started from.

Name and notes rejection returns to the host instead of throwing out of the message loop. Feedback is application-owned: the error notice presents it with the accepted state, and when that cannot be presented, the native caption reports it without rebuilding the rejected presentation. The notice is part of semantic inspection; the feedback text itself is not part of Replay, and it does not turn unrelated host failures into recoverable results. Clipboard no-ops with an empty copy/cut selection retain any previous notice. The native host prepares the candidate's glyph atlas before command publication; a frame that exceeds its 4096-glyph occurrence budget rejects while retaining the accepted view. This frame-wide budget counts both the Hierarchy and Inspector names plus other labels, so the text editor's 4096-byte limit does not guarantee every native presentation fits.

Windows hosting reuses the Settings starter's [optional host](../../examples/settings-starter/native_win32.hpp): pointer capture/cancellation, logical coordinate mapping, keyboard/text messages, GDI glyph coverage and CPU presentation. Its clipboard adapter, which the starter's window uses too, has `CF_UNICODETEXT`, strict UTF-16/UTF-8 conversion, bounded reads, a short retry while another application holds the clipboard and explicit Windows memory ownership. Open/format/lock/write failures return diagnostics without throwing through the message loop.

The window-free checks cover rejected committed name text and text/deletion/selection presentation staging, unchanged items/focus/inspection, reversed Unicode selection and a successful retry. Clipboard checks use injected services for reverse Unicode selections, partial replacement/deletion, modifier/repeat/focus guards, retained independent items, service/validation/presentation failures, retry and reentrant target changes. The injected native smoke checks arrow/Activate selection, Hierarchy drag reordering, text/Checkbox/Slider/Scale/Position scrub/Visibility/Switch/Purpose/Display color edits, Display tab selection, toolbar arrows and Reset, pointer select/return after wheeling the Hierarchy back into view (each smoke click requires the pointer to reach its control), right-click Rename, splitter capture and window resize, a panel tab drop with the vertical resize cursor, plus Ctrl+C/X/V routing, suppression of translated control characters/repeats, Unicode cut/paste, rejection recovery and strict Unicode conversion. It also verifies feedback, in the error notice or in the caption while measurement fails, and recovery after rejected typing, a full Unicode name buffer, invalid paste and an over-budget ASCII glyph atlas. It substitutes an in-memory clipboard, leaving the user's OS clipboard untouched. CTest's `inspector_hierarchy_clipboard` exchanges Notes with [another process](../../tests/native/clipboard_exchange.cpp) through the Windows clipboard of a separate window station: lines pasted with LF and copied with CRLF, and a cut. Exchange with particular applications, physical devices and IME sessions, real text shaping, GPU rendering, native editable accessibility and persistence remain unvalidated. Capability claims and validation limits live in [support](../reference/support-matrix.md).
