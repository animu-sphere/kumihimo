# LinePlot

`authoring::LinePlot` draws bounded host-owned samples as lines: frame durations, a counter over time, any value per sample position. It is the first plot of the [Performance Inspector](../proposals/performance-inspector.md), which records with the [frame profiler](../architecture/inspection.md#implemented-frame-profiling); the [PerformancePanel](performance-panel.md) plots a profiler's CPU update history with it. Missing samples are gaps, never zero.

## Compose a plot

```cpp
namespace ui = kumihimo::authoring;
// The last frames of a FrameProfiler history, oldest first; an unmeasured frame is std::nullopt.
std::vector<std::optional<double>> cpu = {4.1, 3.8, std::nullopt, 9.2, 4.0};
auto plot = ui::LinePlot("Frame time",
                         {{.key = "cpu", .label = "CPU update", .values = cpu}},
                         {.node = {.id = "frame-time"},
                          .unit = "ms",
                          .capacity = 600,
                          .keys = {101, 102, 103, 104, 105},
                          .selected = 104,
                          .references = {{"Budget", 16.67}}});
```

Each `PlotSeries` holds a key, a label, one value per sample position, oldest first, and a color. A value that is `std::nullopt`, NaN or infinite is missing and breaks the line, so an unmeasured sample shows as a gap. Every series has the same number of values.

`LinePlotProps` holds:

- `unit`: follows every presented value after a space, such as `ms`.
- `width` and `height`: the plot area in logical units, 320 by 96 by default.
- `range`: the values at the area's bottom and top. When absent, the range runs from the smaller of 0 and the lowest value to a step of 1, 2, 2.5 or 5 times a power of ten above the highest value or reference: 3.2 and 9.1 with a 16.67 budget give 0 to 20. Empty, all-zero and all-missing series give 0 to 1. Values outside a declared range are drawn at its edge.
- `capacity`: the sample positions across the width, the newest at the right edge, so a history that is still filling keeps its scale instead of stretching. 0 means the number of samples.
- `keys`: the identity of each sample position, such as the frame sequence it measured. Without keys the positions are numbered from 1.
- `selected`: a key to mark with a vertical line in the area's text color and report in the summary. A key that is no longer present marks nothing, so a selection can outlive the samples a bounded history drops.
- `references`: horizontal lines at labelled values, such as a 16.67 ms frame budget. A reference is a value to compare against, not a guarantee.

The host owns the samples, their bound and the selection. It composes the plot again when they change, ideally at a display rate of its own, such as 10 Hz, rather than every measured frame. The plot has no focus, actions, input or clock: select a sample through the host's own controls, such as a frame table beside it.

## Stacked bars

`authoring::StackedBarPlot(label, series, props)` draws one bar per sample position that stacks the series' values, first series at the bottom. Give it the parts of a whole that overlap nowhere, such as the exclusive times of a frame's stages:

```cpp
auto stages = ui::StackedBarPlot("CPU stages",
                                 {{.key = "layout", .label = "Layout", .values = {1.2, 0.8}},
                                  {.key = "paint", .label = "Paint", .values = {0.6, 0.7}, .color = {0.9f, 0.6f, 0.1f, 1}}},
                                 {.node = {.id = "stages"}, .unit = "ms", .keys = {104, 105}, .selected = 105});
```

It takes `LinePlotProps` and has the LinePlot's parts, looks and semantics, with these differences:

- The automatic range covers the highest total rather than the highest value. The references and the selection marker paint over the bars.
- A missing value adds no segment, so its bar is shorter than the whole; the summary counts it. A negative value is rejected with `stacked_bar_plot_value`.
- Up to `max_stacked_bar_plot_series` (16) series. The other diagnostics are the LinePlot's under the prefix `stacked_bar_plot`.
- The summary reports the latest and highest total and the selected key's parts, for example `2 samples, latest total 1.5 ms, highest total 1.8 ms, 0 missing values. Selected 105: Layout 0.8 ms, Paint 0.7 ms, total 1.5 ms`.

`stacked_bar_plot_geometry(series, props)` computes the segments as rectangles, four points each. A bar takes its share of the width across `capacity` positions. Where that is under one logical unit, each unit column shows the bar with the highest total, so a one-frame spike survives.

## Write it in a view

A [`.kumihimo` view](../architecture/ui-model.md#implemented-kumihimo-views) writes the same plot. The series, keys and references are host data the view names, and `width` and `height` are `area_width` and `area_height`, because every element's `width` and `height` size its whole box:

```text
LinePlot {
    id: "frame-time"
    label: "Frame time"
    series: frames
    unit: "ms"
    capacity: 600
    keys: frame_keys
    selected: chosen
    references: budget
}
```

A runtime offers its `std::vector<PlotSeries>`, `std::vector<std::uint64_t>` and `std::vector<PlotReference>` states and computed values by name; a host binds others with `LoadedView::data` or `ViewScope::data`. The view composes again when they change.

## Parts

The plot requires a stable nonempty ID (`line_plot_id`) and a nonempty label (`line_plot_label`). Reserve the generated IDs, each named here with the [part](../architecture/styling.md#implemented-widget-parts) it is:

- `<id>`: a Column (gap 4, the `gap_small` token).
- `<id>-label` (`label`): the label Text, which names the plot.
- `<id>-body` (`body`): a Row (gap 6, `control_gap`) holding the axis and the area.
- `<id>-axis` (`axis`): a Column as tall as the area, in the `text_muted` color, with `<id>-maximum` (`maximum`) at its top and `<id>-minimum` (`minimum`) at its bottom: the range's values with the unit.
- `<id>-area` (`area`): a Box of the declared size on the `canvas` color, painting the references, the selection marker and the series, in that order, as one [vector image](vector-image.md). Its text color, `text_muted`, is the marker's `currentColor`.
- `<id>-legend` (`legend`): a wrapping Row (gap 12) of `<id>-series-<key>` and `<id>-reference-<n>` Rows (`entry`, gap 4, `gap_small`). Each holds a 12-by-3 `-mark` (`mark`) in the line's color and a `-label` Text (`entry_label`): the series label, or the reference label with its value. Series are told apart by their names, not by color alone.
- `<id>-summary` (`summary`): a Text reporting, per series, its sample count, latest value (or `missing`), highest available value and missing count, then the selected key's values, for example `CPU update: 5 samples, latest 4 ms, highest 9.2 ms, 1 missing. Selected 104: CPU update 9.2 ms`.

Values present with at most two decimals and no trailing zeros, as `format_plot_value(value)` returns them.

The colors and gaps above are [widget looks](../architecture/styling.md#implemented-widget-looks) that read the theme's tokens, so `dark_theme()` darkens the area without moving anything. A part takes the class `<class>::<part>` for each of the plot's classes, so a sheet rule on `Chart::area`, or a view style's `part area { }` block, gives the area of every plot with the class `Chart` its own fill, and a `color` on it recolors the selection marker. The series and reference colors are the host's data and the marks keep them.

## Geometry

`line_plot_geometry(series, props)` computes what the area draws without a backend: the resolved range, one `VectorPath` per series in area coordinates (origin at the top left, y downward), each reference's y (absent outside the range) and the selected position's x. A position's x is its share of the width across `capacity` positions.

A series path has one subpath per unbroken run of samples. When several samples of a run fall in one logical-unit column, they collapse to the lowest and highest of them in sample order, so a one-frame spike survives in a long history while the path stays bounded by the area's width. A missing sample still breaks a collapsed run. An isolated sample is a zero-length subpath, which the round cap draws as a dot.

The function reports the plot's other diagnostics: `line_plot_size` for an area under 1 unit or not finite; `line_plot_series` for more than `max_line_plot_series` (8) series, more than `max_line_plot_samples` (16384) samples, keys that are empty, repeated or not letters, digits, `-` and `_`, and series of different lengths; `line_plot_keys` when keys are given but not one per sample; `line_plot_capacity` for a capacity below the samples or above the sample bound; `line_plot_range` for a declared range that is not finite and increasing; and `line_plot_reference` for a reference without a label or a finite value.

## Semantics

The plot projects the `group` role named by its label through `labelled_by`. Its axis values, legend labels and summary are text entries inside the group, so the summary, with the selection, is what an agent or a screen reader reads; the drawn area adds no entry. Pair the plot with a table of the same samples when each sample must be readable on its own.

## Limits

No area, scatter or side-by-side bar forms, and a view cannot write a StackedBarPlot yet. One line style per series: no dashes, markers, logarithmic axes, grid lines, ticks between the range ends or time-based x positions. No hover, pointer or keyboard selection of its own, tooltip or zoom. Changed samples make new vector image markup, which paint parses again; unchanged markup is reused from the shared icon cache.

## Check it

`kumihimo_line_plot_tests` checks the automatic and declared ranges, positions across a filling capacity, gaps and dots, spike-preserving collapse, references, selection by key, diagnostics, stacked bars with their totals, missing values and collapse, the parts and summary, the `group` role and a CPU frame; `kumihimo_view_source_tests` compares a LinePlot written in a view with the same C++ LinePlot.
