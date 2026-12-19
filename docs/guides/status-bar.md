# StatusBar

`authoring::StatusBar` shows an application's state along the bottom of its window: what is selected, how far background work has come, how many edits are done or how many items a search matches, such as `3 items selected` at the left and `17 items` at the right. It takes no focus and runs no commands, so people glance at it while they work. The [Inspector](inspector-hierarchy.md#status-bar) shows its selection, a running item check, its edit history and its item count this way.

## Compose a bar

```cpp
namespace ui = kumihimo::authoring;
std::vector<ui::StatusItem> items{
    {.key = "selection", .text = "3 items selected"},
    {.key = "check", .text = "Checking items: 8 of 17"},
    {.key = "history", .text = "2 edits, 1 undone", .placement = ui::StatusPlacement::trailing},
    {.key = "items", .text = "17 items", .placement = ui::StatusPlacement::trailing}};
std::vector<ui::Element> content{
    MenuBar(),
    ui::Column({Toolbar(), Workspace()}, {.id = "workspace", .style = {.min_height = 0.f, .grow = 1.f, .shrink = 1.f}}),
    ui::StatusBar("Status", std::move(items), {.node = {.id = "status"}, .item = {.classes = {"muted"}}})};
if (!toasts.empty()) content.push_back(ui::ToastStack(std::move(toasts), {.node = {.id = "notices"}}));
for (auto& popup : popups) content.push_back(std::move(popup));
auto form = ui::Column(std::move(content), {.id = "application", .style = {.height = window_height}});
```

Make the bar the last ordinary child of a root Column with the window's height, and let the content above it grow and shrink, so the bar keeps the window's bottom edge at every size. Put [toasts](toast.md), popups and a Modal after it; raise the toast stack's `bottom` by the bar's height so the toasts sit above it.

Each `StatusItem` has:

- `key`: unique and nonempty within the bar, and not `title`, `leading` or `trailing`, which the bar's own parts use; it forms the item's ID.
- `text`: nonempty text that says what it reports, such as `17 items` or `No edits`, not a bare `17`. Agents read the text as the item's name.
- `placement`: `leading`, the default, or `trailing`. Leading items follow one another from the left edge; trailing items end at the right edge. Put what changes most, such as the selection or a running operation, at the leading end, and counts at the trailing end.

`StatusBarProps` holds the node props and `item`, the classes, styles and source of every item Text. The bar's [widget look](../architecture/styling.md#implemented-widget-looks) is 24 units tall with a top border, 8 units of padding at each side and 12-unit secondary text in the `caption` font role, and reads its fill, border and text colors from the theme's tokens, so `dark_theme()` darkens it without moving anything. Theme and sheet rules replace the look; node styles replace either.

The bar fails with `status_bar_id` without a stable nonempty ID, `status_bar_label` for an empty label, `status_item_keys` for an empty, repeated or reserved key, `status_item_text` for empty text, `status_item_placement` for an unknown placement, `status_item_id` when `item` has an ID, and `status_bar_limit` past the document's node limit. Reserve the generated IDs:

- `<id>`: the bar, a Row projected as a `status_bar` named by its title.
- `<id>-title`: the display-none Text holding the label.
- `<id>-leading`: the `leading` part, a Row of the leading items, 16 units apart. It takes the width the trailing items leave and clips its end.
- `<id>-trailing`: the `trailing` part, a Row of the trailing items, 16 units apart, at the right edge.
- `<id>-<key>`: an `item` part, an item's Text. Items never wrap or shrink.

## Restyle its parts

The bar names its generated groups and items as [parts](../architecture/styling.md#implemented-widget-parts), which take the class `<class>::<part>` for each of the bar's classes:

- `leading` and `trailing`: the item groups, whose 16-unit gap, the `gap_large` token, is a widget default.
- `item`: each item's Text, after the classes `item` gives it.

A sheet rule on `AppStatus::item` colors every item of a bar with the class `AppStatus`, and `AppStatus::trailing` with a smaller `gap` packs the counts closer. The clipping of the leading group and the full width of the trailing one stay the bar's own.

## Own the state in the host

Kumihimo keeps no status of its own: the host derives each item from its state and composes the bar again whenever that state changes, as it does for every other part of the view. A few rules keep the bar useful:

- **Report state, not events.** A status item says how things are now, such as `2 edits`. Report what just happened, such as `Reset Cube's properties.`, with a [toast](toast.md).
- **Keep items short and stable.** Use the same key for the same kind of state, so a [semantic diff](inspector-hierarchy.md#semantic-diff) reports a change in its text as a name change of one ID. Leave an item out while it has nothing to report, such as a check that is not running, instead of showing empty text.
- **Show what panels might hide.** Background work shown inside a panel can be hidden when that panel is behind another docked tab; the bar keeps it in view.
- **Keep controls elsewhere.** The bar has no focus or actions. Put the commands that change the state it reports in menus, toolbars or the command palette.

## Semantics and document vocabulary

The bar projects the additive `status_bar` role, named by its title, never focusable and without actions. Each item is an ordinary `text` entry under it, named by its text; the title, leading and trailing Rows have no entries. An agent finds the bar by its role and reads its items.

In UI JSON v1 the bar is a Box with `collection_role` `status_bar`. Like a toolbar or group, it cannot have an activate binding (`collection_action`); its children are ordinary content. The role is serialized like every [semantic role](../architecture/semantics.md#implemented-prototype-projection). Older readers reject it.

## Limits

Items are text only: there are no icons, progress parts, separators between items, buttons or tooltips. Text never wraps or ends in an ellipsis; in a narrow bar the leading Row clips its last items first, while the trailing items keep their width. There is one bar per window, along its bottom, and it is not announced to native accessibility: the role is exposed to Kumihimo's semantic tree, inspection and agents only.

## Check it

`kumihimo_status_bar_tests` checks the parts and their order, the token look in both palettes with sheet rules on the bar and its parts, the strip's height and placement below growing content, the leading and trailing ends, a narrow bar, author classes and styles, diagnostics, the role and text entries, Semantic JSON, an inspection target, a semantic diff of a changed item, UI JSON validation and encoding, and a CPU frame with hit testing. The Inspector's window-free smoke and its snapshot scenarios use it in an application.
