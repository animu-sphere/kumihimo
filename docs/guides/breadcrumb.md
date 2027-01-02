# Breadcrumb

`authoring::Breadcrumb` shows the path from a root to the current location, such as `Scene › Cube`, and lets people go back up it: every step before the current one is a button that goes to that step. Use it where content is nested, such as a scene hierarchy, a folder tree or settings pages, so people see where they are and reach an ancestor in one press. The [Inspector](inspector-hierarchy.md#item-path) shows the shown item's path at the top of its property card.

## Compose a path

```cpp
namespace ui = kumihimo::authoring;
std::vector<ui::BreadcrumbItem> steps{
    {.key = "scene", .text = "Scene", .action = "select.scene"},
    {.key = "lights", .text = "Lights", .action = "select.lights"},
    {.key = "key", .text = "Key light"}};
auto path = ui::Breadcrumb("Item path", std::move(steps), {.node = {.id = "path"}, .item = {.classes = {"crumb"}}});
```

List the steps from the root to the current location. Each `BreadcrumbItem` has:

- `key`: unique and nonempty within the path, and not `title`, `overflow` or `overflow-label`, which the path's own parts use; it forms the step's ID. Use the stable ID of what the step stands for, such as an item ID, so a step keeps its ID as the path changes around it.
- `text`: the step's nonempty name, which people read and agents use as the step's name. Keep it short; the path never wraps.
- `action`: the command that goes to this step. Every step but the last needs one. The last step is the current location and has none.

`BreadcrumbProps` holds:

- `node`: the path's props, with its required stable ID.
- `item`: the classes, styles and source of every step, the current one included.
- `separator`: the text between steps. Empty uses `›` (U+203A); use `/` for file paths.
- `max_items` and `overflow_action`: see [Long paths](#long-paths).

The path is a Row of its steps, 2 units apart, which clips its end when it is too narrow. Steps have 2 units of padding above and below and 4 at each side, ancestors are buttons with 4-unit corners in the `accent` [widget token](../architecture/styling.md#implemented-widget-looks), which fill with `control_hover` on hover and `control_pressed` while pressed, and separators read `text_muted`; node and item styles, and theme and sheet rules, replace any of these. Give the steps hover, press and focus styles with `item` classes or ID rules, as for any other button.

The path fails with `breadcrumb_id` without a stable nonempty ID, `breadcrumb_label` for an empty label, `breadcrumb_items` without any step, `breadcrumb_item_keys` for an empty, repeated or reserved key, `breadcrumb_item_text` for empty text, `breadcrumb_item_action` when a step before the last has no action or the last has one, `breadcrumb_item_id` when `item` has an ID, `breadcrumb_overflow` for a `max_items` of 1 or a `max_items` without `overflow_action`, and `breadcrumb_limit` past the document's node limit. Reserve the generated IDs:

- `<id>`: the path, a Row projected as a `breadcrumb` named by its title.
- `<id>-title`: the display-none Text holding the label.
- `<id>-<key>`: a step: a Button holding its text for an ancestor, and a Text for the current location.
- `<id>-overflow`: the button standing for hidden steps, showing `…`.
- `<id>-overflow-label`: the display-none Text naming that button.

Separators have no ID.

## Long paths

A deep path can be wider than the space it has. Set `max_items` to show at most that many steps: the path then keeps the first step and the last `max_items - 1` steps, and an `<id>-overflow` button showing `…` takes the place of the steps in between. It is named by how many steps it hides, such as `3 hidden steps`, and requests `overflow_action`; the host shows the hidden steps, for example in a [Menu](menu-context.md) anchored to `<id>-overflow`, and goes to the one chosen. `max_items` is at least 2, the first step and the current one, and needs `overflow_action`. A path with no more steps than `max_items` shows every step. The default, 0, shows every step and clips the end of a path that does not fit.

## Own the path in the host

Kumihimo keeps no location of its own: the host derives the steps from its current location and composes the path again whenever it changes.

- **Go, don't toggle.** A step's command moves the location to that step, as selecting it elsewhere would. It changes no data.
- **Move focus with the location.** After a step's command, that step becomes the current location, a Text that takes no focus. Move focus to where the location now shows, such as the item's row in a tree, so the keyboard stays useful.
- **Name each step by what it is.** Use the same name the rest of the application shows. Shorten very long names in the host, since steps never wrap.

## Keyboard and pointer

Steps are ordinary buttons: each is a Tab stop in order, and Enter, Space, gamepad Activate or a press runs its command. Separators and the current location take no focus or presses; a press on a separator passes through to the path. The path itself has no action.

## Semantics and document vocabulary

The path projects the additive `breadcrumb` role, named by its title, never focusable and without actions. Under it, in order, each ancestor is a `button` named by its text with its `activate` action, each separator a static `separator` named by its text, the overflow a `button` named by its hidden count, and the current location a `text` entry named by its text. An agent finds the path by its role, reads the current location from its last entry and activates an ancestor to go there. A [semantic diff](inspector-hierarchy.md#semantic-diff) reports a moved location as removed and added steps, and a step that becomes the current one as a changed role.

In UI JSON v1 the path is a Box with `collection_role` `breadcrumb`. Like a toolbar or group, it cannot have an activate binding (`collection_action`); its children are ordinary content. The role is serialized like every [semantic role](../architecture/semantics.md#implemented-prototype-projection). Older readers reject it.

## Limits

Steps are text only: there are no icons, menus inside steps, editable paths or drop targets. Text never wraps. Set `text_overflow` to `TextOverflow::ellipsis` in `BreadcrumbProps::item.style` to let a long current step [end with an ellipsis](../architecture/text.md#implemented-ellipsis) in a narrow path; the steps before it keep their width. Otherwise, or when those steps alone do not fit, a narrow path clips its end, so set `max_items` where depth varies. Steps are separate Tab stops rather than one roving stop. The role is exposed to Kumihimo's semantic tree, inspection and agents only, not to native accessibility.

## Check it

`kumihimo_breadcrumb_tests` checks the parts and their order, ancestor buttons and the current Text, separators that pass the pointer through, the one-line layout, a narrow path, author classes, styles and separator text, a single-step path, collapsed long paths and the overflow button's name, diagnostics, the role and entries, Semantic JSON, an inspection target, semantic activation, a semantic diff of going up the path, UI JSON validation and encoding, and a CPU frame with hit testing. The Inspector's window-free smoke and its snapshot scenarios use it in an application.
