#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/input/focus.hpp>
#include <kumihimo/input/scroll.hpp>
#include <kumihimo/replay/replay_serialization.hpp>
#include <kumihimo/semantics/semantic_snapshot.hpp>
#include "../check.hpp"
#include <algorithm>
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
const ValidationContext actions{{"select", "toggle"}};

std::string key(std::size_t i) { return "k" + std::to_string(i); }
std::vector<ui::ListItem> rows(std::size_t count, std::initializer_list<std::size_t> disabled = {}) {
    std::vector<ui::ListItem> result;
    result.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
        result.push_back({key(i), "Row " + std::to_string(i), "select",
                          std::find(disabled.begin(), disabled.end(), i) != disabled.end()});
    return result;
}
// `folders` expanded folders f<i> of `leaves` leaves f<i>-<j>, then a collapsed "closed" folder.
std::vector<ui::TreeItem> folders(std::size_t folders, std::size_t leaves, std::size_t collapsed = 1000) {
    std::vector<ui::TreeItem> result;
    for (std::size_t i = 0; i < folders; ++i) {
        ui::TreeItem folder{"f" + std::to_string(i), "Folder " + std::to_string(i), "select", "toggle", i != collapsed};
        for (std::size_t j = 0; j < leaves; ++j)
            folder.children.push_back({folder.key + "-" + std::to_string(j), "Leaf " + std::to_string(j), "select"});
        result.push_back(std::move(folder));
    }
    result.push_back({"closed", "Closed", "select", "toggle", false, false, {{"closed-0", "Hidden", "select"}}});
    return result;
}
// The placeholder text's title and row heights, so that estimated rows stand where laid out ones do.
constexpr float title_height = 20, row_height = 24;
ui::CollectionProps props(std::string id, ui::VirtualLayout layout, std::size_t overscan) {
    const float height = layout.viewport.height;
    layout.header = title_height;
    return {.node = {.id = std::move(id), .style = {.height = Dimension::points(height)}},
            .virtual_rows = ui::VirtualRows{std::move(layout), row_height, overscan}};
}

struct View {
    UiDocument document;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    LayoutResult layout;
    HitTestInput hit() const { return {tree.get(), styles, &layout}; }
    SemanticInput semantic(std::optional<NodeHandle> focused = {}) const {
        return {tree.get(), styles, &layout, focused};
    }
    std::optional<NodeHandle> find(std::string_view id) const { return tree->find(id); }
    NodeHandle node(std::string_view id) const {
        const auto found = tree->find(id);
        check(found.has_value(), "Expected a realized node");
        return *found;
    }
    const LayoutBox& box(std::string_view id) const {
        const auto target = node(id);
        const auto found = std::find_if(layout.boxes.begin(), layout.boxes.end(),
                                        [&](const LayoutBox& box) { return box.node == target; });
        check(found != layout.boxes.end(), "Expected a displayed row");
        return *found;
    }
    std::size_t items() const {
        return static_cast<std::size_t>(std::count_if(
            document.root.children.front().children.begin(), document.root.children.front().children.end(),
            [](const UiNode& node) {
                const auto role = node.properties.find("collection_role");
                return role != node.properties.end() && (std::get<std::string>(role->second) == "list_item" ||
                                                         std::get<std::string>(role->second) == "tree_item");
            }));
    }
};
PlaceholderTextShaper text;

View build(const ui::Element& collection, std::string_view scroll_id, float offset, const StyleSheet& sheet = {},
           Size viewport = {160, 140}) {
    ui::Session session;
    auto authored = take(session.lower(ui::Column({collection}, {.id = "root"}), actions));
    View view;
    view.document = authored.document;
    view.tree = take(UiTree::create(view.document, actions));
    view.styles = take(resolve_styles({view.tree.get(), &sheet, {}, authored.styles}));
    std::vector<Point> offsets(view.tree->size());
    offsets[view.node(scroll_id).index] = {0, offset};
    view.layout = take(compute_layout({view.tree.get(), view.styles, viewport, &text, offsets}));
    return view;
}
const SemanticNode& entry(const SemanticTree& tree, std::string_view id) {
    const auto at =
        std::find_if(tree.nodes.begin(), tree.nodes.end(), [&](const SemanticNode& node) { return node.id == id; });
    check(at != tree.nodes.end(), "Missing semantic entry");
    return *at;
}

void bounded_realization() {
    ui::Session session;
    check(!session.lower(ui::ListView("Log", {}, rows(10000), {.node = {.id = "list"}}), actions).value,
          "An ordinary ListView cannot hold this many logical rows within the document node limit");
    const float offset = title_height + 2500 * row_height;
    const auto view = build(ui::ListView("Log", "k2501", rows(10000),
                                         props("list", {.viewport = {160, 5 * row_height}, .offset = offset}, 2)),
                            "list", offset);
    check(view.items() == 11, "Realize the viewport plus overscan and the first/last rows only");
    check(view.tree->size() < 60, "The realized document stays small");
    const auto& list = view.box("list");
    check(list.scroll && list.scroll->extent.height == title_height + 10000 * row_height &&
              list.scroll->offset.y == offset,
          "Spacers keep the scroll extent equal to every logical row stacked");
    for (std::size_t i = 2498; i < 2507; ++i)
        check(view.box("list-item-" + key(i)).border_box.origin.y ==
                  list.border_box.origin.y + (static_cast<float>(i) - 2500) * row_height,
              "Realized rows sit at their logical positions");
    check(view.box("list-item-k9999").border_box.origin.y == list.border_box.origin.y + 7499 * row_height,
          "The last row stays at its logical position for End");
    check(!view.find("list-item-k2497") && !view.find("list-item-k2507"), "Rows beyond overscan stay unrealized");

    const auto semantics = take(build_semantic_tree(view.semantic()));
    check(entry(semantics, "list").item_count == 10000 && entry(semantics, "list").name == "Log",
          "The list reports its logical count and title");
    check(entry(semantics, "list-item-k2501").item_position == 2502 &&
              entry(semantics, "list-item-k2501").selected == true &&
              entry(semantics, "list-item-k0").item_position == 1,
          "Realized rows report 1-based logical positions and controlled selection");
    const auto exposed = std::count_if(semantics.nodes.begin(), semantics.nodes.end(),
                                       [](const SemanticNode& node) { return node.role == SemanticRole::list_item; });
    check(exposed == 11, "Only realized rows are semantic entries");
    auto snapshot = take(capture_semantics(view.semantic(), 3));
    check(take(load_semantics(take(save_semantics(snapshot)))) == snapshot,
          "Logical count/position survive Semantic JSON");
    auto bad = snapshot;
    bad.nodes.back().item_count = 4;
    check(!validate(bad).empty(), "Only collections carry an item count");
    bad = snapshot;
    for (auto& node : bad.nodes)
        if (node.role == SemanticRole::list_item) node.item_position = 0;
    check(!validate(bad).empty(), "Positions are 1-based");
    check(take(load_document(take(save_document(view.document, actions)), actions)) == view.document,
          "Virtual collections survive UI JSON");

    ReplayRecording recording;
    recording.context = actions;
    recording.viewport = {160, 140};
    recording.document = view.document;
    recording.styles = view.styles;
    recording.steps = {ReplaySemanticAction{SemanticTarget{SemanticRole::list_item, "Row 2500"}, "activate"}};
    const auto replay = take(play_replay(take(load_replay(take(save_replay(recording)))), text));
    check(replay.actions.size() == 1 && replay.actions.front().action == "select" &&
              replay.semantics.front().nodes == own_semantic_records(semantics),
          "Replay acts on realized rows and retains logical observations");

    const auto scrolled =
        take(route_scroll(view.hit(), {{list.border_box.origin.x + 4, list.border_box.origin.y + 4}, {0, 190000}}));
    check(scrolled.updates.size() == 1 && scrolled.updates.front().offset.y == title_height + 9995 * row_height,
          "Wheel input scrolls across unrealized rows to the logical end");
}

void tree_realization() {
    ui::VirtualLayout layout{.viewport = {160, 3 * row_height},
                             .offset = title_height + (10 * 21 + 1 + 15) * row_height};
    auto view =
        build(ui::TreeView("Scene", "closed-0", folders(30, 20), props("tree", layout, 0)), "tree", layout.offset);
    check(view.items() == 3 + 1 + 1 + 1, "Window, first, last and the window's ancestor");
    check(view.box("tree-item-f10").border_box.origin.y < view.box("tree").border_box.origin.y,
          "An ancestor scrolled past is realized at its logical position");
    auto semantics = take(build_semantic_tree(view.semantic()));
    const auto& leaf = entry(semantics, "tree-item-f10-15");
    check(semantics.nodes[leaf.parent].id == "tree-item-f10" && leaf.item_position == 227 &&
              entry(semantics, "tree").item_count == 30 * 21 + 1,
          "Logical hierarchy, positions and the visible count are preserved");

    FocusDispatcher focus;
    std::chrono::microseconds time{};
    (void)take(focus.focus(view.hit(), view.node("tree-item-f10-15")));
    check(take(focus.dispatch(view.hit(), {time += 1us, Navigate{Direction::left}})).focused ==
              view.node("tree-item-f10"),
          "Left reaches a parent outside the viewport");
    const auto collapse = take(focus.dispatch(view.hit(), {time += 1us, Navigate{Direction::left}}));
    check(collapse.actions.size() == 1 && collapse.actions.front().binding == "collapse",
          "Left on an open branch requests its ordinary collapse command");

    (void)take(focus.focus(view.hit(), view.node("tree-item-f10-15")));
    layout.pinned = {"f10-15"};
    layout.offset = 0;
    view = build(ui::TreeView("Scene", {}, folders(30, 20, 10), props("tree", layout, 0)), "tree", 0);
    const auto concealed = view.find("tree-item-f10-15");
    check(view.find("tree-item-f10") && concealed &&
              std::none_of(view.layout.boxes.begin(), view.layout.boxes.end(),
                           [&](const LayoutBox& box) { return box.node == *concealed; }),
          "A collapsed pinned row stays as a display-none row after its visible ancestor");
    semantics = take(build_semantic_tree(view.semantic()));
    check(std::none_of(semantics.nodes.begin(), semantics.nodes.end(),
                       [](const SemanticNode& node) { return node.id == "tree-item-f10-15"; }),
          "A concealed row has no semantic entry");
    check(take(focus.refresh(view.hit())).focused == view.node("tree-item-f10"),
          "Focus recovers to the collapsed ancestor");
}

void rejection() {
    ui::Session session;
    auto reject = [&](const ui::Element& element, std::string_view code) {
        check(has(session.lower(element, actions).diagnostics, code, "/root"), std::string("Expected ") += code);
    };
    const auto rejected = [&](std::size_t count, ui::VirtualRows virtual_rows, std::string_view code) {
        reject(ui::ListView("Rows", {}, rows(count), {.node = {.id = "list"}, .virtual_rows = std::move(virtual_rows)}),
               code);
    };
    rejected(3, {.estimate = 0}, "virtual_window");
    rejected(3, {.overscan = 65}, "virtual_window");
    rejected(3, {.layout = {.offset = std::nanf("")}}, "virtual_window");
    rejected(3, {.layout = {.pinned = std::vector<std::string>(65, "k0")}}, "virtual_window");
    rejected(20, {.estimate = 1000000}, "virtual_extent");
    rejected(2000, {.layout = {.viewport = {100, 30000}}}, "collection_limit");
    reject(ui::ListView("Rows", {}, rows(3), {.virtual_rows = ui::VirtualRows{}}), "collection_id");
    reject(ui::RadioGroup("Rows", {}, rows(3), {.node = {.id = "list"}, .virtual_rows = ui::VirtualRows{}}),
           "collection_virtual_rows");
    const auto grid = [](std::size_t count, ui::VirtualGridProps props = {}) {
        std::vector<ui::VirtualItem> items;
        for (std::size_t i = 0; i < count; ++i) items.push_back({key(i), "Item"});
        if (!props.node.id) props.node.id = "grid";
        return ui::VirtualGrid("Items", std::move(items), [](std::size_t) { return ui::Text("Item"); }, props);
    };
    check(session.lower(grid(3), actions).diagnostics.empty(), "A VirtualGrid must lower without the runtime facade");
    reject(grid(3, {.columns = 0}), "virtual_window");
    reject(grid(3, {.estimate = 0}), "virtual_window");
    reject(grid(3, {.overscan = 65}), "virtual_window");
    reject(grid(3, {.row_gap = -1}), "virtual_window");
    reject(grid(20, {.estimate = 1000000}), "virtual_extent");
    reject(grid(2000, {.layout = {.viewport = {100, 9000}}, .estimate = 20}), "collection_limit");
    reject(grid(3, {.node = {.id = ""}}), "collection_id");
    reject(ui::VirtualGrid("Items", {{"a", ""}, {"a", ""}}, [](std::size_t) { return ui::Text("Item"); },
                           {.node = {.id = "grid"}}),
           "collection_keys");
    reject(ui::VirtualGrid("Items", {{"a", ""}}, {}, {.node = {.id = "grid"}}), "virtual_item");
    reject(ui::ListView("", {}, rows(3), props("list", {}, 2)), "collection_label");
    reject(ui::ListView("Rows", "missing", rows(3), props("list", {}, 2)), "collection_selection");
    auto duplicate = folders(2, 2, 1);
    duplicate.back().children.front().key = "f0-0"; // Hidden under a collapsed branch, still validated.
    reject(ui::TreeView("Scene", {}, duplicate, props("tree", {}, 2)), "collection_keys");
    auto leaf = folders(1, 1);
    leaf.front().children.front().toggle_action = "toggle";
    reject(ui::TreeView("Scene", {}, leaf, props("tree", {}, 2)), "tree_leaf");
    check(session.lower(ui::ListView("Rows", {}, {}, props("list", {}, 2)), actions).value.has_value(),
          "An empty virtual collection is valid");

    UiDocument document;
    document.root.properties["collection_role"] = std::string("list");
    document.root.properties["item_count"] = 3.0;
    for (const double position : {2.0, 1.0}) {
        UiNode item;
        item.properties["collection_role"] = std::string("list_item");
        item.properties["item_position"] = position;
        document.root.children.push_back(std::move(item));
    }
    check(has(validate(document), "item_position", "/root/children/1/properties/item_position"),
          "Positions must increase in collection order");
    document.root.children[1].properties["item_position"] = 4.0;
    check(has(validate(document), "item_position", "/root/children/1/properties/item_position"),
          "Positions must stay within the count");
    document.root.children[1].properties.erase("item_position");
    check(validate(document).empty(), "Display-none rows of a counted collection may omit positions");
    document.root.properties["item_count"] = 2.5;
    check(has(validate(document), "item_count", "/root/properties/item_count"), "Counts must be whole");
    document.root.properties.erase("item_count");
    document.root.children.pop_back();
    check(has(validate(document), "item_position", "/root/children/0/properties/item_position"),
          "A position requires the collection's count");
    document.root.properties["collection_role"] = std::string("menu");
    document.root.properties["item_count"] = 1.0;
    check(has(validate(document), "collection_state", "/root/properties/item_count"),
          "Only lists, trees and tables report a count");
}
} // namespace

int main() {
    try {
        bounded_realization();
        tree_realization();
        rejection();
        std::cout << "Virtual collection checks passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
