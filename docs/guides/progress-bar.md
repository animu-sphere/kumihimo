# ProgressBar

`authoring::ProgressBar` shows how far host-run work has come: an import, a check or an export. It shows a label, a percentage and a filled track, or a moving-looking segment while the amount is still unknown. The [Inspector](inspector-hierarchy.md#check-items) shows an item check with it, after a [Spinner](spinner.md) while the amount is unknown.

## Compose a progress bar

```cpp
namespace ui = kumihimo::authoring;
// Determinate: 8 of 17 items done.
auto bar = ui::ProgressBar("Checking items", 8.0 / 17.0, {.node = {.id = "check-progress"}});
// Indeterminate: the amount is not known yet.
auto busy = ui::ProgressBar("Collecting items", std::nullopt, {.node = {.id = "check-progress"}});
```

`progress` is the completed fraction in [0, 1], or `std::nullopt` while the amount is unknown. The host owns the work and its progress, and composes the bar again whenever the progress changes. The bar has no focus, actions or input of its own, and Kumihimo reads no clock: put Cancel and other controls beside it.

`ProgressBarProps` holds the node props and `show_value`, which is true by default. With `show_value = false` the percentage Text is left out and the bar shows only its label and track.

The bar requires a stable nonempty ID (`progress_bar_id`) and a nonempty label (`progress_bar_label`). A fraction outside [0, 1], or one that is not finite, fails with `progress_value`. Reserve the generated IDs. Each but the plain shares is a [part](../architecture/styling.md#implemented-widget-parts), named in parentheses, which takes the class `<class>::<part>` for each of the bar's classes:

- `<id>`: a Column (gap 4, the `gap_small` token) holding the header and the track.
- `<id>-header` (`header`): a Row with its children at both ends (gap 8, `gap`).
- `<id>-label` (`label`): the label Text. It wraps before it pushes the percentage out of a narrow bar.
- `<id>-value` (`value`): the percentage Text, such as `47%`, at the header's trailing edge. It is present only while the bar is determinate and `show_value` is true.
- `<id>-track` (`track`): a 6-unit-high Row filling the bar's width, on the `control_pressed` color with 3-unit corners. It [clips its shares to that rounded shape](../architecture/rendering.md#implemented-shape-clipping), so the fill's start follows the curve at any width.
- `<id>-fill` (`fill`): while determinate, the completed share of the track in the `accent` color, with a square leading edge; while indeterminate, a 40% `accent` segment with 3-unit corners in the middle of the track, apart from both ends, so it does not read as an amount.
- `<id>-lead`: while indeterminate, the space before the segment.
- `<id>-rest`: the space after the fill.

The fill and its neighbors take their shares of the track as [percentage widths](../architecture/layout.md#implemented-percentage-sizing), so the fill covers the completed share of the track at any width. The colors, gaps, track height and corners are [widget looks](../architecture/styling.md#implemented-widget-looks) that read the theme's tokens, so `dark_theme()` darkens the track without moving anything. A sheet rule on `Busy::fill` or `Busy::track` restyles the fill or the track of every bar with the class `Busy`; the shares' widths stay the value's.

The percentage is `progress_percent_text(fraction)`: the whole percent rounded down, so a bar shows `100%` only when the work is complete. For example, 0.999 shows `99%`.

## In a `.kumihimo` view

```text
style Health {
    part track { height: 10 }
    part fill { background: #D9534F }
}

view Hud {
    input health: float
    input counting: bool

    ProgressBar { id: health  style: Health  label: "Health"  value: health  unknown: counting }
}
```

`value` is the completed share, a number from 0 to 1 or a name or expression that reads one. `unknown: true` presents the indeterminate bar whatever `value` is, so a view states an amount that is not known yet without a second element. `show_value: false` leaves the percentage out. `pointer_through: true`, `Props::pointer_through` in C++, leaves the whole bar out of [pointer hits](../architecture/input.md#sharing-input-with-a-world), such as a health bar over a world. A bar without an `id` is `view_property`, and a share out of range `view_value` where it is read, which rejects the change. The share is the decimal a float state shows, so 0.9 is `90%`.

## Semantics and document vocabulary

The bar projects the additive `progress_bar` role. It is named by its label through `labelled_by`. While determinate it carries `value`, the same percentage text the bar shows; while indeterminate it has no value. It is never focusable and has no actions. The label and percentage Text are presentational.

In UI JSON v1 the bar is a Box with the boolean `progress_bar` marker and, while determinate, the number `progress_value` in [0, 1]. A progress value needs the marker. The marker cannot combine with bindings, `focusable`, a collection, toggle or edit role, `edit_value`, an external texture, or the `modal`, `separator` and `scrollbar` markers. The role is serialized like every [semantic role](../architecture/semantics.md#implemented-prototype-projection). Older readers reject it.

A semantic diff reports each change of the percentage as `value_changed` on the bar, including the switch from indeterminate to determinate, which changes it from no value. An agent can therefore follow host-run work without reading pixels.

## Drive progress from host time

Advance the work from the host's frame clock or from a worker's progress reports, and compose the bar again only when the presented progress changes. Keep the host's frame timer running while work remains: the [Inspector](inspector-hierarchy.md#check-items) does the work due by each frame in `App::advance(now)` and reports `working()` to its window so frames continue until the work finishes. With the [typed async view observations](../architecture/ui-model.md#implemented-typed-async-view-observations), a loading attempt's `progress` is a fraction in [0, 1] that can feed the bar directly, and an absent progress is indeterminate.

## Limits

The indeterminate segment does not move by itself: Kumihimo reads no clock, and the bar adds no animation. For a busy indicator that turns as the host advances it, use a [Spinner](spinner.md). The bar has no vertical or circular form, buffered or segmented progress, minimum/maximum other than 0 and 1, numeric range semantics, live-region announcements or native accessibility.

## Check it

`kumihimo_progress_bar_tests` checks the percentage text, the parts and their widths, indeterminate presentation, the token looks in both palettes with rules on the parts, diagnostics, the role and value, Semantic JSON, inspection targets, UI JSON validation and encoding, and a CPU frame. The Inspector's window-free smoke and its `check` and `check-done` snapshot scenarios use it in an application.
