#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/external_texture.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/semantics/semantic_snapshot.hpp>
#include <kumihimo/ui/authoring.hpp>
#include "../../src/detail/paint_pass.hpp"
#include "../check.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;
namespace ui = kumihimo::authoring;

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

bool near(float a, float b) { return std::abs(a - b) < 1e-4f; }
bool near(Rect a, Rect b) {
    return near(a.origin.x, b.origin.x) && near(a.origin.y, b.origin.y) && near(a.size.width, b.size.width) &&
           near(a.size.height, b.size.height);
}

UiNode viewport(std::string slot, std::optional<std::string> fit = {}) {
    UiNode node;
    node.id = "view";
    node.properties["external_texture"] = std::move(slot);
    if (fit) node.properties["external_texture_fit"] = *fit;
    return node;
}

// A root Box with one external texture child at (10, 20) with a 40x20 content box inside 2 units of padding.
struct Fixture {
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    mutable PlaceholderTextShaper text;
    LayoutResult layout;
    explicit Fixture(UiNode child, Size viewport_size = {100, 80}) {
        UiDocument document;
        document.root.children.push_back(std::move(child));
        tree = take(UiTree::create(document));
        styles.resize(tree->size());
        styles[0].direction = FlexDirection::column;
        styles[0].padding = {20, 0, 0, 10};
        styles[0].align = Align::start;
        auto& view = styles[1];
        view.width = Dimension::points(44);
        view.height = Dimension::points(24);
        view.padding = {2, 2, 2, 2};
        view.background = Color{0, 0, 1, 1};
        relayout(viewport_size);
    }
    void relayout(Size viewport_size = {100, 80}) {
        layout = take(compute_layout({tree.get(), styles, viewport_size, &text}));
    }
    PaintInput paint(std::span<const ExternalTexture> textures) const {
        PaintInput input{tree.get(), styles, &layout, &text};
        input.external_textures = textures;
        return input;
    }
    ExternalTextureInput requests(float scale = 1) const { return {tree.get(), styles, &layout, scale}; }
};

std::vector<DrawImage> images(const UiDrawList& list) {
    std::vector<DrawImage> result;
    for (const auto& command : list.commands)
        if (const auto* image = std::get_if<DrawImage>(&command)) result.push_back(*image);
    return result;
}

void document_vocabulary() {
    const auto validate_root = [](UiNode node) {
        UiDocument document;
        document.root.children.push_back(std::move(node));
        return validate(document);
    };
    check(validate_root(viewport("scene")).empty(), "A named external texture validates");
    check(validate_root(viewport("scene", "contain")).empty() && validate_root(viewport("scene", "cover")).empty(),
          "contain and cover validate");
    check(has(validate_root(viewport("scene", "stretch")), "external_texture_fit",
              "/root/children/0/properties/external_texture_fit"),
          "Unknown fit rejects");
    check(has(validate_root(viewport("")), "invalid_identifier", "/root/children/0/properties/external_texture"),
          "Empty slot name rejects");
    auto marked = viewport("scene");
    marked.properties["separator"] = true;
    check(has(validate_root(marked), "external_texture", "/root/children/0/properties/external_texture"),
          "Another role marker rejects");
    auto edit = viewport("scene");
    edit.properties["collection_role"] = std::string("list");
    check(has(validate_root(edit), "external_texture", "/root/children/0/properties/external_texture"),
          "A collection role rejects");
    UiNode text;
    text.kind = NodeKind::text;
    text.properties["text"] = std::string("x");
    text.properties["external_texture"] = std::string("scene");
    check(has(validate_root(text), "unknown_property", "/root/children/0/properties/external_texture"),
          "Text nodes take no external texture");

    UiDocument document;
    document.root.children.push_back(viewport("scene", "cover"));
    const auto saved = take(save_document(document));
    check(saved.find("\"external_texture\":\"scene\"") != std::string::npos &&
              saved.find("\"external_texture_fit\":\"cover\"") != std::string::npos,
          "Properties encode as ordinary strings");
    check(take(load_document(saved)) == document, "Properties round trip");
    UiDocument plain;
    plain.root.children.push_back(viewport("scene"));
    check(take(save_document(plain)).find("external_texture_fit") == std::string::npos,
          "The fill default is not materialized");
}

void binding_validation() {
    Fixture f(viewport("scene"));
    const std::vector<ExternalTexture> invalid{
        {"", ImageHandle{1}, {4, 4}},
        {"zero", ImageHandle{}, {0, 4}, {{0.5f, 0}, {0.75f, 1}}},
        {"scene", ImageHandle{2}, {4, 4}},
        {"scene", ImageHandle{3}, {4, 4}},
    };
    const auto result = build_paint_list(f.paint(invalid));
    check(!result, "Invalid bindings reject paint");
    const auto& d = result.diagnostics;
    check(has(d, "invalid_identifier", "/external_textures/0/name") &&
              has(d, "invalid_handle", "/external_textures/1/image") &&
              has(d, "out_of_range", "/external_textures/1/size/width") &&
              has(d, "out_of_range", "/external_textures/1/source/size/width") &&
              has(d, "duplicate_texture", "/external_textures/3/name") &&
              !has(d, "duplicate_texture", "/external_textures/2/name"),
          "Each binding error is located");
    const ExternalTexture unused{"elsewhere", ImageHandle{9}, {4, 4}};
    check(static_cast<bool>(build_paint_list(f.paint({&unused, 1}))), "Unreferenced bindings are accepted");
}

void paint_placement() {
    const Rect content{{12, 22}, {40, 20}};
    {
        Fixture f(viewport("scene"));
        check(images(take(build_paint_list(f.paint({})))).empty(), "An unbound slot paints only the Box");
        const ExternalTexture texture{"scene", ImageHandle{7}, {80, 40}};
        const auto list = take(build_paint_list(f.paint({&texture, 1})));
        const auto drawn = images(list);
        check(drawn.size() == 1 && drawn[0].image == ImageHandle{7} && drawn[0].rect == content &&
                  drawn[0].source == texture.source && drawn[0].tint == Color{1, 1, 1, 1},
              "Fill stretches the image over the content box");
        check(std::holds_alternative<DrawRect>(list.commands[0]) && std::holds_alternative<DrawImage>(list.commands[1]),
              "The image paints above the background");
        check(validate(list).empty(), "Paint stays a valid draw list");
    }
    {
        Fixture f(viewport("scene", "contain"));
        const ExternalTexture square{"scene", ImageHandle{7}, {10, 10}};
        const auto drawn = images(take(build_paint_list(f.paint({&square, 1}))));
        check(drawn.size() == 1 && near(drawn[0].rect, {{22, 22}, {20, 20}}) && drawn[0].source == square.source,
              "Contain letterboxes a square image in a wide box");
    }
    {
        Fixture f(viewport("scene", "cover"));
        const ExternalTexture square{"scene", ImageHandle{7}, {10, 10}};
        const auto drawn = images(take(build_paint_list(f.paint({&square, 1}))));
        check(drawn.size() == 1 && drawn[0].rect == content && near(drawn[0].source, {{0, 0.25f}, {1, 0.5f}}),
              "Cover crops a square image to the box aspect");
    }
    {
        // A pooled 200x100 target whose top-left quarter holds a 100x50 frame.
        const ExternalTexture pooled{"scene", ImageHandle{7}, {200, 100}, {{0, 0}, {0.5f, 0.5f}}};
        const auto placed = place_external_texture(content, ExternalTextureFit::cover, pooled);
        check(placed && placed->destination == content && near(placed->source, {{0, 0}, {0.5f, 0.5f}}),
              "Fit uses the source region's texels, not the whole image");
        check(!place_external_texture({{0, 0}, {0, 5}}, ExternalTextureFit::fill, pooled),
              "An empty content box places nothing");
    }
    {
        Fixture f(viewport("scene"));
        f.styles[1].opacity = 0.5f;
        const ExternalTexture texture{"scene", ImageHandle{7}, {4, 4}};
        auto drawn = images(take(build_paint_list(f.paint({&texture, 1}))));
        check(drawn.size() == 1 && drawn[0].tint == Color{1, 1, 1, 0.5f}, "Opacity fades the image tint");
        f.styles[1].opacity = 1;
        f.styles[1].visibility = Visibility::hidden;
        f.relayout();
        check(images(take(build_paint_list(f.paint({&texture, 1})))).empty(), "A hidden Box paints no image");
    }
}

void requests_and_texels() {
    Fixture f(viewport("scene", "contain"));
    auto requests = take(external_texture_requests(f.requests(1.5f)));
    check(requests.size() == 1 && requests[0].node == *f.tree->find("view") && requests[0].name == "scene" &&
              requests[0].fit == ExternalTextureFit::contain && requests[0].content == Rect{{12, 22}, {40, 20}} &&
              requests[0].extent == TextureExtent{60, 30} && requests[0].visible,
          "A request reports the content box, fit and physical extent");
    f.styles[0].height = Dimension::points(10);
    f.styles[0].overflow = Overflow::clip;
    f.relayout();
    check(!take(external_texture_requests(f.requests()))[0].visible, "A clipped-out content box is not visible");
    f.styles[0].height = {};
    f.styles[0].overflow = Overflow::visible;
    f.relayout();
    f.styles[0].opacity = 0;
    f.relayout();
    check(!take(external_texture_requests(f.requests()))[0].visible, "Zero ancestor opacity is not visible");
    f.styles[0].opacity = 1;
    f.relayout();
    check(has(external_texture_requests(f.requests(0)).diagnostics, "out_of_range", "/device_scale"),
          "A nonpositive scale rejects");
    check(has(external_texture_requests(f.requests(3e38f)).diagnostics, "out_of_range", "/nodes/1/extent"),
          "An extent beyond 32 bits rejects");

    // Contain draws a 20x20 square at (22, 22) from a 10x10 image: one texel per two logical units.
    const ExternalTexture square{"scene", ImageHandle{7}, {10, 10}};
    const auto& request = requests[0];
    const auto center = external_texture_texel(request, square, {32, 32});
    check(center && near(center->x, 5) && near(center->y, 5), "The destination center maps to the texel center");
    const auto corner = external_texture_texel(request, square, {22, 22});
    check(corner && near(corner->x, 0) && near(corner->y, 0), "The top left maps to texel origin");
    check(!external_texture_texel(request, square, {15, 30}), "Letterbox area maps to no texel");
    check(!external_texture_texel(request, square, {42, 30}), "The destination's right edge is exclusive");
    const ExternalTexture pooled{"scene", ImageHandle{7}, {40, 40}, {{0.5f, 0.5f}, {0.25f, 0.25f}}};
    const auto offset = external_texture_texel(request, pooled, {42 - 1e-3f, 42 - 1e-3f});
    check(offset && std::abs(offset->x - 10) < 1e-2f && std::abs(offset->y - 10) < 1e-2f,
          "Texels are relative to the source region");
}

void authoring_and_semantics() {
    ui::Session session;
    const ValidationContext actions{{"zoom"}};
    auto authored = take(session.lower(
        ui::Column({ui::ExternalTextureView(
            "Scene view", "scene", {ui::Button("Zoom", "zoom", {.node = {.id = "zoom"}})},
            {.node = {.id = "view", .style = {.width = Dimension::points(80), .height = Dimension::points(40)}},
             .fit = ExternalTextureFit::cover})}),
        actions));
    const auto& view = authored.document.root.children[0];
    check(view.id == "view" && view.properties.at("external_texture") == Property{std::string("scene")} &&
              view.properties.at("external_texture_fit") == Property{std::string("cover")} &&
              view.properties.at("labelled_by") == Property{NodeReference{"view-title"}} && view.children.size() == 2 &&
              view.children[0].id == "view-title",
          "ExternalTextureView lowers to a labelled slot Box with its overlay");
    auto tree = take(UiTree::create(authored.document, actions));
    const StyleSheet sheet;
    auto styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles}));
    check(styles[tree->find("view")->index].display == Display::stack, "The view stacks its overlay");
    PlaceholderTextShaper text;
    auto layout = take(compute_layout({tree.get(), styles, {200, 100}, &text}));
    const auto semantic = take(build_semantic_tree({tree.get(), styles, &layout}));
    const auto image = std::find_if(semantic.nodes.begin(), semantic.nodes.end(),
                                    [](const SemanticNode& node) { return node.id == "view"; });
    check(image != semantic.nodes.end() && image->role == SemanticRole::image && image->name == "Scene view" &&
              image->name_source == NameSource::relationship && image->actions.empty(),
          "The view projects a named image entry");
    const auto zoom = std::find_if(semantic.nodes.begin(), semantic.nodes.end(),
                                   [](const SemanticNode& node) { return node.id == "zoom"; });
    check(zoom != semantic.nodes.end() && zoom->role == SemanticRole::button &&
              semantic.nodes[zoom->parent].id == "view",
          "Overlay controls stay separate entries under the image");
    const auto snapshot = take(capture_semantics({tree.get(), styles, &layout}, 1));
    const auto saved = take(save_semantics(snapshot));
    check(saved.find("\"role\":\"image\"") != std::string::npos && take(load_semantics(saved)) == snapshot,
          "The image role round trips in Semantic JSON");

    check(has(session.lower(ui::Column({ui::ExternalTextureView("Scene", "scene")})).diagnostics, "external_texture_id",
              "/root/children/0"),
          "The view requires an ID");
    check(has(session.lower(ui::Column({ui::ExternalTextureView("", "scene", {}, {.node = {.id = "v"}})})).diagnostics,
              "external_texture_label", "/root/children/0"),
          "The view requires a label");
}

// End to end through the CPU reference backend: the host renders a frame at the requested extent, binds it and the
// pixels inside the content box are the host's.
void cpu_frame() {
    Fixture f(viewport("scene"));
    const auto request = take(external_texture_requests(f.requests(2)))[0];
    check(request.extent == TextureExtent{80, 40}, "Scale 2 doubles the extent");
    std::vector<std::uint8_t> frame(std::size_t(request.extent.width) * request.extent.height * 4);
    for (std::uint32_t y = 0; y < request.extent.height; ++y)
        for (std::uint32_t x = 0; x < request.extent.width; ++x) {
            auto* p = &frame[(std::size_t(y) * request.extent.width + x) * 4];
            const bool left = x < request.extent.width / 2;
            p[0] = left ? 255 : 0;
            p[1] = left ? 0 : 255;
            p[2] = 0;
            p[3] = 255;
        }
    CpuRenderer renderer;
    check(renderer.bind_image(ImageHandle{5}, {{request.extent.width, request.extent.height}, frame}).empty(),
          "The host frame binds");
    const ExternalTexture texture{"scene", ImageHandle{5}, request.extent};
    const auto list = take(build_paint_list(f.paint({&texture, 1})));
    std::vector<std::uint8_t> target(200 * 160 * 4);
    renderer.set_target({{200, 160}, target});
    const auto diagnostics = renderer.submit({1, {100, 80}, 2}, list);
    check(diagnostics.empty(), "The frame submits");
    const auto pixel = [&](int x, int y) { return &target[(std::size_t(y) * 200 + x) * 4]; };
    // Content spans physical x [24, 104), y [44, 84); padding shows the blue background.
    check(pixel(30, 60)[0] == 255 && pixel(30, 60)[1] == 0, "The left half shows the host's red texels");
    check(pixel(98, 60)[0] == 0 && pixel(98, 60)[1] == 255, "The right half shows the host's green texels");
    check(pixel(22, 60)[2] == 255 && pixel(22, 60)[0] == 0, "Padding shows the Box background");
    check(has(renderer.unbind_image(ImageHandle{5}), "resource_in_use", "/image"),
          "The frame stays protected until retirement");
    renderer.retire(1);
    check(renderer.unbind_image(ImageHandle{5}).empty(), "The retired frame unbinds");
}

// A binding's overlay paints over the image and under what the Box paints above it, clipped to where the image is
// drawn, in content box coordinates that external_texture_point() gives for every fit.
void overlay() {
    const DrawRect mark{{{0, 0}, {100, 100}}, {1, 1, 0, 1}};
    ExternalTexture square{"scene", ImageHandle{7}, {10, 10}};
    square.overlay.commands = {mark};
    {
        Fixture f(viewport("scene", "contain"));
        f.styles[1].border = {1, 1, 1, 1};
        f.styles[1].border_color = Color{1, 0, 0, 1};
        f.relayout();
        const auto list = take(build_paint_list(f.paint({&square, 1})));
        const auto image = std::ranges::find_if(
            list.commands, [](const DrawCommand& command) { return std::holds_alternative<DrawImage>(command); });
        check(list.commands.end() - image >= 7 && std::holds_alternative<PushTransform>(image[1]) &&
                  std::holds_alternative<PushClip>(image[2]) && image[3] == DrawCommand{mark} &&
                  std::holds_alternative<PopClip>(image[4]) && std::holds_alternative<PopTransform>(image[5]) &&
                  std::holds_alternative<DrawBorder>(image[6]) && validate(list).empty(),
              "The overlay must paint above the image and below the border");
        const auto request = take(external_texture_requests(f.requests()))[0];
        const auto& drawn = std::get<DrawImage>(*image).rect;
        const auto& clip = std::get<PushClip>(image[2]).rect;
        const auto first = external_texture_point(request, square, {0, 0}),
                   last = external_texture_point(request, square, {10, 10});
        check(first && last && near(first->x, clip.origin.x) && near(first->y, clip.origin.y) &&
                  near(last->x, clip.origin.x + clip.size.width) && near(last->y, clip.origin.y + clip.size.height) &&
                  near(clip.origin.x + request.content.origin.x, drawn.origin.x),
              "Contain must clip the overlay to the image and map its corners there");
    }
    {
        Fixture f(viewport("scene", "cover"));
        const auto request = take(external_texture_requests(f.requests()))[0];
        for (const Point at : {Point{12.5f, 22.5f}, Point{30, 31}, Point{51, 41}}) {
            const auto texel = external_texture_texel(request, square, at);
            const auto back = texel ? external_texture_point(request, square, *texel) : std::nullopt;
            check(back && near(back->x + request.content.origin.x, at.x) &&
                      near(back->y + request.content.origin.y, at.y),
                  "A texel must map back to the point over it");
        }
        const auto above = external_texture_point(request, square, {5, 0});
        check(above && above->y < 0, "A texel cover crops must map outside the image, where the clip hides it");
        f.styles[1].opacity = .5f;
        const auto list = take(build_paint_list(f.paint({&square, 1})));
        check(std::ranges::count(list.commands, DrawCommand{PushLayer{.5f}}) == 1 && validate(list).empty(),
              "The overlay must fade with its Box as one group");
    }
    {
        auto broken = square;
        broken.overlay.commands.push_back(PopClip{});
        check(!validate(broken).empty() && validate(broken).front().path.starts_with("/overlay/commands/1"),
              "An unbalanced overlay must be rejected where it is wrong");
        auto deep = square;
        for (std::size_t i = 0; i < max_draw_layer_depth; ++i)
            deep.overlay.commands.insert(deep.overlay.commands.begin(), PushLayer{});
        for (std::size_t i = 0; i < max_draw_layer_depth; ++i) deep.overlay.commands.push_back(PopLayer{});
        Fixture f(viewport("scene"));
        check(bool(build_paint_list(f.paint({&deep, 1}))), "An overlay may open every layer its Box leaves");
        f.styles[1].opacity = .5f;
        check(has(build_paint_list(f.paint({&deep, 1})).diagnostics, "layer_limit", "/nodes/1/external_texture"),
              "Layers beyond the limit must be reported at the Box");
    }
    // Pixels: the overlay covers the drawn image alone and leaves the letterboxing and the padding.
    Fixture f(viewport("scene", "contain"));
    const std::vector<std::uint8_t> texels(10 * 10 * 4, 255);
    CpuRenderer renderer;
    check(renderer.bind_image(ImageHandle{7}, {{10, 10}, texels}).empty(), "The host frame binds");
    std::vector<std::uint8_t> target(100 * 80 * 4);
    renderer.set_target({{100, 80}, target});
    check(renderer.submit({1, {100, 80}, 1}, take(build_paint_list(f.paint({&square, 1})))).empty(),
          "The overlay submits");
    const auto pixel = [&](int x, int y) { return &target[(std::size_t(y) * 100 + x) * 4]; };
    check(pixel(23, 23)[0] == 255 && pixel(23, 23)[2] == 0 && pixel(41, 41)[2] == 0 && pixel(20, 30)[2] == 255 &&
              pixel(20, 30)[0] == 0 && pixel(43, 30)[2] == 255,
          "The overlay must cover the image and nothing beside it");
}

// An image that fills a bordered box, its own or one around it, starts where the border ends at any scale, and so does
// the host's paint over it. The binding changes nothing else in the list.
void inside_borders() {
    const std::array<std::uint8_t, 4> texel{255, 0, 0, 255};
    const Color white{1, 1, 1, 1};
    ExternalTexture scene{"scene", ImageHandle{7}, {1, 1}};
    for (const bool own : {true, false})
        for (const bool marked : {false, true}) {
            scene.overlay.commands.clear();
            if (marked) scene.overlay.commands.push_back(DrawRect{{{-9, -9}, {200, 200}}, {0, 1, 0, 1}});
            auto view = viewport("scene");
            if (!own) {
                UiNode frame;
                frame.children.push_back(std::move(view));
                view = std::move(frame);
            }
            Fixture f(std::move(view));
            auto& bordered = f.styles[1];
            bordered.padding = {};
            bordered.border = {1, 1, 1, 1};
            bordered.border_color = white;
            if (!own) f.styles[2].grow = 1;
            for (int step = 0; step < 8; ++step) {
                f.styles[0].padding = {20 + step * .125f, 0, 0, 10 + step * .125f};
                f.relayout();
                const auto list = take(build_paint_list(f.paint({&scene, 1})));
                check(images(list).size() == 1 && images(list)[0].joins_border && validate(list).empty(),
                      "The image must join the border");
                auto unbound = list;
                kumihimo::detail::erase_external_textures(unbound, {&scene, 1});
                check(unbound == take(build_paint_list(f.paint({}))),
                      "Without its image the list must equal the paint of an unbound slot");
                for (const float scale : {.75f, 1.f, 1.25f, 1.5f, 1.75f, 2.5f}) {
                    CpuRenderer renderer;
                    check(renderer.bind_image(ImageHandle{7}, {{1, 1}, texel}).empty(), "The host frame binds");
                    const auto width = unsigned(100 * scale), height = unsigned(80 * scale);
                    std::vector<std::uint8_t> target(std::size_t(width) * height * 4);
                    renderer.set_target({{width, height}, target});
                    check(renderer.submit({1, {100, 80}, scale}, list).empty(), "The frame submits");
                    unsigned gaps = 0, shown = 0;
                    for (std::size_t p = 0; p < target.size(); p += 4) {
                        gaps += target[p] == 0 && target[p + 1] == 0 && target[p + 2] == 255; // The background.
                        shown += target[p + 2] == 0 && target[p + (marked ? 1 : 0)] == 255;
                    }
                    check(gaps == 0 && shown > 0, "No background may show between a border and the image");
                }
            }
        }
    // Padding keeps the image off the border, and a border that does not show has no pixels to meet.
    Fixture f(viewport("scene"));
    const auto pushes = [&] {
        return std::ranges::count_if(take(build_paint_list(f.paint({&scene, 1}))).commands,
                                     [](const DrawCommand& c) { return std::holds_alternative<PushBorderBox>(c); });
    };
    f.styles[1].border = {1, 1, 1, 1};
    f.styles[1].border_color = white;
    f.relayout();
    check(pushes() == 0, "An image apart from the border needs no border box");
    f.styles[1].padding = {};
    f.relayout();
    check(pushes() == 1, "An image that meets the border needs its border box");
    f.styles[1].border_color = {};
    check(pushes() == 0, "A border that does not show needs no border box");
}

// A frame of the requested extent shows one texel on each device pixel, unblended by the renderer's linear sampling,
// wherever its box lies between pixels and with or without borders that meet it, and the texel functions agree.
void whole_texels() {
    const Color white{1, 1, 1, 1};
    unsigned shorter = 0, whole = 0;
    for (const std::string fit : {"fill", "cover"})
        for (const int bordered : {0, 1, 2}) {       // None, its own, or its own in one around it.
            if (bordered && fit != "fill") continue; // Cover keeps the aspect ratio of the box without the border.
            auto view = viewport("scene", fit);
            if (bordered == 2) {
                UiNode frame;
                frame.children.push_back(std::move(view));
                view = std::move(frame);
            }
            Fixture f(std::move(view));
            for (std::size_t i = 1; i < f.styles.size(); ++i) {
                f.styles[i].padding = {};
                f.styles[i].background = Color{0, 0, 1, 1};
                if (!bordered) continue;
                f.styles[i].border = {1, 1, 1, 1};
                f.styles[i].border_color = white;
            }
            f.styles[1].width = Dimension::points(33.6f);
            f.styles[1].height = Dimension::points(19.640625f);
            if (bordered == 2) f.styles[2].grow = 1;
            for (int step = 0; step < 9; ++step) {
                f.styles[0].padding = {5 + step * .171875f, 0, 0, 10 + step * .109375f};
                f.relayout();
                for (const float scale : {1.f, 1.25f, 1.5f, 2.f, 2.25f}) {
                    const auto request = take(external_texture_requests(f.requests(scale)))[0];
                    const auto extent = request.extent;
                    check(request.pixels.size.width <= extent.width && request.pixels.size.width + 1 >= extent.width &&
                              request.pixels.size.height <= extent.height &&
                              request.pixels.size.height + 1 >= extent.height,
                          "The extent must hold every pixel the image can cover, with at most one to spare");
                    if (!bordered)
                        check(extent.width == std::ceil(double(request.content.size.width) * scale) &&
                                  extent.height == std::ceil(double(request.content.size.height) * scale),
                              "Without a border the extent is that of the content box");
                    std::vector<std::uint8_t> frame;
                    for (std::uint32_t y = 0; y < extent.height; ++y)
                        for (std::uint32_t x = 0; x < extent.width; ++x)
                            frame.insert(frame.end(), {std::uint8_t(x * 2 + 1), std::uint8_t(y * 4 + 1), 0, 255});
                    const ExternalTexture texture{"scene", ImageHandle{7}, extent};
                    CpuRenderer renderer;
                    check(renderer.bind_image(ImageHandle{7}, {{extent.width, extent.height}, frame}).empty(),
                          "The host frame binds");
                    const auto width = unsigned(100 * scale), height = unsigned(80 * scale);
                    std::vector<std::uint8_t> target(std::size_t(width) * height * 4);
                    renderer.set_target({{width, height}, target});
                    const auto list = take(build_paint_list(f.paint({&texture, 1})));
                    check(renderer.submit({1, {100, 80}, scale}, list).empty(), "The frame submits");
                    int first_x = -1, first_y = -1, last_x = -1, last_y = -1;
                    for (unsigned y = 0; y < height; ++y)
                        for (unsigned x = 0; x < width; ++x) {
                            const auto* p = &target[(std::size_t(y) * width + x) * 4];
                            const auto texel =
                                external_texture_texel(request, texture, {(x + .5f) / scale, (y + .5f) / scale});
                            const bool drawn = p[3] == 255 && p[2] == 0;
                            check(drawn == texel.has_value(), "The texel functions must know every pixel drawn");
                            if (!drawn) continue;
                            const int u = int(std::floor(texel->x)), v = int(std::floor(texel->y));
                            check(p[0] == u * 2 + 1 && p[1] == v * 4 + 1, "A pixel must show one texel, unblended");
                            if (first_x < 0) first_x = u - int(x), first_y = v - int(y);
                            check(u - int(x) == first_x && v - int(y) == first_y,
                                  "No texel may be skipped or repeated");
                            last_x = u, last_y = v;
                            const auto at = external_texture_point(request, texture, {u + .5f, v + .5f});
                            check(at && std::abs((at->x + request.content.origin.x) * scale - x - .5f) < 1e-2f &&
                                      std::abs((at->y + request.content.origin.y) * scale - y - .5f) < 1e-2f,
                                  "A texel must map back to the pixel that shows it");
                        }
                    check(last_x + 2 >= int(extent.width) && last_y + 2 >= int(extent.height),
                          "At most one row or column of the frame may be left out");
                    (last_x + 1 == int(extent.width) && last_y + 1 == int(extent.height) ? whole : shorter) += 1;
                }
            }
        }
    check(shorter > 0 && whole > 0, "The places must cover frames shown whole and with a line left out");
}

// The box of issue 688: 720 rows of texels over 719.640625 rows of pixels.
void fractional_viewport() {
    ExternalTextureRequest request;
    request.content = {{408, 54.71875f}, {1280, 719.640625f}};
    const auto rows = [&](const ExternalTexture& texture) {
        std::vector<int> found;
        for (int y = 0; y < 800; ++y)
            if (const auto texel = external_texture_texel(request, texture, {500, y + .5f}))
                found.push_back(int(texel->y));
        return found;
    };
    ExternalTexture texture{"viewport", ImageHandle{1}, {1280, 720}};
    auto shown = rows(texture);
    check(shown.size() == 719 || shown.size() == 720, "Every pixel row must show a texel");
    for (std::size_t i = 0; i < shown.size(); ++i) check(shown[i] == int(i), "The rows must follow one another");
    // In a pooled image, and with the source a host cropped itself while images were stretched.
    texture.size = {2048, 1024};
    texture.source = {{.25f, .125f}, {1280.f / 2048, 720.f / 1024}};
    check(rows(texture) == shown, "A pooled frame must show the same rows");
    texture = {"viewport", ImageHandle{1}, {1280, 720}, {{0, 0}, {1, 719.640625f / 720}}};
    check(rows(texture) == shown, "A cropped source must show the same rows");
    // An image of another size is stretched as before.
    texture = {"viewport", ImageHandle{1}, {640, 360}};
    const auto placed = place_external_texture(request, texture);
    check(placed && placed->destination == request.content && placed->source == texture.source,
          "An image of another size fills the content box");
}

} // namespace

int main() {
    try {
        document_vocabulary();
        binding_validation();
        paint_placement();
        requests_and_texels();
        authoring_and_semantics();
        cpu_frame();
        overlay();
        inside_borders();
        whole_texels();
        fractional_viewport();
        std::cout << "External texture vocabulary, binding, placement, requests, texels, semantics, CPU frame, overlay "
                     "and border checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
