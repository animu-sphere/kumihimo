# Align Inspector properties with Grid

`authoring::Grid` places ordinary children in explicit row-major cells within its content box. It shares a content-sized label column across Inspector rows: independent Rows cannot derive that common width from unequal labels without application-side measurement or duplicated widths. The [layout contract](../architecture/layout.md#implemented-grid-placement) owns sizing and placement; [form authoring](../architecture/ui-model.md#implemented-c-form-authoring) owns lowering and lifetime.

## Compose shared columns

```cpp
namespace ui = kumihimo::authoring;
using namespace kumihimo;

auto inspector = ui::Grid({
    ui::Text("Display name"),
    ui::TextInput("Name", name_value, "inspector.name", {.node = {.id = "name"}}),
    ui::Text("Kind"),
    ui::TextInput("Group", category_value, "inspector.category", {.node = {.id = "category"}})},
    {.id = "inspector", .style = {.padding = Edges{8, 8, 8, 8},
        .grid_columns = std::vector<GridTrack>{GridTrack{.maximum = 80}, GridTrack::fraction(1, 32)},
        .grid_rows = std::vector<GridTrack>{GridTrack{}, GridTrack{}},
        .column_gap = 8.f, .row_gap = 8.f}});
```

`name_value` and `category_value` are host/session-owned `TextEditState` observations. Register the two ordinary action names and route committed text through their commands, as in the [Grid Inspector fixture](../../tests/render/latest_ui/grid_inspector.cpp). Grid adds no editing policy or application state.

The first column uses the widest label, capped at 80 logical units; the second receives remaining width with a 32-unit minimum. Shortening the longest label resizes the shared column for every row rather than requiring copied Row widths. For a fixed label column instead, use `GridTrack::points(80)`. Each automatic row uses the tallest child after measuring at the assigned column width, so labels and input content wrap without moving the next row over them. At widths below the content/fixed columns plus flexible minima, gaps and padding, the layout overflows rather than silently shrinking; choose ordinary `overflow: clip` or `scroll` to define the application's policy.

For content-sized tracks use `GridTrack{}`. For weighted flexible space use `GridTrack::fraction(weight, minimum, maximum)`; flexible tracks share positive remaining space above their minima, redistributing after a maximum is reached. This is a bounded Grid contract, not CSS Grid conformance.

Each child can set `grid_horizontal` and `grid_vertical` to `start`, `center`, `end` or `stretch` (default). Fixed child dimensions remain fixed; automatic stretch respects margins, min/max limits and border/padding floors. The parent Grid's Flex direction/alignment/gap controls do not place cells; use `column_gap` and `row_gap`.

Declare both axes, at most 256 tracks each, or only the columns with `grid_auto_rows`, described below. Children occupy cells in declared order, skipping `display: none` and [absolute](../architecture/layout.md#implemented-absolute-positioning) children; hidden children retain their cells. Without implicit rows, extra children fail with `grid_capacity` instead of creating tracks. Columns come from `grid_columns` unless you declare [implicit columns](#add-columns-past-the-declared-ones). There is no subgrid or cell clipping; ordinary ancestor clipping, scroll offsets, paint/hit order and focus traversal apply.

## Add rows as children need them

Declare `grid_auto_rows` with the track each added row uses, and leave out `grid_rows` or declare only the first rows. A list of any length then gets one row per two children:

```cpp
ui::Grid(cards, {.style = {.grid_columns = std::vector<GridTrack>{GridTrack::fraction(), GridTrack::fraction()},
                           .grid_auto_rows = std::optional<GridTrack>{GridTrack{}},
                           .column_gap = 8.f, .row_gap = 8.f}});
```

Rows stop at 256 in all. [PropertyGrid](#compose-property-rows) lays out its records this way.

## Fit columns to the width

Declare `grid_fill_columns` instead of `grid_columns` to repeat one column as often as the Grid's width allows. An asset grid of cards at least 112 units wide reflows from five columns to two as its docked panel narrows:

```cpp
ui::Grid(cards, {.style = {.grid_auto_rows = std::optional<GridTrack>{GridTrack{}},
                           .grid_fill_columns = std::optional<GridTrack>{GridTrack::fraction(1, 112)},
                           .column_gap = 4.f, .row_gap = 4.f}});
```

A fractional repeat shares the width above its minimum; a points repeat keeps its size. Fill columns need `grid_auto_rows`, their children are placed automatically, and a longer column span covers every column. The [layout contract](../architecture/layout.md#implemented-fill-columns) owns the count.

## Add columns past the declared ones

Declare `grid_auto_columns` to let a child's `grid_column` or column span reach past `grid_columns`, which may then be empty. A unit label placed in a third column adds that column:

```cpp
ui::Text("px", {.id = "width-unit"}).grid_cell(2, 0)
// on the Grid: .grid_auto_columns = std::optional<GridTrack>{GridTrack{}}
```

The column count covers every named column plus its span and the widest span, up to 256; automatic children then flow across all of them. A Grid declares `grid_auto_columns` or `grid_fill_columns`, not both.

## Backfill holes

A span that does not fit the rest of a row moves to the next one and leaves a hole. Set `grid_auto_flow` to `GridAutoFlow::dense` to let later children fill it: every search then starts from the first row, so each child takes the earliest free area that fits it. Children may then appear out of declared order; focus and semantics keep declared order. The [layout contract](../architecture/layout.md#implemented-implicit-columns-and-dense-placement) owns both rules.

## Place a child in a named cell

`grid_cell(column, row)` puts a child at that column and row, counted from 0, and its spans extend it. Children with only `grid_column` or `grid_row` follow the [placement order](../architecture/layout.md#implemented-explicit-cells-and-implicit-rows) the layout contract defines, and automatic children flow around every placed area:

```cpp
ui::Text("Preview", {.id = "preview"}).grid_cell(1, 0)
```

Two named areas that share a cell fail with `grid_overlap`, and an area past the columns without `grid_auto_columns`, or past the rows without `grid_auto_rows`, with `grid_cell`.

## Span rows and columns

Set `grid_column_span` or `grid_row_span` on a child to occupy consecutive tracks. A full-width note below a property row spans both columns:

```cpp
ui::Text("Enter applies, Esc reverts, Up/Down or drag step.",
         {.id = "scale-hint", .classes = {"muted"}, .style = {.grid_column_span = std::uint16_t{2}}})
```

Declare a row for it like any other child. Children still fill cells row-major in declared order; a span that does not fit the rest of the current row moves to the next one, leaving earlier holes empty unless the Grid is [dense](#backfill-holes). A spanning child aligns within its spanned tracks plus the gaps between them, and spanning text wraps at that width. Its size grows only content-sized tracks it crosses, in equal shares; across a fractional column it relies on that column's share of the width. A span longer than the declared axis, without implicit tracks on that axis, reports `grid_span` at the child; one that finds no free area reports `grid_capacity`.

## Compose property rows

For a caption/control property list, `ui::PropertyGrid` builds this Grid from `InspectorRow` records and generates both columns, one implicit row per record and the caption Labels:

```cpp
auto properties = ui::PropertyGrid({
    {"Display name", "name", ui::TextInput("Name", name_value, "inspector.name", {.node = {.id = "name"}})},
    {"Kind", "category", ui::TextInput("Group", category_value, "inspector.category", {.node = {.id = "category"}})},
    ui::InspectorRow(ui::Text("Enter applies, Esc reverts.", {.id = "hint", .classes = {"muted"}}))},
    {.node = {.id = "inspector"}, .caption_column = GridTrack{.maximum = 80}, .control_column = GridTrack::fraction(1, 32),
     .caption_classes = {"muted"}});
```

Each captioned row generates a Label `<target>-caption` that focuses its control on a press; set the caption props' `id` when the target varies, as for a radio group's checked option. Pass an element as the caption, such as a Row holding a status mark and a Label, to compose it unchanged. A row built from one element spans both columns. Gaps default to 8 units. The [authoring contract](../architecture/ui-model.md#implemented-c-form-authoring) owns the generated parts; the [Inspector](inspector-hierarchy.md#property-captions) uses it for both property sections.

## Write a Grid in a view

A [`.kumihimo` view](../architecture/ui-model.md#implemented-kumihimo-views) writes the same Grid with its tracks as a list, and its children's cells as properties:

```text
Grid {
    id: stats
    grid_columns: auto 1fr
    grid_auto_rows: auto
    column_gap: 12
    for stat in stats {
        Text { key: stat.label text: stat.label }
        Text { key: stat.label + "-value" text: stat.value }
    }
    Text { text: "Session 3" grid_column_span: 2 grid_horizontal: center }
}
```

`auto` is content-sized, a plain number is points and `1fr` is a share of the free space. `clamp(<minimum>, <track>, <maximum>)` keeps one of them between a track's `minimum` and `maximum`, as `GridTrack::fraction(1, 160, 320)` does for `clamp(160, 1fr, 320)`; a maximum of `none` leaves it unbounded. A Grid is a Box with `display: grid`: a Box, or a style, that sets `display: grid` takes the same properties, which are named as the C++ declarations are. `grid_rows`, `grid_auto_columns`, `grid_fill_columns`, `grid_auto_flow: dense` and `row_gap` set the other Grid declarations, and `grid_column`, `grid_row`, `grid_row_span` and `grid_vertical` set the other placement declarations.

## Application operation

The [Grid Inspector fixture](../../tests/render/latest_ui/grid_inspector.cpp) of the [latest-UI GPU regression](development.md#latest-ui-gpu-regression) runs this operation, and the regression compares its frames with the CPU reference. It verifies:

1. Two properties share label and editable-value columns at a 320-unit viewport width.
2. Keyboard focus and normalized committed text edit the display name without changing Category.
3. Resizing to 168 units preserves edits/focus, increases wrapped row height and keeps input content within its field bounds.
4. Pointer activation survives three fresh immutable presentations while held, emits one current-snapshot command, and directional gamepad navigation reaches the same ordinary command owners.
5. An injected measurement rejection retains accepted fields and presentation with diagnostics; a fresh edit succeeds without the rejected text.
6. Growing back to 320 units keeps Category focus and both accepted edits.

The host opts into `PointerSnapshotPolicy::compatible_author_ids` and refreshes pointer/focus dispatchers after every accepted presentation; stable field IDs and unchanged activation bindings preserve an ordinary click while updates continue. The [pointer contract](../architecture/input.md#implemented-pointer-dispatch) owns eligibility, cancellation and lifetime rules.

The host stages session observations, style resolution and layout before accepting an edit; a returned layout failure restores the observation and retains its prior view. Allocation failures propagate; this is not generalized exception rollback. The fixture uses placeholder text metrics and no native window, physical device, real font, IME or persistence. It does not implement caret drawing or hit-to-caret placement. Selective CPU/clip/hit and Replay coverage belongs to the [owner checks](../../tests/layout/grid_tests.cpp) and [codec checks](../../tests/replay/replay_serialization_tests.cpp); tested configurations are recorded in [support](https://github.com/animu-sphere/kumihimo/blob/cf86d0992d0f81f606b557e46ad0ddcba758eaf7/docs/reference/support-matrix.md#grid-evidence--2026-11-04).
