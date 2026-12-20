#include <kumihimo/style/widget_tokens.hpp>
#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/input/focus.hpp>
#include <kumihimo/input/modal.hpp>
#include <kumihimo/input/pointer.hpp>
#include <kumihimo/semantics/semantics.hpp>
#include "../check.hpp"
#include <algorithm>
#include <iostream>

using namespace kumihimo;
using kumihimo::test::check;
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
const ValidationContext actions{{"open", "palette.search", "file.open", "file.save", "view.zoom_in"}};
const std::vector<ui::CommandPaletteItem> commands{
    {"file.open", "Open file", "File", "Ctrl+O", "file.open"},
    {"file.save", "Save", "File", "Ctrl+S", "file.save", true},
    {"view.zoom_in", "Zoom in", "", "", "view.zoom_in"},
};
struct Fixture {
    ui::Session session;
    TextEditState query = take(make_text_edit_state(1, "fi"));
    std::vector<ui::CommandPaletteItem> items = commands;
    std::optional<std::string> active = "file.open";
    bool open = true;
    std::string detail = "Open a document from disk.";
    ui::Presentation authored;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutResult layout;
    Size viewport{640, 360};
    ui::Element form() const {
        return ui::Column({ui::Button("Open palette", "open", {.node = {.id = "opener"}}),
                           ui::CommandPalette("Command palette", query, "palette.search", items, active,
                                              {.node = {.id = "palette"}, .open = open, .detail = detail})},
                          {.id = "root", .style = {.height = Dimension::points(360), .text = {.size = 14.f}}});
    }
    void build() {
        authored = take(session.lower(form(), actions));
        tree = take(UiTree::create(authored.document, actions));
        const StyleSheet sheet;
        styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles, nullptr, authored.defaults}));
        layout = take(compute_layout({tree.get(), styles, viewport, &text, {}}));
    }
    HitTestInput hit() const { return {tree.get(), styles, &layout}; }
    SemanticInput semantic(std::optional<NodeHandle> focused = {}) const {
        return {tree.get(), styles, &layout, focused};
    }
    NodeHandle node(std::string_view id) const {
        const auto found = tree->find(id);
        check(found.has_value(), "Missing palette node " + std::string(id));
        return *found;
    }
    const UiNode& authored_node(std::string_view id) const { return *tree->get(node(id)); }
    const LayoutBox& box(std::string_view id) const {
        const auto target = node(id);
        return *std::find_if(layout.boxes.begin(), layout.boxes.end(),
                             [&](const LayoutBox& box) { return box.node == target; });
    }
    bool shown(std::string_view id) const { return styles[node(id).index].display != Display::none; }
    std::string text_of(std::string_view id) const {
        return std::get<std::string>(authored_node(id).properties.at("text"));
    }
};
const SemanticNode& entry(const SemanticTree& tree, std::string_view id) {
    const auto at =
        std::find_if(tree.nodes.begin(), tree.nodes.end(), [&](const SemanticNode& node) { return node.id == id; });
    check(at != tree.nodes.end(), "Missing palette semantic entry " + std::string(id));
    return *at;
}

void composition() {
    Fixture f;
    f.build();
    check(f.shown("palette") && f.shown("palette-panel") && !f.shown("palette-title") && !f.shown("palette-list-title"),
          "An open palette shows its panel; the titles name without taking space");
    check(f.authored_node("palette-search").events.at("activate") == "palette.search" &&
              f.text_of("palette-search-placeholder") == "Type a command" && !f.shown("palette-search-placeholder"),
          "The search box edits the query through its own action");
    check(f.text_of("palette-list-category-file.open") == "File:" &&
              f.text_of("palette-list-label-file.open") == "Open file" &&
              f.text_of("palette-list-shortcut-file.open") == "Ctrl+O" &&
              !f.tree->find("palette-list-category-view.zoom_in") &&
              !f.tree->find("palette-list-shortcut-view.zoom_in"),
          "Rows hold optional category and shortcut parts around the label");
    check(f.text_of("palette-detail") == "Open a document from disk." && !f.tree->find("palette-empty"),
          "The detail line follows the list; the empty message is absent with items");
    check(f.styles[f.node("palette-list-item-file.open").index].background ==
                  std::get<Color>(default_token_value(WidgetToken::selection)) &&
              f.styles[f.node("palette-list-item-view.zoom_in").index].background == Color{0, 0, 0, 0},
          "Only the active row takes the selection fill from its look");
    const auto& panel = f.box("palette-panel").border_box;
    const auto& search = f.box("palette-search").border_box;
    const auto& list = f.box("palette-list").border_box;
    const auto& shortcut = f.box("palette-list-shortcut-file.open").border_box;
    const auto& row = f.box("palette-list-item-file.open").border_box;
    check(panel.size.width == 480 && panel.origin.x == (640 - 480) / 2.f && panel.origin.y == 24 &&
              search.origin.y < list.origin.y && list.size.height <= 220,
          "The 480-unit panel sits near the top with the search box above the bounded list");
    check(shortcut.origin.x + shortcut.size.width == row.origin.x + row.size.width - 8,
          "The shortcut sits at the row's end");

    // No items show the empty message; an empty detail composes none; a closed palette is hidden.
    f.items.clear();
    f.active.reset();
    f.detail.clear();
    f.build();
    check(f.text_of("palette-empty") == "No matching commands." && !f.tree->find("palette-detail"),
          "An empty list shows the empty message");
    f.open = false;
    f.build();
    check(!f.shown("palette"), "A closed palette is hidden");
}

void semantics_and_input() {
    Fixture f;
    f.build();
    FocusDispatcher focus;
    ModalDispatcher modal("palette");
    // Opening focuses the search box: rows take no focus.
    const auto opened = take(modal.refresh(f.hit()));
    check(opened.active && opened.focus == f.node("palette-search"), "Opening must focus the search box");
    (void)take(focus.focus(f.hit(), *opened.focus));
    const auto focused = take(focus.refresh(f.hit())).focused;
    const auto tree = take(build_semantic_tree(f.semantic(focused)));
    const auto& dialog = entry(tree, "palette");
    const auto& box = entry(tree, "palette-search");
    const auto& list = entry(tree, "palette-list");
    const auto& open = entry(tree, "palette-list-item-file.open");
    const auto& save = entry(tree, "palette-list-item-file.save");
    const auto& zoom = entry(tree, "palette-list-item-view.zoom_in");
    check(dialog.role == SemanticRole::dialog && dialog.name == "Command palette" &&
              box.role == SemanticRole::search_input && box.name == "Command palette" && box.value == "fi" &&
              box.focused && list.role == SemanticRole::list && list.name == "Commands",
          "The palette projects a named dialog, search box and list");
    check(open.role == SemanticRole::list_item && open.name == "Open file" && open.selected == true &&
              !open.focusable && open.enabled &&
              open.actions == std::vector<SemanticAction>{{"activate", "file.open"}} && zoom.selected == false &&
              !zoom.focusable,
          "Rows are named by their label, the active one selected, none focusable");
    check(save.name == "Save" && !save.enabled && save.actions.empty(), "A disabled row offers no action");
    check(!entry(tree, "opener").enabled, "The background is blocked while the palette is open");
    // Tab stays on the search box, the only focus stop.
    (void)take(focus.dispatch(f.hit(), {1us, FocusNext{}}));
    check(take(focus.refresh(f.hit())).focused == f.node("palette-search"), "Tab must stay in the search box");

    // A row's action is requested by semantic activation and by a pointer click alike.
    const auto requested =
        take(request_semantic_action(f.semantic(), f.node("palette-list-item-view.zoom_in"), "activate"));
    check(requested.action == "view.zoom_in", "Semantic activation must request the row's command");
    check(!request_semantic_action(f.semantic(), f.node("palette-list-item-file.save"), "activate"),
          "A disabled row must reject activation");
    PointerDispatcher pointer;
    const auto& zoom_box = f.box("palette-list-item-view.zoom_in").border_box;
    const Point center{zoom_box.origin.x + zoom_box.size.width / 2, zoom_box.origin.y + zoom_box.size.height / 2};
    (void)take(pointer.dispatch(f.hit(), {2us, PointerDown{{1}, center}}));
    const auto released = take(pointer.dispatch(f.hit(), {3us, PointerUp{{1}, center}}));
    check(released.actions.size() == 1 && released.actions.front().action == "view.zoom_in",
          "A click must request the row's command");
}

void rejection() {
    ui::Session session;
    const auto query = take(make_text_edit_state(1, ""));
    const auto missing =
        session.lower(ui::CommandPalette("Commands", query, "palette.search", commands, std::nullopt), actions);
    check(!missing && std::any_of(missing.diagnostics.begin(), missing.diagnostics.end(),
                                  [](const Diagnostic& error) { return error.code == "palette_id"; }),
          "A palette needs a stable ID");
    const auto unknown = session.lower(
        ui::CommandPalette("Commands", query, "palette.search", commands, "edit.undo", {.node = {.id = "palette"}}),
        actions);
    check(!unknown && std::any_of(unknown.diagnostics.begin(), unknown.diagnostics.end(),
                                  [](const Diagnostic& error) { return error.code == "collection_selection"; }),
          "The active key must name an item");
    auto repeated = commands;
    repeated.push_back(commands.front());
    const auto duplicate = session.lower(
        ui::CommandPalette("Commands", query, "palette.search", repeated, std::nullopt, {.node = {.id = "palette"}}),
        actions);
    check(!duplicate && std::any_of(duplicate.diagnostics.begin(), duplicate.diagnostics.end(),
                                    [](const Diagnostic& error) { return error.code == "collection_keys"; }),
          "Row keys must be unique");
}
} // namespace

int main() {
    try {
        composition();
        semantics_and_input();
        rejection();
        std::cout << "CommandPalette composition, semantics, input and rejection checks passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
