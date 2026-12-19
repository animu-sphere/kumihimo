# Spinner

`authoring::Spinner` shows that host-run work is under way while its amount is still unknown: a ring of dots whose head turns as the host advances it, beside a label such as `Collecting items` or `Loading preview`. Use it for short waits and for work that cannot report how much is done; use a [ProgressBar](progress-bar.md) once the amount is known. The [Inspector](inspector-hierarchy.md#check-items) shows one while its item check collects the items to check.

## Compose a spinner

```cpp
namespace ui = kumihimo::authoring;
// `elapsed` is host seconds since the work started.
auto busy = ui::Spinner("Loading preview", ui::spinner_step(elapsed), {.node = {.id = "preview-busy"}});
```

`step` is the dot the head is on. `spinner_step(elapsed)` turns host seconds into a step: the head moves one dot clockwise every `spinner_step_seconds` (0.1), so one turn of the `spinner_dots` (8) dots takes 0.8 seconds. Any step works, taken modulo the dot count, and negative or non-finite times show step 0. The host owns the work and its clock, and composes the spinner again whenever the step changes. The spinner has no focus, actions or input of its own: put Cancel and other controls beside it.

The spinner requires a stable nonempty ID (`spinner_id`) and a nonempty label (`spinner_label`). Reserve the generated IDs. The ring, the dots and the label are [parts](../architecture/styling.md#implemented-widget-parts), named in parentheses, which take the class `<class>::<part>` for each of the spinner's classes:

- `<id>`: a Row (gap 8, the `gap` token, children centered on the cross axis) holding the ring and the label.
- `<id>-ring` (`ring`): a 16-unit square that does not shrink.
- `<id>-dot-<n>` (`dot`): dots 0 to 7, 4-unit circles in the `accent` color placed absolutely around the ring's center at radius 6, clockwise from the top. The head is opaque; each dot behind it has 15% less `opacity`, down to 20%.
- `<id>-label` (`label`): the label Text. It wraps before it pushes the ring out of a narrow row.

Turning changes only the dots' opacity, never geometry. The dots' color and shape and the gap are [widget looks](../architecture/styling.md#implemented-widget-looks) that read the theme's tokens, so `dark_theme()` and a brand `accent` recolor the dots. A sheet rule on `Busy::dot` recolors the dots of every spinner with the class `Busy` and keeps the fade, which stays the step's.

## Semantics and document vocabulary

The spinner projects the [`progress_bar`](progress-bar.md#semantics-and-document-vocabulary) role without a value, the same entry as an indeterminate ProgressBar: work in progress whose amount is unknown. It is named by its label through `labelled_by`, never focusable and without actions; the ring, dots and label are presentational. The step is not part of its semantics, so a semantic diff reports nothing while it turns, and when a host replaces it with a ProgressBar under the same ID, the diff reports that entry's new name and value.

In UI JSON v1 the spinner is an ordinary Box with the `progress_bar` marker and no `progress_value`; its dots are ordinary absolutely positioned Boxes. It adds no vocabulary, so snapshot bundles, capability manifests, semantic diffs and Replay record it as they record an indeterminate ProgressBar.

## Drive it from host time

Advance the spinner from the host's frame clock, and compose it again only when `spinner_step` changes, ten times a second. Keep the host's frame timer running while the work remains: the [Inspector](inspector-hierarchy.md#check-items) computes the step in `App::advance(now)`, publishes a view only when it changes and reports `working()` to its window so frames continue until the work finishes.

## Limits

Kumihimo reads no clock and adds no animation: a spinner that is not composed again stands still. Only paint changes between steps, yet each step publishes an ordinary view. The spinner has no size variants, label-less form, reduced-motion policy, live-region announcements or native accessibility.

## Check it

`kumihimo_spinner_tests` checks steps and wrapping, the parts, ring geometry and clockwise order, the fading trail, the accent look in both palettes with a part rule, turning without geometry changes, diagnostics, the role without a value, unchanged semantics between steps, Semantic JSON, inspection targets, the document round trip and a CPU frame. The Inspector's window-free smoke and its `check-collecting` snapshot scenario use it in an application.
