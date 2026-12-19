#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/inspection/invariants.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/replay/replay_serialization.hpp>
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

// One 200-unit ProgressBar under a Column root, built through every stage up to semantics.
struct Fixture {
    ui::Session session;
    ui::Presentation authored;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutResult layout;
    explicit Fixture(std::optional<double> progress, ui::ProgressBarProps props = {.node = {.id = "export"}},
                     const Theme* theme = nullptr, const StyleSheet& sheet = {}) {
        props.node.style.width = Dimension::points(200);
        authored = take(session.lower(
            ui::Column({ui::ProgressBar("Exporting", progress, std::move(props))},
                       {.id = "root", .style = {.align = Align::start, .padding = Edges{10, 10, 10, 10}}})));
        tree = take(UiTree::create(authored.document));
        styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles, theme, authored.defaults}));
        layout = take(compute_layout({tree.get(), styles, {320, 120}, &text}));
    }
    SemanticInput semantic() const { return {tree.get(), styles, &layout}; }
    const ResolvedStyle& style(std::string_view id) const { return styles[tree->find(id)->index]; }
    bool has_node(std::string_view id) const { return tree->find(id).has_value(); }
    const LayoutBox& box(std::string_view id) const {
        const auto target = *tree->find(id);
        return *std::find_if(layout.boxes.begin(), layout.boxes.end(),
                             [&](const LayoutBox& box) { return box.node == target; });
    }
    float width(std::string_view id) const { return box(id).border_box.size.width; }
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
bool near(float a, float b) { return std::abs(a - b) < 1e-3f; }

void percent_text() {
    check(progress_percent_text(0) == "0%" && progress_percent_text(1) == "100%" &&
              progress_percent_text(0.42) == "42%" && progress_percent_text(0.29) == "29%" &&
              progress_percent_text(0.57) == "57%",
          "Whole percentages present their fraction exactly");
    check(progress_percent_text(0.999) == "99%" && progress_percent_text(0.005) == "0%",
          "Partial percentages round down, so 100% means complete");
    check(progress_percent_text(-0.01).empty() && progress_percent_text(1.01).empty() &&
              progress_percent_text(std::numeric_limits<double>::quiet_NaN()).empty() &&
              progress_percent_text(std::numeric_limits<double>::infinity()).empty(),
          "Fractions outside [0, 1] present nothing");
}

void composition() {
    Fixture f(0.42);
    const auto& owner = find(f.authored.document.root, "export");
    check(owner.properties.at("progress_bar") == Property{true} &&
              owner.properties.at("progress_value") == Property{0.42} &&
              owner.properties.at("labelled_by") == Property{NodeReference{"export-label"}} && owner.events.empty() &&
              owner.children.size() == 2 && owner.children[0].id == "export-header" &&
              owner.children[1].id == "export-track" && owner.children[0].children.size() == 2 &&
              owner.children[0].children[0].id == "export-label" &&
              owner.children[0].children[1].id == "export-value" &&
              owner.children[0].children[1].properties.at("text") == Property{std::string("42%")} &&
              owner.children[1].children.size() == 2 && owner.children[1].children[0].id == "export-fill" &&
              owner.children[1].children[1].id == "export-rest",
          "A determinate ProgressBar lowers to a labelled header and a track of fill and remainder");
    check(validate_sources(f.authored.document, f.authored.sources).empty(), "Generated parts need valid sources");
    check(near(f.width("export-track"), 200) && near(f.width("export-fill"), 84) && near(f.width("export-rest"), 116) &&
              near(f.box("export-track").border_box.size.height, 6) &&
              near(f.box("export-fill").border_box.size.height, 6),
          "The fill covers the completed share of the full-width track");
    check(f.box("export-value").border_box.origin.x + f.width("export-value") ==
              f.box("export-header").border_box.origin.x + f.width("export-header"),
          "The percentage sits at the header's trailing edge");

    Fixture empty(0.);
    Fixture done(1.);
    check(near(empty.width("export-fill"), 0) && near(empty.width("export-rest"), 200) &&
              near(done.width("export-fill"), 200) && near(done.width("export-rest"), 0),
          "No progress shows an empty track and completion fills it");

    Fixture quiet(0.5, {.node = {.id = "export"}, .show_value = false});
    check(!quiet.has_node("export-value") && quiet.has_node("export-label") && near(quiet.width("export-fill"), 100),
          "show_value=false leaves out the percentage only");

    Fixture styled(0.25, {.node = {.id = "export", .classes = {"status"}, .style = {.gap = 2.f}}});
    const auto& custom = find(styled.authored.document.root, "export");
    check(
        custom.classes == std::vector<std::string>{"status"} &&
            near(styled.box("export-track").border_box.origin.y - (styled.box("export-header").border_box.origin.y +
                                                                   styled.box("export-header").border_box.size.height),
                 2),
        "Author classes and a declared gap are kept");
}

void indeterminate() {
    Fixture f(std::nullopt);
    const auto& owner = find(f.authored.document.root, "export");
    check(owner.properties.at("progress_bar") == Property{true} && !owner.properties.contains("progress_value") &&
              !f.has_node("export-value") && owner.children[1].children.size() == 3 &&
              owner.children[1].children[0].id == "export-lead" && owner.children[1].children[1].id == "export-fill" &&
              owner.children[1].children[2].id == "export-rest",
          "An indeterminate ProgressBar carries no value and a lead/fill/rest track");
    check(near(f.width("export-lead"), 60) && near(f.width("export-fill"), 80) && near(f.width("export-rest"), 60),
          "The indeterminate fill is a centered 40% segment");
    const auto& fill = f.style("export-fill");
    check(fill.background == std::get<Color>(default_token_value(WidgetToken::accent)) && fill.corner_radius == 3.f &&
              f.style("export-track").corner_radius == 3.f,
          "The indeterminate segment is a rounded accent pill, apart from both ends, instead of reading as an amount");
}

void diagnostics() {
    ui::Session session;
    check(has(session.lower(ui::Column({ui::ProgressBar("Export", 0.5)})).diagnostics, "progress_bar_id",
              "/root/children/0"),
          "The ProgressBar requires an ID");
    check(has(session.lower(ui::Column({ui::ProgressBar("", 0.5, {.node = {.id = "p"}})})).diagnostics,
              "progress_bar_label", "/root/children/0"),
          "The ProgressBar requires a label");
    for (const double invalid : {-0.1, 1.5, std::numeric_limits<double>::quiet_NaN()})
        check(has(session.lower(ui::Column({ui::ProgressBar("Export", invalid, {.node = {.id = "p"}})})).diagnostics,
                  "progress_value", "/root/children/0"),
              "Progress outside [0, 1] rejects");
}

void semantics() {
    Fixture f(0.42);
    const auto projected = build_semantic_tree(f.semantic());
    check(projected.value && projected.diagnostics.empty(), "A named ProgressBar projects without warnings");
    const auto& nodes = projected.value->nodes;
    const auto bar =
        std::find_if(nodes.begin(), nodes.end(), [](const SemanticNode& node) { return node.id == "export"; });
    check(bar != nodes.end() && bar->role == SemanticRole::progress_bar && bar->name == "Exporting" &&
              bar->name_source == NameSource::relationship && bar->value == "42%" && bar->enabled && !bar->focusable &&
              bar->actions.empty() && !bar->selected && !bar->expanded,
          "The ProgressBar projects a named, unfocusable progress_bar carrying its percentage");
    check(std::none_of(nodes.begin(), nodes.end(),
                       [](const SemanticNode& node) { return node.id == "export-label" || node.id == "export-value"; }),
          "Its label and percentage Text are presentational");

    Fixture busy(std::nullopt);
    const auto unknown = take(build_semantic_tree(busy.semantic()));
    const auto entry = std::find_if(unknown.nodes.begin(), unknown.nodes.end(),
                                    [](const SemanticNode& node) { return node.id == "export"; });
    check(entry != unknown.nodes.end() && entry->role == SemanticRole::progress_bar && !entry->value,
          "An indeterminate ProgressBar carries no value");

    for (const auto* fixture : {&f, &busy}) {
        const auto snapshot = take(capture_semantics(fixture->semantic(), 3));
        const auto saved = take(save_semantics(snapshot));
        check(saved.find("\"role\":\"progress_bar\"") != std::string::npos && take(load_semantics(saved)) == snapshot,
              "The progress_bar role round trips in Semantic JSON with and without a value");
    }
    check(take(save_semantics(take(capture_semantics(f.semantic(), 3)))).find("\"value\":\"42%\"") != std::string::npos,
          "The percentage is the serialized value");

    // Invariants and Replay accept semantic targets naming the new role.
    const SemanticTarget target{SemanticRole::progress_bar, "Exporting"};
    const auto inspection = take(capture_inspection({f.tree.get(), f.styles, &f.layout}));
    check(take(resolve_target(inspection, target)) == *f.tree->find("export"),
          "A progress_bar semantic target resolves");
}

void document_vocabulary() {
    const auto validate_root = [](UiNode child) {
        UiDocument document;
        document.root.children.push_back(std::move(child));
        return validate(document);
    };
    const auto bar = [](std::optional<double> value) {
        UiNode node;
        node.id = "bar";
        node.properties["progress_bar"] = true;
        if (value) node.properties["progress_value"] = *value;
        return node;
    };
    check(validate_root(bar(0.5)).empty() && validate_root(bar(std::nullopt)).empty() &&
              validate_root(bar(0)).empty() && validate_root(bar(1)).empty(),
          "Determinate and indeterminate progress bars validate");
    for (const double invalid : {-0.5, 2.0, std::numeric_limits<double>::infinity()})
        check(has(validate_root(bar(invalid)), "progress_value", "/root/children/0/properties/progress_value"),
              "A progress value outside [0, 1] rejects");
    UiNode loose;
    loose.properties["progress_value"] = 0.5;
    check(has(validate_root(loose), "progress_value", "/root/children/0/properties/progress_value"),
          "A progress value needs the progress_bar marker");
    for (const auto* marker : {"separator", "scrollbar", "focusable", "modal"}) {
        auto marked = bar(0.5);
        marked.properties[marker] = true;
        check(has(validate_root(marked), "progress_bar", "/root/children/0/properties/progress_bar"),
              "Another role marker or focus rejects");
    }
    auto toggle = bar(0.5);
    toggle.properties["toggle_role"] = std::string("checkbox");
    check(has(validate_root(toggle), "progress_bar", "/root/children/0/properties/progress_bar"),
          "A toggle role rejects");
    auto bound = bar(0.5);
    bound.events["activate"] = "open";
    check(has(validate_root(bound), "progress_bar", "/root/children/0/properties/progress_bar"), "A binding rejects");
    auto texture = bar(0.5);
    texture.properties["external_texture"] = std::string("scene");
    check(has(validate_root(texture), "external_texture", "/root/children/0/properties/external_texture"),
          "An external texture rejects");
    UiNode text;
    text.kind = NodeKind::text;
    text.properties["text"] = std::string("x");
    text.properties["progress_bar"] = true;
    check(has(validate_root(text), "unknown_property", "/root/children/0/properties/progress_bar"),
          "Text nodes cannot be progress bars");

    UiDocument document;
    document.root.children.push_back(bar(0.25));
    const auto saved = take(save_document(document));
    check(saved.find("\"progress_bar\":true") != std::string::npos &&
              saved.find("\"progress_value\":0.25") != std::string::npos,
          "Properties encode as ordinary JSON values");
    check(take(load_document(saved)) == document, "Properties round trip");
}

// The CPU reference backend paints the fill's share of the track in the accent color.
// The bar's looks read the tokens: a theme switch restyles the track and fill without moving them, and rules on the
// parts replace the looks while the shares stay the value's.
void look() {
    const auto color = [](WidgetToken token, bool dark = false) {
        return std::get<Color>(dark ? dark_token_value(token) : default_token_value(token));
    };
    Fixture light(0.47);
    check(light.style("export-track").background == color(WidgetToken::control_pressed) &&
              light.style("export-fill").background == color(WidgetToken::accent) &&
              light.style("export").gap == std::get<float>(default_token_value(WidgetToken::gap_small)) &&
              light.style("export-header").gap == std::get<float>(default_token_value(WidgetToken::gap)),
          "Without a theme the bar shows the track and accent tokens and the gaps");
    const auto dark_theme_value = dark_theme();
    Fixture dark(0.47, {.node = {.id = "export"}}, &dark_theme_value);
    check(dark.style("export-track").background == color(WidgetToken::control_pressed, true) &&
              dark.style("export-fill").background == color(WidgetToken::accent, true),
          "The dark theme changes the bar's tokens");
    for (const auto* id : {"export", "export-header", "export-value", "export-track", "export-fill", "export-rest"})
        check(dark.box(id).border_box == light.box(id).border_box,
              std::string("Switching themes keeps ") + id + " in place");

    StyleSheet sheet;
    sheet.rules.push_back(
        {.selector = StyleSelector::of_class("Busy::fill"), .declarations = {.background = Color{1, 0, 0, 1}}});
    sheet.rules.push_back(
        {.selector = StyleSelector::of_class("Busy::track"), .declarations = {.height = Dimension::points(10)}});
    Fixture styled(0.47, {.node = {.id = "export", .classes = {"Busy"}}}, &dark_theme_value, sheet);
    check(styled.style("export-fill").background == Color{1, 0, 0, 1} &&
              near(styled.box("export-track").border_box.size.height, 10) &&
              near(styled.width("export-fill"), light.width("export-fill")),
          "Rules on the fill and track parts replace their looks and keep the fill's share");
    const auto& root = styled.authored.document.root;
    check(find(root, "export-header").classes == std::vector<std::string>{"Busy::header"} &&
              find(root, "export-label").classes == std::vector<std::string>{"Busy::label"} &&
              find(root, "export-value").classes == std::vector<std::string>{"Busy::value"} &&
              find(root, "export-rest").classes.empty(),
          "The header, label and value are parts; the remaining share is not");
}

void cpu_frame() {
    Fixture f(0.5);
    auto list = take(build_paint_list({f.tree.get(), f.styles, &f.layout, &f.text}));
    // Placeholder text has no glyph atlas; only the decorations matter here.
    std::erase_if(list.commands,
                  [](const DrawCommand& command) { return std::holds_alternative<DrawGlyphRun>(command); });
    std::vector<std::uint8_t> target(320 * 120 * 4);
    CpuRenderer renderer;
    renderer.set_target({{320, 120}, target});
    check(renderer.submit({1, {320, 120}, 1}, list).empty(), "The frame submits");
    const auto pixel = [&](float x, float y) {
        const auto at = (std::size_t(y) * 320 + std::size_t(x)) * 4;
        return std::array<std::uint8_t, 4>{target[at], target[at + 1], target[at + 2], target[at + 3]};
    };
    const auto track = f.box("export-track").border_box;
    const float y = track.origin.y + 3;
    const auto filled = pixel(track.origin.x + 50, y);
    const auto remaining = pixel(track.origin.x + 150, y);
    check(filled[2] > filled[0] && filled != remaining && remaining[0] > 200,
          "The fill paints the accent and the remainder the light track");

    const auto dark_theme_value = dark_theme();
    Fixture dark(0.5, {.node = {.id = "export"}}, &dark_theme_value);
    auto dark_list = take(build_paint_list({dark.tree.get(), dark.styles, &dark.layout, &dark.text}));
    std::erase_if(dark_list.commands,
                  [](const DrawCommand& command) { return std::holds_alternative<DrawGlyphRun>(command); });
    std::fill(target.begin(), target.end(), std::uint8_t{0});
    check(renderer.submit({2, {320, 120}, 1}, dark_list).empty(), "The dark frame submits");
    check(pixel(track.origin.x + 150, y)[0] < 100, "In the dark theme the remainder paints a dark track");
}
} // namespace

int main() {
    try {
        percent_text();
        composition();
        indeterminate();
        diagnostics();
        semantics();
        document_vocabulary();
        look();
        cpu_frame();
        std::cout << "ProgressBar percentage, composition, indeterminate, diagnostics, semantics, vocabulary, look and "
                     "CPU frame checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
