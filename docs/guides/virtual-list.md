# Virtual collections

A virtual collection shows any number of items and realizes only the ones near its viewport.

- **[VirtualGrid](#virtualgrid)** holds any elements, in one column or several, in lines of any height. The [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) measures the lines and keeps the scroll position. Use it for a log, a large pack or an asset browser.
- **[VirtualListView and VirtualTreeView](#virtuallistview-and-virtualtreeview)** are a [ListView and TreeView](tree-list.md) with rows of one fixed height, whose window the host drives.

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

## VirtualListView and VirtualTreeView

VirtualListView and VirtualTreeView present collections too large to realize, such as a 50,000-row event log, through public `kumihimo::core` APIs while realizing only the rows near the window. No application uses them yet; the [owner fixture](../../tests/input/virtual_collection_tests.cpp) is the evidence.

Use these collections when the rows of a [ListView or TreeView](tree-list.md) would exceed the document node limit or make every update proportional to the whole data set. Items, generated IDs, roles, selection, disclosure, commands and keyboard/gamepad navigation are the same; only the realized rows differ.

### Compose a virtual collection

```cpp
namespace ui = kumihimo::authoring;
ui::VirtualWindow window{.item_extent = 20, .viewport = pane.viewport, .offset = pane.offset, .overscan = 2};
if (pane.focus) window.pinned.push_back(*pane.focus);
auto log = ui::VirtualListView("Event log", selected_event, events,
    {.node = {.id = "log", .style = {.height = Dimension::points(160)}}, .window = window});
auto scene = ui::VirtualTreeView("Scene", selected_object, outline,
    {.node = {.id = "scene", .style = {.height = Dimension::points(200)}}, .window = scene_window});
```

Every row is an `<id>-item-<key>` Row of exactly `item_extent` logical units, clipped to that height. Unrealized rows become the top margin of the next realized row and the bottom margin of the last one, so the scroll extent equals every logical row stacked and a realized row sits where it would in the full list. The collection is named by its display-none `<id>-title` and its padding and gap are zero; style rows through classes on the surrounding layout, not padding on the collection. Rows take the same selectable row look and [parts](tree-list.md) as a ListView's or TreeView's; a list row's divider lies inside its `item_extent`.

The window realizes, in logical order:

- the rows intersecting the viewport, after clamping the offset as layout does, plus `overscan` rows beyond each edge (at most 64);
- the first and last enabled rows, so Home/End reach the logical ends;
- each visible `pinned` key (at most 64) with its nearest enabled row before and after, so arrows and Tab reach the logical neighbors;
- each pinned key under a collapsed branch as a display-none row after that branch, with its hidden ancestors, so focus recovers to the logical parent as in TreeView;
- every tree ancestor of a realized row, at its own logical position, so `tree_parent`, disabled ancestry and Left reach the parent.

At most 1024 rows are realized; a larger window fails lowering with `collection_limit`. The item count times `item_extent` must stay within 2^24 logical units (`virtual_extent`), keeping float layout positions exact for integral extents. An invalid extent, viewport, offset, overscan or pin count fails with `virtual_window`. Keys, selection and branch rules are validated over every logical item, including collapsed descendants, with the [TreeView diagnostics](tree-list.md#compose-controlled-collections). A [`MultipleSelection`](tree-list.md#select-several-items) makes the collection multiselectable as for TreeView; selected rows outside the window are simply not realized, so pass `selectable_keys(items)` as the selection order rather than the realized rows.

### Drive the window from the host

Kumihimo keeps no window state. After each accepted layout, the host:

1. Stores the collection's applied scroll offset and its padding-box height (border box less border) as `offset` and `viewport`.
2. Pins the focused row's key, or none.
3. Reveals **changed** focus with `scroll_into_view` and stores the offset, as for any scroll box.
4. Recomposes when any of these inputs changed and repeats until they settle. The example settles in at most three passes.

Wheel input routes with `route_scroll` across unrealized rows, because the margins carry the full extent. Before the first layout, pass the collection's styled height as an estimate of `viewport`.

To operate on a row that may be unrealized, such as a find or go-to command, set the offset to `virtual_reveal(keys, window, key)`, recompose, then focus or act on the realized row. `virtual_keys` returns the visible logical keys in order: every list key, or the tree keys whose ancestors are all expanded. Before removing the focused row, pin the row that should receive focus: ordinary neighbor recovery then lands on it as in a fully realized list.

Neighbor and Home/End realization use item and collection `disabled`. Mark rows whose commands are unavailable as disabled, so the realized neighbor is the eligible one.

### Keep content in place across data changes

Retain the scroll position as an anchor when data is replaced, for example when history is prepended to a log:

```cpp
const auto anchor = ui::virtual_anchor(ui::virtual_keys(events), 20, pane.offset);
events.insert(events.begin(), history.begin(), history.end());
if (anchor)
    if (const auto offset = ui::virtual_offset(ui::virtual_keys(events), 20, *anchor)) pane.offset = *offset;
```

The anchor is the key of the row at the viewport's leading edge plus the offset within it. Restoring it keeps that row at the same place; a removed anchor key returns `nullopt`, leaving the host to choose a fallback.

### Observe and operate

Only realized rows are semantic entries. The collection reports `item_count`, the number of visible logical rows, and each displayed row its 1-based `item_position`. Both reach [semantics and owned snapshots](../architecture/semantics.md#implemented-prototype-projection), inspection, Semantic JSON v1 and Replay observations, and round trip through UI JSON v1. An agent or test can tell how many rows exist and where each realized row sits, then use a host reveal operation to reach the rest. Semantic actions, replay steps and inspection targets address realized rows only.

## Check it

```powershell
cmake -S . -B build
cmake --build build --config Debug --target kumihimo_virtual_collection_tests --parallel 4
ctest --test-dir build -C Debug -R '^virtual_collection$' --output-on-failure --no-tests=error
```

The [owner fixture](../../tests/input/virtual_collection_tests.cpp) covers the bounded realized set beyond the ordinary node limit, window arithmetic, anchors and reveal, CPU pixel and geometry parity with a fully realized collection at several offsets, navigation through pinned neighbors and disabled runs, Home/End, offscreen focus, removal, tree ancestors, collapse recovery, codecs, replay and rejection.

The [runtime tests](../../tests/ui/runtime_tests.cpp) cover VirtualGrid against a Grid of every item in geometry and CPU pixels, in one column and several; places held across insertion, removal and resize; following the end; revealed items; and keyboard movement and focus beyond the viewport. The [view tests](../../tests/ui/view_source_tests.cpp) compare the `.kumihimo` form with the C++ one, and the [game UI](../../examples/game-ui/main.cpp) moves items across its pack by gamepad and by a drag that a wheel scrolls under.

In VirtualListView and VirtualTreeView, rows of different heights and windows that the runtime drives are not included. In any of the three, recycled item instances, horizontal and table virtualization, drag reordering with `CollectionDragDispatcher`, automatic scrolling while dragging, lazy loading, native accessibility and physical-input validation are not included. [Support](../reference/support-matrix.md) owns validation scope.
