# Show what is being dragged

Use `ui::DragPreview` from [authoring.hpp](../../include/kumihimo/ui/authoring.hpp) with the build prerequisites from [Getting Started](getting-started.md). The [Hierarchy / Inspector application](inspector-hierarchy.md) shows one for each of its drags: a dragged Hierarchy row's name, a dragged panel tab's title and a swatch of a dragged Display color.

A drag preview is a small piece of content that follows the pointer while something is dragged, so people can see what they are carrying. It sits beside the pointer, not under it, so it does not hide the row, tab or insertion mark the pointer is over. Near the window's right or bottom edge it moves to the pointer's other side.

## Compose

Declare the preview anywhere below the root, only while a drag is in progress; it is a [Portal](portal.md) layer, presented above the content in tree preorder among the popups and below a Modal:

```cpp
namespace ui = kumihimo::authoring;
std::vector<ui::Element> content{Toolbar(), Panels()};
if (dragged)
    content.push_back(ui::DragPreview(dragged->pointer, {ui::Text(dragged->name)},
                                      {.node = {.id = "drag-preview",
                                                .style = {.padding = kumihimo::Edges{4, 10, 4, 10},
                                                          .background = kumihimo::Color{1, 1, 1, .94f}}}}));
auto form = ui::Column(std::move(content), {.id = "application"});
```

`DragPreview(pointer, children, props)` is a Column. `pointer` is the root-logical pointer position; `props.node` gives its ID, size and styles like any other element, and `props.offset` (default 14) is the distance from the pointer. Its children can be Text, Boxes, separators or an [external texture](external-texture.md), but no controls: lowering and document validation reject bindings, focusable nodes, labels and control or collection roles inside it with `drag_preview_content`.

## Placement

- The preview's border box starts `offset` logical units right of and below the pointer.
- If it would pass the right edge of the boundary, the root's content box within the window, and there is more room left of the pointer, it ends `offset` units left of the pointer instead. The bottom edge works the same way, independently.
- It is then moved inside that boundary. A preview wider or taller than the boundary shrinks to it, like a popup.
- It does not take part in the layout of other content and is never clipped by the panel the drag started in.

The preview paints above all ordinary content, including raised rows, and above open popups declared before it.

## What the preview does not do

- **It takes no pointer input.** Hit tests pass through it, even when it is authored with `pointer_events: true`, so the drop target under it receives the pointer.
- **It is not in the semantic tree.** Neither it nor its text appears in semantic snapshots, semantic diffs or capability manifests, and its text does not name other entries. Describe the drag through your own state and commands instead.
- **It does not drag anything.** It only presents a drag the host already tracks.

## Track the pointer

Each drag dispatcher reports the pointer for the preview while a drag is in progress: `CollectionDragDispatchResult::position` for [reordering a ListView or TreeView](tree-list.md#drag-items-to-reorder), `DockDragDispatchResult::position` for [panel tabs](docking.md#route-input) and `DragDropDispatchResult::position` for [typed drag and drop](../architecture/input.md#implemented-typed-drag-and-drop). The position is empty before the drag starts and in the result that drops or cancels it, and `refresh` reports the last position after a replacement:

```cpp
auto result = take(rows.dispatch(hit, event));
dragged_pointer = result.ended ? std::nullopt : result.position;
if (dragged_pointer != shown_pointer) recompose();
```

Recompose whenever the position changes, and remove the preview when the drag ends. A drop, Escape, `PointerCancel` and a release outside every target all end it.

## In a `.kumihimo` view

A view writes a `DragPreview` once, and it shows itself while something is dragged:

```kumihimo
view Pack {
    input drag: data
    input lifted: string

    Column {
        id: pack
        DragPreview { id: "drag-preview"  drag: drag  Text { text: lifted } }
    }
}
```

`drag` names the state the [runtime facade](../architecture/input.md#implemented-typed-drag-and-drop) stages a drag on: a `std::optional` of `TypedDrag`, `CollectionDrag` or `DockDrag`. The preview follows its position, and is composed neither before the drag nor after a drop or cancellation, so the host keeps no position of its own. A host that tracks the pointer itself gives a `std::optional<Point>` instead. `offset` is the C++ `DragPreviewProps::offset`. A DragPreview cannot be the view's root.

The [game UI](../integrations/game-ui.md#pack)'s pack shows the name of the item it carries this way.

## In UI JSON

The preview is a Box with `drag_preview_x` and `drag_preview_y`, the paired pointer coordinates, and an optional `drag_preview_offset`. See the [property table](../architecture/ui-model.md#implemented-foundation-contract).

## Limits

There is no drag image from the operating system, no custom cursor, no hotspot that keeps the preview under the grab point, no animation when the preview appears or settles, and no preview for keyboard or agent drags. [Owner tests](../../tests/input/drag_preview_tests.cpp) cover placement, flipping, clamping, pointer transparency, semantic exclusion, paint order, serialization and validation; the [view tests](../../tests/ui/view_source_tests.cpp) cover the `.kumihimo` form.
