# TreeTable

Use `authoring::TreeTable` for hierarchical data with a column per property, such as the prims of an OpenUSD stage with their type, visibility and purpose. Its rows behave like [TreeView](tree-list.md) items, and its cells like [DataGrid](table.md) cells. Kumihimo has no OpenUSD dependency: the host walks its own stage or scene model and passes rows, as it does for any other view model.

```cpp
namespace ui = kumihimo::authoring;
using kumihimo::Dimension;
using kumihimo::GridTrack;

// Build rows from the host's hierarchy, for example a prim's children in stage order.
ui::TreeTableRow prim_row(const Prim& prim, const View& view) {
    ui::TreeTableRow row{
        .key = prim.path,
        .cells = {{prim.name},
                  {prim.type},
                  {prim.visible ? "On" : "Off", {},
                   ui::Checkbox("Visible", prim.visible, "visible." + prim.path,
                                {.node = {.id = "visible-" + prim.path}})}},
        .action = "select." + prim.path,
    };
    if (!prim.children.empty()) {
        row.toggle_action = "toggle." + prim.path;
        row.expanded = view.expanded.contains(prim.path);
        for (const auto& child : prim.children) row.children.push_back(prim_row(child, view));
    }
    return row;
}

auto stage = ui::TreeTable(
    "Stage", ui::MultipleSelection{view.selection.keys},
    {{"prim", "Prim"}, {"type", "Type", GridTrack::points(96)}, {"visible", "Visible", GridTrack::points(72)}},
    {prim_row(root, view)},
    {.node = {.id = "stage", .style = {.height = Dimension::points(320)}}});
```

## Rows and columns

Columns are [TableColumn](table.md) values with point or fractional widths, shared by the header and every row. Each row supplies one cell per column in column order. The first cell indents its line by `TreeTableProps::indent` per level, 16 units by default, and starts with the disclosure. Leaves get a spacer of the same width, so names at one level line up. The first cell's text names the row.

Keys are unique across the whole tree, including collapsed descendants. A row requires an `action`, which its activation requests, typically selection. A branch requires `toggle_action`, which both expand and collapse request; a leaf cannot be expanded or declare one. `disabled` disables the row and its logical descendants, and `TreeTableProps::disabled` disables the table. Pass one optional selected key or a `MultipleSelection`, with the same rules as TreeView. A selected row takes the `selection` fill of the row's [widget look](../architecture/styling.md#implemented-widget-looks), so `dark_theme()` darkens it with the rest of the table; no mark is added, so selecting moves no name. Under the pointer an unselected row fills with `control`, and every row draws the Table's thin divider, with no connector lines or indent guides. A sheet rule on the `row` part with the `selected` state replaces the fill, and `TreeTableProps::selected`, empty by default, is an instance style that comes last. `TreeTableProps::striped` fills every second row that expansion shows with `canvas`. `header` and `cell` style the header and body cells as for Table, and its rows and cells are the same [parts](table.md#restyle-its-parts).

The host owns selection, expansion, values and editors. Lowering and navigation never change them. Invalid keys, selections, branch rules, cells and limits return the [TreeView](tree-list.md#compose-controlled-collections) and [Table](table.md) diagnostics through `Session::lower`, plus `tree_table_action` for a row without an action and `tree_table_indent` for a negative or non-finite indent. Every row, collapsed ones included, counts toward the document's 10000-node limit. At about 5 + 2 × columns nodes a row, three columns allow about nine hundred rows. Trees are at most 64 levels deep.

## Input and editing

Rows are tree items, so the [TreeView input contract](tree-list.md#wire-input-and-scrolling) applies unchanged. Up/Down move between visible rows, Right expands a closed branch or enters its first child, Left collapses an open branch or moves to the parent, and Home/End reach the first and last rows. Enter, Space or a click requests the row's action. A click on the disclosure requests its toggle; as with TreeView, the host focuses the row on that press. A focused row hidden by collapsing recovers focus to its nearest visible ancestor.

[select_items](tree-list.md#select-several-items) and `selectable_keys(rows)` give the conventional Control and Shift gestures. A [CollectionDragDispatcher](tree-list.md#drag-items-to-reorder) constructed with the table's ID reports drop targets on its rows, as it does for TreeView.

Cells work as in [DataGrid](table.md): text, text with an `activate` command, or an `editor` such as a Checkbox or an inline TextInput. A cell's own command or control takes the press, so a row can be selected from its other cells while a cell edits in place. An editor in the first cell takes the name's indented place and grows to fill it. A display-none copy of the accepted text keeps naming the row while the editor shows a draft. Tab visits each row and then its focusable cells and controls, in document order.

## Generated IDs and semantics

| Part | ID |
| --- | --- |
| Table | the widget ID |
| Title | `<id>-title`, display-none |
| Header row | `<id>-header` |
| Column header | `<id>-column-<column>` |
| Row | `<id>-item-<key>` |
| Name text | `<id>-label-<key>` |
| Disclosure | `<id>-toggle-<key>`, branches only: a triangle icon that points right while collapsed and down while expanded |
| Disclosure name | `<id>-disclosure-<key>`, display-none `Expand` or `Collapse` Text naming the disclosure |
| Cell | `table_cell_id(id, key, column)` |

The table projects a `tree_table` entry named by its label, `multiselectable` when given a `MultipleSelection`. The header row is a `table_row` of `column_header` entries. Each body row is a `tree_item` with `selected` and, for branches, `expanded` with its applicable `expand` or `collapse` action. It nests under its logical parent row, as TreeView items do. Its cells are `grid_cell` entries named by their column and carrying the host's text as their value. These roles round trip through UI JSON, Semantic JSON v1, Replay, capability manifests, semantic diffs and snapshot bundles. Older readers reject `tree_table`.

The [Inspector's Items tab](inspector-hierarchy.md#edit-items-in-a-table) shows its Scene hierarchy as a TreeTable with Name, Enabled, Purpose and Scale columns.

## Limits

TreeTable realizes every row. There is no virtual TreeTable yet, so a stage beyond about nine hundred prims needs the host to page or filter its rows; a [TreeView with virtual rows](virtual-list.md#virtual-rows) covers large outlines without columns. Column resizing, sorting, cell-level keyboard navigation within a row, type-ahead and lazy loading of children are not included.
