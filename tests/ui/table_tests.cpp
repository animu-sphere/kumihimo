#include <kumihimo/input/focus.hpp>
#include <kumihimo/semantics/semantic_snapshot.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include <kumihimo/ui/authoring.hpp>
#include "../check.hpp"
#include <algorithm>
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

const ValidationContext actions{{"edit.name", "edit.flag"}};
const std::vector<ui::TableColumn> columns{{"name", "Name"}, {"flag", "Enabled", GridTrack::points(96)}};
const ui::TableProps props{.node = {.id = "items", .style = {.height = Dimension::points(72)}}};

struct GridView {
    ui::Session session;
    ui::Presentation authored;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutResult layout;
    GridView(ui::Element widget, float width, const StyleSheet& sheet = {}) {
        authored = take(session.lower(ui::Column({std::move(widget)}, {.id = "root"}), actions));
        tree = take(
            UiTree::create(take(load_document(take(save_document(authored.document, actions)), actions)), actions));
        styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles, nullptr, authored.defaults}));
        layout = take(compute_layout({tree.get(), styles, {width, 160}, &text}));
    }
    // The styles in an interaction state or theme, without the sheet.
    std::vector<ResolvedStyle> restyled(InteractionState state, const Theme* theme = nullptr) const {
        const StyleSheet none;
        return take(resolve_styles({tree.get(), &none, std::move(state), authored.styles, theme, authored.defaults}));
    }
    const ResolvedStyle& style(std::string_view id) const { return styles[tree->find(id)->index]; }
    SemanticInput semantic(std::optional<NodeHandle> focus = {}) const { return {tree.get(), styles, &layout, focus}; }
    const LayoutBox& box(std::string_view id) const {
        const auto target = tree->find(id);
        return *std::find_if(layout.boxes.begin(), layout.boxes.end(),
                             [&](const LayoutBox& box) { return box.node == target; });
    }
};

const SemanticRecord& entry(const SemanticSnapshot& snapshot, std::string_view id) {
    const auto found = std::find_if(snapshot.nodes.begin(), snapshot.nodes.end(),
                                    [&](const SemanticRecord& record) { return record.id == id; });
    check(found != snapshot.nodes.end(), "Missing semantic entry");
    return *found;
}

void read_only_table() {
    for (const float width : {140.f, 310.f}) {
        GridView view(ui::Table("Items", columns,
                                {{"one", {"A long name that wraps in a narrow column", "Off"}}, {"two", {"", "On"}}},
                                props),
                      width);
        const auto id = ui::table_cell_id("items", "two", "name");
        const auto flag = ui::table_cell_id("items", "one", "flag");
        check(view.box("items-column-name").border_box.size.width == width - 96 &&
                  view.box("items-column-flag").border_box.origin.x == view.box(flag).border_box.origin.x &&
                  view.box(id).border_box.size.width == width - 96 && view.box("items").scroll_limit().y > 0,
              "Header and body columns must align across widths and overflow vertically");
        const auto snapshot = take(capture_semantics(view.semantic(), 1));
        check(take(load_semantics(take(save_semantics(snapshot)))) == snapshot,
              "Table roles and values must survive Semantic JSON");
        const auto& cell = entry(snapshot, id);
        check(entry(snapshot, "items").role == SemanticRole::table && cell.role == SemanticRole::cell &&
                  snapshot.nodes[cell.parent].id == "items-row-two" && cell.name == "Name" && cell.value == "" &&
                  !cell.focusable && cell.actions.empty(),
              "An empty value remains an addressable read-only cell named by its column");
    }
    GridView empty(ui::Table("Items", columns, {}, props), 240);
    check(entry(take(capture_semantics(empty.semantic(), 1)), "items-column-name").role == SemanticRole::column_header,
          "An empty table must still expose its column headers");
}

// A table names its generated nodes as parts of its classes; its header look is a widget default that rules replace,
// and a header label stays on one line in a narrow column.
void table_parts() {
    const std::vector<ui::TableColumn> narrow{{"name", "Name"}, {"session", "Session", GridTrack::points(40)}};
    ui::TableProps classed = props;
    classed.node.classes = {"Dark"};
    const auto table = ui::Table("Items", narrow, {{"one", {"A", "B"}}}, classed);
    GridView plain(table, 240);
    const auto node = [&](const GridView& view, std::string_view id) -> const UiNode& {
        return *view.tree->get(*view.tree->find(id));
    };
    const auto classes = [&](std::string_view id) { return node(plain, id).classes; };
    const auto cell = ui::table_cell_id("items", "one", "session");
    check(classes("items-header") == std::vector<std::string>{"Dark::header_row"} &&
              classes("items-column-session") == std::vector<std::string>{"Dark::header"} &&
              classes("items-row-one") == std::vector<std::string>{"Dark::row"} &&
              classes(cell) == std::vector<std::string>{"Dark::cell"},
          "Header row, headers, rows and cells must be parts of the table's classes");
    const auto header = *plain.tree->find("items-column-session");
    const auto label = plain.tree->children(header).front();
    check(plain.tree->get(label)->classes == std::vector<std::string>{"Dark::header_label"},
          "A header's label must be a part");
    const auto background = [](const GridView& view, NodeHandle handle) {
        return view.styles[handle.index].background;
    };
    const auto box_of = [&](NodeHandle handle) {
        return *std::find_if(plain.layout.boxes.begin(), plain.layout.boxes.end(),
                             [&](const LayoutBox& box) { return box.node == handle; });
    };
    const auto name_label = plain.tree->children(*plain.tree->find("items-column-name")).front();
    check(box_of(label).border_box.size.width > plain.box("items-column-session").content_box().size.width &&
              box_of(label).border_box.size.height == box_of(name_label).border_box.size.height,
          "A header label in a narrow column must stay on one line, clipped by its cell");

    const Color dark{.1f, .1f, .12f, 1}, light{.9f, .9f, .9f, 1};
    StyleSheet sheet;
    sheet.rules.push_back({StyleSelector::of_class("Dark::header"), {.background = dark, .color = light}});
    sheet.rules.push_back({StyleSelector::of_class("Dark::cell"), {.color = light}});
    GridView styled(table, 240, sheet);
    check(background(styled, *styled.tree->find("items-column-session")) == dark &&
              styled.styles[styled.tree->find("items-column-session")->index].color == light &&
              styled.styles[styled.tree->find(cell)->index].color == light,
          "Sheet rules on the parts must replace the header's default look and style the cells");
}

Color light(WidgetToken token) { return std::get<Color>(default_token_value(token)); }
Color dark(WidgetToken token) { return std::get<Color>(dark_token_value(token)); }

// A table reads by thin row dividers alone: no stripes, column lines or cell borders by default, a header set apart by
// its text and a divider rather than a fill, and a quiet fill under the pointer. Each decoration comes back on its own:
// `striped` fills every second row and part rules draw column lines or remove the dividers.
void table_look() {
    const std::vector<ui::TableRow> rows{{"one", {"A", "B"}}, {"two", {"C", "D"}}, {"three", {"E", "F"}}};
    ui::TableProps classed = props;
    classed.node.classes = {"Ruled"};
    GridView plain(ui::Table("Items", columns, rows, classed), 240);
    const auto& header = plain.style("items-column-name");
    const auto& one = plain.style("items-row-one");
    const auto& two = plain.style("items-row-two");
    const auto& cell = plain.style(ui::table_cell_id("items", "one", "name"));
    check(header.background == Color{} && header.color == light(WidgetToken::text_secondary) &&
              header.text.weight == 600 && plain.style("items-header").border == Edges{0, 0, 1, 0} &&
              plain.style("items-header").border_color == light(WidgetToken::border),
          "The header has no fill: secondary text at weight 600 over a border divider");
    check(one.border == Edges{0, 0, 1, 0} && one.border_color == light(WidgetToken::border) && two.border == one.border,
          "Every body row draws a 1-unit border divider along its bottom");
    check(one.background == Color{} && two.background == Color{} && cell.border == Edges{} &&
              cell.background == Color{},
          "No row is striped and no cell draws a border or a fill by default");
    const auto hovered = plain.restyled({.hovered = {*plain.tree->find(ui::table_cell_id("items", "two", "flag"))}});
    check(hovered[plain.tree->find("items-row-two")->index].background == light(WidgetToken::control) &&
              hovered[plain.tree->find("items-row-one")->index].background == Color{},
          "A row fills with control while the pointer is over one of its cells");
    const auto theme = dark_theme();
    const auto darker = plain.restyled({}, &theme);
    check(darker[plain.tree->find("items-row-one")->index].border_color == dark(WidgetToken::border) &&
              darker[plain.tree->find("items-column-name")->index].color == dark(WidgetToken::text_secondary),
          "The dark theme recolors the dividers and the header text");

    classed.striped = true;
    GridView striped(ui::Table("Items", columns, rows, classed), 240);
    check(striped.style("items-row-one").background == Color{} &&
              striped.style("items-row-two").background == light(WidgetToken::canvas) &&
              striped.style("items-row-three").background == Color{} &&
              striped.style("items-row-two").border == Edges{0, 0, 1, 0},
          "A striped table fills every second body row with canvas and keeps the dividers");
    for (const auto& id : {"items-row-one", "items-row-two", "items-column-name"})
        check(striped.box(id).border_box == plain.box(id).border_box, "Striping moves nothing");

    StyleSheet ruled;
    ruled.rules.push_back({StyleSelector::of_class("Ruled::cell"), {.border = Edges{0, 1, 0, 0}}});
    ruled.rules.push_back({StyleSelector::of_class("Ruled::row"), {.border = Edges{}}});
    GridView lined(ui::Table("Items", columns, rows, classed), 240, ruled);
    check(lined.style(ui::table_cell_id("items", "one", "name")).border == Edges{0, 1, 0, 0} &&
              lined.style("items-row-one").border == Edges{} &&
              lined.style("items-row-two").background == light(WidgetToken::canvas),
          "Part rules draw column lines and remove the row dividers, each on its own");
}

// A column that does not wrap keeps every row at one height, clips the text at the cell and leaves its value whole; a
// cell's own color and weight change nothing else about it.
void cell_text() {
    const std::string words = "A long value of words", broken = "Two\r\nlines";
    std::vector<ui::TableColumn> narrow{{"name", "Name"}, {"kind", "Kind", GridTrack::points(60)}};
    narrow[1].wrap = false;
    const auto kind = [](std::string_view row) { return ui::table_cell_id("items", row, "kind"); };
    const std::vector<ui::TableRow> rows{{"one", {"A", "Mesh"}}, {"two", {"B", words}}, {"three", {"C", broken}}};
    GridView view(ui::Table("Items", narrow, rows, props), 240);
    const auto snapshot = take(capture_semantics(view.semantic(), 1));
    const float height = view.box("items-row-one").border_box.size.height;
    for (const auto* row : {"two", "three"})
        check(view.box("items-row-" + std::string(row)).border_box.size.height == height &&
                  view.box(kind(row)).border_box.size == view.box(kind("one")).border_box.size,
              "A row whose text does not wrap must keep its height");
    check(entry(snapshot, kind("two")).value == words && entry(snapshot, kind("three")).value == broken,
          "A clipped cell must keep its whole value");
    const auto shown = view.tree->children(*view.tree->find(kind("three"))).front();
    check(std::get<std::string>(view.tree->get(shown)->properties.at("text")) == "Two lines",
          "Line breaks must show as spaces on the one line");
    narrow[1].wrap = true;
    GridView wrapped(ui::Table("Items", narrow, rows, props), 240);
    check(wrapped.box("items-row-two").border_box.size.height > height, "Text wraps by default");

    const Color dim{.5f, .5f, .5f, 1}, ink{.1f, .1f, .1f, 1};
    ui::TableProps inked = props;
    inked.cell.color = ink;
    const auto grid = [&](ui::DataGridCell cell) {
        return ui::DataGrid("Items", columns, {{"one", {{"Cube", "edit.name"}, std::move(cell)}}}, inked);
    };
    GridView bare(grid({"V", "edit.flag"}), 240);
    GridView dimmed(grid({.text = "V", .activate = "edit.flag", .color = dim, .weight = 700}), 240);
    const auto flag = ui::table_cell_id("items", "one", "flag");
    const auto text = dimmed.tree->children(*dimmed.tree->find(flag)).front();
    check(dimmed.styles[text.index].color == dim && dimmed.styles[text.index].text.weight == 700 &&
              dimmed.style(ui::table_cell_id("items", "one", "name")).color == ink && bare.style(flag).color == ink,
          "A cell's color and weight must reach its text alone, over the table's cell style");
    check(take(capture_semantics(bare.semantic(), 1)) == take(capture_semantics(dimmed.semantic(), 1)) &&
              bare.box(flag).border_box == dimmed.box(flag).border_box,
          "A cell with a color must keep its semantics, command and size");
}

void editable_grid() {
    const auto name = ui::table_cell_id("items", "one", "name");
    const auto flag = ui::table_cell_id("items", "one", "flag");
    GridView before(ui::DataGrid("Items", columns,
                                 {{"one", {{"Old", "edit.name"}, {"Off"}}}, {"two", {{"Another"}, {"Off"}}}}, props),
                    280);
    const HitTestInput hit{before.tree.get(), before.styles, &before.layout};
    const auto target = *before.tree->find(name);
    FocusDispatcher focus;
    check(take(focus.dispatch(hit, {std::chrono::microseconds{1}, FocusNext{}})).focused == target &&
              take(focus.dispatch(hit, {std::chrono::microseconds{2}, Activate{}})).actions ==
                  std::vector<ActionRequest>{{"activate", "edit.name", target}} &&
              take(request_semantic_action(before.semantic(), target, "activate")).action == "edit.name",
          "An actionable grid cell must accept ordinary focus and activation requests");
    GridView after(ui::DataGrid("Items", columns,
                                {{"two", {{"Another"}, {"Off"}}},
                                 {"one",
                                  {{"New", "edit.name"},
                                   {"On", {}, ui::Checkbox("Enabled", true, "edit.flag", {.node = {.id = "check"}})}}}},
                                props),
                   280);
    const auto before_snapshot = take(capture_semantics(before.semantic(target), 1));
    const HitTestInput new_hit{after.tree.get(), after.styles, &after.layout};
    const auto next_focus = take(focus.refresh(new_hit)).focused;
    check(next_focus == after.tree->find(name), "Focus must follow the cell's author ID after reordering");
    const auto after_snapshot = take(capture_semantics(after.semantic(next_focus), 2));
    check(take(load_semantics(take(save_semantics(after_snapshot)))) == after_snapshot,
          "DataGrid cells and child editors must survive Semantic JSON");
    const auto& checkbox = entry(after_snapshot, "check");
    check(entry(after_snapshot, "items").role == SemanticRole::data_grid &&
              entry(after_snapshot, name).role == SemanticRole::grid_cell &&
              entry(after_snapshot, name).value == "New" && checkbox.role == SemanticRole::checkbox &&
              checkbox.selected == true && after_snapshot.nodes[checkbox.parent].id == flag &&
              entry(before_snapshot, name).value == "Old",
          "The grid owns cell addresses and values, and its editor keeps ordinary checkbox semantics");
}

void invalid_tables() {
    ui::Session session;
    const auto lower = [&](ui::Element widget) { return session.lower(std::move(widget), actions).diagnostics; };
    check(has(lower(ui::Table("Items", columns, {{"one", {"short row"}}}, props)), "table_cell_count", "/root"),
          "Reject a row with a missing cell");
    check(has(lower(ui::Table("Items", {{"name", "Name", GridTrack{}}}, {}, props)), "table_column_width", "/root"),
          "Reject per-row content-sized tracks");
    check(has(lower(ui::Table("Items", {columns[0], columns[0]}, {}, props)), "table_column_key", "/root"),
          "Reject repeated column keys");
    check(has(lower(ui::Table("Items", columns, {{"one", {"", ""}}, {"one", {"", ""}}}, props)), "table_row_key",
              "/root"),
          "Reject repeated row keys");
    check(has(lower(ui::DataGrid("Items", {columns[0]}, {{"one", {{"", "edit.name", ui::Button("Edit", "edit.name")}}}},
                                 props)),
              "table_cell_action", "/root"),
          "Reject an action on a cell that already contains its editor");
    check(ui::table_cell_id("t", "a-b", "c") != ui::table_cell_id("t", "a", "b-c"),
          "Keys containing hyphens must not collide");
}
} // namespace

int main() {
    try {
        read_only_table();
        table_parts();
        table_look();
        cell_text();
        editable_grid();
        invalid_tables();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
