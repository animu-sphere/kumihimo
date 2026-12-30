# Toast

`authoring::ToastStack` shows short notifications in a corner of the window: the result of an operation, such as `Reset Cube's properties.` with an Undo button, or an error the person should notice, such as `Scale could not finish. Enter a number from 0 to 10.` Toasts do not take focus or block other input, so people keep working while they read them. The [Inspector](inspector-hierarchy.md#notices) shows Reset and Display color results and rejected edits this way.

## Compose a stack

```cpp
namespace ui = kumihimo::authoring;
std::vector<ui::Toast> toasts{
    {.key = "result", .message = "Reset Cube's properties.", .severity = ui::ToastSeverity::success,
     .action_label = "Undo", .action = "edit.undo", .dismiss_action = "notice.dismiss.result"},
    {.key = "feedback", .message = "Scale could not finish. Enter a number from 0 to 10.",
     .severity = ui::ToastSeverity::error, .dismiss_action = "notice.dismiss.feedback"}};
std::vector<ui::Element> content{Toolbar(), Workspace()};
if (!toasts.empty()) content.push_back(ui::ToastStack(std::move(toasts), {.node = {.id = "notices"}}));
for (auto& popup : popups) content.push_back(std::move(popup));
auto form = ui::Column(std::move(content), {.id = "application", .style = {.overflow = kumihimo::Overflow::clip}});
```

Put the stack directly under the root, after ordinary content. Popups, drag previews and dialogs are [Portal](portal.md) layers, so they cover the toasts, and the toasts cover the content below them. The stack is an absolute Column placed against the root's padding box, so it takes no space from the content.

Each `Toast` has:

- `key`: unique and nonempty within the stack; it forms the toast's IDs.
- `message`: nonempty text that names the toast. Say what happened, such as `Copied Cube's Display color to Light.`, not only that something did.
- `severity`: `info`, `success`, `warning` or `error`. It picks the color of the toast's mark and its role.
- `action_label` and `action`: an optional button, such as Undo, and the command it requests. Give both or neither.
- `dismiss_action`: the command the Dismiss button requests. Leave it empty to leave the button out.

`ToastStackProps` holds the node props, the toast `width` (default 320), the `inset` from the parent's right and bottom padding edges (default 16) and `button`, the classes, styles and source of every action and Dismiss button. Toasts appear in the order given, from top to bottom, 8 units apart: append new ones so the newest sits nearest the corner.

The stack fails with `toast_stack_id` without a stable nonempty ID, `toast_keys` for an empty or repeated key, `toast_message` for an empty message, `toast_action` for an action with only its text or only its command, `toast_severity` for an unknown severity, `toast_stack_geometry` for a width that is not positive and finite or an inset that is negative or not finite, `toast_button_id` when `button` has an ID, and `toast_limit` past the document's node limit. Reserve the generated IDs:

- `<id>`: the absolute Column holding the toasts.
- `<id>-<key>`: a toast, a Row on the surface color with a 1-unit border, 8-unit corners and a soft shadow that clips its mark.
- `<id>-<key>-mark`: a 4-unit strip along the toast's leading edge, blue for info, green for success, amber for warnings and red for errors.
- `<id>-<key>-body`: a Row holding the message and the buttons, centered on the cross axis.
- `<id>-<key>-message`: the message Text. It wraps before it pushes the buttons out of the toast.
- `<id>-<key>-action`: the action Button, in the accent color.
- `<id>-<key>-dismiss`: the Dismiss Button, in the secondary text color. It shows a multiplication sign (U+00D7) and is named by `<id>-<key>-dismiss-label`, a hidden `Dismiss` Text.

## Place a notice yourself

`Notice` is one toast without the stack, for a screen whose notices belong elsewhere, such as the top corner of a game's HUD. Its container places it and gives it its width:

```cpp
auto news = ui::Column({ui::Notice("The north gate is open", {.node = {.id = "gate"}}),
                        ui::Notice("Cold drains your health",
                                   {.node = {.id = "cold"}, .severity = ui::ToastSeverity::warning})},
                       {.id = "news", .style = {.width = kumihimo::Dimension::points(240), .gap = 8.f}});
```

`NoticeProps` holds the node props, `severity`, `action_label` and `action`, `dismiss_action` and `button`, as a `Toast` and its stack do. The notice's ID takes the place of `<id>-<key>` in the generated IDs, and a missing one is `notice_id`. `action_arguments` and `dismiss_arguments`, which a `Toast` has too, are what the buttons request their commands with, so one Dismiss command can take the notice's key.

### Let presses through to a world

A notice over a game's board keeps the presses on it from the board. Set `pointer_through` on the notice, `.node = {.id = "gate", .pointer_through = true}` in C++ or `pointer_through: true` in a view, when it only tells something: the card, mark, body and message then leave [pointer hits](../architecture/input.md#sharing-input-with-a-world), while the action and Dismiss buttons keep theirs. Its role and name stay the same. On a `ToastStack` the property covers the stack's own box only; for toasts that let presses through, place notices in a Column.

### In a `.kumihimo` view

A view writes `Notice`, usually one for each record of a list the host owns:

```text
view Hud {
    input notices: list<record>
    command notice.dismiss(id: string)

    Column {
        id: notices
        width: 240
        gap: 8
        child_presence { enter: 200ms ease_out  exit: 200ms ease_out }
        for notice in notices {
            Notice {
                key: notice.id
                id: "notice-" + notice.id
                message: notice.message
                severity: notice.severity
                on dismiss: notice.dismiss(id: notice.id)
            }
        }
    }
}
```

A ToastStack's corner is the same Column with `position: absolute`, `right` and `bottom`. `action_label` and `on action` go together (`view_property`). An unknown severity is `view_value` and an empty message `toast_message`, where they are read; both reject the change. A style's `part` blocks restyle `mark`, `body`, `message`, `action` and `dismiss`.

## Restyle its parts

The toasts have [widget looks](../architecture/styling.md#implemented-widget-looks) that read the theme's tokens, so `dark_theme()` darkens them without moving anything. A card is `surface` with a `border` border, `surface_radius` corners and `text` text. The action and Dismiss buttons have no fill until the pointer is over them, `control_hover`, or presses them, `control_pressed`; focus draws a 2-unit `focus` outline around them, which takes no space, inside 2 by 8 units of padding, so no state moves a label. The action reads `accent` and Dismiss `text_secondary`. The stack and each body read `gap` between their items. The mark's severity color is a widget default too. Theme and sheet rules replace the looks, and the `button` props' styles replace either.

A Notice has the card's look and the parts inside it, under its own classes. The stack names its generated nodes as [parts](../architecture/styling.md#implemented-widget-parts), which take the class `<class>::<part>` for each of the stack's classes: `toast` (each card), and in it `mark`, `body`, `message`, `action` and `dismiss`, after the classes `button` gives the buttons. A sheet rule on `Notices::toast` gives the cards of a stack with the class `Notices` their own fill, and `Notices::action` their action's color. The stack's placement and width, the card's row and clipping, and the message's wrapping stay the stack's own.

## Own the list in the host

Kumihimo reads no clock and keeps no list of toasts: the host decides which toasts show, replaces them and removes them, and composes the stack again after each change. A few rules keep toasts useful:

- **Replace instead of piling up.** Give each kind of notice its own key, such as `result` and `feedback`, and replace the toast with that key when a new one comes.
- **Let results expire.** `toast_duration(severity)` returns `toast_seconds` (5) for info and success toasts, and nothing for warnings and errors, which stay until the host dismisses or replaces them. Start the time when the toast is first shown, for example on the next frame, and keep the frame timer running while a toast is waiting to expire. Start it again while focus is on one of the toast's buttons, so it never leaves under the keyboard.
- **Keep actions valid.** An Undo button undoes the last edit, so remove a result toast once a later edit replaces the one it reports.
- **Move focus when a toast leaves.** A toast's buttons are ordinary Tab stops after the content declared before the stack. When a button that had focus leaves with its toast, focus a sensible control, such as the item the operation changed.

## Semantics and document vocabulary

A toast projects the additive `status` role for info and success, a polite notice, or the `alert` role for warnings and errors, an assertive one. It is named by its message through `labelled_by`, is never focusable and has no actions of its own. Its message is presentational; its action and Dismiss buttons are ordinary buttons inside it, so an agent can find a notice by its role and name and press its buttons. The stack, mark and body have no entries.

In UI JSON v1 a toast is a Box with the string `live_region`, `status` or `alert`. A live region cannot combine with bindings, `focusable`, a collection, toggle or edit role, `edit_value`, an external texture, or the `modal`, `separator`, `scrollbar` and `progress_bar` markers; put its controls inside it. Both roles are serialized like every [semantic role](../architecture/semantics.md#implemented-prototype-projection). Older readers reject them. A semantic diff reports a toast that appears or leaves as an added or removed entry.

## Animate the notices

For [enter and exit fades](../architecture/styling.md#implemented-enter-and-exit-animation), compose the `ToastStack` even when the list is empty. Set `.child_presence = ChildPresence{{.18f, Easing::ease_out}, {.15f, Easing::ease_in}}` on its node style and present with a host-owned `PresenceTransitions`. Removing a toast immediately removes its buttons and semantic entry. Its last painted frame fades in place while any surviving toasts take their new positions.

## Limits

The host owns expiry, animation time, and the number of toasts. The stack has one placement, the bottom-right corner (place [notices](#place-a-notice-yourself) for another), and a fixed width: in a parent narrower than the width plus the inset, it overflows the parent's leading edge. Kumihimo exposes the roles to its semantic tree, inspection and agents. Swipe, pointer-hover pause, progress, icon and title parts, and native accessibility announcements remain open.

## Check it

`kumihimo_toast_tests` checks the durations, the parts, the token looks in both palettes with the buttons' states and sheet rules on the parts, their placement and order, wrapping in a narrow stack, author classes and inset, diagnostics, the roles, names and buttons, Semantic JSON, inspection targets, UI JSON validation and encoding, and a CPU frame with hit testing. The Inspector's window-free smoke, its injected native step and its `notices` snapshot scenario use it in an application.
