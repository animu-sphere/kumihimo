# Show an SVG icon

A Box can show a vector icon written in SVG. The icon scales to the Box without blurring, takes its color from the Box's text color through `currentColor`, and fades with the Box. Kumihimo parses the SVG itself, so no image file, GPU resource or asset loader is involved.

[vector_image.hpp](../../include/kumihimo/style/vector_image.hpp) and [vector_path.hpp](../../include/kumihimo/style/vector_path.hpp) hold the parsers; the [rendering contract](../architecture/rendering.md#implemented-vector-paths) states how paths are drawn. The CPU and Vulkan renderers draw icons alike, sample for sample. An icon's markup is parsed once and cached, so an unchanged icon costs no parsing per frame.

## Put an icon in a Box

Set the Box-only string property `vector_image` to the SVG markup:

```json
{
  "type": "Box",
  "id": "save-icon",
  "properties": {
    "vector_image": "<svg viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"currentColor\" stroke-width=\"2\" stroke-linecap=\"round\" stroke-linejoin=\"round\"><path d=\"M5 12l5 5L20 7\"/></svg>"
  }
}
```

In C++, set the same property in a `UiNode`'s `properties`. Give the Box a size with style, such as `width` and `height` of 16 or 24 units: the icon does not size its Box. It fills the Box's content box, keeping its aspect ratio and centered unless the SVG's `preserveAspectRatio` says otherwise, and is clipped to it. It paints above the Box's background and below its border, outline and children.

- `currentColor` is the Box's resolved `color`, so the icon follows whatever color the style rules give the Box, for example on hover. The color is inherited, so an icon Box inside a button takes the button's text color unless a rule sets its own. A `color` attribute in the SVG overrides it for its subtree.
- The Box's opacity fades every paint. `opacity` on an SVG group, or on a shape with both fill and stroke, composes that part as one [layer](../architecture/rendering.md#implemented-offscreen-layers).
- The icon has no semantic entry, takes no input and does not change layout. Name the control that contains it, as for any decoration.

Document validation reports an SVG the parser cannot use at `/.../properties/vector_image`, with the SVG's byte offset in the message.

## Icons in buttons and collections

`ButtonProps::icon`, `TreeItem::icon` and `ListItem::icon` take the same markup and add the 16-unit icon Box for you, before the label:

```cpp
const std::string undo = R"(<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" )"
                         R"(stroke-linecap="round" stroke-linejoin="round"><path d="M9 14 4 9l5-5"/>)"
                         R"(<path d="M4 9h10a6 6 0 0 1 0 12h-3"/></svg>)";
ui::Button("Undo", "edit.undo", {.node = {.id = "undo"}, .icon = undo});
ui::TreeView("Hierarchy", selected, {{.key = "cube", .label = "Cube", .action = "select.cube", .icon = cube}},
             {.node = {.id = "hierarchy"}});
```

The Button's icon is `<id>-icon`, 6 units before the centered label; a collection row's icon is `<id>-icon-<key>`. Both follow the control's text color, so a disabled Button greys its icon and a selected row whitens it. The [Inspector](inspector-hierarchy.md#hierarchy-and-toolbar-icons) uses both.

### In a `.kumihimo` view

A Button takes the same markup as `icon`. Quote the SVG's attributes with `'`, or write `\"`:

```text
Button {
    id: "zoom-in"
    label: ""
    icon: "<svg viewBox='0 0 24 24' fill='none' stroke='currentColor' stroke-width='2'><path d='M12 5v14M5 12h14'/></svg>"
    accessible_name: "Zoom in"
    on activate: view.zoom_in
}
```

- With an empty `label` the Button shows only its icon and needs an `accessible_name`.
- `icon` can also be a name or an expression, so a string the host binds as `toggle_icon` turns one Button from play to pause: `icon: toggle_icon`. An empty string shows no icon.
- A style's `part icon { ... }` block styles the icon.

`kumihimo_view check` reports an SVG written as one string that the parser cannot use at its line and column, with the codes [below](#supported-svg). Markup read from a name or an expression is checked when the view is composed and reported at the property's value.

### Import an `.svg` file

`import icon` names a file's markup, so an icon stays the file a design tool wrote and several Buttons share it:

```text
import icon "../icons/play.svg" as Play

view Transport {
    Button { id: play  label: "Play"  icon: Play  on activate: transport.play }
}
```

The path is relative to the importing file. The host supplies the markup through the same `ViewSources` as imported views, so `kumihimo_view check` and `kumihimo_add_documents` read, copy and watch `.svg` files without more options. An SVG the parser cannot use rejects the view and is reported at its line and column in the `.svg` file. Give the markup `currentColor` paints to have it follow the Button's text color; a color the design tool wrote stays as it is. The [views contract](../architecture/ui-model.md#implemented-kumihimo-views) owns the rules.

## Supported SVG

The subset covers what icon sets use:

| Kind | Supported |
| --- | --- |
| Root | `svg` with `viewBox`, or numeric `width` and `height` alone; `preserveAspectRatio` (`none`, or `xMinYMin` to `xMaxYMax` with `meet` or `slice`) |
| Elements | `g`, `path`, `rect` (with `rx`/`ry`), `circle`, `ellipse`, `line`, `polyline`, `polygon`; `title`, `desc`, `metadata` and namespaced editor elements are skipped |
| Paint | `fill`, `stroke`: `none`, `currentColor`, `#rgb`, `#rgba`, `#rrggbb`, `#rrggbbaa`, `rgb()`/`rgba()` and the basic color keywords; `fill-opacity`, `stroke-opacity`, `opacity` |
| Stroke | `stroke-width`, `stroke-linecap` (`butt`, `round`, `square`), `stroke-linejoin` (`miter`, `round`, `bevel`), `stroke-miterlimit` |
| Other | `fill-rule` (`nonzero`, `evenodd`), `transform` (`matrix`, `translate`, `scale`, `rotate`, `skewX`, `skewY`), `display="none"`, `visibility`, `style="prop: value; ..."`, XML character references |
| Path data | All commands, absolute and relative: `M L H V C S Q T A Z` |

Lengths are unitless or `px`. `id`, `class`, `xmlns`, `aria-*`, `data-*` and namespaced attributes are ignored.

Anything else reports `unsupported_svg` instead of drawing something different: gradients and other `url()` paints, `<style>` sheets and class selectors, `use`, `text`, `image`, `clipPath`, `mask`, filters, dashes, percentages and other units, and any unknown attribute. Malformed markup reports `invalid_svg`. More than 4096 shapes and groups, 65536 points or four nested opacity groups report `svg_limit`.

## Draw paths directly

Hosts and custom paint code can emit `DrawPath` commands without SVG markup:

```cpp
auto path = parse_svg_path("M2 2h20v20H2z").value;
list.commands.push_back(DrawPath{*path, PathFill{{0.2f, 0.4f, 0.9f, 1}, FillRule::nonzero},
                                 PathStroke{{0, 0, 0, 1}, 2, StrokeCap::round, StrokeJoin::round}});
```

`VectorPath::move_to`, `line_to`, `quadratic_to`, `cubic_to` and `close` build the same paths in code. Coordinates are logical units in the current transform, and the stroke width scales with it.
