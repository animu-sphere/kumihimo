# Current

## v0.14.0 candidate: Editor workspace, custom widgets and accessibility

Make a tool built on Kumihimo something a person can arrange, extend and operate without a mouse or a screen: panels and menus that behave as in an editor, widgets of the application's own that are full members of the runtime, and the semantic tree on the operating system. The [overlays proposal](../proposals/overlays-and-portals.md), the [control template rules](../architecture/styling.md#proposed-control-templates) and the [semantics](../architecture/semantics.md) page own the designs; this page names only outcomes. Each slice is its own pull request.

The [Hierarchy / Inspector](../guides/inspector-hierarchy.md) is the reference application for all three parts, with the [Settings starter](../guides/settings-starter.md) as the second application for accessibility and the [UI Kit](../guides/ui-kit.md) for looks and contrast. The custom widget is a CurveEditor that the Inspector uses; no slice adds a demo of its own.

### Editor workspace

| Outcome | Remaining scope | Done when |
| --- | --- | --- |
| Saved layouts and closed panels | Closing a [docked panel](../guides/docking.md) from its tab, opening it again where it was, and a versioned form of the layout that a host stores | The Inspector restarts with the arrangement it was left in; a stored layout that names an unknown panel or is damaged is rejected or repaired by a stated rule |
| Floating panels | Raising a [floating panel](../guides/floating-panel.md) by a press, resizing it, and moving and resizing it by key | Two overlapping panels are raised, moved and resized by pointer and by keyboard, and keep their place and size |
| Floating and docked | Docking a floating panel, floating a docked one, and docking by keyboard, through one typed command | A panel moves between both forms with its identity, state and focus, and a rejected move changes nothing |
| Menus | Submenus in [Menu and ContextMenu](../guides/menu-context.md), a hover delay and a pointer path toward an open submenu, and [MenuBar](../guides/menu-bar.md) access keys | A nested ContextMenu is operated by pointer and by keyboard, and focus returns after dismissal |
| Nested overlays and focus scopes | A Tab order of its own for a floating panel that asks for one; outside presses and a removed parent between open layers of different kinds | Dismissing or removing one of several nested layers closes what it held and restores focus, also after a rejected update |

### Custom widgets

A custom widget takes part in the same contracts as a built-in one, without core gaining code specific to it.

| Outcome | Remaining scope | Done when |
| --- | --- | --- |
| Custom widget contract | Extension points for properties, bindings, layout, input and paint; how a widget joins semantics, parts, styles, inspection and Replay; its lifetime, ownership and errors written down; registration in C++ and use from `.kumihimo` | A CurveEditor with control points and interpolation, built outside core through public headers, edits a curve in the Inspector from C++ and from a view, with undo, diagnostics, semantics and Replay like a built-in widget's |
| Shared widget schema | Descriptors registered by the code that owns each widget, [built-in and custom](../proposals/kumihimo-language.md#widget-schema-and-registry) | `kumihimo_view` and a tool read the kinds, properties and types of both without a table of their own |
| First control template | Replacing the structure of one widget, the Slider, while its behavior stays | A Slider with a replaced template keeps its input, focus, command and semantic results; a template without a required part is rejected at its location |

### Accessibility

| Outcome | Remaining scope | Done when |
| --- | --- | --- |
| Semantic completeness | Numeric ranges, increment and decrement actions, orientation, and relations such as a [Tooltip](../guides/popup-tooltip.md)'s text with its anchor, for built-in and custom widgets | Sliders, number fields, scrollbars and split handles expose their range and take a value through the ordinary validated change path, alike for a program and for a person |
| Windows accessibility adapter | The semantic tree on UI Automation in a host adapter outside core: names, roles, states, values, actions, focus and live notices | An automated client finds, reads and operates the controls of both applications; a screen reader names, navigates and activates them |
| Keyboard and contrast | Operating each reference application with the keyboard alone, and contrast of the shipped themes | Each application completes its main operation without a pointer, and contrast checks run on the UI Kit's snapshots in every theme |

### Order

The parts advance independently, with these dependencies. Semantic completeness comes before the adapter and before the custom widget contract fixes how a widget joins semantics. The Slider's template follows that contract's split of behavior and presentation. Keyboard operation is checked last, over the new panels and menus.

### Exit criteria

- The Inspector's panels are rearranged, closed, floated and restored after a restart, with every step also available by keyboard.
- C++ and `.kumihimo` give equal semantics, layout and draw requests where both express a feature, and new interactions play back in Replay.
- A rejected layout, template, widget registration or semantic action keeps the accepted presentation and says where it failed.
- The adapter stays out of core, opens nothing in a host that does not construct it, and answers safely for elements that have left the tree.
- The [support matrix](../reference/support-matrix.md) records the screen reader sessions with the reader, its version and the Windows version. Checks by an automated client alone are not called screen reader support.

Panels in windows of their own, tabs that overflow, drags from the operating system, templates for other widgets, platforms other than Windows, and reading the caret inside text fields are not selected.

Unselected candidates: [backlog](backlog.md).
Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
