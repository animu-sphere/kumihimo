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

const ValidationContext actions{{"content.open"}};

std::vector<ui::StatusItem> sample() {
    return {{"selection", "Cube selected"},
            {"check", "Checking items: 8 of 17"},
            {"history", "3 edits", ui::StatusPlacement::trailing},
            {"items", "17 items", ui::StatusPlacement::trailing}};
}

// A StatusBar below a growing Button in a Column root, built through every stage up to semantics.
struct Fixture {
    ui::Session session;
    ui::Presentation authored;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutResult layout;
    explicit Fixture(std::vector<ui::StatusItem> items = sample(),
                     ui::StatusBarProps props = {.node = {.id = "status"}}, Size size = {480, 240}) {
        authored = take(session.lower(
            ui::Column(
                {ui::Button("Content", "content.open",
                            {.node = {.id = "content", .style = {.grow = 1.f, .background = Color{1, 1, 1, 1}}}}),
                 ui::StatusBar("Status", std::move(items), std::move(props))},
                {.id = "root",
                 .style = {.align = Align::stretch,
                           .height = Dimension::points(size.height),
                           .background = Color{.9f, .9f, .9f, 1}}}),
            actions));
        tree = take(UiTree::create(authored.document, actions));
        const StyleSheet sheet;
        styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles}));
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
float bottom(Rect rect) { return rect.origin.y + rect.size.height; }

void composition() {
    Fixture f;
    const auto& root = f.authored.document.root;
    const auto& bar = find(root, "status");
    check(bar.properties.at("collection_role") == Property{std::string("status_bar")} &&
              bar.properties.at("labelled_by") == Property{NodeReference{"status-title"}} && bar.events.empty(),
          "The bar is a status_bar named by its title, without bindings");
    check(bar.children.size() == 3 && bar.children[0].id == "status-title" && bar.children[1].id == "status-leading" &&
              bar.children[2].id == "status-trailing" && bar.children[1].children.size() == 2 &&
              bar.children[1].children[0].id == "status-selection" &&
              bar.children[1].children[1].id == "status-check" && bar.children[2].children.size() == 2 &&
              bar.children[2].children[0].id == "status-history" && bar.children[2].children[1].id == "status-items",
          "The bar holds its title, then the leading and trailing items in order");
    check(validate_sources(f.authored.document, f.authored.sources).empty(), "Generated parts need valid sources");

    // The bar spans the bottom of the root at 24 units and takes its height from the content above it.
    const auto strip = f.border("status");
    check(near(strip.origin.x, 0) && near(strip.size.width, 480) && near(strip.size.height, 24) &&
              near(bottom(strip), 240) && near(f.border("content").size.height, 216),
          "The bar is a 24-unit strip below the content");
    const auto selection = f.border("status-selection");
    const auto progress = f.border("status-check");
    const auto history = f.border("status-history");
    const auto items = f.border("status-items");
    check(near(selection.origin.x, 8) && near(progress.origin.x, right(selection) + 16) &&
              near(right(items), 480 - 8) && near(items.origin.x, right(history) + 16),
          "Leading items start at the left padding edge, past the hidden title, and trailing items end at the right "
          "one, 16 units apart");
    check(near(selection.origin.y + selection.size.height / 2, strip.origin.y + 12.5f, .6f) &&
              near(items.origin.y + items.size.height / 2, strip.origin.y + 12.5f, .6f),
          "Items are centered in the strip below its top border");

    // A narrow bar clips the leading items' end and keeps every item on one line.
    Fixture narrow(sample(), {.node = {.id = "status"}}, {200, 240});
    const auto leading = narrow.border("status-leading");
    check(near(narrow.border("status-trailing").size.width, f.border("status-trailing").size.width) &&
              near(right(narrow.border("status-items")), 200 - 8) &&
              near(narrow.border("status-selection").size.height, selection.size.height) &&
              near(narrow.border("status-check").size.width, progress.size.width) &&
              right(leading) <= narrow.border("status-trailing").origin.x,
          "Trailing items keep their width and leading items keep one line");
    check(near(narrow.border("status").size.height, 24), "A narrow bar keeps its height");

    Fixture styled(sample(), {.node = {.id = "status", .classes = {"bar"}, .style = {.height = Dimension::points(30)}},
                              .item = {.classes = {"muted"}}});
    check(near(styled.border("status").size.height, 30) &&
              find(styled.authored.document.root, "status").classes == std::vector<std::string>{"bar"} &&
              find(styled.authored.document.root, "status-items").classes == std::vector<std::string>{"muted"},
          "Author classes and styles, and item classes, are kept");

    Fixture empty({});
    check(find(empty.authored.document.root, "status-leading").children.empty() &&
              find(empty.authored.document.root, "status-trailing").children.empty() &&
              near(empty.border("status").size.height, 24),
          "An empty bar keeps its strip");
}

void diagnostics() {
    ui::Session session;
    const auto lowered = [&](std::vector<ui::StatusItem> items, ui::StatusBarProps props = {.node = {.id = "s"}},
                             std::string label = "Status") {
        return session.lower(ui::Column({ui::StatusBar(std::move(label), std::move(items), std::move(props))}), actions)
            .diagnostics;
    };
    check(has(lowered(sample(), {}), "status_bar_id", "/root/children/0"), "The bar requires an ID");
    check(has(lowered(sample(), {.node = {.id = "s"}}, ""), "status_bar_label", "/root/children/0"),
          "The bar requires a label");
    check(has(lowered({{"a", "One"}, {"a", "Two", ui::StatusPlacement::trailing}}), "status_item_keys",
              "/root/children/0") &&
              has(lowered({{"", "One"}}), "status_item_keys", "/root/children/0"),
          "Item keys are unique and nonempty across both ends");
    for (const auto* reserved : {"title", "leading", "trailing"})
        check(has(lowered({{reserved, "One"}}), "status_item_keys", "/root/children/0"),
              "Item keys cannot repeat a generated part's suffix");
    check(has(lowered({{"a", ""}}), "status_item_text", "/root/children/0"), "An item needs text");
    check(
        has(lowered({{"a", "One", static_cast<ui::StatusPlacement>(5)}}), "status_item_placement", "/root/children/0"),
        "An unknown placement rejects");
    check(has(lowered(sample(), {.node = {.id = "s"}, .item = {.id = "i"}}), "status_item_id", "/root/children/0"),
          "Item IDs are generated");
    check(lowered(sample()).empty(), "A valid bar lowers without diagnostics");
}

void semantics() {
    Fixture f;
    const auto projected = build_semantic_tree(f.semantic());
    check(projected.value && projected.diagnostics.empty(), "A named bar projects without warnings");
    const auto& nodes = projected.value->nodes;
    const auto entry = [&](std::string_view id) {
        const auto found =
            std::find_if(nodes.begin(), nodes.end(), [&](const SemanticNode& node) { return node.id == id; });
        check(found != nodes.end(), "Missing semantic entry");
        return found;
    };
    const auto bar = entry("status");
    check(bar->role == SemanticRole::status_bar && bar->name == "Status" &&
              bar->name_source == NameSource::relationship && !bar->focusable && bar->actions.empty() && !bar->value,
          "The bar is a named, unfocusable status_bar without actions");
    const auto index = static_cast<std::uint32_t>(bar - nodes.begin());
    const std::array<std::pair<const char*, const char*>, 4> expected{{{"status-selection", "Cube selected"},
                                                                       {"status-check", "Checking items: 8 of 17"},
                                                                       {"status-history", "3 edits"},
                                                                       {"status-items", "17 items"}}};
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto item = entry(expected[i].first);
        check(item->role == SemanticRole::text && item->name == expected[i].second && item->parent == index &&
                  item - nodes.begin() == std::ptrdiff_t(index + 1 + i),
              "Each item is a text entry of the bar, in order");
    }
    check(std::none_of(nodes.begin(), nodes.end(),
                       [](const SemanticNode& node) {
                           return node.id && (*node.id == "status-title" || *node.id == "status-leading" ||
                                              *node.id == "status-trailing");
                       }),
          "The title and both ends have no entries");

    const auto captured = take(capture_semantics(f.semantic(), 4));
    const auto saved = take(save_semantics(captured));
    check(saved.find("\"role\":\"status_bar\"") != std::string::npos && take(load_semantics(saved)) == captured,
          "The role round trips in Semantic JSON");

    const auto inspection = take(capture_inspection({f.tree.get(), f.styles, &f.layout}));
    check(take(resolve_target(inspection, SemanticTarget{SemanticRole::status_bar, "Status"})) ==
              *f.tree->find("status"),
          "A status_bar semantic target resolves");

    // A semantic diff reports a changed item as a name change of its author ID.
    auto items = sample();
    items[3].text = "3 of 17 items shown";
    items.erase(items.begin() + 1);
    Fixture later(std::move(items));
    const auto diff = take(diff_semantics(captured, take(capture_semantics(later.semantic(), 5))));
    const auto* renamed = diff.find("status-items", SemanticChangeKind::name_changed);
    check(renamed && std::get<std::string>(renamed->before) == "17 items" &&
              std::get<std::string>(renamed->after) == "3 of 17 items shown" &&
              diff.find("status-check", SemanticChangeKind::node_removed),
          "Item changes show as name changes and removals");

    check(take(load_document(take(save_document(f.authored.document, actions)), actions)) == f.authored.document,
          "A StatusBar's document round trips");
}

void document_vocabulary() {
    const auto validate_root = [](UiNode child) {
        UiDocument document;
        document.root.children.push_back(std::move(child));
        return validate(document, ValidationContext{{"open"}});
    };
    UiNode bar;
    bar.id = "status";
    bar.properties["collection_role"] = std::string("status_bar");
    UiNode text;
    text.kind = NodeKind::text;
    text.properties["text"] = std::string("17 items");
    bar.children.push_back(text);
    check(validate_root(bar).empty(), "A status_bar with Text validates");
    auto bound = bar;
    bound.events["activate"] = "open";
    check(has(validate_root(bound), "collection_action", "/root/children/0/events/activate"),
          "A binding on the bar rejects");
    UiNode button;
    button.events["activate"] = "open";
    auto controls = bar;
    controls.children.push_back(std::move(button));
    check(validate_root(controls).empty(), "Ordinary controls inside a status_bar validate");

    UiDocument document;
    document.root.children.push_back(bar);
    const auto saved = take(save_document(document));
    check(saved.find("\"collection_role\":\"status_bar\"") != std::string::npos, "The role encodes as a string");
    check(take(load_document(saved)) == document, "The role round trips");
}

// The CPU reference backend paints the strip's top border and fill, and hit testing reaches the items.
void cpu_frame() {
    Fixture f;
    auto list = take(build_paint_list({f.tree.get(), f.styles, &f.layout, &f.text}));
    std::erase_if(list.commands,
                  [](const DrawCommand& command) { return std::holds_alternative<DrawGlyphRun>(command); });
    std::vector<std::uint8_t> target(480 * 240 * 4);
    CpuRenderer renderer;
    renderer.set_target({{480, 240}, target});
    check(renderer.submit({1, {480, 240}, 1}, list).empty(), "The frame submits");
    const auto pixel = [&](Point at) {
        const auto index = (std::size_t(at.y) * 480 + std::size_t(at.x)) * 4;
        return std::array<std::uint8_t, 4>{target[index], target[index + 1], target[index + 2], target[index + 3]};
    };
    const auto strip = f.border("status");
    const auto edge = pixel({240, strip.origin.y});
    const auto fill = pixel({240, strip.origin.y + 12});
    const auto content = pixel({240, strip.origin.y - 4});
    check(edge[0] < fill[0] && edge[2] < fill[2] && fill[2] >= fill[0] && fill[0] < content[0],
          "The bar paints a darker top border over a light blue-gray fill below the white content");

    const auto hit = take(hit_test({f.tree.get(), f.styles, &f.layout}, f.center("status-items")));
    check(hit.target && f.tree->get(*hit.target)->id == "status-items", "A press on an item hits the item");
}
} // namespace

int main() {
    try {
        composition();
        diagnostics();
        semantics();
        document_vocabulary();
        cpu_frame();
        std::cout
            << "StatusBar composition, diagnostics, semantics, document vocabulary and CPU frame checks passed.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
