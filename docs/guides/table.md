# Table and DataGrid

Use `authoring::Table` for read-only data and `authoring::DataGrid` to put commands or existing controls in cells. Both take a label, keyed columns, ordered rows and a stable widget ID.

```cpp
namespace ui = kumihimo::authoring;
using kumihimo::Dimension;
using kumihimo::GridTrack;

const std::vector<ui::TableColumn> columns{
    {"name", "Name", GridTrack::fraction()},
    {"enabled", "Enabled", GridTrack::points(96)},
};
const ui::TableProps props{.node = {.id = "items", .style = {.height = Dimension::points(200)}}};
auto table = ui::Table("Items", columns, {{"cube", {"Cube", "On"}}}, props);

// Use the value and command from the current host state when composing the editable view.
auto grid = ui::DataGrid(
    "Items", columns,
    {{"cube", {{"Cube", "cube.rename"},
               {"On", {}, ui::Checkbox("Enabled", true, "cube.toggle", {.node = {.id = "cube-enabled"}})}}}},
    props);
```

Give each row one cell per column in column order. Row and column keys are unique within their respective lists. Zero rows displays the headers. Point and fractional widths are shared across rows, so the header aligns with the body even when values wrap. Constrain the height to scroll the header and body together. Use the ordinary [scroll handling](scrollbar.md) to retain offsets and reveal focus. Customize common header and body cell styles with `TableProps::header` and `TableProps::cell`.

A DataGrid cell can display text, display text with an `activate` command, or contain an editor. Activate a command cell with pointer input or ordinary keyboard activation. The host can replace it with an inline editor such as [TextInput](text-number-input.md), move focus to that editor and recompose from accepted edits. An embedded control such as Checkbox takes focus and dispatches its own commands. Tab visits actionable cells and controls in document order, and directional focus uses their layout geometry. Register actions through the same context and command registry as the rest of the application.

The widget ID identifies the table or grid. Headers use `<id>-column-<key>`, rows use `<id>-row-<key>`, and `table_cell_id(id, row_key, column_key)` returns the stable ID of a cell. These IDs follow the data when rows are reordered. Cells expose the column name and the text supplied by the host as their semantic value, even while a child editor presents a draft. The standard [semantic and replay tooling](../architecture/semantics.md#implemented-prototype-projection) can inspect and target the resulting controls.

For hierarchical rows, such as a scene's prims, use a [TreeTable](tree-table.md): the same columns and cells on rows that expand, collapse and select like TreeView items. The [Inspector's Items tab](inspector-hierarchy.md#edit-items-in-a-table) uses one to edit item names and enabled state. Its `items-grid` snapshot shows both kinds of edits.

## Write a Table in a view

A [`.kumihimo` view](../architecture/ui-model.md#implemented-kumihimo-views) writes a Table over a list of records the host names, one row per record:

```text
Table {
    id: uploads
    label: "Uploads"
    rows: upload_rows
    row_key: kind
    TableColumn { key: kind label: "Kind" width: 2fr }
    TableColumn { key: frame label: "Last frame" width: 90 }
    TableColumn { key: session label: "Session" }
}
```

Each TableColumn shows its `key` field of every record: a string as written and a number in its shortest decimal form. `row_key` names the field that tells rows apart, so a row keeps its IDs as the records change each frame. A record without a column's field is reported at `rows`. A column's `width` is points or an fr share, `1fr` by default; `auto` is rejected because every row shares the tracks. Row selection is not available in views yet.
