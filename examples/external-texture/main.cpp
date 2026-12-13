// A host-rendered scene shown inside Kumihimo UI through an external texture slot. The "renderer" here is a
// tiny software rasterizer standing in for a 3D engine, Hydra delegate or video decoder: it owns its frames and
// their size, Kumihimo owns the layout, overlay controls, input routing and composition. A GPU host follows the
// same steps with its own images; see docs/guides/external-texture.md.
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/external_texture.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/text/glyph_cache.hpp>
#include <kumihimo/input/pointer.hpp>
#include <kumihimo/semantics/semantics.hpp>
#include <kumihimo/ui/authoring.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace kumihimo;
namespace ui = kumihimo::authoring;
using namespace std::chrono_literals;

namespace {
template<class T> T take(Result<T> result) {
    if (!result) {
        std::string message;
        for (const auto& error : result.diagnostics)
            message += error.code + " at " + error.path + ": " + error.message + "\n";
        throw std::runtime_error(message);
    }
    return std::move(*result.value);
}
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// ---- Application form: ordinary authoring, no renderer types. ----
ui::Element SceneWindow(ui::Value<std::string> zoom, ui::Value<std::string> status) {
    const StyleDeclarations button{.padding = Edges{4, 8, 4, 8}, .background = Color{0.85f, 0.88f, 0.95f, 1}};
    return ui::Column(
        {ui::Text("Scene", {.id = "title", .style = {.margin = Edges{6, 8, 6, 8}}}),
         ui::ExternalTextureView(
             "Scene view", "scene",
             {ui::Toolbar("View tools",
                          {ui::Button("Zoom in", "view.zoom", {.node = {.id = "zoom-in", .style = button}}),
                           ui::Button("Reset", "view.reset", {.node = {.id = "reset", .style = button}})},
                          {.id = "tools",
                           .style = {.margin = Edges{8, 8, 8, 8},
                                     .stack_horizontal = Align::end,
                                     .stack_vertical = Align::start}}),
              ui::Text(zoom, {.id = "zoom",
                              .style = {.margin = Edges{8, 8, 8, 8},
                                        .color = Color{1, 1, 1, 1},
                                        .stack_horizontal = Align::start,
                                        .stack_vertical = Align::end}})},
             {.node = {.id = "view",
                       .style = {.overflow = Overflow::clip, .grow = 1.f, .background = Color{0.1f, 0.1f, 0.12f, 1}}}}),
         ui::Text(status, {.id = "status", .style = {.margin = Edges{6, 8, 6, 8}}})},
        {.id = "window", .style = {.background = Color{0.96f, 0.96f, 0.97f, 1}}});
}
const ValidationContext actions{{"view.zoom", "view.reset"}};

struct View {
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    LayoutResult layout;
    HitTestInput hit() const { return {tree.get(), styles, &layout}; }
    NodeHandle node(const char* id) const { return *tree->find(id); }
    Rect bounds(const char* id) const {
        const auto target = node(id);
        for (const auto& box : layout.boxes)
            if (box.node == target) return box.border_box;
        throw std::runtime_error("Application control has no layout");
    }
};
View prepare(ui::Session& session, const ui::Element& form, Size viewport, TextShaper& text) {
    auto authored = take(session.lower(form, actions));
    auto tree = take(UiTree::create(authored.document, actions));
    const StyleSheet sheet;
    auto styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles, nullptr, authored.defaults}));
    auto layout = take(compute_layout({tree.get(), styles, viewport, &text}));
    return {std::move(tree), std::move(styles), std::move(layout)};
}

// ---- Host-owned producer: everything below stands in for an external renderer. ----
using Texel = std::array<std::uint8_t, 4>;
constexpr Texel sky{70, 110, 170, 255}, ground{70, 120, 60, 255}, marker{230, 90, 40, 255};
struct Camera {
    double yaw = 0; // Radians; the marker's horizontal position follows sin(yaw).
    int zoom = 100; // Percent; the marker's size follows it.
};
struct Producer {
    TextureExtent extent;
    ImageHandle image;
    std::vector<std::uint8_t> pixels;
    std::uint64_t next_handle = 100, frames = 0, allocations = 0;
    // Marker square in content texels for this camera and extent.
    std::array<double, 4> marker_box(const Camera& camera) const {
        const double side = std::min(extent.width, extent.height) * 0.25 * camera.zoom / 100.0;
        const double x = extent.width * (0.5 + 0.35 * std::sin(camera.yaw)), y = extent.height * 0.5;
        return {x - side / 2, y - side / 2, x + side / 2, y + side / 2};
    }
    // Reallocates when the request's extent changed. The old image must be unbound first, which the backend
    // allows only after the last frame that sampled it retired.
    void prepare(const ExternalTextureRequest& request, CpuFrameCapture& backend) {
        if (request.extent == extent && image.value) return;
        if (image.value) require(backend.unbind_image(image).empty(), "Retired producer image must unbind");
        extent = request.extent;
        image = ImageHandle{next_handle++};
        pixels.assign(std::size_t(extent.width) * extent.height * 4, 0);
        ++allocations;
    }
    void render(const Camera& camera, CpuFrameCapture& backend) {
        const auto box = marker_box(camera);
        for (std::uint32_t y = 0; y < extent.height; ++y)
            for (std::uint32_t x = 0; x < extent.width; ++x) {
                const double cx = x + 0.5, cy = y + 0.5;
                Texel color = y * 3 >= extent.height * 2 ? ground : sky;
                if (cx >= box[0] && cx < box[2] && cy >= box[1] && cy < box[3]) color = marker;
                std::copy(color.begin(), color.end(), pixels.begin() + (std::size_t(y) * extent.width + x) * 4);
            }
        // CpuFrameCapture completes and retires each capture synchronously, so the same image can be rebound
        // for the next frame. A GPU host keeps one image per frame in flight instead.
        (void)backend.unbind_image(image);
        require(backend.bind_image(image, {{extent.width, extent.height}, pixels}).empty(), "Producer frame binds");
        ++frames;
    }
    ExternalTexture binding() const { return {"scene", image, extent}; }
};

Texel at(const CapturedImage& image, Point logical, float scale) {
    const auto x = std::uint32_t(logical.x * scale), y = std::uint32_t(logical.y * scale);
    const auto* p = &image.pixels[(std::size_t(y) * image.extent.width + x) * 4];
    return {p[0], p[1], p[2], p[3]};
}
// The root logical point over a content texel, for checking captured pixels against the producer's scene.
Point over(const ExternalTextureRequest& request, double tx, double ty) {
    return {float(request.content.origin.x + tx / request.extent.width * request.content.size.width),
            float(request.content.origin.y + ty / request.extent.height * request.content.size.height)};
}
struct SyntheticGlyphs final : GlyphRasterizer {
    std::uint64_t face_revision(FontId font) const override { return font.value == 0 ? 1 : 0; }
    Result<GlyphBitmap> rasterize(const GlyphRasterRequest&) override {
        return {GlyphBitmap{5, 7, 0, 7, std::vector<std::uint8_t>(35, 255)}, {}};
    }
};
} // namespace

int main() {
    try {
        ui::Session session;
        Camera camera;
        Producer producer;
        const auto zoom = session.state("zoom", camera.zoom);
        const auto status = session.state("status", std::string("No frame yet"));
        const auto caption =
            session.computed("zoom-caption", [zoom] { return "Zoom " + std::to_string(zoom.read()) + "%"; });
        const auto form = SceneWindow(caption, status);
        PlaceholderTextShaper text;
        SyntheticGlyphs raster;
        GlyphCache cache(raster);
        CpuFrameCapture backend(&cache);
        Size viewport{320, 200};
        float scale = 1;
        auto view = prepare(session, form, viewport, text);
        session.publish();
        PointerDispatcher pointer;
        ExternalTextureRequest request;

        // One host frame: layout is settled, so ask what the slot needs, let the producer render at that extent,
        // then paint the UI with this frame's binding and composite it.
        auto frame = [&] {
            const auto requests = take(external_texture_requests({view.tree.get(), view.styles, &view.layout, scale}));
            require(requests.size() == 1 && requests[0].name == "scene" && requests[0].visible,
                    "The scene view must request one visible frame");
            request = requests[0];
            producer.prepare(request, backend);
            producer.render(camera, backend);
            const auto binding = producer.binding();
            PaintInput input{view.tree.get(), view.styles, &view.layout, &text};
            input.external_textures = {&binding, 1};
            const auto paint = take(build_paint_list(input));
            const auto extent = take(capture_extent(viewport, scale));
            return take(backend.capture({producer.frames, viewport, scale, extent, &paint}));
        };
        auto refresh = [&] {
            session.update([&] {
                zoom.write(camera.zoom);
                status.write("Frame " + std::to_string(producer.frames + 1) + " - " +
                             std::to_string(producer.extent.width) + "x" + std::to_string(producer.extent.height) +
                             " px");
            });
            auto candidate = prepare(session, form, viewport, text);
            session.publish();
            view = std::move(candidate);
            (void)take(pointer.refresh(view.hit()));
        };
        // Checks the captured view against the producer's scene: marker center, sky and the overlay above it.
        auto verify = [&](const CapturedImage& image, const char* message) {
            const auto box = producer.marker_box(camera);
            require(at(image, over(request, (box[0] + box[2]) / 2, (box[1] + box[3]) / 2), scale) == marker, message);
            require(at(image, over(request, 2, 2), scale) == sky, "Sky shows in the view's corner");
            require(at(image, over(request, 2, request.extent.height - 2.0), scale) == ground, "Ground shows");
            const auto tools = view.bounds("zoom-in");
            require(at(image, {tools.origin.x + 2, tools.origin.y + 2}, scale) != sky,
                    "The toolbar paints above the producer frame");
        };

        auto image = frame();
        require(request.content == Rect{view.bounds("view").origin, view.bounds("view").size} &&
                    request.extent == TextureExtent{320, std::uint32_t(std::ceil(request.content.size.height))},
                "At scale 1 the producer renders one texel per logical unit of the view");
        verify(image, "The initial marker shows at the view center");
        const auto semantic = take(build_semantic_tree({view.tree.get(), view.styles, &view.layout}));
        const auto entry = std::find_if(semantic.nodes.begin(), semantic.nodes.end(),
                                        [](const SemanticNode& node) { return node.id == "view"; });
        require(entry != semantic.nodes.end() && entry->role == SemanticRole::image && entry->name == "Scene view",
                "The view is a named image for assistive technology and agents");

        // Toolbar click: Kumihimo routes it to the overlay control, never to the producer underneath.
        const auto zoom_in = view.bounds("zoom-in");
        const Point press{zoom_in.origin.x + 4, zoom_in.origin.y + 4};
        require(take(hit_test(view.hit(), press)).target == view.node("zoom-in"), "The overlay owns its pixels");
        (void)take(pointer.dispatch(view.hit(), {1us, PointerDown{{1}, press}}));
        const auto clicked = take(pointer.dispatch(view.hit(), {2us, PointerUp{{1}, press}}));
        require(clicked.actions.size() == 1 && clicked.actions[0].action == "view.zoom", "Zoom in is requested");
        camera.zoom += 25;
        refresh();
        const auto before = producer.marker_box({camera.yaw, 100});
        image = frame();
        verify(image, "The zoomed marker shows");
        require(at(image, over(request, before[2] + 2, (before[1] + before[3]) / 2), scale) == marker,
                "Zooming grows the producer's marker");
        require(view.tree->get(view.node("zoom"))->properties.at("text") == Property{std::string("Zoom 125%")},
                "The overlay caption follows host state");

        // Camera drag: a press that hits the view itself goes to the producer, in its own texel coordinates.
        const Point start = over(request, request.extent.width / 2.0, request.extent.height / 2.0);
        const Point end{start.x + 40, start.y};
        require(take(hit_test(view.hit(), start)).target == view.node("view"), "The scene area hits the view");
        const auto from = external_texture_texel(request, producer.binding(), start);
        const auto to = external_texture_texel(request, producer.binding(), end);
        require(from && to && std::abs(from->x - request.extent.width / 2.f) < 1e-3f,
                "The press maps to the frame's center texel");
        camera.yaw += (to->x - from->x) / request.extent.width * 3.14159265358979;
        refresh();
        image = frame();
        verify(image, "The orbited marker shows");
        require(at(image, start, scale) == sky, "Orbiting moves the marker off the view's center");

        // Resize and a DPI change: the request's extent follows, and the producer reallocates once.
        viewport = {240, 160};
        scale = 1.5f;
        refresh();
        const auto allocations = producer.allocations;
        image = frame();
        require(producer.allocations == allocations + 1 &&
                    request.extent == TextureExtent{std::uint32_t(std::ceil(request.content.size.width * 1.5)),
                                                    std::uint32_t(std::ceil(request.content.size.height * 1.5))},
                "A new size reallocates the producer at the physical extent");
        verify(image, "The marker shows after resize and scale change");
        image = frame();
        require(producer.allocations == allocations + 1, "An unchanged extent reuses the producer image");
        refresh();
        require(view.tree->get(view.node("status"))->properties.at("text") ==
                    Property{"Frame " + std::to_string(producer.frames + 1) + " - " +
                             std::to_string(producer.extent.width) + "x" + std::to_string(producer.extent.height) +
                             " px"},
                "The status line reports the producer's frame");
        std::cout << "External texture: " << producer.frames << " producer frames, " << producer.allocations
                  << " allocations; overlay zoom, camera drag, resize and scale change passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
