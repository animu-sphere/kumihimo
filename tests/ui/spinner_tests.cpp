#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/inspection/invariants.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/semantics/semantic_snapshot.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include "../check.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>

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

// One Spinner under a Column root, built through every stage up to semantics.
struct Fixture {
    ui::Session session;
    ui::Presentation authored;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutResult layout;
    explicit Fixture(std::uint32_t step, ui::SpinnerProps props = {.node = {.id = "load"}}, float width = 320,
                     const Theme* theme = nullptr, const StyleSheet& sheet = {}) {
        authored = take(session.lower(
            ui::Column({ui::Spinner("Loading preview", step, std::move(props))},
                       {.id = "root", .style = {.align = Align::start, .padding = Edges{10, 10, 10, 10}}})));
        tree = take(UiTree::create(authored.document));
        styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles, theme, authored.defaults}));
        layout = take(compute_layout({tree.get(), styles, {width, 120}, &text}));
    }
    SemanticInput semantic() const { return {tree.get(), styles, &layout}; }
    const LayoutBox& box(std::string_view id) const {
        const auto target = *tree->find(id);
        return *std::find_if(layout.boxes.begin(), layout.boxes.end(),
                             [&](const LayoutBox& box) { return box.node == target; });
    }
    const ResolvedStyle& style(std::string_view id) const { return styles[tree->find(id)->index]; }
    float alpha(std::uint32_t dot) const { return style("load-dot-" + std::to_string(dot)).opacity; }
    Point center(std::string_view id) const {
        const auto& border = box(id).border_box;
        return {border.origin.x + border.size.width / 2, border.origin.y + border.size.height / 2};
    }
};
const UiNode* search(const UiNode& node, std::string_view id) {
    if (node.id == id) return &node;
    for (const auto& child : node.children)
        if (const auto* found = search(child, id)) return found;
    return nullptr;
}
const UiNode& find(const UiNode& node, std::string_view id) {
    const auto* found = search(node, id);
    check(found != nullptr, "Missing authored node");
    return *found;
}
bool near(float a, float b, float tolerance = 1e-3f) { return std::abs(a - b) < tolerance; }

void steps() {
    check(ui::spinner_step(0) == 0 && ui::spinner_step(.05) == 0 && ui::spinner_step(.1) == 1 &&
              ui::spinner_step(.3) == 3 && ui::spinner_step(.79) == 7,
          "Each spinner_step_seconds moves the head one dot");
    check(ui::spinner_step(.8) == 0 && ui::spinner_step(1.25) == 4 && ui::spinner_step(3600.05) == 0,
          "Steps wrap after one turn, also after long work");
    check(ui::spinner_step(-1) == 0 && ui::spinner_step(std::numeric_limits<double>::quiet_NaN()) == 0 &&
              ui::spinner_step(std::numeric_limits<double>::infinity()) == 0,
          "Negative and non-finite times show the first step");
}

void composition() {
    Fixture f(0);
    const auto& owner = find(f.authored.document.root, "load");
    check(owner.properties.at("progress_bar") == Property{true} && !owner.properties.contains("progress_value") &&
              owner.properties.at("labelled_by") == Property{NodeReference{"load-label"}} && owner.events.empty() &&
              owner.children.size() == 2 && owner.children[0].id == "load-ring" &&
              owner.children[1].id == "load-label" &&
              owner.children[1].properties.at("text") == Property{std::string("Loading preview")} &&
              owner.children[0].children.size() == ui::spinner_dots,
          "A Spinner lowers to a ring of dots and its label, marked as an indicator without a value");
    for (std::uint32_t i = 0; i < ui::spinner_dots; ++i)
        check(owner.children[0].children[i].id == "load-dot-" + std::to_string(i), "Dots are numbered in order");
    check(validate_sources(f.authored.document, f.authored.sources).empty(), "Generated parts need valid sources");

    const auto ring = f.box("load-ring").border_box;
    check(near(ring.size.width, 16) && near(ring.size.height, 16), "The ring is 16 units square");
    const auto middle = f.center("load-ring");
    for (std::uint32_t i = 0; i < ui::spinner_dots; ++i) {
        const auto id = "load-dot-" + std::to_string(i);
        const auto dot = f.box(id).border_box;
        const auto at = f.center(id);
        check(near(dot.size.width, 4) && near(dot.size.height, 4) &&
                  near(std::hypot(at.x - middle.x, at.y - middle.y), 6, 1e-2f) &&
                  f.style(id).background_shape == FillShape::ellipse,
              "Each dot is a 4-unit circle 6 units from the ring's center");
    }
    check(near(f.center("load-dot-0").x, middle.x) && f.center("load-dot-0").y < middle.y &&
              f.center("load-dot-2").x > middle.x && near(f.center("load-dot-2").y, middle.y) &&
              f.center("load-dot-4").y > middle.y && f.center("load-dot-6").x < middle.x,
          "Dots go clockwise from the top");
    const auto label = f.box("load-label").border_box;
    check(label.origin.x >= ring.origin.x + ring.size.width + 8 - 1e-3f &&
              near(f.center("load-label").y, middle.y, .5f),
          "The label follows the ring after an 8-unit gap, centered on it");

    Fixture styled(0, {.node = {.id = "load", .classes = {"status"}, .style = {.gap = 2.f}}});
    check(find(styled.authored.document.root, "load").classes == std::vector<std::string>{"status"} &&
              near(styled.box("load-label").border_box.origin.x -
                       (styled.box("load-ring").border_box.origin.x + styled.box("load-ring").border_box.size.width),
                   2),
          "Author classes and a declared gap are kept");

    // In a narrow row the label wraps and the ring keeps its size.
    Fixture narrow(0, {.node = {.id = "load", .style = {.width = Dimension::points(60)}}}, 80);
    check(near(narrow.box("load-ring").border_box.size.width, 16) &&
              narrow.box("load-label").border_box.origin.x + narrow.box("load-label").border_box.size.width <=
                  narrow.box("load").border_box.origin.x + 60 + 1e-3f,
          "A narrow Spinner wraps its label and keeps its ring");
}

void turning() {
    Fixture first(0);
    check(near(first.alpha(0), 1) && near(first.alpha(7), .85f) && near(first.alpha(6), .7f) &&
              near(first.alpha(1), .2f) && near(first.alpha(2), .2f),
          "The head is opaque and the dots behind it fade to a faint trail");
    Fixture third(3);
    check(near(third.alpha(3), 1) && near(third.alpha(2), .85f) && near(third.alpha(0), .55f) &&
              near(third.alpha(4), .2f),
          "Another step moves the head clockwise");
    Fixture wrapped(11);
    for (std::uint32_t i = 0; i < ui::spinner_dots; ++i)
        check(near(wrapped.alpha(i), third.alpha(i)), "Steps are taken modulo the dot count");
    check(first.box("load-dot-3").border_box == third.box("load-dot-3").border_box &&
              first.box("load-label").border_box == third.box("load-label").border_box,
          "Turning changes only paint, never geometry");
}

void diagnostics() {
    ui::Session session;
    check(has(session.lower(ui::Column({ui::Spinner("Loading", 0)})).diagnostics, "spinner_id", "/root/children/0"),
          "The Spinner requires an ID");
    check(has(session.lower(ui::Column({ui::Spinner("", 0, {.node = {.id = "s"}})})).diagnostics, "spinner_label",
              "/root/children/0"),
          "The Spinner requires a label");
}

void semantics() {
    Fixture f(0);
    const auto projected = build_semantic_tree(f.semantic());
    check(projected.value && projected.diagnostics.empty(), "A named Spinner projects without warnings");
    const auto& nodes = projected.value->nodes;
    const auto spinner =
        std::find_if(nodes.begin(), nodes.end(), [](const SemanticNode& node) { return node.id == "load"; });
    check(spinner != nodes.end() && spinner->role == SemanticRole::progress_bar && spinner->name == "Loading preview" &&
              spinner->name_source == NameSource::relationship && !spinner->value && spinner->enabled &&
              !spinner->focusable && spinner->actions.empty(),
          "The Spinner projects a named, unfocusable, indeterminate progress_bar");
    check(std::none_of(nodes.begin(), nodes.end(),
                       [](const SemanticNode& node) { return node.id && node.id->starts_with("load-"); }),
          "Its ring, dots and label are presentational");

    Fixture later(5);
    const auto before = take(capture_semantics(f.semantic(), 3));
    const auto after = take(capture_semantics(later.semantic(), 3));
    check(before == after, "Turning changes no semantics, so a semantic diff stays quiet while work runs");
    const auto saved = take(save_semantics(before));
    check(saved.find("\"role\":\"progress_bar\"") != std::string::npos && take(load_semantics(saved)) == before,
          "The Spinner round trips in Semantic JSON as an indeterminate progress_bar");

    const SemanticTarget target{SemanticRole::progress_bar, "Loading preview"};
    const auto inspection = take(capture_inspection({f.tree.get(), f.styles, &f.layout}));
    check(take(resolve_target(inspection, target)) == *f.tree->find("load"), "A Spinner's semantic target resolves");

    // The lowered document is ordinary UI JSON v1.
    check(take(load_document(take(save_document(f.authored.document)))) == f.authored.document,
          "A Spinner's document round trips");
}

// The CPU reference backend paints the head darker than the faint dots behind it.
// The dots read the accent token, so a theme restyles them without moving them while the step keeps fading the trail
// by opacity, and rules on the parts replace the look.
void look() {
    const auto accent = [](bool dark) {
        return std::get<Color>(dark ? dark_token_value(WidgetToken::accent) : default_token_value(WidgetToken::accent));
    };
    Fixture light(0);
    for (std::uint32_t i = 0; i < ui::spinner_dots; ++i)
        check(light.style("load-dot-" + std::to_string(i)).background == accent(false),
              "Every dot shows the accent token");
    check(light.style("load").gap == std::get<float>(default_token_value(WidgetToken::gap)),
          "The ring and the label are the group gap apart");
    const auto dark_theme_value = dark_theme();
    Fixture dark(0, {.node = {.id = "load"}}, 320, &dark_theme_value);
    check(dark.style("load-dot-0").background == accent(true) && near(dark.alpha(7), light.alpha(7)) &&
              dark.box("load-dot-3").border_box == light.box("load-dot-3").border_box &&
              dark.box("load-label").border_box == light.box("load-label").border_box,
          "The dark theme changes the dots' color and keeps their fade and places");
    StyleSheet sheet;
    sheet.rules.push_back(
        {.selector = StyleSelector::of_class("Busy::dot"), .declarations = {.background = Color{1, 0, 0, 1}}});
    Fixture styled(0, {.node = {.id = "load", .classes = {"Busy"}}}, 320, nullptr, sheet);
    check(styled.style("load-dot-5").background == Color{1, 0, 0, 1} && near(styled.alpha(7), light.alpha(7)),
          "A rule on the dot part replaces the color and keeps the fade");
    const auto& root = styled.authored.document.root;
    check(find(root, "load-ring").classes == std::vector<std::string>{"Busy::ring"} &&
              find(root, "load-label").classes == std::vector<std::string>{"Busy::label"},
          "The ring and the label are parts");
}

void cpu_frame() {
    Fixture f(2);
    auto list = take(build_paint_list({f.tree.get(), f.styles, &f.layout, &f.text}));
    std::erase_if(list.commands,
                  [](const DrawCommand& command) { return std::holds_alternative<DrawGlyphRun>(command); });
    std::vector<std::uint8_t> target(320 * 120 * 4, 255);
    CpuRenderer renderer;
    renderer.set_target({{320, 120}, target});
    check(renderer.submit({1, {320, 120}, 1}, list).empty(), "The frame submits");
    const auto pixel = [&](Point at) {
        const auto index = (std::size_t(at.y) * 320 + std::size_t(at.x)) * 4;
        return std::array<std::uint8_t, 4>{target[index], target[index + 1], target[index + 2], target[index + 3]};
    };
    const auto head = pixel(f.center("load-dot-2"));
    const auto faint = pixel(f.center("load-dot-3"));
    const auto middle = pixel(f.center("load-ring"));
    check(head[2] > head[0] && head[0] < faint[0] && faint[0] < middle[0],
          "The head paints the accent and the trail fades toward the background");
}
} // namespace

int main() {
    try {
        steps();
        composition();
        turning();
        diagnostics();
        semantics();
        look();
        cpu_frame();
        std::cout << "Spinner steps, composition, turning, diagnostics, semantics, look and CPU frame checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
