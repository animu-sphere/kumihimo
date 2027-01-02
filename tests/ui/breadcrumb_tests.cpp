#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/input/pointer.hpp>
#include <kumihimo/inspection/invariants.hpp>
#include <kumihimo/inspection/semantic_diff.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/semantics/semantic_snapshot.hpp>
#include "../check.hpp"
#include <algorithm>
#include <array>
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

const ValidationContext actions{{"go.scene", "go.props", "go.lights", "go.key", "path.more"}};

// Scene > Props > Lights > Key light > Fill, with Fill the current location.
std::vector<ui::BreadcrumbItem> sample() {
    return {{"scene", "Scene", "go.scene"},
            {"props", "Props", "go.props"},
            {"lights", "Lights", "go.lights"},
            {"key", "Key light", "go.key"},
            {"fill", "Fill"}};
}

// A Breadcrumb at the top of a Column root, built through every stage up to semantics.
struct Fixture {
    ui::Session session;
    ui::Presentation authored;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutResult layout;
    explicit Fixture(std::vector<ui::BreadcrumbItem> items = sample(),
                     ui::BreadcrumbProps props = {.node = {.id = "path"}}, Size size = {480, 120}) {
        authored = take(session.lower(ui::Column({ui::Breadcrumb("Item path", std::move(items), std::move(props))},
                                                 {.id = "root",
                                                  .style = {.align = Align::stretch,
                                                            .height = Dimension::points(size.height),
                                                            .padding = Edges{8, 8, 8, 8},
                                                            .background = Color{1, 1, 1, 1}}}),
                                      actions));
        tree = take(UiTree::create(authored.document, actions));
        const StyleSheet sheet;
        styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles, nullptr, authored.defaults}));
        layout = take(compute_layout({tree.get(), styles, size, &text}));
    }
    SemanticInput semantic() const { return {tree.get(), styles, &layout}; }
    const LayoutBox& box(std::string_view id) const {
        const auto target = *tree->find(id);
        return *std::find_if(layout.boxes.begin(), layout.boxes.end(),
                             [&](const LayoutBox& box) { return box.node == target; });
    }
    Rect border(std::string_view id) const { return box(id).border_box; }
    Point center(std::string_view id) const {
        const auto rect = border(id);
        return {rect.origin.x + rect.size.width / 2, rect.origin.y + rect.size.height / 2};
    }
    const UiNode& node(std::string_view id) const { return *tree->get(*tree->find(id)); }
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
float right(Rect rect) { return rect.origin.x + rect.size.width; }
bool marked(const UiNode& node, std::string_view property) {
    const auto found = node.properties.find(std::string(property));
    return found != node.properties.end() && found->second == Property{true};
}
std::string text_of(const UiNode& node) { return std::get<std::string>(node.properties.at("text")); }

void composition() {
    Fixture f;
    const auto& path = find(f.authored.document.root, "path");
    check(path.properties.at("collection_role") == Property{std::string("breadcrumb")} &&
              path.properties.at("labelled_by") == Property{NodeReference{"path-title"}} && path.events.empty(),
          "The path is a breadcrumb named by its title, without bindings");
    // Title, then step, separator, step... with the current location last.
    const auto& children = path.children;
    check(children.size() == 10 && children[0].id == "path-title" && children[1].id == "path-scene" &&
              children[3].id == "path-props" && children[5].id == "path-lights" && children[7].id == "path-key" &&
              children[9].id == "path-fill",
          "The path holds its title, then its steps in order");
    for (const std::size_t i : {1, 3, 5, 7})
        check(children[i].events.contains("activate") && children[i].children.size() == 1 &&
                  children[i].children[0].kind == NodeKind::text,
              "Every step but the last is a Button showing its text");
    check(children[1].events.at("activate") == "go.scene" && children[7].events.at("activate") == "go.key",
          "Each step requests its own action");
    check(children[9].kind == NodeKind::text && text_of(children[9]) == "Fill" && children[9].events.empty(),
          "The current location is Text without an action");
    for (const std::size_t i : {2, 4, 6, 8})
        check(!children[i].id && marked(children[i], "separator") &&
                  children[i].properties.at("pointer_events") == Property{false} &&
                  text_of(children[i].children.at(0)) == "\xe2\x80\xba",
              "Static separators holding U+203A sit between steps and pass the pointer through");
    check(validate_sources(f.authored.document, f.authored.sources).empty(), "Generated parts need valid sources");

    // Steps run from the left padding edge, in one line, centered in the path.
    const auto strip = f.border("path");
    const auto scene = f.border("path-scene");
    const auto fill = f.border("path-fill");
    check(near(strip.origin.x, 8) && near(strip.size.width, 464) && near(scene.origin.x, 8) &&
              scene.origin.x < f.border("path-props").origin.x && f.border("path-key").origin.x < fill.origin.x &&
              near(scene.origin.y + scene.size.height / 2, fill.origin.y + fill.size.height / 2),
          "Steps run left to right on one line");
    check(near(strip.size.height, scene.size.height) && near(fill.size.height, scene.size.height),
          "The current location keeps the steps' height");

    // A narrow path clips its end and keeps every step on one line at its width.
    Fixture narrow(sample(), {.node = {.id = "path"}}, {120, 120});
    check(near(narrow.border("path").size.width, 104) &&
              near(narrow.border("path-key").size.width, f.border("path-key").size.width) &&
              near(narrow.border("path-fill").size.height, fill.size.height) && narrow.box("path-fill").clip &&
              near(right(*narrow.box("path-fill").clip), right(narrow.border("path"))),
          "A narrow path clips steps that keep their size");

    // A custom separator and author classes and styles are kept.
    Fixture styled(sample(), {.node = {.id = "path", .classes = {"crumbs"}, .style = {.gap = 6.f}},
                              .item = {.classes = {"crumb"}},
                              .separator = "/"});
    const auto& styled_path = find(styled.authored.document.root, "path");
    check(styled_path.classes == std::vector<std::string>{"crumbs"} &&
              find(styled_path, "path-scene").classes == std::vector<std::string>{"crumb"} &&
              find(styled_path, "path-fill").classes == std::vector<std::string>{"crumb"} &&
              text_of(styled_path.children[2].children[0]) == "/",
          "Author classes, step classes and the separator text are kept");
    check(near(styled.border("path-props").origin.x - right(styled.border("path-scene")),
               f.border("path-props").origin.x - right(f.border("path-scene")) + 8),
          "The author gap replaces the default between each step and separator");

    // A path of one step is its current location alone.
    Fixture root({{"scene", "Scene"}});
    check(find(root.authored.document.root, "path").children.size() == 2 &&
              root.node("path-scene").kind == NodeKind::text,
          "A root location shows only its text");
}

void ellipsis() {
    const auto props = [](TextOverflow overflow) {
        return ui::BreadcrumbProps{.node = {.id = "path"}, .item = {.style = {.text_overflow = overflow}}};
    };
    const Fixture f({{"scene", "Scene", "go.scene"}, {"lights", "Lights beside the long wall"}},
                    props(TextOverflow::ellipsis), {200, 120});
    const auto path = f.border("path"), last = f.border("path-lights"), first = f.border("path-scene");
    check(last.origin.x + last.size.width <= path.origin.x + path.size.width + .01f && first.size.width == 48 &&
              last.size.height == first.size.height &&
              std::get<std::string>(f.node("path-lights").properties.at("text")) == "Lights beside the long wall",
          "A current step that ends with an ellipsis narrows to its path, keeps its text and leaves the others whole");
    const Fixture wide({{"scene", "Scene", "go.scene"}, {"lights", "Lights"}}, props(TextOverflow::ellipsis)),
        plain({{"scene", "Scene", "go.scene"}, {"lights", "Lights"}});
    check(wide.border("path-scene") == plain.border("path-scene") &&
              wide.border("path-lights") == plain.border("path-lights"),
          "Steps that fit keep their width");
}

void overflow() {
    // Four steps shown of five: Scene, the overflow, Lights, Key light and Fill.
    Fixture f(sample(), {.node = {.id = "path"}, .max_items = 4, .overflow_action = "path.more"});
    const auto& children = find(f.authored.document.root, "path").children;
    check(children.size() == 10 && children[1].id == "path-scene" && children[3].id == "path-overflow" &&
              children[5].id == "path-lights" && children[7].id == "path-key" && children[9].id == "path-fill" &&
              !search(f.authored.document.root, "path-props"),
          "The overflow replaces the hidden steps after the first");
    const auto& more = children[3];
    check(more.events.at("activate") == "path.more" &&
              more.properties.at("labelled_by") == Property{NodeReference{"path-overflow-label"}} &&
              text_of(more.children.at(0)) == "\xe2\x80\xa6" && text_of(more.children.at(1)) == "1 hidden step",
          "The overflow shows an ellipsis, is named by its hidden step count and requests the overflow action");

    // Two steps shown: the first and the current one.
    Fixture shortest(sample(), {.node = {.id = "path"}, .max_items = 2, .overflow_action = "path.more"});
    const auto& kept = find(shortest.authored.document.root, "path").children;
    check(kept.size() == 6 && kept[1].id == "path-scene" && kept[3].id == "path-overflow" &&
              kept[5].id == "path-fill" && text_of(kept[3].children.at(1)) == "3 hidden steps",
          "max_items 2 keeps the first and the current step");

    // A path within the limit shows every step and no overflow.
    Fixture within(sample(), {.node = {.id = "path"}, .max_items = 5, .overflow_action = "path.more"});
    check(!search(within.authored.document.root, "path-overflow") &&
              search(within.authored.document.root, "path-props"),
          "A path within the limit shows every step");

    const auto projected = take(build_semantic_tree(f.semantic()));
    const auto entry = std::find_if(projected.nodes.begin(), projected.nodes.end(),
                                    [](const SemanticNode& node) { return node.id == "path-overflow"; });
    check(entry != projected.nodes.end() && entry->role == SemanticRole::button && entry->name == "1 hidden step" &&
              entry->focusable && entry->actions.size() == 1 && entry->actions[0].action == "path.more",
          "The overflow is a focusable button named by its hidden step count");
}

void diagnostics() {
    ui::Session session;
    const auto lowered = [&](std::vector<ui::BreadcrumbItem> items, ui::BreadcrumbProps props = {.node = {.id = "p"}},
                             std::string label = "Path") {
        return session
            .lower(ui::Column({ui::Breadcrumb(std::move(label), std::move(items), std::move(props))}), actions)
            .diagnostics;
    };
    check(has(lowered(sample(), {}), "breadcrumb_id", "/root/children/0"), "The path requires an ID");
    check(has(lowered(sample(), {.node = {.id = "p"}}, ""), "breadcrumb_label", "/root/children/0"),
          "The path requires a label");
    check(has(lowered({}), "breadcrumb_items", "/root/children/0"), "The path requires its current location");
    check(has(lowered({{"a", "One", "go.scene"}, {"a", "Two"}}), "breadcrumb_item_keys", "/root/children/0") &&
              has(lowered({{"", "One"}}), "breadcrumb_item_keys", "/root/children/0"),
          "Step keys are unique and nonempty");
    for (const auto* reserved : {"title", "overflow", "overflow-label"})
        check(has(lowered({{reserved, "One"}}), "breadcrumb_item_keys", "/root/children/0"),
              "Step keys cannot repeat a generated part's suffix");
    check(has(lowered({{"a", ""}}), "breadcrumb_item_text", "/root/children/0"), "A step needs text");
    check(has(lowered({{"a", "One"}, {"b", "Two"}}), "breadcrumb_item_action", "/root/children/0"),
          "Every step but the last needs an action");
    check(has(lowered({{"a", "One", "go.scene"}}), "breadcrumb_item_action", "/root/children/0"),
          "The current location has no action");
    check(has(lowered(sample(), {.node = {.id = "p"}, .item = {.id = "i"}}), "breadcrumb_item_id", "/root/children/0"),
          "Step IDs are generated");
    check(has(lowered(sample(), {.node = {.id = "p"}, .max_items = 3}), "breadcrumb_overflow", "/root/children/0"),
          "A limit needs an overflow action");
    check(has(lowered(sample(), {.node = {.id = "p"}, .max_items = 1, .overflow_action = "path.more"}),
              "breadcrumb_overflow", "/root/children/0"),
          "A limit shows at least two steps");
    check(lowered(sample()).empty(), "A valid path lowers without diagnostics");
}

void semantics() {
    Fixture f;
    const auto projected = build_semantic_tree(f.semantic());
    check(projected.value && projected.diagnostics.empty(), "A named path projects without warnings");
    const auto& nodes = projected.value->nodes;
    const auto entry = [&](std::string_view id) {
        const auto found =
            std::find_if(nodes.begin(), nodes.end(), [&](const SemanticNode& node) { return node.id == id; });
        check(found != nodes.end(), "Missing semantic entry");
        return found;
    };
    const auto path = entry("path");
    check(path->role == SemanticRole::breadcrumb && path->name == "Item path" &&
              path->name_source == NameSource::relationship && !path->focusable && path->actions.empty() &&
              !path->value,
          "The path is a named, unfocusable breadcrumb without actions");
    const auto index = static_cast<std::uint32_t>(path - nodes.begin());
    // Under the breadcrumb: button, separator, button, separator, button, separator, button, separator, text.
    std::vector<const SemanticNode*> under;
    for (const auto& node : nodes)
        if (node.parent == index) under.push_back(&node);
    check(under.size() == 9, "The steps and separators are direct entries of the path");
    const std::array<std::pair<const char*, const char*>, 4> buttons{
        {{"path-scene", "Scene"}, {"path-props", "Props"}, {"path-lights", "Lights"}, {"path-key", "Key light"}}};
    for (std::size_t i = 0; i < buttons.size(); ++i) {
        const auto* step = under[i * 2];
        check(step->id == buttons[i].first && step->role == SemanticRole::button && step->name == buttons[i].second &&
                  step->focusable && step->actions.size() == 1 && step->actions[0].binding == "activate",
              "Each ancestor is a focusable button named by its text");
        const auto* separator = under[i * 2 + 1];
        check(separator->role == SemanticRole::separator && !separator->focusable && separator->actions.empty() &&
                  separator->name == "\xe2\x80\xba",
              "Separators are static separator entries");
    }
    check(under[8]->id == "path-fill" && under[8]->role == SemanticRole::text && under[8]->name == "Fill" &&
              !under[8]->focusable,
          "The current location is the last, a text entry");
    check(std::none_of(nodes.begin(), nodes.end(), [](const SemanticNode& node) { return node.id == "path-title"; }),
          "The title has no entry");

    const auto captured = take(capture_semantics(f.semantic(), 4));
    const auto saved = take(save_semantics(captured));
    check(saved.find("\"role\":\"breadcrumb\"") != std::string::npos && take(load_semantics(saved)) == captured,
          "The role round trips in Semantic JSON");

    const auto inspection = take(capture_inspection({f.tree.get(), f.styles, &f.layout}));
    check(take(resolve_target(inspection, SemanticTarget{SemanticRole::breadcrumb, "Item path"})) ==
              *f.tree->find("path"),
          "A breadcrumb semantic target resolves");
    const auto request = take(request_semantic_action(f.semantic(), *f.tree->find("path-lights"), "activate"));
    check(request.action == "go.lights", "Activating a step requests its action");
    check(!request_semantic_action(f.semantic(), *f.tree->find("path-fill"), "activate"),
          "The current location has no action");

    // Going up to Lights: Key light and Fill leave, and Lights becomes the current text.
    auto items = sample();
    items.resize(3);
    items[2].action.clear();
    Fixture later(std::move(items));
    const auto diff = take(diff_semantics(captured, take(capture_semantics(later.semantic(), 5))));
    check(diff.find("path-fill", SemanticChangeKind::node_removed) &&
              diff.find("path-key", SemanticChangeKind::node_removed) &&
              diff.find("path-lights", SemanticChangeKind::action_removed) &&
              diff.find("path-lights", SemanticChangeKind::role_changed),
          "Going up removes the deeper steps and turns the new location into text without an action");

    check(take(load_document(take(save_document(f.authored.document, actions)), actions)) == f.authored.document,
          "A Breadcrumb's document round trips");
}

void document_vocabulary() {
    const auto validate_root = [](UiNode child) {
        UiDocument document;
        document.root.children.push_back(std::move(child));
        return validate(document, ValidationContext{{"open"}});
    };
    UiNode path;
    path.id = "path";
    path.properties["collection_role"] = std::string("breadcrumb");
    UiNode step;
    step.events["activate"] = "open";
    UiNode text;
    text.kind = NodeKind::text;
    text.properties["text"] = std::string("Cube");
    path.children.push_back(step);
    path.children.push_back(text);
    check(validate_root(path).empty(), "A breadcrumb with a button and Text validates");
    auto bound = path;
    bound.events["activate"] = "open";
    check(has(validate_root(bound), "collection_action", "/root/children/0/events/activate"),
          "A binding on the path rejects");

    UiDocument document;
    document.root.children.push_back(path);
    const auto saved = take(save_document(document, ValidationContext{{"open"}}));
    check(saved.find("\"collection_role\":\"breadcrumb\"") != std::string::npos, "The role encodes as a string");
    check(take(load_document(saved, ValidationContext{{"open"}})) == document, "The role round trips");
}

// The CPU reference backend paints the steps, and hit testing reaches buttons but passes separators through.
void cpu_frame() {
    Fixture f(sample(), {.node = {.id = "path"}, .item = {.style = {.background = Color{.8f, .88f, 1, 1}}}});
    auto list = take(build_paint_list({f.tree.get(), f.styles, &f.layout, &f.text}));
    const auto glyphs = std::count_if(list.commands.begin(), list.commands.end(), [](const DrawCommand& command) {
        return std::holds_alternative<DrawGlyphRun>(command);
    });
    check(glyphs == 9, "Every step and separator paints its text, and the title none");
    std::erase_if(list.commands,
                  [](const DrawCommand& command) { return std::holds_alternative<DrawGlyphRun>(command); });
    std::vector<std::uint8_t> target(480 * 120 * 4);
    CpuRenderer renderer;
    renderer.set_target({{480, 120}, target});
    check(renderer.submit({1, {480, 120}, 1}, list).empty(), "The frame submits");
    const auto pixel = [&](Point at) {
        const auto index = (std::size_t(at.y) * 480 + std::size_t(at.x)) * 4;
        return std::array<std::uint8_t, 4>{target[index], target[index + 1], target[index + 2], target[index + 3]};
    };
    const Point gap{(right(f.border("path-scene")) + f.border("path-props").origin.x) / 2, f.center("path-props").y};
    const auto step = pixel(f.center("path-scene"));
    const auto current = pixel(f.center("path-fill"));
    const auto between = pixel(gap);
    check(step[0] < 230 && step[2] == 255 && current == step && between[0] == 255 && between[1] == 255,
          "Step styles paint every step, current one included, and the separator between them none");

    const auto hit = take(
        hit_test({f.tree.get(), f.styles, &f.layout}, {f.border("path-props").origin.x + 1, f.center("path-props").y}));
    check(hit.target && f.tree->get(*hit.target)->id == "path-props", "A press on a step's padding hits its button");
    const auto separator = take(hit_test({f.tree.get(), f.styles, &f.layout}, gap));
    check(separator.target && f.tree->get(*separator.target)->id == "path",
          "A press on a separator passes through to the path");
}
} // namespace

int main() {
    try {
        composition();
        ellipsis();
        overflow();
        diagnostics();
        semantics();
        document_vocabulary();
        cpu_frame();
        std::cout << "Breadcrumb composition, overflow, diagnostics, semantics, document vocabulary and CPU frame "
                     "checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
