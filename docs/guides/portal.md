# Portal

A Portal declares content where it belongs in the tree and presents it in the root's overlay layer, outside the clips, transforms and opacity around it. [Popup and Tooltip](popup-tooltip.md), [Modal and Dialog](modal-dialog.md), [menus](menu-context.md), combo box lists, color picker panels, [floating panels](floating-panel.md) and [drag previews](drag-preview.md) are Portals with their own placement, so each can be declared beside its trigger. [Layout](../architecture/layout.md#implemented-portals) owns the contract; [input](../architecture/input.md#implemented-popup-and-tooltip-interaction) and [semantics](../architecture/semantics.md#implemented-prototype-projection) own what follows the declaration.

## Declare a layer where it belongs

```cpp
namespace ui = kumihimo::authoring;
auto form = ui::Column({
    ui::ScrollView({
        ui::Button("Theme", "theme.open", {.node = {.id = "theme"}}),
        ui::Popup("theme", {
            ui::Button("Dark", "theme.dark", {.node = {.id = "dark"}}),
            ui::Button("Light", "theme.light", {.node = {.id = "light"}})
        }, {.node = {.id = "theme-popup"}, .open = popup_open}),
        ui::Portal({ui::Text("Saved")},
            {.id = "saved", .style = {.right = 16.f, .bottom = 16.f}})
    }, {.style = {.height = kumihimo::Dimension::points(72)}})
});
```

The Popup sits beside its trigger inside the scroll view, yet opens past the scroll view's edge. `Portal(children, props)` is a Column placed against the window's content area as an absolute child would be against its parent: `left`, `top`, `right` and `bottom` offsets, sizes and limits apply, and without offsets it starts at the top-left corner. It takes no space where it is declared. Hide it with an ordinary `display: none` style; it has no open state of its own.

A Portal is presented above all ordinary content, ignoring `z_index`. Layers stack in tree preorder, except that floating panels are below the others and that a Modal and the layers declared inside it are presented above every layer outside it, wherever it is declared. Several Modals [stack](modal-dialog.md#stack-a-confirmation) in tree preorder.

## What follows the declaration

- Inherited styles, such as text color, come from the parent where the Portal is declared.
- A Portal inside disabled content is disabled, and a Portal inside the Modal stays in the Modal's scope: it receives input while the Modal is open, above it.
- Tab and Shift-Tab reach its controls right after the controls before its declaration.
- A press inside a layer declared inside a Popup counts as inside the Popup, so it does not dismiss it.
- Semantic entries sit at the declaration: the Portal's controls belong to the dialog, list or group around it.

Geometry follows the presentation: clips, transforms, opacity, hit order and scrolling. Activation bubbling and collection, toolbar and drag owner lookups go from the layer to the root rather than to its declaration, so put `activate` bindings on controls inside it.

## Check it

```powershell
cmake --build build --config Debug --target kumihimo_portal_tests --parallel 4
ctest --test-dir build -C Debug -R '^portal$' --output-on-failure --no-tests=error
```

The [owner fixture](../../tests/input/portal_tests.cpp) checks a popup declared in a clipped scroll area, a Portal inside clipped, transformed and translucent content, inherited style and disabled state, a Modal declared before other layers with a Portal inside it, nested layers, inspection and document validation. Anchoring a popup to content inside another layer, other than a submenu item, is not supported.
