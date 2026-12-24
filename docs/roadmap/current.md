# Current

## v0.10.0 candidate: Application Experience

Shift from widget coverage to making an ordinary desktop application comfortable to build, operate, inspect and verify.

### Smooth edges

Draw rounded fills and borders without stair steps in every widget, through the shared primitives, under the [smooth edges design](../proposals/look.md#smooth-edges). The reference application is the [UI Kit](../guides/ui-kit.md).

- Add edge scenarios to the UI Kit at whole and fractional scales, and record the images and timings before the change.
- Make rounded and elliptical fills smooth by default, sampling only the pixels an edge crosses.
- Make borders smooth, with no fringe where they meet the fill, and decide how straight edges at fractional positions are drawn.

Done when:

- Button, text field, Checkbox, RadioGroup, Switch, Slider, card and focus ring corners are smooth in the UI Kit's light and dark scenarios at every listed scale, and straight edges on whole pixels stay as crisp as before.
- The CPU and Vulkan renderers agree within declared tolerances, including translucent, sub-pixel and collapsed borders.
- Layout, hit testing, focus and semantics are unchanged, and older recordings still load, with any change in their pixels declared.
- CPU frame time, draw calls and upload size are compared with the baseline, and the accepted cost is agreed from those measurements.

### Next operation

Choose the next bounded editing or observation need from the [Hierarchy / Inspector application](../guides/inspector-hierarchy.md) or the [backlog](backlog.md). [Snapshot bundles](../architecture/inspection.md#implemented-snapshot-bundle-tooling) can now be captured, verified and compared, so a change to an [Inspector scenario](../guides/inspector-hierarchy.md#snapshot-bundles) can be checked from files.

Implemented capabilities and limits: [support matrix](../reference/support-matrix.md).
Delivered work: [changelog](../../CHANGELOG.md).
