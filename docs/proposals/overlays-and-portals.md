# Overlays and portals

> [Portals](../architecture/layout.md#implemented-portals) are implemented: Popup, Tooltip, menus, combo box lists, color picker panels, [floating panels](../guides/floating-panel.md), drag previews and [stacked Modals](../architecture/input.md#implemented-modal-interaction) are layers declared at any depth and presented in the root's overlay layer. A popup can [anchor inside a layer](../architecture/layout.md#implemented-anchored-popups) that declares it too. Anchors in any other layer and additional focus scopes remain proposed. Active scope is in [current work](../roadmap/current.md).

## Proposed follow-ups

A layer keeps its declaration's identity, style inheritance, disabled state, Modal scope, containment, sequential focus order and semantic parent, while clips, transforms, opacity, paint and hit order follow its presentation. Extensions must keep that split and the single presentation order that layout, paint, input and inspection share, rather than inventing independent z-order schemes. Overlays remain logical UI managed by the runtime; native windows remain host-managed.

- **Anchors inside layers.** A popup declared outside the layer that holds its anchor needs placement after that layer, and Popup and Modal dispatch that cooperate on dismissal and scope. MenuBar submenus already anchor to an item of an earlier menu.
- **Focus scopes.** A non-modal layer may need its own bounded Tab order, such as a floating tool panel that Tab should not leave.

## Promotion criteria

Promote a follow-up only when an application operation needs it, naming placement, hit eligibility and focus recovery outcomes first, and verify that relocated paint, clips, targeting, focus recovery, inspection, source mapping and replay agree for the same generation.
