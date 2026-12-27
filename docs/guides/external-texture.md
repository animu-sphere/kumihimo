# Show a host-rendered texture in the UI

An external texture lets an application put content that another renderer produces, such as a 3D viewport, a Hydra render delegate's frame, a game engine view or a decoded video, inside Kumihimo layout, under ordinary overlay controls. The producer keeps its own device work, images and frame size; Kumihimo keeps layout, input routing, semantics and composition. The document names only a slot, so no GPU object enters a document, style or draw list.

[external_texture.hpp](../../include/kumihimo/render/external_texture.hpp) holds the host-facing calls; the [rendering contract](../architecture/rendering.md#implemented-external-textures) states the rules. The window-free [external texture example](../../examples/external-texture/main.cpp) runs every step below with a small software renderer standing in for the producer.

## Place the view

```cpp
namespace ui = kumihimo::authoring;

ui::ExternalTextureView(
    "Scene view", "scene",
    {ui::Toolbar("View tools", {ui::Button("Zoom in", "view.zoom", {.node = {.id = "zoom-in"}})},
                 {.id = "tools", .style = {.stack_horizontal = Align::end, .stack_vertical = Align::start}})},
    {.node = {.id = "view", .style = {.grow = 1.f, .background = Color{0.1f, 0.1f, 0.12f, 1}}},
     .fit = ExternalTextureFit::fill});
```

`ExternalTextureView(label, texture, overlay, props)` is a [Stack](stack.md) whose content box shows the image bound to slot `texture`; the overlay children stack above it. It needs a stable ID, because the label becomes a display-none `<id>-title` that names the view. The view projects an `image` semantic entry; overlay controls keep their own entries under it, so people, assistive technology and agents reach them as usual.

`fit` places the image in the content box:

| Fit | Result |
| --- | --- |
| `fill` (default) | Stretched to the content box. With the producer sized from the request below, [one texel lands on one physical pixel](#one-texel-on-one-pixel). |
| `contain` | Whole image, aspect ratio kept and centered; the view's background shows around it. |
| `cover` | Content box covered, aspect ratio kept and centered; the image is cropped through its source region, not clipped. |

The image paints above the view's background and below its inset shadow, border, outline and overlay, faded by the view's opacity. Until the host binds a frame for the slot, the view shows its background only. The image is not clipped by `corner_radius`; keep the view's corners square, or cover them with the overlay.

In a UI JSON document the view is an ordinary Box with the string properties `external_texture` (the slot) and `external_texture_fit`; see the [format](../../formats/kumihimo-ui/README.md).

### Place it from a view

A [`.kumihimo` view](../architecture/ui-model.md#implemented-kumihimo-views) writes the same view, with its overlay as children; an expression names one slot per record:

```text
ExternalTextureView {
    id: scene
    label: "Scene"
    texture: "scene"
    fit: cover
    Row { id: toolbar stack_horizontal: start stack_vertical: start
        Button { id: orbit label: "Orbit" on activate: app.orbit }
    }
}
for layer in layers {
    ExternalTextureView { key: layer.id id: "shadow-" + layer.id label: "Shadow layer " + layer.id
                          texture: "shadow-" + layer.id fit: contain width: 64 height: 64 }
}
```

A slot the host has not bound shows the view's own background, as in C++.

## Produce frames at the requested size

After layout, ask what each slot needs:

```cpp
const auto requests = take(external_texture_requests({tree.get(), styles, &layout, device_scale}));
for (const auto& request : requests) {
    // request.name, request.content (logical), request.extent (physical texels), request.fit, request.visible
    producer.resize_if_needed(request.extent);
    if (request.visible) producer.render();
}
```

`extent` is the most device pixels the view's content box covers per axis: `ceil(content size * device_scale)`, and at a fractional scale up to a pixel more on each side where a border meets the content, because a border is [drawn in whole pixels](../architecture/rendering.md#implemented-edge-snapping). It does not depend on where the box lies between pixels. It changes with window resizes, layout changes and DPI changes; there is no separate notification. `visible` is false when the view is hidden, at zero cumulative opacity, without area or clipped out, so the producer can skip work. Several views may show one slot; each gets its own request.

Reallocate only when the extent changes. The old image stays referenced by frames in flight: unbind it from the backend after the host retires the last frame that drew it, as for any bound image.

### One texel on one pixel

A view below a menu bar or in a split pane rarely starts and ends on whole pixels: a content box 719.64 units high at scale 1 covers 720 rows of pixels in some places and 719 in others, and its `extent` is 720. A producer that renders at `extent` and binds the image with the default `source` and `fill` is drawn from the first pixel of the view on, one texel to a pixel, with any sampler. Nothing is stretched, skipped, repeated or blended. Where the view covers one pixel less, the last row or column of texels is left out.

The renderer decides this for each axis, when the view is not rotated, skewed or mirrored and the binding's `source` holds as many texels as the view covers pixels, or up to one more. `request.pixels` tells which pixels those are, and `place_external_texture(request, binding)` which of them show which texels. Texels do not land on single pixels in these cases:

| Case | What to do |
| --- | --- |
| The image has another size, such as a frame rendered at half the resolution or one from before a resize | It is stretched to the content box. Render at the new `extent`. |
| `contain` or `cover` | They keep the image's aspect ratio, which scales it by less than a pixel in a box of fractional size. Use `fill` with a producer that renders at `extent` and takes its aspect ratio from it. |
| The view or a box around it is scaled | Multiply `device_scale` by the scale when asking for the requests. |

A `source` that crops the image to `content size * device_scale / extent`, as hosts did before v0.11.5, still shows the same texels.

## Bind the frame for paint

```cpp
const kumihimo::ExternalTexture binding{"scene", producer.handle(), producer.extent()};
kumihimo::PaintInput input{tree.get(), styles, &layout, &text};
input.external_textures = {&binding, 1};
const auto paint = take(build_paint_list(input));
```

`image` is the handle the host bound with the backend: `VulkanRenderer::bind_image` with the producer's `VkImageView` and sampler, or `CpuRenderer::bind_image` / `CpuFrameCapture::bind_image` with its pixels. The binding fixes the alpha convention, so a premultiplied producer binds with `ImageAlpha::premultiplied`. `size` is the image's texel extent. When the producer renders into part of a larger, pooled image, set `source` to that normalized region and `size` to the whole image; fit and texel mapping then use the region only.

Each slot takes at most one binding per paint (`duplicate_texture`), and bindings for slots that no view shows are ignored.

### Bind it in a Runtime

A host that mounts its view through `Runtime` paints `Runtime::frame()`, so it gives the runtime its bindings instead of building a paint list:

```cpp
const auto requests = take(runtime.external_texture_requests(device_scale));
// Size and render the producer from the requests as above, then:
take(runtime.bind_external_textures({{"scene", producer.handle(), producer.extent()}}));
renderer.render(runtime.frame(), frame_info);
```

`bind_external_textures` replaces the runtime's bindings and rebuilds only paint, as `advance` does, so the image lands between the view's background and its overlay together with what only the runtime paints, such as text editing and eased transitions. Every later presentation keeps the bindings; an empty list unbinds every slot, and the same list again changes nothing (`replaced` is false). Invalid bindings are rejected at `/external_textures/<index>` and keep the previous ones. Bindings given before `mount` apply to the first presentation. `RuntimeOptions::prepare` sees each frame with its images, so a host that prepares resources there checks the handles too.

On Vulkan the producer records its pass before the UI in the same submission, or on another queue with a semaphore the host waits on, and leaves the image in `SHADER_READ_ONLY_OPTIMAL`, visible to fragment-shader reads. A producer that writes a new frame while an earlier one is in flight uses one image per frame in flight: an image is a frame reference until `retire` covers its last frame, and rebinding or unbinding it before that returns `resource_in_use`. The [GPU fixture](../../tests/render/vulkan_tests.cpp) records such a producer pass at four scales and compares the result with the CPU reference.

## Paint over the image

A host draws its own diagnostics over the image, such as a skeleton's bones, joints and names, by giving the binding an `overlay`: ordinary draw commands that paint above the image and below the view's overlay controls. Project the scene to the producer's texels, as its camera already does, and let `external_texture_point` place them:

```cpp
kumihimo::ExternalTexture binding{"scene", producer.handle(), producer.extent()};
for (const auto& joint : skeleton) {
    const auto texel = camera.project(joint.position); // Content texels, (0, 0) at the top left.
    if (const auto at = external_texture_point(request, binding, texel))
        binding.overlay.commands.push_back(
            kumihimo::DrawRect{.rect = {{at->x - 3, at->y - 3}, {6, 6}}, .color = joint.color,
                               .corner_radius = 3, .antialias = true});
}
take(runtime.bind_external_textures({std::move(binding)}));
```

Overlay coordinates are logical units from the top left of the view's content box, so line widths and text keep their size at every scale and fit. The commands are clipped to where the image is drawn, fade with the view and follow the draw list rules. Use `DrawPath` for lines, and `DrawGlyphRun` with a run from the runtime's `TextShaper` for text. Binding a new list each frame repaints the view alone. The overlay has no semantics and takes no input: use an overlay control for anything a person operates.

Every view that shows the slot paints the same overlay, from its own content box's corner. Bind a slot per view when their sizes differ.

## Forward input to the producer

Overlay controls take their pixels first: a press on the toolbar hits the toolbar, never the view. Leave everything else over the image to the producer with `pointer_through`, on the view, on the captions over it and on each box around it that only places others, up to the root. A SplitPane leaves the boxes of its panes out with it; its handle and the other pane keep their input.

```text
HorizontalSplitPane {
    id: window
    size: bind(panel_width)
    pointer_through: true
    Surface { id: panel Text { text: "Properties" } }
    ExternalTextureView {
        id: scene
        label: "Scene"
        texture: "scene"
        pointer_through: true
        Text { text: "Perspective" pointer_through: true }
        Button { id: orbit label: "Orbit" on activate: app.orbit stack_horizontal: end stack_vertical: start }
    }
}
```

In C++ it is `Props::pointer_through` of the same elements. [`RuntimeUpdate::claimed`](../architecture/input.md#sharing-input-with-a-world) then says whose each press, move and wheel is, and a drag stays with whoever got its press, so the host follows none of them itself. Convert the position of a press that nobody claimed into the producer's coordinates:

```cpp
if (!take(app.dispatch({time, down}, CommandSource::pointer)).claimed)
    if (const auto texel = external_texture_texel(request, binding, down.position))
        camera.press(*texel); // Content texels: (0, 0) is the top left of the source region.
```

A host that routes input with dispatchers of its own keeps the view in pointer hits instead: when `hit_test` returns the view, the press belongs to the producer.

`external_texture_texel` applies the same placement as paint at the request's device scale, so the center of a pixel gives the center of the texel it shows: `contain` letterboxing maps to nothing, and `cover` maps through the cropped region. The view has no actions of its own; a host that wants a semantic operation on the scene adds an overlay control for it.

## Limits

- Replay, snapshot bundles, the offscreen runner and `Runtime::record` paint without host bindings, so recorded or replayed frames show the view's background and overlay controls, not the producer's image or what the host paints over it.
- Images are sampled at level 0 through the binding's sampler; there are no mipmaps, and the producer owns color management up to the bound view (an sRGB view decodes to linear light).
- The core does not import shared memory, external semaphores or images from other APIs or processes; the host creates the backend image or view that `bind_image` borrows.
