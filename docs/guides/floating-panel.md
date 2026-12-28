# Floating panel

A FloatingPanel floats over the content without blocking it: a pass log over a 3D viewport, a tool palette or a list of issues that stays open while the person works beside it. The person drags it by its header. For a question that must be answered first, use a [Dialog](modal-dialog.md); for content that closes when the person presses elsewhere, a [Popup](popup-tooltip.md); for panels that share the window without covering anything, [docking](docking.md).

[Layout](../architecture/layout.md#implemented-portals) owns where it goes, [input](../architecture/input.md#floating-panels) how it takes input and [the runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) its routing. The `panel` scenario of the [UI Kit](ui-kit.md) shows one.

## Compose it

```cpp
namespace ui = kumihimo::authoring;
auto log_open = app.state("log_open", true);
app.command(ui::Command("log.close", "Close the pass log").run([=](ui::Change& change) {
    change.set(log_open, false);
}));

root.push_back(ui::FloatingPanel("Pass log", std::move(rows),
                                 {.node = {.id = "pass-log",
                                           .style = {.width = kumihimo::Dimension::points(320),
                                                     .max_height = 240.f,
                                                     .top = 16.f,
                                                     .right = 16.f}},
                                  .open = log_open.read(),
                                  .close = "log.close"}));
```

Declare it anywhere below the root and give it a stable ID. The offsets `left`, `top`, `right` and `bottom` say where it opens first, against the window; without them it is at the top-left corner. The width is at most 360 unless the style says otherwise. The children are in a body that scrolls when they are taller than the panel, so give the panel a `height` or `max_height`.

The close button requests `close`, a command without arguments, which clears what `open` reads. An unregistered one rejects the presentation with `runtime_floating_panel`. Without `close` there is no button, and Escape does nothing to the panel.

In a [`.kumihimo` view](../architecture/ui-model.md#implemented-kumihimo-views):

```text
view Viewport {
    input log_open: bool
    command log.close

    Stack {
        id: viewport
        FloatingPanel {
            id: pass_log
            title: "Pass log"
            open: log_open
            on close: log.close
            width: 320
            max_height: 240
            top: 16
            right: 16
            Text { text: "Lighting: 2.6 ms" }
        }
    }
}
```

`id`, `title` and `open` are required. It cannot be the view's root.

## What the runtime does

- **Input beside it stays yours.** The panel takes only the input over it: the wheel, presses, drags and keys beside it reach the scene as [without the panel](../architecture/input.md#sharing-input-with-a-world).
- **Dragging.** A primary press on the header, beside the close button, moves the panel with the pointer and leaves focus where it is. The panel cannot leave the window. Escape or a cancelled pointer ends the drag where the panel is.
- **Focus.** Opening the panel leaves focus alone; a command that should move into it calls `Change::focus`. Tab reaches its controls after those before its declaration.
- **Closing.** Escape and `Cancel` request `close` while focus is inside, for the innermost panel first; with focus elsewhere they are yours. What was typed into a focused input that [applies when focus leaves](text-number-input.md#apply-when-focus-leaves) is taken back first. When a panel that holds focus closes, focus returns to the control that had it before it moved in, or to nothing if nothing had it, so that a viewport gets its keys back.
- **Order.** Panels are above the content, in tree order, and below open menus, popups, toasts in a Portal and Modals.

## Keep where it is

The runtime keeps where a person put a panel, by its ID, also while the panel is closed. A window made smaller moves the panel inside, and it returns when the window grows. To keep the place between runs, save it and place the panel again, before or after it opens:

```cpp
settings.log_position = app.panel_position("pass-log"); // nullopt until someone moves it

app.update([&](ui::Change& change) { change.place_panel("pass-log", settings.log_position); });
```

`place_panel` with `nullopt` returns the panel to its offsets, as for a "Reset layout" command.

## Restyle its parts

The parts are `header`, `title`, `close` and `body`, with the IDs `<id>-header`, `<id>-title`, `<id>-close` and `<id>-body`. [Styling](../architecture/styling.md#implemented-widget-looks) lists the look and its tokens.

```text
style Log {
    part header { background: #F4F4F8 }
    part body { padding: 8  gap: 4 }
}
```

## Limits

- A press on a panel does not raise it over another; the order in the tree decides.
- A person moves a panel by pointer only, and cannot resize it. A command can move it with `place_panel`.
- A host without the runtime facade gets the panel where its offsets put it, and moves it by setting the `floating_x` and `floating_y` properties of the document.

## Check it

```powershell
cmake --build build --config Debug --target kumihimo_floating_panel_tests --parallel 4
ctest --test-dir build -C Debug -R '^floating_panel$' --output-on-failure --no-tests=error
```
