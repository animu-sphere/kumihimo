#include <kumihimo/input/collection_drag.hpp>
#include <kumihimo/input/collection_selection.hpp>
#include <kumihimo/input/focus.hpp>
#include <kumihimo/semantics/semantic_snapshot.hpp>
#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include "../check.hpp"
#include <algorithm>
#include <iostream>

using namespace kumihimo;
using namespace std::chrono_literals;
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

// A small USD-like stage: prims with their type and a visibility toggle.
const ValidationContext actions{
    {"select", "toggle.world", "toggle.geo", "toggle.lights", "visible.world", "rename.cube"}};
const std::vector<ui::TableColumn> columns{
    {"prim", "Prim"}, {"type", "Type", GridTrack::points(96)}, {"visible", "Visible", GridTrack::points(72)}};
const ui::TreeTableProps props{.node = {.id = "stage", .style = {.height = Dimension::points(240)}}};

struct Stage {
    bool geo = true;
    bool lights = false;
    bool world_visible = true;
    bool renaming = false;
    bool key_disabled = false;
};

ui::TreeTableRow prim(std::string key, std::string name, std::string type, std::vector<ui::TreeTableRow> children = {},
                      std::string toggle = {}, bool expanded = false) {
    return {
        std::move(key),     {{std::move(name)}, {std::move(type)}, {""}}, "select", std::move(toggle), expanded, false,
        std::move(children)};
}

std::vector<ui::TreeTableRow> stage_rows(const Stage& stage) {
    auto cube = prim("cube", "Cube", "Mesh");
    if (stage.renaming)
        cube.cells[0].editor = ui::TextInput("Name", take(make_text_edit_state(1, "Cube draft")), "rename.cube",
                                             {.node = {.id = "rename"}, .show_selection_details = false});
    auto key = prim("key", "Key", "DistantLight");
    key.disabled = stage.key_disabled;
    auto world = prim(
        "world", "World", "Xform",
        {prim("geo", "Geo", "Scope", {std::move(cube), prim("sphere", "Sphere", "Sphere")}, "toggle.geo", stage.geo),
         prim("lights", "Lights", "Scope", {std::move(key)}, "toggle.lights", stage.lights)},
        "toggle.world", true);
    world.cells[2] = {stage.world_visible ? "On" : "Off",
                      {},
                      ui::Checkbox("Visible", stage.world_visible, "visible.world", {.node = {.id = "world-visible"}})};
    return {std::move(world)};
}

struct TableView {
    ui::Session session;
    ui::Presentation authored;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutResult layout;
    explicit TableView(ui::Element widget, float width = 360) {
        authored = take(session.lower(ui::Column({std::move(widget)}, {.id = "root"}), actions));
        tree = take(
            UiTree::create(take(load_document(take(save_document(authored.document, actions)), actions)), actions));
        const StyleSheet sheet;
        styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles}));
        layout = take(compute_layout({tree.get(), styles, {width, 320}, &text}));
    }
    HitTestInput hit() const { return {tree.get(), styles, &layout}; }
    SemanticInput semantic(std::optional<NodeHandle> focus = {}) const { return {tree.get(), styles, &layout, focus}; }
    NodeHandle node(std::string_view id) const { return *tree->find(id); }
    const LayoutBox* box(std::string_view id) const {
        const auto target = tree->find(id);
        const auto found = std::find_if(layout.boxes.begin(), layout.boxes.end(),
                                        [&](const LayoutBox& box) { return box.node == target; });
        return found == layout.boxes.end() ? nullptr : &*found;
    }
};

const SemanticRecord* entry(const SemanticSnapshot& snapshot, std::string_view id) {
    const auto found = std::find_if(snapshot.nodes.begin(), snapshot.nodes.end(),
                                    [&](const SemanticRecord& record) { return record.id == id; });
    return found == snapshot.nodes.end() ? nullptr : &*found;
}

// A name that does not wrap stays on its line beside the disclosure, at every level.
void clipped_names() {
    auto narrow = columns;
    narrow[0].width = GridTrack::points(80);
    narrow[0].wrap = false;
    auto rows = stage_rows({});
    rows[0].children[0].cells[0].text = "A very long name of a prim";
    TableView view(ui::TreeTable("Stage", std::nullopt, narrow, rows, props));
    check(view.box("stage-item-geo")->border_box.size == view.box("stage-item-lights")->border_box.size &&
              view.box("stage-toggle-geo")->border_box.size == view.box("stage-toggle-lights")->border_box.size,
          "A long name must neither wrap nor press its disclosure");
    const auto snapshot = take(capture_semantics(view.semantic(), 1));
    check(entry(snapshot, "stage-item-geo")->name == "A very long name of a prim", "The row keeps its whole name");
}

void structure() {
    TableView view(ui::TreeTable("Stage", ui::MultipleSelection{{"cube", "key"}}, columns, stage_rows({}), props));
    const auto snapshot = take(capture_semantics(view.semantic(), 1));
    check(take(load_semantics(take(save_semantics(snapshot)))) == snapshot,
          "Tree table roles and state must survive Semantic JSON");
    const auto& owner = *entry(snapshot, "stage");
    check(owner.role == SemanticRole::tree_table && owner.name == "Stage" && owner.multiselectable == true &&
              !owner.focusable && owner.actions.empty(),
          "The owner is a named, multiselectable tree table without its own action");
    check(entry(snapshot, "stage-column-type")->role == SemanticRole::column_header &&
              entry(snapshot, "stage-column-type")->name == "Type",
          "The header row exposes column headers");
    const auto& geo = *entry(snapshot, "stage-item-geo");
    check(geo.role == SemanticRole::tree_item && geo.name == "Geo" && geo.expanded == true && geo.selected == false &&
              geo.focusable && geo.actions.size() == 2 && geo.actions[0].action == "select" &&
              geo.actions[1].binding == "collapse",
          "A branch row is a tree item named by its first cell, with selection and disclosure actions");
    check(snapshot.nodes[entry(snapshot, "stage-item-world")->parent].id == "stage" &&
              snapshot.nodes[geo.parent].id == "stage-item-world",
          "Rows nest semantically under their logical parent row");
    const auto& cube = *entry(snapshot, "stage-item-cube");
    check(cube.selected == true && !cube.expanded && cube.actions.size() == 1, "A leaf row carries only selection");
    const auto type = ui::table_cell_id("stage", "cube", "type");
    check(entry(snapshot, type)->role == SemanticRole::grid_cell && entry(snapshot, type)->name == "Type" &&
              entry(snapshot, type)->value == "Mesh" && snapshot.nodes[entry(snapshot, type)->parent].id == cube.id,
          "Cells are grid cells of their row, named by their column and carrying the host value");
    check(!entry(snapshot, "stage-item-key") && !view.box("stage-item-key"),
          "Rows under a collapsed branch are display-none, even when selected");
    const auto& visible = *entry(snapshot, "world-visible");
    check(visible.role == SemanticRole::checkbox && visible.selected == true &&
              snapshot.nodes[visible.parent].id == ui::table_cell_id("stage", "world", "visible"),
          "A cell editor keeps its own control semantics inside the cell");

    // Every row lays out on the header's tracks; the first column indents by level.
    const auto header = view.box("stage-column-type")->border_box;
    const auto cell = view.box(type)->border_box;
    check(header.origin.x == cell.origin.x && header.size.width == cell.size.width && cell.size.width == 96,
          "Body cells align with their column header");
    const auto label = [&](const char* key) {
        return view.box(std::string("stage-label-") + key)->border_box.origin.x;
    };
    check(label("geo") - label("world") == 16 && label("cube") - label("geo") == 16 && label("sphere") == label("cube"),
          "Names indent one step per level and line up within a level");
    check(view.box("stage-item-cube")->border_box.origin.y > view.box("stage-item-geo")->border_box.origin.y &&
              view.box("stage-item-lights")->border_box.origin.y > view.box("stage-item-sphere")->border_box.origin.y,
          "Rows follow the hierarchy in preorder");
    const auto sphere = view.box("stage-item-sphere")->border_box;
    const auto drop = take(collection_drop_target(view.hit(), "stage",
                                                  {sphere.origin.x + 8, sphere.origin.y + sphere.size.height * .75f}));
    check(drop && drop->key == "sphere" && drop->placement == DropPlacement::after,
          "Row dragging resolves drop targets on tree table rows");
    check(ui::selectable_keys(stage_rows({})) == std::vector<std::string>{"world", "geo", "cube", "sphere", "lights"} &&
              ui::selectable_keys(stage_rows({.geo = false, .lights = true, .key_disabled = true})) ==
                  std::vector<std::string>{"world", "geo", "lights"},
          "Selectable keys skip collapsed and disabled rows");
}

void navigation() {
    TableView view(ui::TreeTable("Stage", std::optional<std::string>("geo"), columns, stage_rows({}), props));
    FocusDispatcher focus;
    const auto hit = view.hit();
    const auto move = [&](Direction direction) { return take(focus.dispatch(hit, {1us, Navigate{direction}})); };
    check(take(focus.dispatch(hit, {1us, FocusNext{}})).focused == view.node("stage-item-world"),
          "Tab enters the first row");
    check(take(focus.dispatch(hit, {1us, FocusNext{}})).focused == view.node("world-visible") &&
              take(focus.dispatch(hit, {1us, FocusNext{}})).focused == view.node("stage-item-geo"),
          "Tab visits a row's cell controls before the next row");
    check(move(Direction::right).focused == view.node("stage-item-cube"), "Right on an open branch enters its child");
    check(move(Direction::down).focused == view.node("stage-item-sphere") &&
              move(Direction::down).focused == view.node("stage-item-lights"),
          "Down moves through visible rows in preorder");
    const auto expand = move(Direction::right);
    check(expand.focused == view.node("stage-item-lights") && expand.actions.size() == 1 &&
              expand.actions[0].binding == "expand" && expand.actions[0].action == "toggle.lights",
          "Right on a closed branch requests expansion");
    check(move(Direction::left).focused == view.node("stage-item-world"),
          "Left on a closed branch moves to its parent");
    const auto collapse = move(Direction::left);
    check(collapse.actions.size() == 1 && collapse.actions[0].binding == "collapse", "Left collapses an open branch");
    check(take(focus.dispatch(hit, {1us, KeyDown{Key::end}})).focused == view.node("stage-item-lights") &&
              take(focus.dispatch(hit, {1us, KeyDown{Key::home}})).focused == view.node("stage-item-world"),
          "Home and End reach the first and last visible rows");
    check(take(focus.dispatch(hit, {1us, Activate{}})).actions ==
              std::vector<ActionRequest>{{"activate", "select", view.node("stage-item-world")}},
          "Activating a row requests its action");

    // Collapsing Geo hides the focused Cube; focus recovers to its logical parent.
    (void)take(focus.focus(hit, view.node("stage-item-cube")));
    TableView collapsed(
        ui::TreeTable("Stage", std::optional<std::string>("geo"), columns, stage_rows({.geo = false}), props));
    check(take(focus.refresh(collapsed.hit())).focused == collapsed.node("stage-item-geo"),
          "A hidden focused row recovers to its parent row");
}

void editing() {
    TableView view(ui::TreeTable("Stage", std::nullopt, columns, stage_rows({.renaming = true}), props));
    const auto snapshot = take(capture_semantics(view.semantic(), 1));
    const auto name = ui::table_cell_id("stage", "cube", "prim");
    check(entry(snapshot, "stage-item-cube")->name == "Cube" && entry(snapshot, name)->value == "Cube" &&
              entry(snapshot, "rename")->role == SemanticRole::text_input &&
              entry(snapshot, "rename")->value == "Cube draft" &&
              snapshot.nodes[entry(snapshot, "rename")->parent].id == name,
          "An editor in the first cell shows a draft while the row and cell keep the accepted name");
    check(view.box("rename")->border_box.origin.x > view.box("stage-label-geo")->border_box.origin.x &&
              !view.box("stage-label-cube"),
          "The editor takes the name's indented place");
}

void invalid() {
    ui::Session session;
    const auto lower = [&](std::vector<ui::TreeTableRow> rows, std::optional<std::string> selected = {}) {
        return session.lower(ui::TreeTable("Stage", std::move(selected), columns, std::move(rows), props), actions)
            .diagnostics;
    };
    auto branch = stage_rows({});
    branch[0].toggle_action.clear();
    check(has(lower(branch), "tree_toggle", "/root"), "Reject a branch without a toggle action");
    auto leaf = prim("leaf", "Leaf", "Mesh");
    leaf.expanded = true;
    check(has(lower({leaf}), "tree_leaf", "/root"), "Reject an expanded leaf");
    leaf.unloaded_children = true;
    check(has(lower({leaf}), "tree_toggle", "/root"), "Unread children need a toggle action");
    leaf.toggle_action = "toggle.world";
    leaf.expanded = false;
    TableView unread(ui::TreeTable("Stage", std::nullopt, columns, {leaf}, props));
    const auto unread_snapshot = take(capture_semantics(unread.semantic(), 1));
    check(entry(unread_snapshot, "stage-item-leaf")->expanded == false && unread.box("stage-toggle-leaf"),
          "A row whose children are not read is a collapsed branch");
    check(has(lower({prim("a", "A", "Mesh"), prim("a", "B", "Mesh")}), "collection_keys", "/root"),
          "Reject repeated keys");
    check(has(lower(stage_rows({}), "missing"), "collection_selection", "/root"), "Reject an unknown selection");
    auto short_row = prim("a", "A", "Mesh");
    short_row.cells.pop_back();
    check(has(lower({short_row}), "table_cell_count", "/root"), "Reject a row with a missing cell");
    auto silent = prim("a", "A", "Mesh");
    silent.action.clear();
    check(has(lower({silent}), "tree_table_action", "/root"), "Reject a row without an action");
    ui::TreeTableRow deep = prim("d0", "D", "Xform");
    for (std::size_t i = 1; i <= max_tree_depth; ++i)
        deep = prim("d" + std::to_string(i), "D", "Xform", {std::move(deep)}, "select", true);
    check(has(lower({deep}), "collection_limit", "/root"), "Reject trees deeper than the limit");
    check(has(session
                  .lower(ui::TreeTable("Stage", std::nullopt, columns, {}, {.node = {.id = "stage"}, .indent = -1}),
                         actions)
                  .diagnostics,
              "tree_table_indent", "/root"),
          "Reject a negative indent");

    // Documents keep grid cells inside tree table rows and tree table headers inside tree tables.
    const auto document = take(save_document(
        take(ui::Session{}.lower(ui::TreeTable("Stage", std::nullopt, columns, stage_rows({}), props), actions))
            .document,
        actions));
    auto tree = document;
    for (auto at = tree.find("\"tree_table\""); at != std::string::npos; at = tree.find("\"tree_table\""))
        tree.replace(at, 12, "\"tree\"");
    const auto errors = load_document(tree, actions).diagnostics;
    check(has(errors, "table_parent", "/root/children/1") && has(errors, "table_child", "/root/children/2") &&
              std::count_if(errors.begin(), errors.end(),
                            [](const Diagnostic& error) { return error.path == "/root/children/2"; }) == 1,
          "A plain tree rejects table rows and grid cells, once per row");
}
} // namespace

// A selected row's fill is the row look's selection token, so a theme switch restyles it without moving it, and a
// sheet rule on the row part or the selected instance style replaces it; unselected rows keep no fill.
void look() {
    TableView view(
        ui::TreeTable("Stage", ui::MultipleSelection{{"cube", "key"}}, columns, stage_rows({.lights = true}), props));
    const auto resolve = [&](const Theme* theme, const StyleSheet& sheet = {}) {
        return take(resolve_styles({view.tree.get(), &sheet, {}, view.authored.styles, theme, view.authored.defaults}));
    };
    const auto at = [&](const std::vector<ResolvedStyle>& styles, std::string_view id) {
        return styles[view.node(id).index];
    };
    const auto selection = [](const ThemeValue& value) { return std::get<Color>(value); };
    const auto light = resolve(nullptr);
    check(at(light, "stage-item-cube").background == selection(default_token_value(WidgetToken::selection)) &&
              at(light, "stage-item-key").background == at(light, "stage-item-cube").background &&
              at(light, "stage-item-sphere").background == Color{0, 0, 0, 0},
          "Selected rows take the selection fill and other rows none");
    const auto dark = dark_theme();
    const auto darkened = resolve(&dark);
    check(at(darkened, "stage-item-cube").background == selection(dark_token_value(WidgetToken::selection)),
          "The dark theme changes the selection fill");
    const auto moved = take(compute_layout({view.tree.get(), darkened, {360, 320}, &view.text}));
    check(moved.boxes == take(compute_layout({view.tree.get(), light, {360, 320}, &view.text})).boxes,
          "Switching themes moves no row");

    StyleSheet sheet;
    sheet.rules.push_back({.selector = StyleSelector::of_class("Prims::row", {.selected = true}),
                           .declarations = {.background = Color{1, 0, 1, 1}}});
    TableView classed(ui::TreeTable("Stage", std::string("cube"), columns, stage_rows({}),
                                    {.node = {.id = "stage", .classes = {"Prims"}}}));
    const auto ruled = take(
        resolve_styles({classed.tree.get(), &sheet, {}, classed.authored.styles, &dark, classed.authored.defaults}));
    check(ruled[classed.node("stage-item-cube").index].background == Color{1, 0, 1, 1},
          "A selected rule on the row part replaces the selection fill");
    TableView instance(ui::TreeTable("Stage", std::string("cube"), columns, stage_rows({}),
                                     {.node = {.id = "stage"}, .selected = {.background = Color{0, 1, 0, 1}}}));
    const auto styled = take(
        resolve_styles({instance.tree.get(), &sheet, {}, instance.authored.styles, &dark, instance.authored.defaults}));
    check(styled[instance.node("stage-item-cube").index].background == Color{0, 1, 0, 1},
          "The selected instance style comes last");
}

// Every row draws the same border divider, selected or not, so selecting moves no row or name; hover fills an
// unselected row with control and leaves a selected row's selection; `striped` fills every second row expansion
// shows with canvas, skipping collapsed rows.
void divided_rows() {
    const auto resolve = [](const TableView& view, InteractionState state = {}) {
        const StyleSheet sheet;
        return take(resolve_styles(
            {view.tree.get(), &sheet, std::move(state), view.authored.styles, nullptr, view.authored.defaults}));
    };
    const auto light = [](WidgetToken token) { return std::get<Color>(default_token_value(token)); };
    TableView none(ui::TreeTable("Stage", std::nullopt, columns, stage_rows({}), props));
    TableView chosen(ui::TreeTable("Stage", std::string("cube"), columns, stage_rows({}), props));
    const auto styles = resolve(chosen);
    const auto at = [&](std::string_view id) { return styles[chosen.node(id).index]; };
    check(at("stage-item-cube").border == Edges{0, 0, 1, 0} && at("stage-item-sphere").border == Edges{0, 0, 1, 0} &&
              at("stage-item-cube").border_color == light(WidgetToken::border) &&
              at("stage-item-cube").background == light(WidgetToken::selection),
          "The selected row fills with selection over the same border divider as its neighbors");
    const auto layout = [&](TableView& view) {
        return take(compute_layout({view.tree.get(), resolve(view), {360, 320}, &view.text}));
    };
    const auto before = layout(none), after = layout(chosen);
    const auto border_box = [](const LayoutResult& result, NodeHandle node) {
        return std::find_if(result.boxes.begin(), result.boxes.end(),
                            [&](const LayoutBox& box) { return box.node == node; })
            ->border_box;
    };
    for (const auto& id : {"stage-item-cube", "stage-label-cube", "stage-label-sphere", "stage-item-lights"})
        check(border_box(before, none.node(id)) == border_box(after, chosen.node(id)),
              "Selecting a row moves no row or name");
    const auto cube = chosen.node("stage-item-cube"), sphere = chosen.node("stage-item-sphere");
    check(resolve(chosen, {.hovered = {cube}})[cube.index].background == light(WidgetToken::selection) &&
              resolve(chosen, {.hovered = {sphere}})[sphere.index].background == light(WidgetToken::control),
          "Hover fills an unselected row with control and leaves a selected row's selection");

    auto striped_props = props;
    striped_props.striped = true;
    TableView striped(ui::TreeTable("Stage", std::nullopt, columns, stage_rows({}), striped_props));
    const auto fills = resolve(striped);
    const auto fill = [&](std::string_view id) { return fills[striped.node(id).index].background; };
    const auto canvas = light(WidgetToken::canvas);
    check(fill("stage-item-world") == Color{} && fill("stage-item-geo") == canvas &&
              fill("stage-item-cube") == Color{} && fill("stage-item-sphere") == canvas &&
              fill("stage-item-lights") == Color{} && fill("stage-item-key") == Color{},
          "Striping alternates over the rows expansion shows, skipping collapsed ones");

    const std::vector<ui::TreeItem> items{{.key = "world",
                                           .label = "World",
                                           .action = "select",
                                           .toggle_action = "toggle.world",
                                           .expanded = true,
                                           .children = {{.key = "geo", .label = "Geo", .action = "select"}}},
                                          {.key = "lights",
                                           .label = "Lights",
                                           .action = "select",
                                           .toggle_action = "toggle.lights",
                                           .children = {{.key = "key", .label = "Key", .action = "select"}}},
                                          {.key = "camera", .label = "Camera", .action = "select"},
                                          {.key = "looks", .label = "Looks", .action = "select"}};
    TableView tree(ui::TreeView("Prims", "looks", items, {.node = {.id = "prims"}, .striped = true}));
    const auto rows = resolve(tree);
    const auto row = [&](std::string_view key) {
        return rows[tree.node("prims-item-" + std::string(key)).index].background;
    };
    check(row("world") == Color{} && row("geo") == canvas && row("lights") == Color{} && row("key") == Color{} &&
              row("camera") == canvas && row("looks") == light(WidgetToken::selection),
          "A striped TreeView alternates as a striped TreeTable does, under the selection");
    TableView quiet(ui::TreeView("Prims", "looks", items, {.node = {.id = "prims"}}));
    check(resolve(quiet)[quiet.node("prims-item-camera").index].background == Color{},
          "A TreeView has no stripes by default");
}

int main() {
    try {
        structure();
        clipped_names();
        navigation();
        editing();
        invalid();
        look();
        divided_rows();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
