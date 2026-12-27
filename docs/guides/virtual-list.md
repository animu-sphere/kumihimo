# Virtual collections

A virtual collection shows any number of items and realizes only the ones near its viewport. The [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) measures what is realized and keeps the scroll position.

- **[VirtualGrid](#virtualgrid)** holds any elements, in one column or several, in lines of any height. Use it for a log, a large pack or an asset browser.
- **[Virtual rows](#virtual-rows)** make a [ListView, TreeView](tree-list.md), [Table, DataGrid](table.md) or [TreeTable](tree-table.md) of any size, with its selection, disclosure and keyboard navigation.

Both keep the same rules for [heights, places and the end](#virtualgrid).

## VirtualGrid

Compose it from `Runtime::virtual_layout` inside the composition function:

```cpp
namespace ui = kumihimo::authoring;
std::vector<ui::VirtualItem> items; // A stable key and a name for assistive technology.
for (const auto& entry : entries) items.push_back({entry.id, entry.title});
auto log = ui::VirtualGrid("Event log", items, [&](std::size_t i) { return Entry(entries[i]); },
    {.node = {.id = "log", .style = {.height = Dimension::points(240)}},
     .layout = app.virtual_layout("log"), .estimate = 48, .row_gap = 4, .follow_end = true});
```

The function makes the content of one item, any elements, and runs only for realized items. Each is a `<id>-item-<key>` list item with its logical position; an empty `label` leaves its own Text to name it. `columns` arranges the items in equal columns. `min_item_width` fits as many columns that wide as the grid has room for instead. The grid needs a bounded height, or it has no viewport to realize for.

**Heights.** A line is as tall as its tallest item. A line never realized counts as `estimate` until it is measured, so choose an estimate near a typical item. The scrollbar moves a little as lines are measured, but the content does not. When a composition realized too few lines or put them at the wrong offset, the runtime composes the same replacement again before it accepts it, so no frame shows a gap. Heights must not depend on what is realized; a grid that does not settle is rejected with `runtime_virtual_layout`.

**What stays in place.** The runtime holds the item at the leading edge and the offset within its line, not a pixel offset. Adding, removing or measuring items above it does not move it, and neither does a resize that changes the columns. If that item goes away, the pixel offset stands.

**The end.** With `follow_end`, the grid opens at its end and stays there as items are added. Scrolling back stops that, and `Change::follow_end(id)` resumes it.

**Reach an item.** `Change::reveal_item(id, key)` brings an item into view whether or not it is realized, and the same change can focus a control in it. An unknown grid or key is rejected with `runtime_virtual_target`.

**Focus and drags.** The item that holds focus and the source of a [typed drag](../architecture/input.md#implemented-typed-drag-and-drop) stay realized with the lines beside them, however far they are scrolled away. Arrows, the gamepad and Tab therefore go on from there, and [directions stay in the grid](../architecture/input.md#implemented-prototype-focus-dispatch) while an item lies ahead. Tab enters the grid at its first realized control rather than at its first item. State local to an item's own component ends when the item is no longer realized, so keep what must last in the host's state by key.

At most 256 lines and 1024 items are realized at once (`collection_limit`), and all lines with their gaps must fit in 2^24 logical units (`virtual_extent`). The grid scrolls at once even where its style eases scrolling. Its padding is zero.

Without the runtime facade, a VirtualGrid still lowers from the `VirtualLayout` it is given, but nothing measures or anchors it.

### In a `.kumihimo` view

```kumihimo
VirtualGrid {
    id: log
    label: "Event log"
    item_label: title
    height: 240
    estimate: 48
    row_gap: 4
    follow_end: true
    for entry in entries {
        Column {
            key: entry.id
            Text { text: entry.title }
            Text { text: entry.detail }
        }
    }
}
```

Its one child is a `for` that repeats one element, composed only for the realized items. Every item's `key` is read, and `item_label` names the record field that names the item. The other properties are the C++ ones, with `column_gap` and `row_gap` as on a Grid. A mounted view gets its layout from the runtime. A host that composes a view itself supplies `ViewScope::virtual_layouts`.

The [game UI](../integrations/game-ui.md#pack)'s pack is a VirtualGrid of 2,000 slots.

## Virtual rows

Give a collection or table `virtual_rows` when its rows would exceed the document node limit or slow down every update:

```cpp
auto log = ui::ListView("Event log", selected_event, events,
    {.node = {.id = "log", .style = {.height = Dimension::points(160)}},
     .virtual_rows = ui::VirtualRows{app.virtual_layout("log")}});
auto scene = ui::TreeView("Scene", selected_object, outline,
    {.node = {.id = "scene", .style = {.height = Dimension::points(200)}},
     .virtual_rows = ui::VirtualRows{.layout = app.virtual_layout("scene"), .estimate = 28}});
auto joints = ui::Table("Joints", ui::bind(joint), columns, rows,
    {.node = {.id = "joints", .style = {.height = Dimension::points(320)}},
     .virtual_rows = ui::VirtualRows{.layout = app.virtual_layout("joints"), .estimate = 31}});
```

Items, generated IDs, roles, looks, selection, disclosure, commands and keyboard and gamepad navigation are those of the collection without it. Rows may differ in height; `estimate` stands for a row that was never realized. `overscan` and `follow_end` work as on a VirtualGrid. The collection needs a bounded height, and its padding and gap are the ones set on its own node, not by a rule.

These rows are realized besides the ones near the viewport:

- the first and last enabled rows, which Home and End reach; in a DataGrid, the first and last rows with a command or an editor, and in a Table that does not select, none;
- the focused row and the source of a [row drag](tree-list.md#drag-items-to-reorder), each with the enabled rows beside it, so arrows and Tab go on from a row scrolled out of view, and focus recovers beside it when it is removed;
- every logical parent of a realized tree row, so Left and disabled ancestry reach it;
- a focused row that a collapsed branch hides, not displayed, so focus goes to that branch. When the row at the leading edge is hidden, the branch takes its place there.

A row scrolled out of view may therefore still be in the document. `Change::reveal_item(id, key)` reaches any row that is not under a collapsed branch, realized or not. Every key, selection and branch is validated, including rows that are not realized, once for each vector of rows. [Share the rows](#share-the-rows) so that an update does not do that again. At most 1024 rows are realized (`collection_limit`), and all rows must fit in 2^24 logical units (`virtual_extent`).

For a [`MultipleSelection`](tree-list.md#select-several-items), pass `selectable_keys(items)` as the selection order, not the realized rows. `virtual_keys(items)` lists the visible logical keys in order.

A table's header row scrolls with its rows. To keep it in view, give its `header_row` [part](table.md#restyle-its-parts) a [sticky position](../architecture/layout.md#implemented-sticky-positioning) with `top` 0, a `z_index` and a background. Rows that arrows, focus or `Change::reveal_item` bring into view then stop below it.

In a `.kumihimo` view, a [Table](table.md#write-a-table-in-a-view) takes `virtual_rows: true`, with `estimate`, `overscan` and `follow_end`:

```kumihimo
Table {
    id: joints
    label: "Joints"
    rows: joints
    row_key: path
    height: 320
    virtual_rows: true
    estimate: 31
    TableColumn { key: path label: "Joint" }
}
```

Without the runtime facade, a host supplies its own `VirtualLayout`: the viewport's size, the scroll offset, the header's height and the keys to pin. Nothing then measures the rows, so they must be as tall as `estimate`.

## Virtual columns

A table with virtual rows can realize only the columns near its viewport too. Set `virtual_columns` and give every column a width in points:

```cpp
auto samples = ui::DataGrid("Samples", columns, rows, // Such as {"c12", "Channel 12", GridTrack::points(90)}.
    {.node = {.id = "samples", .style = {.height = Dimension::points(320)}},
     .virtual_rows = ui::VirtualRows{.layout = app.virtual_layout("samples"), .estimate = 31},
     .virtual_columns = true});
```

It works for a Table, a DataGrid and a [TreeTable](tree-table.md), and as `virtual_columns: true` on a Table or TreeTable in a `.kumihimo` view. A table takes up to 4096 columns this way instead of 256, of which at most 256 are realized at once. The `overscan` of its virtual rows also counts the columns realized beyond each side. Rows, IDs, semantics and scrolling are those of the table without it, because the widths tell where every column stands.

These columns are realized besides the ones near the viewport:

- the column of the focused cell, and the nearest cells beside it that take focus, in its row and the rows next to it, so arrows and Tab go on from a cell scrolled out of view;
- the first cell that takes focus in the table and the last, where Tab and Shift+Tab enter;
- the first column of a TreeTable or a selectable Table, which names the row and holds its disclosure.

`Change::reveal_column(id, key)` brings a column into view, realized or not; with `reveal_item` in the same change it reaches one cell. An unknown column is rejected with `runtime_virtual_target`. Virtual columns without virtual rows or with a column whose width is not in points are rejected with `table_virtual_columns`.

A row is as tall as its tallest realized cell. Keep cells to one line, or the rows change height as columns with taller cells come into view. A `column_gap` that a rule sets on the rows is not counted.

## Load rows as they are needed

When a collection holds only part of what there is, name the commands that bring the rest in `loading`, on `VirtualRows` or `VirtualGridProps`:

```cpp
const auto older = *app.command(ui::Command("feed.older", "Load older entries").run([&](ui::Change& change) {
    change.set(loading, true);
    fetch_before(entries.read().front().id); // Later: update() prepends what came and clears `loading`.
})).value;
// In the composition function:
ui::ListView("Feed", selected, rows.read(),
    {.node = {.id = "feed", .style = {.height = Dimension::points(320)}},
     .virtual_rows = ui::VirtualRows{
         .layout = app.virtual_layout("feed"),
         .follow_end = true,
         .loading = {.before = has_older.read() && !loading.read() ? std::optional(older) : std::nullopt}}});
```

The runtime requests `before` when less than a viewport of rows lies above what is shown, and `after` when less than that lies below. It does so after any update, input, resize or the first frame, and the command runs like any other, with its arguments and an entry in `RuntimeUpdate::executions`. The host fetches the rows and puts them in its own state; the leading row [stays in place](#virtualgrid) as they arrive.

- **Once for each end.** The runtime does not request a side again until another row ends it, so scrolling to and fro does not repeat a request that is under way.
- **No more rows, or a failure.** Leave the command out when there is nothing more on that side. Setting it again requests it again. A host that leaves it out while a fetch runs, as above, must therefore keep it out after a failure until the user retries, for example with a Retry button, or the failed fetch starts over at once.
- **An empty collection** requests `after`, or `before` when that is all it has, so it can load its first rows too.
- **A command that adds rows at once** is requested again until a viewport of rows is left, at most 16 times in one call.
- **A command that is disabled or fails** changes nothing else about the update, and is requested again when that end comes near once more.

A collection that follows its end cannot load rows there and rejects `after` with `virtual_load`. A command that is not registered is rejected with `runtime_virtual_load`. `item_count` and `item_position` count the rows the collection has, not the ones still to come. A collection that is not displayed requests nothing.

In a `.kumihimo` view, a VirtualGrid and a Table with `virtual_rows` take the commands as `on load_before` and `on load_after`, and `more_before` and `more_after`, true by default, say whether there are more:

```kumihimo
VirtualGrid {
    id: feed
    label: "Feed"
    height: 320
    on load_after: feed.load(older: false)
    more_after: more
    for entry in entries {
        Text { key: entry.id  text: entry.title }
    }
}
```

## Share the rows

A composition that is given its rows as a vector copies and checks every one of them, so each update, such as a step of the wheel, costs more the more rows there are. Give a large collection `SharedRows` that outlive the composition instead:

```cpp
const auto rows = app.computed("rows", [events] { return ui::share_rows(list_items(events.read())); });
// In the composition function:
ui::ListView("Event log", selected_event, rows.read(),
    {.node = {.id = "log", .style = {.height = Dimension::points(160)}},
     .virtual_rows = ui::VirtualRows{app.virtual_layout("log")}});
```

`share_rows` takes the rows of a ListView, TreeView, Table, DataGrid, TreeTable or VirtualGrid, which never change after that. The computed value above makes new ones when `events` changes, and [`edit_rows`](#change-some-rows) makes them from the former ones when only some change; a host can also keep them in a state. The first composition with new rows checks and indexes all of them. Later ones look up only the realized rows, the selection and the leading row, however many rows there are. `SharedRows` equal only their own copies, and `*rows` is the vector.

### Change some rows

When some rows of many change, make the new `SharedRows` from the ones shown with `edit_rows`:

```cpp
// const auto prims = app.state("prims", ui::share_rows(read_stage()));
ui::RowEdits<ui::TreeTableRow> edits;
edits.set("/World/Cube", {.key = "/World/Cube", .cells = {{"Cube (inactive)"}, {"Mesh"}}});
edits.append_to("/World", new_prim);
edits.remove("/World/Old");
auto next = ui::edit_rows(prims.read(), std::move(edits));
if (next) take(app.update([&](ui::Change& change) { change.set(prims, *next.value); }));
```

| Edit | Effect |
| --- | --- |
| `set(key, row)` | Replaces the row alone and keeps the rows below it, such as for another text, another key or a branch that opens. `row` has no children. |
| `replace(key, row)` | Replaces the row and all rows below it with `row` and its children. |
| `insert_before(key, row)`, `insert_after(key, row)` | Add a row and its children beside another, at its level. |
| `append(row)`, `append_to(parent, row)` | Add a row and its children behind all others, or as the last child of a TreeItem or TreeTableRow. |
| `remove(key)` | Removes the row and all rows below it. |

The edits are made in order, and each names a row by the key it has by then. The collection shows what it would show given all rows anew: selection, focus, open branches, measured heights and the scroll position are kept by key. If one edit cannot be made, there is no result, and the diagnostics locate it at `/edits/<index>`: an unknown key (`row_unknown`), an empty or repeated one (`row_key`), a `set` with children (`row_children`) or too many levels (`tree_depth`). A branch without its last child is a leaf, so `set` it as one if it was open or names a `toggle_action`.

The new rows share all others with the former ones, which stay valid. Both the edit and the update after it therefore cost what the edits and the rows in view do, with a small part for every few hundred rows. These are milliseconds with 100,000 rows of which one gets another text, measured in Release on a Ryzen 9 7950X without a window:

| | All rows again | `edit_rows` |
| --- | --- | --- |
| Make the rows | 106 | 0.03 |
| Update | 27 | 0.22, as another text beside the table takes |

Opening, closing or disabling a branch also looks at every row below it. Rows added or removed before measured ones move their heights, which costs a lookup for each row that was in view since. `*rows` lists the rows of an edit when it is first read, which copies all of them; `selectable_keys` takes `SharedRows` without that. A replaced row stays in memory as long as rows shared with it by one `share_rows` do, so share all rows anew where nearly all of them change.

Keep the rows and their selection apart: a computed value that reads the selection makes the rows again when it changes.

In a mounted `.kumihimo` view there is nothing to do: a Table and a VirtualGrid keep the rows they made from a list until the list changes, or a name that a `key` reads. When a long list changes often, a Table also takes [`SharedRows` from the host](table.md#write-a-table-in-a-view), so that each change costs less. A VirtualGrid whose `key` reads a prop, an item of a `for` around it or a state of its component makes them again in every composition, as does a view the host composes itself with `LoadedView::compose`; its updates visit every record.

## Observe and operate

Only realized items are semantic entries. The header row of a table with virtual columns reports its number of columns as `item_count`, and each realized column header which one it is as `item_position`. The collection reports `item_count`, the number of visible logical items, and each displayed item its 1-based `item_position`. Both reach [semantics and owned snapshots](../architecture/semantics.md#implemented-prototype-projection), inspection, Semantic JSON v1 and Replay observations, and round trip through UI JSON v1. An agent or test can tell how many items exist and where each realized one sits. Semantic actions, replay steps and inspection targets address realized items only.

## Check it

```powershell
cmake -S . -B build
cmake --build build --config Debug --target kumihimo_virtual_collection_tests --parallel 4
ctest --test-dir build -C Debug -R '^virtual_collection$' --output-on-failure --no-tests=error
```

The [owner fixture](../../tests/input/virtual_collection_tests.cpp) covers lowering without the runtime facade: a bounded realized set of 10,000 rows, tree parents, collapse recovery, codecs, replay and rejection.

The [shared rows tests](../../tests/ui/shared_rows_tests.cpp) compare rows after random edits, one and many at a time in trees of up to about 2,400 rows, with the same rows shared anew: every row's place, parent, visibility and neighbors, and the rows listed from them. Two runtimes, one given edited rows and one all of them, show equal frames, focus, selection and scroll offsets.

The [runtime collection tests](../../tests/ui/runtime_collection_tests.cpp) cover VirtualGrid against a Grid of every item in geometry and CPU pixels, in one column and several; places held across insertion, removal and resize; following the end; revealed items; and keyboard movement and focus beyond the viewport. They compare a ListView and a TreeView of 280 rows of different heights, with and without virtual rows, in the rows shown, pixels and focus: scrolled, by arrows, Tab, Home and End, after the focused row is removed out of view and after a branch collapses. A row drag scrolls to a row that was not realized. Tables of 160 rows, some with wrapped cells, are compared the same way for a Table, a selectable Table, a DataGrid and a TreeTable, and a row of a 20,000-row Table is revealed. Every collection is compared with shared rows and with a vector of the same ones, scrolled, with rows revealed and removed, and with branches collapsed. In a view, Tables and VirtualGrids that keep their rows are compared with the same view composed from nothing each time, as their records, strings and keys change and after a list is refused. The [view tests](../../tests/ui/view_source_tests.cpp) compare the `.kumihimo` forms with the C++ ones, and the [game UI](../../examples/game-ui/main.cpp) moves items across its pack by gamepad and by a drag that a wheel scrolls under.

They also compare the four tables with and without virtual columns, 40 columns by 50 rows, in the rows and cells shown, pixels and focus: scrolled both ways, resized, by arrows, Tab and Shift+Tab over cells that are far apart, and after columns leave. A column of a 3,000-column Table is revealed.

Each kind of collection is checked to request rows once for each end, to keep its place as they arrive on either side, to fill when empty and to request again after a withdrawn or disabled command; the view tests check the `.kumihimo` events. Fetching itself is the host's, and no application loads rows this way yet.

Recycled item instances, automatic scrolling while dragging, native accessibility and physical-input validation are not included. [Support](../reference/support-matrix.md) owns validation scope.
