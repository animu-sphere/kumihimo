# Show where a drag can drop

Use `drop_targets` and `DragDropDispatchResult::targets` from [drag_drop.hpp](../../include/kumihimo/input/drag_drop.hpp) with the `drop_target` and `drop_over` style states from [style_sheet.hpp](../../include/kumihimo/style/style_sheet.hpp), with the build prerequisites from [Getting Started](getting-started.md). The [Hierarchy / Inspector application](inspector-hierarchy.md#copy-a-display-color-by-dragging) uses them while a Display color is dragged: every Hierarchy row the color could be dropped on shows a light blue border, and the row under the pointer adds a dashed ring.

Drop target feedback shows, as soon as a drag starts, every place that would accept it, so people can see where to go before they get there. The place under the pointer, where a release would drop, gets a stronger mark of its own.

## List the targets

While a [typed drag](../architecture/input.md#implemented-typed-drag-and-drop) is in progress, every result of `DragDropDispatcher::dispatch` and `refresh` carries `targets`: one `DragOver` per target that a drop could reach, in tree order, with the operation a drop there would perform. `target` is still the one under the pointer. Both are empty before the drag starts and in the result that drops or cancels it.

A target is listed when it is in the scope you pass, its node is displayed, enabled and inside an open Modal's scope, part of it is visible and takes pointer input, and it accepts the source's type with an operation the current modifiers select. Pressing or releasing Control or Shift changes the list on the next move, so a drop that the modifiers turn into an operation nobody offers shows no droppable region at all. Scrolling a target out of view removes it after the next `refresh`.

The list does not check what covers a target at a particular point; `target` and `drop` stay decisive for where a release lands. `drop_targets(input, scope, source, modifiers)` returns the same list without a dispatcher, for example to show the regions before your own drag starts.

List only the targets a drop would change. The Inspector leaves out the shown item's own row and rows that already have the dragged color, so its list is exactly the rows to highlight:

```cpp
DragDropScope scope;
scope.sources.push_back({"display-color", "application/x-hsv-color", {.copy = true}});
for (const auto& item : items)
    if (item.id != shown.id && item.color != shown.color)
        scope.targets.push_back({"hierarchy-item-" + item.id, {"application/x-hsv-color"}, {.copy = true}});
```

## Style them

Pass the targets to style resolution through `InteractionState`, next to hover and focus:

```cpp
InteractionState state;
for (const auto& over : result.targets)
    if (const auto node = tree.find(over.target)) state.drop_targets.push_back(*node);
if (result.target) state.drop_over = tree.find(result.target->target);
```

Then write rules for the two states:

```cpp
sheet.rules.push_back({StyleSelector::of_id("hierarchy-item-light", {.drop_target = true}),
                       {.border_color = Color{.45f, .62f, .95f, 1}}});
sheet.rules.push_back({StyleSelector::of_id("hierarchy-item-light", {.drop_over = true}),
                       {.outline = Outline{2.f, 0.f, {.2f, .4f, .85f, 1}, 4.f, 3.f}}});
```

- `drop_target` matches every node in `drop_targets`, and the `drop_over` node too.
- `drop_over` matches the `drop_over` node only.
- Both match the node itself, not its ancestors or descendants, like `focus`. A node disabled by itself or an ancestor matches neither.
- State rules apply in source order after base rules, so put the `drop_over` rule after the `drop_target` rule and after any hover rule it should replace.

Change paint-only fields such as `border_color`, `outline`, `background` or `box_shadow`, so the regions appear without moving anything. Styles that change size, such as a thicker border, change the layout under the pointer while it moves.

## What it does not do

- **It is not in the semantic tree.** Semantic snapshots, semantic diffs and capability manifests do not say which nodes accept a drag.
- **It does not cover the other drags.** [Reordering a ListView or TreeView](tree-list.md#drag-items-to-reorder) and [docking panels](docking.md#route-input) have their own insertion marks and drop indicators and do not report `targets`.
- **It shows no cursor.** There is no drop or no-drop cursor from the operating system.

## Limits

No animation when regions appear beyond ordinary [style transitions](../architecture/styling.md), no feedback for keyboard, semantic or agent drags and no external OS drags. [Owner tests](../../tests/input/drag_drop_tests.cpp) cover the listed targets, their order, operations, modifiers, clipping, scope changes, cancellation and rejection; [style sheet tests](../../tests/style/style_sheet_tests.cpp) cover state matching, disabled suppression and stale handles.
