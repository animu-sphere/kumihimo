#include <kumihimo/input/focus.hpp>
#include <kumihimo/input/modal.hpp>
#include <kumihimo/input/popup.hpp>
#include <kumihimo/inspection/inspection.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/semantics/semantics.hpp>
#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/ui/serialization.hpp>
#include "../check.hpp"
#include <array>
#include <functional>
#include <iostream>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;
using namespace std::chrono_literals;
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
const ValidationContext actions{{"open", "dark", "light", "after", "save", "cancel", "confirm", "inner"}};
constexpr Color blue{0, 0, 1, 1};

struct Fixture {
    ui::Session session;
    UiDocument document;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutResult layout;
    Size viewport{200, 150};
    std::vector<Point> offsets;

    void build(const ui::Element& form, const std::function<void(UiDocument&)>& edit = {}) {
        auto authored = take(session.lower(form, actions));
        document = authored.document;
        if (edit) edit(document);
        tree = take(UiTree::create(document, actions));
        const StyleSheet sheet;
        styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles}));
        offsets.clear();
        recompute();
    }
    void recompute() { layout = take(compute_layout({tree.get(), styles, viewport, &text, offsets})); }
    HitTestInput hit() const { return {tree.get(), styles, &layout}; }
    NodeHandle node(const char* id) const { return *tree->find(id); }
    std::size_t index(const char* id) const {
        for (std::size_t i = 0; i < layout.boxes.size(); ++i)
            if (layout.boxes[i].node == node(id)) return i;
        return layout.boxes.size();
    }
    const LayoutBox* box(const char* id) const {
        const auto at = index(id);
        return at == layout.boxes.size() ? nullptr : &layout.boxes[at];
    }
    std::array<std::uint8_t, 4> pixel(Point at) {
        for (auto& style : styles) style.color.a = 0;
        const auto paint = take(build_paint_list({tree.get(), styles, &layout, &text}));
        CpuFrameCapture frames;
        const auto image = take(frames.capture({0, viewport, 1, take(capture_extent(viewport, 1)), &paint}));
        const auto offset = (static_cast<std::size_t>(at.y) * static_cast<std::size_t>(viewport.width) +
                             static_cast<std::size_t>(at.x)) *
                            4;
        return {image.pixels[offset], image.pixels[offset + 1], image.pixels[offset + 2], image.pixels[offset + 3]};
    }
    // Whether `target` is the node with `id` or lies inside it, such as a button's label Text.
    bool inside(const char* id, std::optional<NodeHandle> target) const {
        if (!target) return false;
        const std::function<std::uint32_t(const UiNode&)> size = [&](const UiNode& item) {
            std::uint32_t total = 1;
            for (const auto& child : item.children) total += size(child);
            return total;
        };
        const auto at = node(id);
        return target->index >= at.index && target->index - at.index < size(*tree->get(at));
    }
    bool hits(const char* id, Point point) const { return inside(id, take(hit_test(hit(), point)).target); }
    std::optional<std::size_t> semantic(const SemanticTree& semantics, const char* id) const {
        for (std::size_t i = 0; i < semantics.nodes.size(); ++i)
            if (semantics.nodes[i].node == node(id)) return i;
        return std::nullopt;
    }
};

ui::Element button(const char* label, const char* action, const char* id, float height = 20) {
    return ui::Button(label, action, {.node = {.id = id, .style = {.height = Dimension::points(height)}}});
}

// The popup is declared inside the clipped scroll area, beside its trigger.
ui::Element scrolled_popup(bool open) {
    return ui::Column(
        {ui::ScrollView(
             {ui::Button("Theme", "open",
                         {.node = {.id = "trigger",
                                   .style = {.width = Dimension::points(40),
                                             .height = Dimension::points(20),
                                             .margin = Edges{20, 0, 0, 0}}}}),
              ui::Popup("trigger", {button("Dark", "dark", "dark"), button("Light", "light", "light")},
                        {.node = {.id = "menu", .style = {.width = Dimension::points(60), .background = blue}},
                         .open = open}),
              ui::Column({}, {.style = {.height = Dimension::points(200)}})},
             {.id = "scroll", .style = {.width = Dimension::points(120), .height = Dimension::points(50)}}),
         button("After", "after", "after")});
}

void popup_escapes_a_scroll_clip() {
    Fixture f;
    f.build(scrolled_popup(true));
    check(validate(f.hit()).empty(), "A popup declared inside a scroll area must give a coherent snapshot");
    const auto* menu = f.box("menu");
    check(menu && menu->border_box == Rect{{0, 44}, {60, 40}} && menu->parent == 0 && !menu->clip,
          "The popup must sit below its trigger as a child of the root box, outside the scroll clip");
    check(f.box("trigger")->clip == Rect{{0, 0}, {120, 50}} && f.box("dark")->clip == menu->border_box,
          "The popup's content is clipped by the popup alone, not by the scroll area");
    check(f.box("after")->border_box.origin.y == 50 && f.box("scroll")->scroll->extent.height == 240,
          "The popup must take no flow space or scroll extent where it is declared");
    check(f.index("menu") > f.index("after") && f.index("dark") == f.index("menu") + 1,
          "Boxes follow presentation order: the popup's subtree after the ordinary content");
    check(f.hits("light", {10, 74}), "The popup must take the hit beyond the scroll clip, above the content under it");
    check(f.pixel({50, 80}) == std::array<std::uint8_t, 4>{0, 0, 255, 255},
          "CPU paint must agree with the hit beyond the clip");

    PopupDispatcher popup("menu");
    const auto opened = take(popup.refresh(f.hit()));
    check(opened.focus == f.node("dark"), "Opening must focus the popup's first control");
    FocusDispatcher focus;
    take(focus.focus(f.hit(), f.node("dark")));
    check(take(focus.dispatch(f.hit(), {1ms, FocusPrevious{}})).focused == f.node("trigger"),
          "Tab order is tree preorder: before the popup's first control comes its trigger");
    take(focus.focus(f.hit(), f.node("light")));
    check(take(focus.dispatch(f.hit(), {2ms, FocusNext{}})).focused == f.node("after"),
          "After the popup's last control comes the content following its declaration");
    const auto inside = take(popup.dispatch(f.hit(), {3ms, PointerDown{{}, {10, 74}}}));
    check(!inside.dismiss && !inside.consumed, "A press inside the presented popup must not dismiss it");
    const auto outside = take(popup.dispatch(f.hit(), {4ms, PointerDown{{}, {150, 120}}}));
    check(outside.dismiss && outside.consumed && outside.focus == f.node("trigger"),
          "A press outside must dismiss and return focus to the trigger");

    const auto semantics = take(build_semantic_tree({f.tree.get(), f.styles, &f.layout}));
    const auto dark = f.semantic(semantics, "dark");
    const auto after = f.semantic(semantics, "after");
    const auto trigger = f.semantic(semantics, "trigger");
    check(dark && after && trigger && *trigger < *dark && *dark < *after && semantics.nodes[*dark].enabled &&
              semantics.nodes[*dark].layout_box == f.index("dark"),
          "Semantic entries keep the popup at its declaration, with presented bounds");

    f.offsets.resize(f.tree->size());
    f.offsets[f.node("scroll").index] = {0, 10};
    f.recompute();
    check(f.box("menu")->border_box.origin == Point{0, 34}, "The popup must follow its scrolled trigger");
    f.offsets[f.node("scroll").index] = {0, 40};
    f.recompute();
    check(!f.box("menu") && !f.box("dark") && validate(f.hit()).empty(),
          "A fully clipped trigger must suppress the popup with a coherent snapshot");
    f.build(scrolled_popup(false));
    check(!f.box("menu") && validate(f.hit()).empty(), "A closed popup must have no boxes");
}

void portal_escapes_its_declaration() {
    Fixture f;
    const auto form = ui::Column(
        {ui::Column(
             {ui::Portal({ui::Text("Saved", {.id = "saved"})}, {.id = "toast",
                                                                .style = {.width = Dimension::points(50),
                                                                          .height = Dimension::points(20),
                                                                          .background = blue,
                                                                          .right = std::optional<float>(10.f),
                                                                          .bottom = std::optional<float>(10.f)}}),
              ui::Portal({},
                         {.id = "corner", .style = {.width = Dimension::points(10), .height = Dimension::points(10)}})},
             {.id = "faded",
              .style = {.overflow = Overflow::clip,
                        .width = Dimension::points(20),
                        .height = Dimension::points(20),
                        .opacity = 0.5f,
                        .color = Color{0, 1, 0, 1},
                        .transform = BoxTransform{{30, 0}, {1, 1}}}}),
         ui::Column({ui::Portal({button("Save", "save", "save")}, {.id = "locked-layer"})}, {.id = "locked"}),
         button("After", "after", "after")});
    f.build(form, [](UiDocument& document) { document.root.children[1].properties["disabled"] = true; });
    check(validate(f.hit()).empty(), "Portals below the root must give a coherent snapshot");
    const auto* toast = f.box("toast");
    check(toast && toast->border_box == Rect{{140, 120}, {50, 20}} && toast->parent == 0 && !toast->clip &&
              toast->transform == BoxTransform{},
          "A Portal sits against the root boundary by its offsets, outside its declaration's clip and transform");
    check(f.box("corner")->border_box.origin == Point{0, 0}, "A Portal without offsets starts at the top-left corner");
    check(f.box("faded")->border_box.size == Size{20, 20} && f.box("after")->border_box.origin.y == 20,
          "Portals take no space where they are declared");
    check(f.styles[f.node("saved").index].color == Color{0, 1, 0, 1},
          "Inherited style follows the declaration rather than the presentation");
    check(f.pixel({160, 130}) == std::array<std::uint8_t, 4>{0, 0, 255, 255},
          "A Portal paints at full opacity outside its faded declaration");
    check(!f.hits("save", f.box("save")->border_box.origin),
          "A Portal declared in disabled content is disabled with it");
    const auto semantics = take(build_semantic_tree({f.tree.get(), f.styles, &f.layout}));
    const auto save = f.semantic(semantics, "save");
    check(save && !semantics.nodes[*save].enabled && semantics.nodes[*save].actions.empty(),
          "Semantic observations report the inherited disabled state");
}

// The Dialog is declared before the content and an open popup; it stays above them and holds a Portal.
ui::Element early_dialog() {
    return ui::Column({ui::Column({ui::Dialog("Confirm?",
                                              {button("Cancel", "cancel", "cancel"),
                                               ui::Portal({button("Inner", "inner", "inner")},
                                                          {.id = "inner-layer",
                                                           .style = {.width = Dimension::points(40),
                                                                     .height = Dimension::points(20),
                                                                     .background = blue,
                                                                     .left = std::optional<float>(5.f),
                                                                     .bottom = std::optional<float>(5.f)}})},
                                              {.node = {.id = "dialog"}, .open = true})}),
                       button("Open", "open", "open"),
                       ui::Popup("open", {button("Light", "light", "light")}, {.node = {.id = "menu"}, .open = true})});
}

void modal_stays_topmost() {
    Fixture f;
    f.build(early_dialog());
    check(validate(f.hit()).empty(), "A Modal declared before other layers must give a coherent snapshot");
    check(f.index("menu") < f.index("dialog") && f.index("dialog") < f.index("cancel") &&
              f.index("cancel") < f.index("inner-layer"),
          "The Modal presents after the other layers, and the layer inside it after the Modal");
    check(!f.hits("light", f.box("light")->border_box.origin), "A popup outside the Modal is covered and ineligible");
    check(f.hits("inner", {10, 140}),
          "A Portal declared inside the Modal is presented above it and stays in its scope");
    check(f.pixel({30, 136}) == std::array<std::uint8_t, 4>{0, 0, 255, 255}, "CPU paint shows the inner Portal on top");
    ModalDispatcher modal("dialog");
    check(take(modal.refresh(f.hit(), std::nullopt)).focus == f.node("cancel"),
          "Opening focuses the Modal's first control in tree preorder");
    FocusDispatcher focus;
    take(focus.focus(f.hit(), f.node("cancel")));
    check(take(focus.dispatch(f.hit(), {1ms, FocusNext{}})).focused == f.node("inner"),
          "Tab moves into the Portal declared inside the Modal");
    check(take(focus.dispatch(f.hit(), {2ms, FocusNext{}})).focused == f.node("cancel"),
          "Tab wraps within the Modal's logical scope");
    const auto semantics = take(build_semantic_tree({f.tree.get(), f.styles, &f.layout}));
    const auto inner = f.semantic(semantics, "inner");
    const auto dialog = f.semantic(semantics, "dialog");
    check(inner && dialog && semantics.nodes[*inner].enabled, "The inner control is an enabled semantic entry");
    auto parent = semantics.nodes[*inner].parent;
    while (parent != no_semantic_parent && parent != *dialog) parent = semantics.nodes[parent].parent;
    check(parent == *dialog, "The inner Portal's semantic ancestry passes through the dialog");
}

void nested_layers_follow_their_layer() {
    Fixture f;
    const auto form =
        ui::Column({button("Open", "open", "open"),
                    ui::Popup("missing", {ui::Portal({button("Inner", "inner", "inner")}, {.id = "nested"})},
                              {.node = {.id = "menu"}, .open = true})});
    f.build(form);
    check(!f.box("menu") && !f.box("nested") && !f.box("inner") && validate(f.hit()).empty(),
          "A layer inside a popup without its anchor is not presented either");
}

void composites_declared_in_place() {
    Fixture f;
    auto combo = ui::ComboBox("Purpose", "a", {{"a", "Alpha", "dark"}, {"b", "Beta", "light"}}, "open",
                              {.node = {.id = "purpose"}, .open = true});
    f.build(ui::Column({ui::Toolbar("Tools", {std::move(combo.field), std::move(combo.list)}, {.id = "tools"}),
                        button("After", "after", "after")}));
    check(validate(f.hit()).empty() && f.box("purpose-list") && f.box("purpose-list")->parent == 0,
          "A ComboBox list declared beside its field inside a Toolbar is a layer, not a toolbar control");
    FocusDispatcher focus;
    take(focus.focus(f.hit(), f.node("purpose")));
    check(take(focus.dispatch(f.hit(), {1ms, Navigate{Direction::right}})).focused == f.node("purpose"),
          "Toolbar arrows stay among the toolbar's own controls");
}

void inspection_and_documents() {
    Fixture f;
    f.build(scrolled_popup(true));
    const auto snapshot = take(capture_inspection({f.tree.get(), f.styles, &f.layout}));
    check(snapshot.elements[f.node("menu").index].parent == f.node("scroll").index,
          "Inspection keeps the popup's logical parent");
    check(f.inside("light", take(resolve_target(snapshot, PointTarget{{10, 74}}))),
          "Point targets follow presentation, beyond the scroll clip");

    f.build(ui::Column({ui::Column({ui::Portal({ui::Text("Saved")}, {.id = "toast"})})}));
    check(take(load_document(take(save_document(f.document, actions)), actions)) == f.document,
          "The portal marker must round trip through UI JSON v1");
    auto invalid = f.document;
    invalid.root.children[0].children[0].properties["portal"] = std::string("true");
    check(has(validate(invalid, actions), "property_type", "/root/children/0/children/0/properties/portal"),
          "The portal marker must reject coercion");
    invalid = f.document;
    invalid.root.children[0].children[0].properties["popup_anchor"] = std::string("x");
    check(has(validate(invalid, actions), "portal_layer", "/root/children/0/children/0"),
          "A Portal cannot also be a Popup");
    invalid = f.document;
    invalid.root.children[0].children[0].events["activate"] = "save";
    check(has(validate(invalid, actions), "portal_action", "/root/children/0/children/0/events/activate"),
          "A Portal takes no activate binding of its own");
    invalid = f.document;
    invalid.root.properties["portal"] = true;
    check(has(validate(invalid, actions), "layer_root", "/root"), "The root cannot be a layer");
}
} // namespace

int main() {
    try {
        popup_escapes_a_scroll_clip();
        portal_escapes_its_declaration();
        modal_stays_topmost();
        nested_layers_follow_their_layer();
        composites_declared_in_place();
        inspection_and_documents();
        std::cout << "Portal presentation, logical relationships, input, semantics and document checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
