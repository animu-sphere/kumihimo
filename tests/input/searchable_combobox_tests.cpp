#include <kumihimo/style/widget_tokens.hpp>
#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/input/focus.hpp>
#include <kumihimo/input/popup.hpp>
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
const ValidationContext actions{{"before", "after", "material.search", "material.toggle", "material.none",
                                 "material.brick", "material.brushed", "material.glass", "material.painted",
                                 "material.wood"}};
std::vector<ui::ComboBoxOption> materials(bool painted_disabled = false) {
    return {{"none", "None", "material.none"},
            {"brick", "Brick", "material.brick"},
            {"brushed", "Brushed metal", "material.brushed"},
            {"glass", "Glass", "material.glass"},
            {"painted", "Painted metal", "material.painted", painted_disabled},
            {"wood", "Wood", "material.wood"}};
}
struct Options {
    std::string query = "None";
    std::optional<std::string> chosen = "none";
    bool open = false;
    bool disabled = false;
    bool painted_disabled = false;
    std::optional<std::string> active;
    std::optional<std::vector<ui::ComboBoxOption>> shown; // Defaults to search_options of the query.
    std::string placeholder = "Search materials";
};
struct Fixture {
    ui::Session session;
    UiDocument document;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutResult layout;
    Size viewport{480, 360};
    void build(Options options = {}) {
        auto query = take(make_text_edit_state(1, options.query));
        auto shown = options.shown.value_or(
            ui::search_options(materials(options.painted_disabled), options.query,
                               options.chosen ? std::optional<std::string_view>(*options.chosen) : std::nullopt));
        auto parts = ui::SearchableComboBox("Material", query, options.chosen, std::move(shown),
                                            {.query = "material.search", .toggle = "material.toggle"},
                                            {.node = {.id = "material"},
                                             .open = options.open,
                                             .disabled = options.disabled,
                                             .active = options.active,
                                             .placeholder = options.placeholder});
        auto authored =
            take(session.lower(ui::Column({ui::Button("Before", "before", {.node = {.id = "before"}}), parts.field,
                                           ui::Button("After", "after", {.node = {.id = "after"}}), parts.list},
                                          {.id = "root", .style = {.align = Align::start, .gap = 8.f}}),
                               actions));
        document = authored.document;
        tree = take(UiTree::create(document, actions));
        const StyleSheet sheet;
        styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles, nullptr, authored.defaults}));
        layout = take(compute_layout({tree.get(), styles, viewport, &text, {}}));
    }
    HitTestInput hit() const { return {tree.get(), styles, &layout}; }
    SemanticInput semantic(std::optional<NodeHandle> focused = {}) const {
        return {tree.get(), styles, &layout, focused};
    }
    NodeHandle node(std::string_view id) const { return *tree->find(id); }
    const LayoutBox* find_box(std::string_view id) const {
        const auto target = node(id);
        const auto found = std::find_if(layout.boxes.begin(), layout.boxes.end(),
                                        [&](const LayoutBox& box) { return box.node == target; });
        return found == layout.boxes.end() ? nullptr : &*found;
    }
    const LayoutBox& box(std::string_view id) const {
        const auto* found = find_box(id);
        check(found != nullptr, "Missing layout box");
        return *found;
    }
    Point center(std::string_view id) const {
        const auto& rect = box(id).border_box;
        return {rect.origin.x + rect.size.width / 2, rect.origin.y + rect.size.height / 2};
    }
};
const SemanticNode& entry(const SemanticTree& tree, std::string_view id) {
    const auto at =
        std::find_if(tree.nodes.begin(), tree.nodes.end(), [&](const SemanticNode& node) { return node.id == id; });
    check(at != tree.nodes.end(), "Missing searchable combobox semantic entry");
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
std::vector<std::string> keys(const std::vector<ui::ComboBoxOption>& options) {
    std::vector<std::string> result;
    for (const auto& option : options) result.push_back(option.key);
    return result;
}

void composition_and_semantics() {
    Fixture f;
    f.build();
    const auto& field = find(f.document.root, "material");
    check(field.properties.at("edit_role") == text("combobox") && field.properties.at("expanded") == Property{false} &&
              field.properties.at("edit_value") == text("None") &&
              field.properties.at("labelled_by") == Property{NodeReference{"material-label"}} &&
              field.events.at("activate") == "material.search" && field.events.at("expand") == "material.toggle" &&
              field.events.at("collapse") == "material.toggle" && field.children.size() == 3 &&
              find(field, "material-label").properties.at("text") == text("Material") &&
              find(field, "material-value").properties.at("text") == text("None") &&
              find(field, "material-arrow").children.front().properties.contains("vector_image"),
          "The field must carry its role, state, query, label and actions");
    check(!f.find_box("material-placeholder"), "The placeholder is hidden while the query is not empty");
    const auto& list = f.document.root.children.back();
    check(list.id == "material-list" && list.properties.at("collection_role") == text("listbox") &&
              list.properties.at("popup_anchor") == text("material") &&
              list.properties.at("popup_match_width") == Property{true} &&
              list.properties.at("labelled_by") == Property{NodeReference{"material-list-title"}} &&
              list.children.size() == 7,
          "The list must be a root-sibling listbox anchored at the field holding every option");
    const auto& none = find(list, "material-option-none");
    check(none.properties.at("collection_role") == text("option") &&
              none.properties.at("focusable") == Property{false} && none.properties.at("selected") == Property{false} &&
              none.events.at("activate") == "material.none" && none.children[0].properties.contains("vector_image") &&
              !find(list, "material-option-brick").children[0].properties.contains("vector_image"),
          "Options take no focus and mark the chosen option");
    check(!f.find_box("material-list"), "A closed list must not be displayed");
    const auto closed = take(build_semantic_tree(f.semantic()));
    const auto& combo = entry(closed, "material");
    check(combo.role == SemanticRole::combobox && combo.name == "Material" &&
              combo.name_source == NameSource::relationship && combo.value == "None" && combo.expanded == false &&
              combo.focusable &&
              combo.actions ==
                  std::vector<SemanticAction>{{"activate", "material.search"}, {"expand", "material.toggle"}},
          "The field must project a named editable combobox with its query and expand action");
    check(std::none_of(closed.nodes.begin(), closed.nodes.end(),
                       [](const SemanticNode& node) {
                           return node.role == SemanticRole::text || node.role == SemanticRole::listbox;
                       }),
          "Field Text is presentational and a closed list has no entries");
    check(take(request_semantic_action(f.semantic(), combo.node, "expand")).action == "material.toggle",
          "Semantic expansion requests the toggle action");

    // The arrow holds a chevron icon, down while closed and up while open.
    const auto closed_arrow = find(f.document.root, "material-arrow").children.front().properties.at("vector_image");
    f.build({.query = "metal", .open = true, .active = "painted"});
    const auto& anchor = f.box("material").border_box;
    const auto& popup = f.box("material-list").border_box;
    check(popup.origin.x == anchor.origin.x && popup.origin.y == anchor.origin.y + anchor.size.height + 4 &&
              popup.size.width >= anchor.size.width,
          "An open list sits below the field and is at least as wide");
    check(find(f.document.root, "material-arrow").children.front().properties.at("vector_image") != closed_arrow &&
              f.document.root.children.back().children.size() == 3 &&
              f.styles[f.node("material-option-painted").index].background ==
                  std::get<Color>(default_token_value(WidgetToken::selection)) &&
              f.styles[f.node("material-option-brushed").index].background.a == 0,
          "The open list holds the matches and highlights the active option");
    const auto open = take(build_semantic_tree(f.semantic(f.node("material"))));
    const auto& listbox = entry(open, "material-list");
    const auto& painted = entry(open, "material-option-painted");
    check(entry(open, "material").expanded == true && entry(open, "material").focused &&
              entry(open, "material").value == "metal" &&
              entry(open, "material").actions ==
                  std::vector<SemanticAction>{{"activate", "material.search"}, {"collapse", "material.toggle"}},
          "An open field keeps focus and offers collapse");
    check(listbox.role == SemanticRole::listbox && listbox.name == "Material" && listbox.actions.empty() &&
              painted.role == SemanticRole::option && painted.name == "Painted metal" && painted.selected == true &&
              !painted.focusable && entry(open, "material-option-brushed").selected == false &&
              painted.actions == std::vector<SemanticAction>{{"activate", "material.painted"}},
          "The active option is the listbox's selected option and takes no focus");

    f.build({.query = "zzz", .open = true});
    const auto empty = take(build_semantic_tree(f.semantic()));
    check(f.document.root.children.back().children.size() == 2 &&
              entry(empty, "material-empty").role == SemanticRole::text &&
              entry(empty, "material-empty").name == "No matches",
          "A list without matches shows its empty text");

    f.build({.query = "", .open = true, .active = "none"});
    check(f.box("material-placeholder").visible && !find(f.document.root, "material-option-none").children.empty(),
          "An empty query shows the placeholder and every option");
    f.build({.open = true, .disabled = true});
    const auto disabled = take(build_semantic_tree(f.semantic()));
    check(!entry(disabled, "material").enabled && !entry(disabled, "material").focusable &&
              entry(disabled, "material").actions.empty() &&
              std::none_of(disabled.nodes.begin(), disabled.nodes.end(),
                           [](const SemanticNode& node) { return node.role == SemanticRole::option && node.enabled; }),
          "Disabling the SearchableComboBox disables its field and every option");
}

void helpers() {
    const auto all = materials();
    check(keys(ui::search_options(all, "None", "none")).size() == 6,
          "The chosen label as the query shows every option");
    check(keys(ui::search_options(all, "metal", "none")) == std::vector<std::string>{"brushed", "painted"},
          "A typed query filters by label");
    check(keys(ui::search_options(all, "  GLA ", "none")) == std::vector<std::string>{"glass"},
          "Matching trims and folds ASCII case");
    check(keys(ui::search_options(all, "Brick")) == std::vector<std::string>{"brick"},
          "Without a chosen key the query always filters");
    check(keys(ui::search_options(all, "")).size() == 6, "An empty query shows every option");
    const auto disabled = materials(true);
    check(ui::active_option(disabled, "glass") == "glass" && ui::active_option(disabled, "painted") == "none" &&
              ui::active_option(disabled, "missing") == "none" && ui::active_option({}, "none") == std::nullopt,
          "The preferred key is active while shown and enabled, else the first enabled option");
    check(ui::active_option({{"painted", "Painted metal", "material.painted", true}}) == std::nullopt,
          "Without an enabled option nothing is active");
}

void codecs() {
    Fixture f;
    f.build({.query = "metal", .open = true, .active = "brushed"});
    check(take(load_document(take(save_document(f.document, actions)), actions)) == f.document,
          "The editable combobox role, expansion bindings and listbox must survive UI JSON");
    const auto snapshot = take(capture_semantics(f.semantic(f.node("material")), 3));
    check(take(load_semantics(take(save_semantics(snapshot)))) == snapshot,
          "The query, expansion and active option must round trip in Semantic JSON");
    const auto inspection = take(capture_inspection({f.tree.get(), f.styles, &f.layout}));
    const SemanticTarget field{SemanticRole::combobox, "Material"};
    const SemanticTarget painted{SemanticRole::option, "Painted metal"};
    check(take(resolve_target(inspection, field)) == f.node("material") &&
              take(resolve_target(inspection, painted)) == f.node("material-option-painted"),
          "Inspection must resolve the field and option targets");
    for (const auto version : {replay_version, replay_host_version}) {
        ReplayRecording recording;
        recording.version = version;
        recording.context = actions;
        recording.viewport = f.viewport;
        recording.document = f.document;
        recording.styles = f.styles;
        recording.steps = {ReplaySemanticAction{field, "collapse"}, ReplaySemanticAction{painted, "activate"}};
        const auto restored = take(load_replay(take(save_replay(recording))));
        check(restored == recording, "Replay codecs must retain searchable combobox targets");
        const auto output = take(play_replay(restored, f.text));
        check(output.actions.size() == 2 && output.actions[0].action == "material.toggle" &&
                  output.actions[1].action == "material.painted",
              "Replay must share collapse and option activation");
    }
}

void keyboard_and_pointer() {
    Fixture f;
    f.build();
    std::chrono::microseconds time{0};
    const auto event = [&](auto data) {
        time += 1us;
        return InputEvent{time, std::move(data)};
    };
    FocusDispatcher focus;
    SearchableComboBoxDispatcher combo{"material"};
    check(take(combo.refresh(f.hit())) == SearchableComboBoxDispatchResult{},
          "A closed SearchableComboBox requests nothing");
    (void)take(focus.focus(f.hit(), f.node("before")));
    check(take(focus.dispatch(f.hit(), event(FocusNext{}))).focused == f.node("material"),
          "The field is an ordinary Tab stop");
    const Modifiers alt{.alt = true};
    auto result = take(combo.dispatch(f.hit(), event(KeyDown{Key::down}), f.node("before")));
    check(!result.open && !result.consumed, "Down elsewhere does not open the list");
    result = take(combo.dispatch(f.hit(), event(KeyDown{Key::down, {}, true}), f.node("material")));
    check(!result.open && !result.consumed, "A repeated Down does not open the list");
    result = take(combo.dispatch(f.hit(), event(KeyDown{Key::up}), f.node("material")));
    check(!result.open && !result.consumed, "Up does not open the list");
    for (const auto modifiers : {Modifiers{}, alt}) {
        result = take(combo.dispatch(f.hit(), event(KeyDown{Key::down, modifiers}), f.node("material")));
        check(result.open && result.consumed && !result.dismiss && !result.focus,
              "Down and Alt+Down on the focused field open the list");
    }
    result = take(combo.dispatch(f.hit(), event(PointerDown{{1}, f.center("material-arrow")}), f.node("before")));
    check(result.open && result.consumed && result.focus == f.node("material"),
          "A press on the arrow opens the list and focuses the field");
    result = take(combo.dispatch(f.hit(), event(PointerDown{{1}, f.center("material-value")}), f.node("material")));
    check(!result.open && !result.consumed, "A press on the query places the caret without opening");
    check(take(text_pointer_target(f.hit(), f.center("material-value"))) == f.node("material") &&
              take(text_pointer_target(f.hit(), f.center("material-arrow"))) == std::nullopt,
          "The query takes caret presses and the arrow keeps its own meaning");

    const auto open = [&](Options options) {
        options.open = true;
        f.build(options);
        (void)take(focus.focus(f.hit(), f.node("material")));
        return take(combo.refresh(f.hit()));
    };
    result = open({.active = "none"});
    check(result == SearchableComboBoxDispatchResult{}, "Opening keeps focus in the field");
    const auto key = [&](Key pressed, Modifiers modifiers = {}) {
        return take(combo.dispatch(f.hit(), event(KeyDown{pressed, modifiers}), f.node("material")));
    };
    result = key(Key::down);
    check(result.active == "brick" && result.consumed && !result.action && !result.dismiss,
          "Down makes the next option active without choosing");
    open({.active = "wood"});
    result = key(Key::down);
    check(result.consumed && !result.active, "Down stops at the last option");
    result = key(Key::up);
    check(result.active == "painted", "Up makes the previous option active");
    result = take(combo.dispatch(f.hit(), event(Navigate{Direction::up}), f.node("material")));
    check(result.active == "painted" && result.consumed, "Gamepad navigation moves the active option");
    open({.active = "none"});
    check(key(Key::up).active == std::nullopt, "Up stops at the first option");
    open({.query = "metal"});
    check(key(Key::down).active == "brushed" && key(Key::up).active == "painted",
          "Without an active option Down starts at the first and Up at the last");
    open({.painted_disabled = true, .active = "glass"});
    check(key(Key::down).active == "wood", "Movement skips disabled options");
    open({.query = "zzz"});
    result = key(Key::down);
    check(result.consumed && !result.active, "Without matches movement does nothing");
    result = key(Key::enter);
    check(result.consumed && !result.action, "Enter without an active option chooses nothing");
    result = key(Key::home);
    check(!result.consumed, "Home stays with the field's editing");

    open({.query = "metal", .active = "painted"});
    result = key(Key::enter);
    check(result.consumed && !result.dismiss && result.action &&
              *result.action == ActionRequest{"activate", "material.painted", f.node("material-option-painted")},
          "Enter requests the active option's selection");
    result = take(combo.dispatch(f.hit(), event(Activate{}), f.node("material")));
    check(result.action && result.action->action == "material.painted", "Activate chooses like Enter");
    result = take(combo.dispatch(f.hit(), event(KeyDown{Key::enter}), f.node("before")));
    check(!result.action && !result.consumed, "Enter chooses only from the focused field");
    result = take(combo.dispatch(f.hit(), event(PointerMove{{1}, f.center("material-option-brushed")})));
    check(result.active == "brushed" && !result.consumed, "Hover makes an option active");
    result = take(combo.dispatch(f.hit(), event(PointerMove{{1}, f.center("material-option-painted")})));
    check(!result.active, "Hovering the active option requests nothing");
    result = take(combo.dispatch(f.hit(), event(PointerDown{{1}, f.center("material-option-brushed")})));
    check(!result.dismiss && !result.consumed, "A press on an option is ordinary input");

    for (const auto& dismissal :
         {InputEvent{0us, KeyDown{Key::escape}}, InputEvent{0us, Cancel{}}, InputEvent{0us, KeyDown{Key::up, alt}}}) {
        auto copy = dismissal;
        time += 1us;
        copy.timestamp = time;
        result = take(combo.dispatch(f.hit(), copy, f.node("material")));
        check(result.dismiss && result.consumed && result.focus == f.node("material"),
              "Escape, Cancel and Alt+Up dismiss and keep field focus");
    }
    result = take(combo.dispatch(f.hit(), event(FocusNext{}), f.node("material")));
    check(result.dismiss && !result.consumed && result.focus == f.node("material"),
          "Sequential focus dismisses without consuming the command");
    result = take(combo.dispatch(f.hit(), event(KeyDown{Key::tab, {.shift = true}}), f.node("material")));
    check(result.dismiss && !result.consumed, "Raw Shift+Tab dismisses without consuming");
    result = take(combo.dispatch(f.hit(), event(PointerDown{{1}, f.center("material-value")}), f.node("material")));
    check(!result.dismiss && !result.consumed, "A press on the query keeps the list open");
    result = take(combo.dispatch(f.hit(), event(PointerDown{{1}, f.center("material-arrow")}), f.node("material")));
    check(result.dismiss && result.consumed && result.focus == f.node("material"),
          "A press on the arrow closes the list");
    result = take(combo.dispatch(f.hit(), event(PointerDown{{1}, f.center("before")}), f.node("material")));
    check(result.dismiss && result.consumed && result.focus == f.node("material"),
          "An outside press dismisses without clicking through");

    f.build();
    result = take(combo.refresh(f.hit()));
    check(result.focus == f.node("material") && !result.dismiss, "Closing keeps focus on the field");
    f.build({.open = true, .active = "none"});
    (void)take(combo.refresh(f.hit()));
    f.build({.open = true, .disabled = true});
    result = take(combo.refresh(f.hit()));
    check(result.dismiss, "A list whose field becomes ineligible asks the host to close it");
    result = take(combo.dispatch(f.hit(), event(KeyDown{Key::down}), f.node("material")));
    check(!result.open, "A disabled field does not open");
}

void rejection() {
    ui::Session session;
    const auto query = take(make_text_edit_state(1, "A"));
    const ui::SearchableComboBoxActions commands{"material.search", "material.toggle"};
    const auto lower = [&](ui::SearchableComboBoxParts parts) {
        return session.lower(ui::Column({std::move(parts.field), std::move(parts.list)}), actions);
    };
    const std::vector<ui::ComboBoxOption> one{{"a", "A", "material.none"}};
    check(has(lower(ui::SearchableComboBox("Material", query, "a", one, commands)).diagnostics,
              "searchable_combobox_id", "/root/children/0"),
          "SearchableComboBox requires a stable ID");
    check(has(lower(ui::SearchableComboBox("", query, "a", one, commands, {.node = {.id = "c"}})).diagnostics,
              "searchable_combobox_label", "/root/children/0"),
          "SearchableComboBox requires a label");
    check(has(lower(ui::SearchableComboBox("Material", query, "a", one, {"material.search", ""}, {.node = {.id = "c"}}))
                  .diagnostics,
              "searchable_combobox_toggle", "/root/children/0"),
          "SearchableComboBox requires a toggle action");
    check(has(lower(ui::SearchableComboBox("Material", query, "a",
                                           {{"a", "A", "material.none"}, {"a", "B", "material.brick"}}, commands,
                                           {.node = {.id = "c"}}))
                  .diagnostics,
              "searchable_combobox_keys", "/root/children/0"),
          "Option keys must be unique");
    check(has(lower(ui::SearchableComboBox("Material", query, "a", {{"a", "", "material.none"}}, commands,
                                           {.node = {.id = "c"}}))
                  .diagnostics,
              "searchable_combobox_option_label", "/root/children/0"),
          "Options require labels");
    check(has(lower(ui::SearchableComboBox("Material", query, "a", one, commands, {.node = {.id = "c"}, .active = "z"}))
                  .diagnostics,
              "searchable_combobox_active", "/root/children/0"),
          "The active key must name a shown option");
    check(has(lower(ui::SearchableComboBox("Material", query, "a", {{"a", "A", "material.none", true}}, commands,
                                           {.node = {.id = "c"}, .active = "a"}))
                  .diagnostics,
              "searchable_combobox_active", "/root/children/0"),
          "The active option must be enabled");
    check(has(lower(ui::SearchableComboBox("Material", query, "a", one, commands,
                                           {.node = {.id = "c"}, .list = {.id = "x"}}))
                  .diagnostics,
              "searchable_combobox_list_id", "/root/children/1"),
          "The list ID is generated");
    check(lower(ui::SearchableComboBox("Material", query, "missing", {}, commands, {.node = {.id = "c"}}))
              .value.has_value(),
          "A chosen key the shown options leave out and an empty list are valid");
    check(has(lower(ui::SearchableComboBox("Material", take(make_text_edit_state(1, "a\nb", TextLines::multiple)), "a",
                                           one, commands, {.node = {.id = "c"}}))
                  .diagnostics,
              "edit_lines", "/root/children/0/children/1/children/0/properties/text"),
          "The query is single-line");

    Fixture f;
    f.build({.open = true, .active = "none"});
    // root/children/1 is the field; root/children/3 is the list.
    auto malformed = f.document;
    malformed.root.children[1].properties.erase("expanded");
    check(has(validate(malformed, actions), "combobox_state", "/root/children/1/properties/expanded"),
          "An editable combobox declares its expansion state");
    malformed = f.document;
    malformed.root.children[1].properties.erase("edit_value");
    check(has(validate(malformed, actions), "edit_value", "/root/children/1/properties/edit_value"),
          "An editable combobox declares its query");
    malformed = f.document;
    malformed.root.children[1].events.erase("activate");
    check(has(validate(malformed, actions), "edit_action", "/root/children/1/events/activate"),
          "An editable combobox requires its edit command");
    malformed = f.document;
    malformed.root.children[1].properties["edit_role"] = std::string("search_input");
    check(has(validate(malformed, actions), "collection_state", "/root/children/1/properties/expanded") &&
              has(validate(malformed, actions), "collection_event", "/root/children/1/events/expand"),
          "Only editable comboboxes among edit roles have expansion state and bindings");
    malformed = f.document;
    malformed.root.children[1].properties["edit_role"] = std::string("dropdown");
    check(has(validate(malformed, actions), "edit_role", "/root/children/1/properties/edit_role"),
          "Unknown edit roles are rejected");
    malformed = f.document;
    malformed.root.children[3].children[2].properties["selected"] = true;
    check(has(validate(malformed, actions), "collection_selection", "/root/children/3/children/2/properties/selected"),
          "At most one option is active");

    Fixture g;
    g.build();
    check(!SearchableComboBoxDispatcher("after").refresh(g.hit()) && !SearchableComboBoxDispatcher("").refresh(g.hit()),
          "The dispatcher rejects non-combobox and empty IDs");
}
} // namespace

int main() {
    try {
        composition_and_semantics();
        helpers();
        codecs();
        keyboard_and_pointer();
        rejection();
        std::cout << "SearchableComboBox composition, helpers, semantics, codecs, input and rejection checks passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
