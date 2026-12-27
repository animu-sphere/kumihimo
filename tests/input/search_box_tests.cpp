#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/input/focus.hpp>
#include <kumihimo/input/text_pointer.hpp>
#include <kumihimo/inspection/invariants.hpp>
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
const ValidationContext actions{{"before", "filter.edit", "after", "pick.a", "pick.b", "pick.c", "pick.d", "open"}};
struct Fixture {
    ui::Session session;
    Signal<TextEditState> query = session.state("query", take(make_text_edit_state(1, "")));
    Signal<bool> disabled = session.state("disabled", false);
    ui::Presentation authored;
    UiDocument document;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutResult layout;
    Size viewport{320, 240};
    ui::Element form() const {
        return ui::Column({ui::Button("Before", "before", {.node = {.id = "before"}}),
                           ui::SearchBox("Filter items", query, "filter.edit",
                                         {.node = {.id = "filter", .style = {.width = Dimension::points(200)}},
                                          .disabled = disabled,
                                          .placeholder = "Filter"}),
                           ui::Button("After", "after", {.node = {.id = "after"}})},
                          {.id = "root", .style = {.align = Align::start, .text = {.size = 20.f}}});
    }
    void build() {
        authored = take(session.lower(form(), actions));
        document = authored.document;
        tree = take(UiTree::create(document, actions));
        const StyleSheet sheet;
        styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles}));
        layout = take(compute_layout({tree.get(), styles, viewport, &text, {}}));
    }
    void write(std::string text) {
        auto next = take(make_text_edit_state(1, std::move(text)));
        session.update([&] { query.write(next); });
        build();
    }
    HitTestInput hit() const { return {tree.get(), styles, &layout}; }
    SemanticInput semantic(std::optional<NodeHandle> focused = {}) const {
        return {tree.get(), styles, &layout, focused};
    }
    NodeHandle node(std::string_view id) const { return *tree->find(id); }
    const LayoutBox& box(std::string_view id) const {
        const auto target = node(id);
        return *std::find_if(layout.boxes.begin(), layout.boxes.end(),
                             [&](const LayoutBox& box) { return box.node == target; });
    }
    bool shown(std::string_view id) const { return styles[node(id).index].display != Display::none; }
};
const SemanticNode& entry(const SemanticTree& tree, std::string_view id) {
    const auto at =
        std::find_if(tree.nodes.begin(), tree.nodes.end(), [&](const SemanticNode& node) { return node.id == id; });
    check(at != tree.nodes.end(), "Missing search semantic entry");
    return *at;
}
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
Property text(const char* value) { return Property{std::string(value)}; }

void composition() {
    Fixture f;
    f.build();
    const auto& owner = find(f.document.root, "filter");
    check(owner.properties.at("edit_role") == text("search_input") && owner.properties.at("edit_value") == text("") &&
              owner.properties.at("labelled_by") == Property{NodeReference{"filter-label"}} &&
              owner.events.at("activate") == "filter.edit" && owner.children.size() == 3 &&
              owner.children[0].id == "filter-label" && owner.children[1].id == "filter-field" &&
              owner.children[2].id == "filter-clear" && owner.children[1].children.size() == 2 &&
              owner.children[1].children[0].id == "filter-value" &&
              owner.children[1].children[1].id == "filter-placeholder" &&
              owner.children[1].children[1].properties.at("text") == text("Filter"),
          "SearchBox must lower to a labelled search_input Row with label, field and clear parts");
    check(validate_sources(f.authored.document, f.authored.sources).empty(), "Generated parts need valid sources");
    check(!f.shown("filter-label") && f.shown("filter-placeholder") && !f.shown("filter-clear"),
          "An empty query shows the placeholder without the clear part; the label takes no space");
    check(f.box("filter").border_box.size.width == 200 && f.box("filter-field").border_box.size.width == 200,
          "The field takes the whole box while the clear part is hidden");

    f.write("Cube");
    check(find(f.document.root, "filter").properties.at("edit_value") == text("Cube") &&
              find(f.document.root, "filter-value").properties.at("text") == text("Cube") &&
              !f.shown("filter-placeholder") && f.shown("filter-clear") &&
              f.box("filter-clear").border_box.size.width == 20 &&
              f.box("filter-field").border_box.size.width == 200 - 4 - 20,
          "A query hides the placeholder and shows the 20-unit clear part after the gap");

    auto composing = take(make_text_edit_state(1, ""));
    composing = take(edit_text(composing, {1, composing.revision, TextCompositionStart{}}));
    composing =
        take(edit_text(composing, {1, composing.revision, TextCompositionUpdate{composing.composition->id, "に", 3}}));
    f.session.update([&] { f.query.write(composing); });
    f.build();
    check(find(f.document.root, "filter").properties.at("edit_value") == text("に") && !f.shown("filter-placeholder") &&
              f.shown("filter-clear"),
          "An open composition presents its preedit as the query");

    ui::Session literal;
    const auto plain = take(literal.lower(
        ui::SearchBox("Search", take(make_text_edit_state(2, "x")), "filter.edit", {.node = {.id = "plain"}}),
        actions));
    const auto& field = find(plain.document.root, "plain-field");
    // Preorder styles end with the clear part and its glyph Text.
    check(field.children.size() == 1 && plain.styles[plain.styles.size() - 2].display == std::nullopt,
          "Without a placeholder the field holds only the value; a literal query shows the clear part");
}

void semantics() {
    Fixture f;
    f.write("Sphere");
    const auto tree = take(build_semantic_tree(f.semantic()));
    const auto& box = entry(tree, "filter");
    check(box.role == SemanticRole::search_input && box.name == "Filter items" &&
              box.name_source == NameSource::relationship && box.value == "Sphere" && box.focusable && !box.selected &&
              !box.expanded && box.actions == std::vector<SemanticAction>{{"activate", "filter.edit"}},
          "SearchBox must project a labelled search_input with its presented query");
    check(std::none_of(tree.nodes.begin(), tree.nodes.end(),
                       [](const SemanticNode& node) {
                           return node.id == "filter-clear" || node.name == "Sphere" || node.name == "\xc3\x97" ||
                                  node.name == "Filter";
                       }),
          "Label, value, placeholder and clear parts are presentational");
    std::chrono::microseconds time{0};
    FocusDispatcher focus;
    (void)take(focus.focus(f.hit(), f.node("before")));
    check(take(focus.dispatch(f.hit(), {++time, FocusNext{}})).focused == f.node("filter") &&
              take(focus.dispatch(f.hit(), {++time, FocusNext{}})).focused == f.node("after"),
          "The search box is one Tab stop");

    const auto center = [&](std::string_view id) {
        const auto rect = f.box(id).border_box;
        return Point{rect.origin.x + rect.size.width / 2, rect.origin.y + rect.size.height / 2};
    };
    check(take(text_pointer_target(f.hit(), center("filter-field"))) == f.node("filter") &&
              !take(text_pointer_target(f.hit(), center("filter-clear"))),
          "The field places the caret; the clear part keeps its own press meaning");

    f.session.update([&] { f.disabled.write(true); });
    f.build();
    const auto disabled_tree = take(build_semantic_tree(f.semantic()));
    const auto& disabled = entry(disabled_tree, "filter");
    check(!disabled.enabled && !disabled.focusable && disabled.actions.empty() && disabled.value == "Sphere",
          "A disabled search box stays exposed with its query but without actions or focus");
}

void codecs() {
    Fixture f;
    f.write("Light");
    const auto saved_document = take(save_document(f.document, actions));
    check(saved_document.find(R"("edit_role":"search_input")") != std::string::npos &&
              take(load_document(saved_document, actions)) == f.document,
          "The search role and query must survive UI JSON");
    const auto snapshot = take(capture_semantics(f.semantic(), 3));
    const auto saved = take(save_semantics(snapshot));
    check(saved.find(R"("role":"search_input")") != std::string::npos &&
              saved.find(R"("value":"Light")") != std::string::npos && take(load_semantics(saved)) == snapshot,
          "The search role and value must round trip in Semantic JSON");
    const auto inspection = take(capture_inspection({f.tree.get(), f.styles, &f.layout}));
    const SemanticTarget filter{SemanticRole::search_input, "Filter items"};
    check(take(resolve_target(inspection, filter)) == f.node("filter"), "Inspection must resolve search targets");
    const std::vector<UiInvariant> invariants{{"filter", SemanticNameInvariant{filter, "Filter items"}}};
    check(take(evaluate_invariants({&inspection, invariants, f.viewport})).passed(),
          "Invariant schema must accept search targets");
    for (const auto version : {replay_version, replay_host_version}) {
        ReplayRecording recording;
        recording.version = version;
        recording.context = actions;
        recording.viewport = f.viewport;
        recording.document = f.document;
        recording.styles = f.styles;
        recording.steps = {ReplayFocus{filter}, InputEvent{1us, Activate{}}, ReplaySemanticAction{filter, "activate"}};
        const auto restored = take(load_replay(take(save_replay(recording))));
        check(restored == recording, "Replay codecs must retain search targets");
        const auto output = take(play_replay(restored, f.text));
        check(output.actions.size() == 2 && output.actions[0].action == "filter.edit" &&
                  output.actions[1].action == "filter.edit",
              "Replay must share keyboard and semantic search activation");
        check(!output.semantics.empty() &&
                  std::any_of(output.semantics.back().nodes.begin(), output.semantics.back().nodes.end(),
                              [](const ReplaySemanticNode& node) {
                                  return node.role == SemanticRole::search_input && node.value == "Light";
                              }),
              "Replay semantic observations carry the query");
    }
}

void matching() {
    check(ui::search_matches("", "Cube") && ui::search_matches("  ", "Cube") && ui::search_matches("cu", "Cube") &&
              ui::search_matches("UBE", "Cube") && ui::search_matches(" be\t", "Cube") &&
              ui::search_matches("Extra 1", "extra 10") && !ui::search_matches("Cubes", "Cube") &&
              !ui::search_matches("x", "") && !ui::search_matches("ub e", "Cube"),
          "Matching is a trimmed substring test with ASCII case folding");
    check(ui::search_matches("に", "にほんご") && !ui::search_matches("\xc3\xa9", "\xc3\x89") &&
              !ui::search_matches("e", "\xc3\xa9"),
          "Non-ASCII bytes compare exactly, without Unicode case folding or normalization");

    const std::vector<ui::ListItem> list{
        {"a", "Alpha", "pick.a"}, {"b", "Beta", "pick.b", true}, {"c", "Gamma", "pick.c"}};
    const auto kept = ui::filter_items(list, "a");
    check(kept.size() == 3, "Every label containing 'a' stays");
    const auto beta = ui::filter_items(list, "ET");
    check(beta.size() == 1 && beta[0].key == "b" && beta[0].action == "pick.b" && beta[0].disabled,
          "A kept list item keeps its key, action and disabled state");
    check(ui::filter_items(list, "zz").empty() && ui::filter_items(list, "").size() == list.size(),
          "No match keeps no items; an empty query keeps them all");

    const std::vector<ui::TreeItem> tree{
        {"scene",
         "Scene",
         "pick.a",
         "open",
         false,
         false,
         {{"cube", "Cube", "pick.b"},
          {"group", "Group", "pick.c", "open", false, false, {{"cone", "Cone", "pick.d"}}}}}};
    const auto unchanged = ui::filter_items(tree, " ");
    check(unchanged.size() == 1 && !unchanged[0].expanded && unchanged[0].children.size() == 2 &&
              unchanged[0].children[1].children.size() == 1,
          "An empty query returns the tree unchanged, collapsed branches included");
    const auto cones = ui::filter_items(tree, "co");
    check(cones.size() == 1 && cones[0].expanded && cones[0].toggle_action == "open" && cones[0].children.size() == 1 &&
              cones[0].children[0].key == "group" && cones[0].children[0].expanded &&
              cones[0].children[0].children.size() == 1 && cones[0].children[0].children[0].key == "cone",
          "A match inside collapsed branches keeps and expands every ancestor");
    const auto group = ui::filter_items(tree, "group");
    check(group[0].children.size() == 1 && group[0].children[0].children.empty() &&
              group[0].children[0].toggle_action.empty() && !group[0].children[0].expanded,
          "A matching branch without matching descendants becomes a leaf");
    const auto scene = ui::filter_items(tree, "scene");
    check(scene.size() == 1 && scene[0].children.empty() && scene[0].toggle_action.empty() && !scene[0].expanded,
          "A matching root keeps no unmatched children");
    check(ui::filter_items(tree, "missing").empty(), "No match leaves an empty tree");
    check(ui::virtual_keys(cones) == std::vector<std::string>{"scene", "group", "cone"},
          "Every remaining row of a filtered tree is visible");

    const std::vector<ui::TreeItem> unread{
        {.key = "set", .label = "Set", .action = "pick.a", .toggle_action = "open", .unloaded_children = true},
        {.key = "other",
         .label = "Other set",
         .action = "pick.b",
         .toggle_action = "open",
         .children = {{.key = "part", .label = "Part", .action = "pick.c"}},
         .unloaded_children = true}};
    const auto sets = ui::filter_items(unread, "set");
    check(sets.size() == 2 && sets[0].unloaded_children && !sets[0].expanded && sets[0].toggle_action == "open" &&
              !sets[1].unloaded_children && sets[1].toggle_action.empty(),
          "A matching branch with unread children stays a branch; one whose known children are all gone does not");
    check(ui::filter_items(unread, "part").size() == 1, "Unread children match nothing");

    // Filtered trees, including empty ones, are valid TreeView items.
    ui::Session session;
    for (const auto* query : {"co", "group", "scene", "missing"})
        check(session
                  .lower(ui::TreeView("Items", std::nullopt, ui::filter_items(tree, query), {.node = {.id = "items"}}),
                         actions)
                  .value.has_value(),
              "A filtered tree lowers");
}

void rejection() {
    ui::Session session;
    const auto lower = [&](ui::Element element) { return session.lower(ui::Column({std::move(element)}), actions); };
    const auto multiple = take(make_text_edit_state(1, "a\nb", TextLines::multiple));
    const auto single = take(make_text_edit_state(2, "a"));
    check(has(lower(ui::SearchBox("Search", single, "filter.edit")).diagnostics, "search_input_id", "/root/children/0"),
          "SearchBox requires a stable ID");
    check(has(lower(ui::SearchBox("Search", multiple, "filter.edit", {.node = {.id = "filter"}})).diagnostics,
              "edit_lines", "/root/children/0/children/1/children/0/properties/text"),
          "SearchBox rejects a multiple-line state at its value Text");
    auto bad = single;
    bad.caret = 9;
    const auto malformed_query =
        lower(ui::SearchBox("Search", bad, "filter.edit", {.node = {.id = "filter"}, .placeholder = "Hint"}));
    check(!malformed_query && malformed_query.diagnostics.size() == 1 &&
              malformed_query.diagnostics[0].path == "/root/children/0/children/1/children/0/properties/text",
          "A malformed query is reported once, at the generated value Text");

    Fixture f;
    f.build();
    auto malformed = f.document;
    malformed.root.children[1].properties.erase("edit_value");
    check(has(validate(malformed, actions), "edit_value", "/root/children/1/properties/edit_value"),
          "Search boxes require a presented value");
    malformed = f.document;
    malformed.root.children[1].events.clear();
    check(has(validate(malformed, actions), "edit_action", "/root/children/1/events/activate"),
          "Search boxes require a command");
    auto snapshot = take(capture_semantics(f.semantic(), 1));
    std::find_if(snapshot.nodes.begin(), snapshot.nodes.end(), [](const auto& node) {
        return node.id == "filter";
    })->value.reset();
    check(!validate(snapshot).empty(), "A semantic search box requires a value");
}
} // namespace

int main() {
    try {
        composition();
        semantics();
        codecs();
        matching();
        rejection();
        std::cout << "SearchBox composition, semantics, codec, filtering and rejection checks passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
