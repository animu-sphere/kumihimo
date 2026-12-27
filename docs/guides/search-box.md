# SearchBox and filtering

`authoring::SearchBox` presents a host-owned single-line query with a placeholder and a clear part. `search_matches` and `filter_items` turn the query into a filtered ListView or TreeView. The [Inspector](inspector-hierarchy.md#search-the-hierarchy) filters its Hierarchy with them.

## Compose a search box

```cpp
namespace ui = kumihimo::authoring;
auto search = ui::SearchBox("Search hierarchy", state.search, "hierarchy.search",
                            {.node = {.id = "search"}, .placeholder = "Filter items"});
auto rows = ui::filter_items(all_rows, state.search.text);
```

The label is a `Value<std::string>` and the query a `Value<TextEditState>` created with `TextLines::single`. `SearchBoxProps` holds the node props, a `Value<bool>` disabled flag and the `placeholder` text. Register the action in the validation context and command registry.

The search box requires a stable nonempty ID; lowering without one fails with `search_input_id`. A multiple-line state fails at the value Text with `edit_lines`, and other malformed observations fail there with the [logical editor's](../architecture/input.md#implemented-logical-string-editing) diagnostics. Reserve the generated IDs:

- `<id>`: a Row (default gap 4, centered) holding the parts below. It carries the text field [look](../architecture/styling.md#implemented-widget-looks), whose border turns `border_strong` on hover and `focus` when focused.
- `<id>-label`: the label Text. It is `display: none`; it names the box without taking space.
- `<id>-field`: a Row that grows and clips. It holds the `<id>-value` Text with the presented query and, with a nonempty `placeholder`, the `<id>-placeholder` Text in `text_muted`.
- `<id>-clear`: a 20-unit-wide part holding a `×` Text.

While the presented query is empty, `<id>-placeholder` is shown and `<id>-clear` is `display: none`. Otherwise the placeholder is hidden and the clear part shown. An open [composition](../architecture/input.md#implemented-ime-composition-state) counts as presented text, so a preedit hides the placeholder. Both follow reactive queries as other generated parts do. Style the parts by ID, or by the [part](../architecture/styling.md#implemented-widget-parts) classes `field`, `value`, `placeholder` and `clear`; the clear part has no decoration of its own.

### In a `.kumihimo` view

```kumihimo
SearchBox { id: search  label: "Search prims"  value: bind(query)  placeholder: "Filter" }
```

`query` is a text edit state the host names, for example with `binding query: text_edit`. The host filters the rows it gives the view, as [below](#filter-items).

## Semantics and document vocabulary

The box projects the additive `search_input` role. It is named by its label through `labelled_by` and carries `value`, the presented query including any preedit. While enabled it exposes focus and one ordinary `activate` action. The label, value, placeholder and clear parts are presentational; the clear part has no action. A disabled box stays exposed with its value but without actions or focus.

In UI JSON v1 the box uses `edit_role: search_input` with `edit_value`, under the same rules as the [TextInput roles](text-number-input.md#semantics-and-document-vocabulary). The role is serialized like every [semantic role](../architecture/semantics.md#implemented-prototype-projection). Older readers reject it.

## Wire input

The [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) does all of this. A host that dispatches input itself follows these rules:

- Keep the ordinary `PointerDispatcher` and `FocusDispatcher`; the box is one Tab stop.
- While it is focused, map committed text and editing keys to revision-addressed `TextEditRequest`s before navigation and run them through the box's command, as for a [TextInput](text-number-input.md#wire-input). Copy, paste and IME composition work the same way.
- Map Escape to clearing a nonempty query, and a primary press on `<id>-clear` to focusing the box and clearing the query. `text_pointer_target` and `TextPointerDispatcher` place the caret for presses on the field but not on `<id>-label` or `<id>-clear`.
- Apply the committed `TextEditState::text`, not the preedit, unless the host wants to filter while composing.

Clearing replaces the query with empty text and a new revision. The Inspector does it with a node-free command, so an agent can clear the search without typing.

## Filter items

`search_matches(query, text)` reports whether `text` contains `query`. ASCII letters compare case-insensitively; every other byte compares exactly, so non-ASCII text matches only its own spelling. Leading and trailing ASCII whitespace in the query is ignored, and an empty query matches every text.

`filter_items` applies it to the labels of ListView or TreeView items and returns the remaining items with their keys, actions and disabled state unchanged:

- A list keeps every item whose label matches, in order.
- A tree keeps an item when its label or a descendant's label matches, and keeps only the children that remain. A branch with remaining children is expanded, so every match is visible. An item without remaining children becomes a leaf: its `expanded` flag and `toggle_action` are cleared, as a TreeView requires of leaves.
- An item with [`unloaded_children`](tree-list.md#load-children-on-demand) is kept unchanged when its own label matches, and dropped otherwise: what it does not hold cannot match.
- An empty query returns the items unchanged, collapsed branches included.

The result may be empty; an empty ListView or TreeView is valid. A controlled selection must name existing items, so pass only the selected keys that remain. Selected items that were filtered out can stay selected in host state. `select_items` and `select_all` keep keys outside the order they are given, so `selectable_keys` of the filtered items gives the ranges and Control+A of the visible rows.

The helpers do no Unicode case folding, normalization, diacritic matching, tokenizing, fuzzy matching or ranking, and report no match ranges for highlighting.

## Build and check

```powershell
cmake --build build --config Debug --target kumihimo_search_box_tests kumihimo_inspector_hierarchy
ctest --test-dir build -C Debug -R '^(search_box|inspector_hierarchy\..+)$' --output-on-failure --no-tests=error
```

The [owner fixture](../../tests/input/search_box_tests.cpp) covers generated IDs and sources, placeholder and clear-part presence for empty, nonempty, reactive and composing queries, field geometry, semantics, the Tab stop, pointer targets, disabled boxes, UI/Semantic JSON, inspection/invariant targets, Replay v1/v2, matching, list and tree filtering, lowering of filtered trees and lowering/document/snapshot rejection.
