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

Give each row one cell per column in column order. Row and column keys are unique within their respective lists. Zero rows displays the headers. Point and fractional widths are shared across rows, so the header aligns with the body even when values wrap. Constrain the height to scroll the header and body together. Use the ordinary [scroll handling](scrollbar.md) to retain offsets and reveal focus. A row is as wide as its columns when their widths are all in points, even where the table is narrower, so its fill and divider reach every cell. For more rows than the document node limit allows, set [`TableProps::virtual_rows`](virtual-list.md#virtual-rows).

### Keep cells on one line

Text wider than its column wraps, which makes the row higher. Set `TableColumn::wrap` to false, or `wrap: false` on a view's `TableColumn`, to keep a column's text on one line, clipped by the cell without an ellipsis:

```cpp
const std::vector<ui::TableColumn> columns{
    {.key = "name", .label = "Name", .wrap = false},
    {.key = "type", .label = "Type", .width = GridTrack::points(96), .wrap = false},
};
```

When no column wraps, all rows with plain text of one font size have one height, whatever the text and the widths. Line breaks in the text show as spaces. The cell's semantic value stays the whole text. An `editor` is laid out as before.

### Let a person resize columns

Give `TableProps::widths`, or `TreeTableProps::widths`, a `ColumnWidths` state bound with `bind`:

```cpp
const auto widths = app.state("widths", ui::ColumnWidths{{{"type", 120.f}}});
auto table = ui::Table("Prims", columns, rows, {.node = {.id = "prims"}, .widths = ui::bind(widths)});
```

A person then drags the border at the right of a header. It takes the pointer 8 units wide, however thin the line it draws, and neither the row nor a cell's command gets that press. The width follows the pointer, and the drag can leave the header and the table. Escape ends it at the last width.

The state holds the widths in logical units by column key, for the columns that were resized. Read it to save them, give it an initial value or set it to restore them, and set it to `ColumnWidths{}` to return to the declared widths. A column it does not hold has its declared width, so an fr column keeps filling the table until a person changes it. A key that no column has stays in the state for when the column returns. `on_accept(widths, ...)` runs after each change, such as to save it; `validate` can round or limit a width.

`TableColumn::min_width`, 24 units by default, is the least width of a resized column, and the least an fr column keeps when the others grow. A table whose columns no longer fit scrolls sideways where its style lets it, as one with point widths does. There is no greatest width, and a double press does not fit a column to its text.

The handles of a table are one Tab stop before its rows. Control+Left and Control+Right move between them; Left and Right change the focused column's width by 8 units and Home goes to the least width. A dialog that opens focuses what it would without them, such as the first row. Resizing works in a sticky header, with virtual rows and columns, and in every kind of table. An agent reads it as a `separator` named `Resize Type: 120 logical units`, or `Resize Type` while the column has an fr share, and can request `state.widths` with a `key` and a `width`.

To show a resize cursor, ask the runtime which control holds the pointer or would take a press:

```cpp
const auto held = app.captured() ? app.captured() : app.press_target(pointer);
const bool resizing = held && held->starts_with("prims-resize-");
```

### Restyle its parts

A Table, DataGrid or [TreeTable](tree-table.md) names what it generates as [parts](../architecture/styling.md#implemented-widget-parts) of its classes: `header_row`, each column `header` holding its `header_label`, and each body `row` holding its `cell`s. A sheet rule on `of_class("Dark::header")` styles the headers of every table with the class `Dark`, without listing generated column IDs. A header label stays on one line and its cell clips it, so a narrow column does not break a word. `TableProps::header` and `TableProps::cell` still give every header or body cell an instance style, above all rules.

The default look reads by rows: each body row and the header row draw a thin `border` divider along their bottom, and nothing else draws a line. There are no stripes, column lines or cell borders, except the line of a [resize handle](#let-a-person-resize-columns) at the right of each header. The headers have no fill; their `text_secondary` text at weight 600 sets them apart. A row fills with `control` under the pointer. These are [widget looks](../architecture/styling.md#implemented-widget-looks) that read the theme's tokens, so `dark_theme()` darkens them, and each decoration can be turned on or off without touching the others:

- `TableProps::striped`, or `TreeTableProps::striped`, fills every second body row with `canvas`. It is off by default.
- A rule on the `cell` part with a right border, such as `of_class("Ruled::cell")` with `border = Edges{0, 1, 0, 0}`, draws column lines; a full border draws cell borders.
- A rule on the `row` part with `border = Edges{}` removes the row dividers, and one on `header_row` the header's.

A DataGrid or TreeTable cell can have a text color and weight of its own, over the part's rules and `TableProps::cell`: `{.text = "V", .activate = "prim.toggle", .color = dimmed}` is a value that looks inactive and can still be pressed. Its ID, semantics, focus and height are those of the cell without them.

A DataGrid cell can display text, display text with an `activate` command, or contain an editor. Activate a command cell with pointer input or ordinary keyboard activation. The host can replace it with an inline editor such as [TextInput](text-number-input.md), move focus to that editor and recompose from accepted edits. An embedded control such as Checkbox takes focus and dispatches its own commands. Tab visits actionable cells and controls in document order, and directional focus uses their layout geometry. Register actions through the same context and command registry as the rest of the application.

The widget ID identifies the table or grid. Headers use `<id>-column-<key>`, their resize handles `<id>-resize-<key>`, rows use `<id>-row-<key>`, and `table_cell_id(id, row_key, column_key)` returns the stable ID of a cell. These IDs follow the data when rows are reordered. Cells expose the column name and the text supplied by the host as their semantic value, even while a child editor presents a draft. The standard [semantic and replay tooling](../architecture/semantics.md#implemented-prototype-projection) can inspect and target the resulting controls.

For hierarchical rows, such as a scene's prims, use a [TreeTable](tree-table.md): the same columns and cells on rows that expand, collapse and select like TreeView items. The [Inspector's Items tab](inspector-hierarchy.md#edit-items-in-a-table) uses one to edit item names and enabled state. Its `items-grid` snapshot shows both kinds of edits.

## Select a row

Give a Table a string state bound with `bind` to let its rows select. The state holds the selected row's key, and the host reads it like any other state:

```cpp
const auto joint = app.state("joint", std::string{});
auto table = ui::Table("Joints", ui::bind(joint), columns, rows, {.node = {.id = "joints"}});
```

A press on a row selects it. Up, Down, Home and End move focus between the rows, and Enter or Space selects the focused one. Row keys may be any text a row key may be, such as a path. The empty string selects no row. Neither does a key no row has, so the state keeps its key while rows come and go, and the row shows as selected again when it returns.

Such a Table is a [TreeTable](tree-table.md) without branches and with the same [generated IDs and semantics](tree-table.md#generated-ids-and-semantics): its rows are `tree_item`s with the ID `<id>-item-<key>` instead of `<id>-row-<key>`. Use a TreeTable directly to select several rows, disable some or put controls in cells.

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

Each TableColumn shows its `key` field of every record: a string as written and a number in its shortest decimal form. `row_key` names the field that tells rows apart, so a row keeps its IDs as the records change each frame. A record without a column's field is reported at `rows`. A column's `width` is points or an fr share, `1fr` by default; `auto` is rejected because every row shares the tracks. `striped: true` fills every second row, as `TableProps::striped` does. `widths: bind(widths)` lets a person [resize the columns](#let-a-person-resize-columns), over a state the view declares as `binding widths: column_widths`, and a TableColumn's `min_width` is the least width in points. `virtual_rows: true` composes only the [rows near the viewport](virtual-list.md#virtual-rows), and `virtual_columns: true` with it only the [columns](virtual-list.md#virtual-columns) there.

New records are all turned into rows again. Where a host changes one value of thousands many times a second, it can give `rows` the [shared rows](virtual-list.md#share-the-rows) a C++ Table takes, as host data of the type `SharedRows<TableRow>`, and make each new version of them with [`edit_rows`](virtual-list.md#change-some-rows). An update then costs about what it does in C++:

```text
view Properties {
    input properties: data
    Table {
        id: properties
        label: "Properties"
        rows: properties
        virtual_rows: true
        height: 320
        TableColumn { key: name label: "Name" }
        TableColumn { key: value label: "Value" }
    }
}
```

```cpp
const auto properties = app.state("properties", ui::share_rows(std::vector<ui::TableRow>{
    {.key = "size", .cells = {"size", "2"}}, {.key = "purpose", .cells = {"purpose", "render"}}}));
```

Such rows have their own keys, so the Table takes no `row_key`, and their cells are in the order of the TableColumns, whose `key`s only form IDs. Everything else is the same with both kinds of rows.

`selected: bind(joint)` makes the rows [selectable](#select-a-row), so a view needs no Button per record to pick one:

```text
Table {
    id: joints
    label: "Joints"
    rows: joints
    row_key: path
    selected: bind(joint)
    TableColumn { key: path label: "Joint" }
    TableColumn { key: depth label: "Depth" width: 60 }
}
```

A named style restyles the [parts](#restyle-its-parts) with `part` blocks, so a dark panel writes its header in the view:

```text
style Dark {
    part header { background: #202020  color: #E0E0E0 }
    part cell { color: #E0E0E0 }
}
```
