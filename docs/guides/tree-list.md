# TreeView and ListView

TreeView and ListView present controlled collections with public `kumihimo::core` APIs. The [Inspector's Hierarchy](inspector-hierarchy.md#multiple-selection) is a multiselectable TreeView, and the [browser fixture](../../tests/render/latest_ui/tree_list.cpp) of the [latest-UI GPU regression](development.md#latest-ui-gpu-regression) connects folder expansion, single selection, a dependent asset list and detail text.

## Compose controlled collections

```cpp
namespace ui = kumihimo::authoring;
auto folders = ui::TreeView("Folders", "models", {
    {"workspace", "Workspace", "folder.all", "workspace.toggle", expanded, false, {
        {"models", "Models", "folder.models"},
        {"materials", "Materials", "folder.materials"}}}
}, {.node = {.id = "folders", .style = {.height = Dimension::points(120)}}});

auto assets = ui::ListView("Assets", selected_asset, {
    {"cube", "Cube mesh", "asset.cube"},
    {"sphere", "Sphere mesh", "asset.sphere"}
}, {.node = {.id = "assets", .style = {.height = Dimension::points(100)}}});
```

Register every action in the validation context and command registry. The host owns the selected key, expanded branch flags, data and dependent details. Activation requests selection; disclosure requests the branch's toggle command. Neither lowering nor navigation mutates application state. Collapsing a branch retains a selected descendant. When replacing data, explicitly retain a surviving selected key, choose another or use `std::nullopt`; an unknown key fails lowering rather than silently clearing.

Both collections require a stable nonempty ID and label. Keys must be nonempty and unique across the entire collection, including collapsed descendants. A branch requires `toggle_action` or [`CollectionProps::toggle`](#one-command-for-every-row); a leaf cannot supply it or be expanded, unless it says that its children are [not loaded](#load-children-on-demand). `CollectionProps::disabled` disables the collection; a disabled tree item disables its logical descendants. Empty collections with no selection are valid. A tree has at most 256 levels, with or without [virtual rows](virtual-list.md#virtual-rows): a deeper item rejects the tree with `collection_limit`, which names the first such item. Invalid keys, state and document limits return diagnostics through `Session::lower`.

Generated IDs are `<id>-title`, `<id>-item-<key>`, `<id>-label-<key>` and, for branches, `<id>-toggle-<key>`. Items are ordinary flat Row Boxes in a scrollable Column, with indentation and a 16-unit disclosure on branches, a triangle that points right while collapsed and down while expanded; a tree leaf leaves the disclosure's place empty, so the labels of one level line up. The disclosure takes no focus and is named Expand or Collapse by its display-none `<id>-disclosure-<key>` Text; reserve that ID stem too. Set `TreeItem::icon` or `ListItem::icon` to SVG markup to show a decorative 16-unit [icon](vector-image.md) Box, `<id>-icon-<key>`, before the label. The row then centers its parts vertically; the icon takes the row's text color, as the label does, and adds no semantic entry or name. Label references keep the disclosure out of semantic names. A typed `tree_parent` reference preserves the logical hierarchy independently of row geometry; selected/expanded state reaches [semantics and owned snapshots](../architecture/semantics.md#implemented-prototype-projection), inspection and replay. No widget node kind or renderer dependency is introduced.

Each row carries the selectable row [look](../architecture/styling.md#implemented-widget-looks): selection shows as the row's `selection` fill alone, with no mark beside the label, so selecting moves nothing. Other rows have no fill, and fill with `control` under the pointer. ListView rows draw a thin `border` divider along their bottom; TreeView rows draw none, and show the hierarchy by indentation and the disclosure. A ListView and a TreeView name `row`, and in each row `toggle`, `icon` and `label`, as [parts](../architecture/styling.md#implemented-widget-parts), so `of_class("Outline::row", {.selected = true})` restyles the selected rows of every collection with the class `Outline`, and theme and sheet rules replace the look as for any widget default.

`CollectionProps::striped` fills every second shown row with `canvas`, as on a [Table](table.md) and a [TreeTable](tree-table.md): it counts the rows that expansion shows, also with virtual rows, and hover, selection and rules go over it. It is off by default. A view writes `striped: true` on its TreeView.

### One command for every row

A tree built from application data usually requests the same thing for every row. Leave `TreeItem::action` empty and bind the selected key instead, and leave `toggle_action` empty and give one command for every branch:

```cpp
auto prims = ui::TreeView("Prims", ui::bind(selected_prim), rows, {.node = {.id = "prims"}, .toggle = toggle_prim});
```

A row then sets `selected_prim` to its key. A key that names no row selects nothing, so the state can outlive the row. `CollectionProps::select` is a command in place of the binding, for a host that keeps several keys or does more than set one; a ListView takes it too. Both commands are requested without arguments, and read which row asked from `Change::control()`: `<id>-item-<key>`, or `<id>-toggle-<key>` for a press on a branch's disclosure. An item's own `action` or `toggle_action` still wins.

### In a `.kumihimo` view

```kumihimo
view Prims {
    input prims: data
    binding selected_prim: string
    command prims.toggle
    TreeView {
        id: prims
        label: "Prims"
        rows: prims
        selected: bind(selected_prim)
        on toggle: prims.toggle
        virtual_rows: true
        height: 320
    }
}
```

`rows` is host data of the type `SharedRows<TreeItem>`, which `share_rows` makes from a vector, and [`edit_rows`](virtual-list.md#change-some-rows) from other rows of which some change: `names.data("prims", ui::Value<ui::SharedRows<ui::TreeItem>>(rows))`. The rows stay C++ data because a view's records do not nest. For [several selected rows](#select-several-items), write `selection: chosen_prims`, a list of strings, with `on select` in place of `selected`. `virtual_rows` and the properties that go with it are [as on a Table](table.md#write-a-table-in-a-view).

## Load children on demand

A large hierarchy need not be read before its branches are expanded. Set `unloaded_children` on a `TreeItem` that has children the host has not read:

```cpp
ui::TreeItem{.key = "group", .label = "Group", .action = "item.select", .toggle_action = "item.toggle",
             .unloaded_children = true}
```

The item is a branch: it shows its disclosure, projects `expanded: false` and requests `toggle_action` by pointer, Right and the semantic `expand` action, with and without [virtual rows](virtual-list.md#virtual-rows). The host reads the children when that command runs and supplies them. Until they arrive it can already set `expanded`; if there turn out to be none, clear all three fields and the item is a leaf. The flag means nothing once `children` holds any. A [TreeTable](tree-table.md) row has the same field, and [filtering](search-box.md#filter-items) looks only at what is supplied.

## Wire input and scrolling

- Keep ordinary `PointerDispatcher` and `FocusDispatcher`. Click the row/label to select; click its disclosure to toggle. On disclosure press, focus its item row, not the nonfocusable disclosure button. Preserve the accepted press snapshot until release.
- Translate keyboard arrows and gamepad directions to `Navigate`; Enter/Space or confirmation to `Activate`. Up/Down use eligible item preorder within the collection and stop at its ends. Movement changes focus, not selection. Tree Right expands a closed branch or enters its first eligible child; Left collapses an open branch or moves to its parent. List Left/Right do nothing.
- A gamepad's direction that would do nothing, such as Down on the last row, [leaves the collection](../architecture/input.md#leaving-a-group-by-direction).
- Unmodified `KeyDown{Key::home}`/`KeyDown{Key::end}` reach the first/last eligible collection item. Outside an item they do nothing. Ordinary Tab/Shift-Tab still traverse individual eligible rows and other controls; this is not a one-Tab-stop/roving-tabindex composite. Disclosure buttons do not add Tab stops.
- Refresh focus after publishing a replacement. A collapsed/disabled focused item recovers to the nearest surviving eligible logical ancestor before the ordinary neighbor fallback. Removing a key uses ordinary author-ID/neighbor recovery.
- Constrain the collection's height/width through node styles. Retain offsets by collection ID, route wheel input with `route_scroll` and reveal **changed** focus with `scroll_into_view`, then recompute layout. Clamp stored offsets from the accepted layout; do not let unchanged focus undo intentional wheel scrolling.
- Execute returned requests with `CommandSnapshot::resolve_action` and `CommandExecutor`, then recompose. `apply_eligibility` considers activation and the applicable expansion command; disabled state is per item, not per binding, so an unavailable branch operation disables that item and its logical descendants. Never reuse handles after replacement.

Replay v1/v2 retain collection roles, relationships and state and execute normalized navigation/semantic actions. As before, replay does not record raw key events, including Home/End; use a resolved focus step for those host operations. Controlled expansion/selection changes require explicit host-built replacement views.

## Select several items

Pass a `MultipleSelection` instead of one optional key to let users select several rows.:

```cpp
auto assets = ui::ListView("Assets", ui::MultipleSelection{selected_assets}, items,
                           {.node = {.id = "assets", .style = {.height = Dimension::points(100)}}});
```

Every listed key is selected and the collection carries `multiselectable`; an empty list selects nothing but stays multiselectable. Keys must be unique and name existing items, including collapsed descendants, or lowering rejects with `collection_selection`. The constructor is explicit, so `{}` still means an empty single selection. Rows, IDs, actions, navigation and drag reordering are unchanged: activation still requests the item's own command, and the host decides what it does to the selection.

Include [collection_selection.hpp](../../include/kumihimo/input/collection_selection.hpp) for the conventional gestures. Keep a `CollectionSelection`, the selected keys plus the anchor that ranges start from, and apply each request with `select_items(order, selection, key, gesture)`:

| Input | Gesture | Result |
| --- | --- | --- |
| Click, Enter, Space | `replace` | Only the key; it becomes the anchor |
| Control+click, Control+Space | `toggle` | The key added or removed; it becomes the anchor |
| Shift+click, Shift+Space, Shift+arrows, Shift+Home/End | `extend` | The rows from the anchor to the key, replacing the rest |
| Control+Shift+click | `add_range` | The rows from the anchor to the key, added |
| Control+A | `select_all` | Every row added |

`selection_gesture(modifiers)` maps a click's modifiers to the first four rows. `order` is the rows a user can select now, in display order; `selectable_keys(items)` returns the visible rows without disabled items or descendants of a disabled branch. For a search, pass the [filtered items](search-box.md#filter-items) and only the selected keys that remain; selected keys that were filtered out are kept by toggles, added ranges and select all like collapsed rows. A key outside `order` returns nullopt. Without an anchor in `order`, the key starts the range. Toggles, ranges added with Control and select all keep selected keys outside `order`, such as rows under a collapsed branch; replace and extend drop them. Results list keys in `order` first.

On the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade), the command a row requests has all it needs: `Change::modifiers()` are those held with the click or key.

```cpp
auto chosen = app.state("chosen", CollectionSelection{});
auto select = *app.command(ui::Command("asset.select", "Select asset").run([=](ui::Change& change) {
        const auto key = change.control().substr(std::string_view("assets-item-").size());
        if (auto next = select_items(selectable_keys(items), chosen.read(), key, selection_gesture(change.modifiers())))
            change.set(chosen, *next);
    })).value;
// In the composition:
ui::ListView("Assets", ui::MultipleSelection{chosen.read().keys}, items, {.node = {.id = "assets"}, .select = select});
```

An agent's request, `Runtime::activate` and `Runtime::invoke` have no modifiers, so they replace the selection whatever a person holds. The runtime takes Control+Space and Shift+Space on a focused row from their `KeyDown`; a host that translates them instead sends `Activate{modifiers}`. For Shift+arrows, dispatch the plain `Navigate`, then `Activate` with Shift, which extends to the newly focused row.

A host with dispatchers of its own takes the modifiers from the `PointerUp` that produced the request, since pointer activation happens on release. The sample Windows host sends Control+Space and Shift+Space as `KeyDown{Key::space}` outside text editors. The [Inspector](inspector-hierarchy.md#multiple-selection) wires all of these and shows bulk commands over the selection.

## Drag items to reorder

On the [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade), give the ListView or TreeView a `CollectionReorder` and the runtime routes the drag for you. Register a typed move command taking object ID `item` and `target` and enumeration `placement` (`before`, `after`), publish the row keys with `Runtime::objects`, and make a state for the drag in progress. The runtime stages each drag on that state, so a `validate` check can refuse a source or clear a target that would not move the item, and a release over the target the state holds requests the command once:

```cpp
auto drag = runtime.state("drag", std::optional<ui::CollectionDrag>{});
(void)runtime.validate(drag, [&](std::optional<ui::CollectionDrag>& value, ui::Change& change) {
    if (value && value->source == pinned) return change.fail("item_move", "This row stays first.");
    if (value && value->target && !moves(value->source, *value->target)) value->target.reset();
});
// In the composition: read drag to dim the source, mark the target and place a DragPreview.
ui::ListView("Items", selected, rows, {.node = {.id = "items"}, .reorder = ui::CollectionReorder{drag, "item.move"}});
```

A disabled move command or a refused source leaves the press an ordinary click. The steps below are what the runtime does, for a host that composes the stages itself.

Include [collection_drag.hpp](../../include/kumihimo/input/collection_drag.hpp) and retain a `CollectionDragDispatcher` constructed with the collection's ID to let users drag rows to a new position. The host owns the order; the dispatcher only reports where a row would land.

1. Dispatch it before ordinary pointer routing and refresh it at every accepted view. A press on a row is not consumed, so selection by click and focus on press work as before. A press that travels 4 logical units (`CollectionDragOptions::threshold`) starts a drag; on `started`, reset the ordinary `PointerDispatcher` so the release selects nothing. Reset the dispatcher instead when the source cannot move.
2. While dragging, each result carries `source` and `target`: a row key with `before` or `after`. Validate it against your own structure, treating positions that leave the order unchanged as no target, and show feedback with ordinary styles. `position` is the pointer for a [drag preview](drag-preview.md). The Inspector dims the source, draws a two-unit inset band on the target row's top or bottom edge and shows the dragged item's name beside the pointer.
3. On `drop`, execute your own move command. `canceled` and `ended` clear the feedback. Escape, `Cancel` and `PointerCancel` cancel; Tab and other keys cancel and continue to ordinary routing.

`collection_drop_target(input, id, position)` computes the same insertion point without a dispatcher. Disabled rows remain targets, while disabled rows and disabled collections cannot be dragged. In a TreeView, `after` an expanded branch and `before` its first child are distinct targets; map them to your hierarchy. Offer a keyboard equivalent, such as the Inspector's Alt+Up/Down.

## Check it

```powershell
cmake -S . -B build
cmake --build build --config Debug --target kumihimo_collection_tests --parallel 4
ctest --test-dir build -C Debug -R '^collection$' --output-on-failure --no-tests=error
```

The [selection fixture](../../tests/input/collection_selection_tests.cpp) covers every gesture, kept and dropped hidden keys, selectable keys, the multiselectable projection through UI JSON, Semantic JSON and Replay, and rejection. The [drag fixture](../../tests/input/collection_drag_tests.cpp) covers insertion points, the threshold, click pass-through, cancellation, replacement and rejection. The [owner fixture](../../tests/input/collection_tests.cpp) covers logical hierarchy, state/actions, disabled ancestry, navigation/recovery, scroll, modal exclusion, rejection and UI/Semantic JSON and Replay v1/v2. The browser fixture verifies pointer/keyboard/gamepad command parity, dependent list/details, retained hidden selection, resize and focus reveal.

Selection that follows focus, a separate keyboard cursor that Control+arrows move without focus, filtering, type-ahead, dragging between collections or into other targets, automatic scrolling while dragging, horizontal trees, automatic selection-on-focus, native accessibility and physical-input validation are not included. For collections too large to realize every row, set [`virtual_rows`](virtual-list.md#virtual-rows). The optional [latest-UI Vulkan regression](development.md#latest-ui-gpu-regression) captures expansion, selection, collapse, scroll and resize through that fixture. [Support](../reference/support-matrix.md) owns validation scope.
