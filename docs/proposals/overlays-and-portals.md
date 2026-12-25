# Overlays and portals

> [Portals](../architecture/layout.md#implemented-portals) are implemented: Popup, Tooltip, menus, combo box lists, color picker panels, drag previews and the single Modal are layers declared at any depth and presented in the root's overlay layer. Nested or stacked modal lifetimes, popups anchored inside another layer and additional focus scopes remain proposed. Active scope is in [current work](../roadmap/current.md).

## Proposed follow-ups

A layer keeps its declaration's identity, style inheritance, disabled state, Modal scope, containment, sequential focus order and semantic parent, while clips, transforms, opacity, paint and hit order follow its presentation. Extensions must keep that split and the single presentation order that layout, paint, input and inspection share, rather than inventing independent z-order schemes. Overlays remain logical UI managed by the runtime; native windows remain host-managed.

- **Anchors inside layers.** A popup anchored to content of an earlier layer, such as a ComboBox list inside a Dialog, needs placement against an anchor that is itself presented in a layer, and Popup and Modal dispatch that cooperate on dismissal and scope. MenuBar submenus already anchor to an item of an earlier menu.
- **Nested or stacked Modals.** More than one Modal needs an ordered stack of scopes, each restoring focus to an opener that is eligible in the accepted generation, with ordinary actions and command scopes under the logical owner.
- **Modal routing in the runtime.** The [runtime facade](../architecture/ui-model.md#implemented-c-runtime-facade) routes only a CommandPalette's Modal. An ordinary Modal or Dialog should give it a close command, as a menu does, and leave its host no dispatcher to run.
- **Focus scopes.** A non-modal layer may need its own bounded Tab order, such as a floating tool panel.

## Promotion criteria

Promote a follow-up only when an application operation needs it, naming placement, hit eligibility and focus recovery outcomes first, and verify that relocated paint, clips, targeting, focus recovery, inspection, source mapping and replay agree for the same generation.
