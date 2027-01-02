#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/input/dock_drag.hpp>
#include <kumihimo/input/split_pane.hpp>
#include <kumihimo/semantics/semantics.hpp>
#include "../check.hpp"
#include <algorithm>
#include <cmath>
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
bool rejects(const Result<DockLayout>& result, std::string_view code) {
    return !result && has(result.diagnostics, code, "");
}

// Two stacks side by side: a | b,c (c shown).
DockLayout two() {
    return {
        dock_split("main", DockAxis::horizontal, 120, dock_stack("left", {"a"}), dock_stack("right", {"b", "c"}, "c"))};
}

void model() {
    const auto layout = two();
    check(validate(layout).empty(), "A well-formed layout must validate");
    check(dock_panels(layout) == std::vector<std::string>{"a", "b", "c"}, "Panels must list in stack preorder");
    check(dock_panel_stack(layout, "c") == "right" && !dock_panel_stack(layout, "z"), "Panels must find their stack");
    check(find_dock_node(layout, "main")->split() && !find_dock_node(layout, "missing"), "Nodes must find by key");
    check(dock_stack("s", {"x", "y"}).active == "x", "A stack must show its first panel by default");

    auto invalid = layout;
    invalid.root.panes[1].panels.push_back("a");
    check(has(validate(invalid), "dock_layout", "/root/panes/1/panels/2"), "A panel listed twice must reject");
    invalid = layout;
    invalid.root.panes[0].key = "right";
    check(has(validate(invalid), "dock_layout", "/root/panes/1/key"), "Duplicate keys must reject");
    invalid = layout;
    invalid.root.size = NAN;
    check(has(validate(invalid), "dock_layout", "/root/size"), "A nonfinite split size must reject");
    invalid = layout;
    invalid.root.panes[0].active = "b";
    check(has(validate(invalid), "dock_layout", "/root/panes/0/active"), "An unlisted active panel must reject");
    invalid = layout;
    invalid.root.panes[0].panels.clear();
    invalid.root.panes[0].active.clear();
    check(has(validate(invalid), "dock_layout", "/root/panes/0/panels"), "An empty stack must reject");
    invalid = layout;
    invalid.root.panes.pop_back();
    check(has(validate(invalid), "dock_layout", "/root/panes"), "A one-pane split must reject");
    DockLayout deep{dock_stack("s0", {"p"})};
    for (int i = 1; i <= 64; ++i)
        deep.root = dock_split("d" + std::to_string(i), DockAxis::vertical, 1, std::move(deep.root),
                               dock_stack("s" + std::to_string(i), {"p" + std::to_string(i)}));
    check(!validate(deep).empty(), "Layouts beyond 64 levels must reject");
}

void moves() {
    const auto layout = two();
    // Center: join tabs; the source shows its neighbor.
    auto joined = take(move_panel(layout, {"c", "left", DockPlacement::center}));
    check(joined.root.panes[0].panels == std::vector<std::string>{"a", "c"} && joined.root.panes[0].active == "c" &&
              joined.root.panes[1].panels == std::vector<std::string>{"b"} && joined.root.panes[1].active == "b",
          "Center must append the panel and show it");
    // Moving the only panel of a stack collapses its split.
    auto collapsed = take(move_panel(layout, {"a", "right", DockPlacement::center}));
    check(!collapsed.root.split() && collapsed.root.key == "right" &&
              collapsed.root.panels == std::vector<std::string>{"b", "c", "a"},
          "An emptied stack must disappear with its split");
    // Edges: a new stack on that side with the first free keys.
    auto below = take(move_panel(layout, {"a", "right", DockPlacement::bottom, 90}));
    check(below.root.split() && below.root.key == "split-1" && below.root.axis == DockAxis::vertical &&
              below.root.size == 90 && below.root.panes[0].key == "right" && below.root.panes[1].key == "stack-1" &&
              below.root.panes[1].panels == std::vector<std::string>{"a"},
          "Bottom must split the target with the panel below it");
    auto left = take(move_panel(layout, {"b", "right", DockPlacement::left, 50}));
    const auto& split = left.root.panes[1];
    check(split.split() && split.axis == DockAxis::horizontal &&
              split.panes[0].panels == std::vector<std::string>{"b"} && split.panes[1].key == "right" &&
              split.panes[1].panels == std::vector<std::string>{"c"},
          "Left of its own multi-panel stack must split it");
    auto top = take(move_panel(left, {"c", "left", DockPlacement::top, 40}));
    check(top.root.panes[0].key == "split-2" && top.root.panes[0].panes[0].key == "stack-2" &&
              top.root.panes[1].key == "stack-1",
          "Further moves must take the next free keys and collapse emptied stacks");
    check(validate(top).empty() && dock_panels(top).size() == 3, "Moves must keep a valid layout");

    check(rejects(move_panel(layout, {"z", "left"}), "dock_move"), "A missing panel must reject");
    check(rejects(move_panel(layout, {"a", "main"}), "dock_move"), "A split target must reject");
    check(rejects(move_panel(layout, {"a", "nowhere"}), "dock_move"), "A missing target must reject");
    check(rejects(move_panel(layout, {"b", "right"}), "dock_move"), "Center within the own stack must reject");
    check(rejects(move_panel(layout, {"a", "left", DockPlacement::right, 10}), "dock_move"),
          "An edge of the own single-panel stack must reject");
    check(rejects(move_panel(layout, {"a", "right", DockPlacement::top, -1}), "dock_move"),
          "A negative edge size must reject");
    auto invalid = layout;
    invalid.root.size = -1;
    check(!move_panel(invalid, {"a", "right"}) && !activate_panel(invalid, "a") && !resize_split(invalid, "main", 1),
          "Invalid layouts must reject every operation");

    auto shown = take(activate_panel(layout, "b"));
    check(shown.root.panes[1].active == "b", "Activation must show the panel");
    check(rejects(activate_panel(layout, "z"), "dock_panel"), "Activating a missing panel must reject");
    auto resized = take(resize_split(layout, "main", 200));
    check(resized.root.size == 200, "Resizing must set the first-pane size");
    check(rejects(resize_split(layout, "left", 10), "dock_split") &&
              rejects(resize_split(layout, "main", NAN), "dock_split"),
          "Resizing a stack or to a nonfinite size must reject");
}

void closing() {
    const auto layout = two();
    auto closed = take(close_panel(layout, "c"));
    const auto& right = closed.root.panes[1];
    check(right.panels == std::vector<std::string>{"b", "c"} && right.closed == std::vector<std::string>{"c"} &&
              right.active == "b" && right.open_panels() == std::vector<std::string>{"b"} &&
              dock_panels(closed) == std::vector<std::string>{"a", "b"} && !dock_panel_open(closed, "c") &&
              dock_panel_open(closed, "b") && !dock_panel_open(closed, "z") && dock_panel_stack(closed, "c") == "right",
          "A closed panel must keep its place and show its neighbor");
    check(take(activate_panel(closed, "c")) == layout, "Showing a closed panel must open it where it was");

    // The next open panel shows, else the previous one; closed ones are passed over.
    DockLayout row{dock_stack("s", {"1", "2", "3", "4"}, "2")};
    row = take(close_panel(row, "3"));
    check(row.root.active == "2", "Closing a hidden panel must keep the shown one");
    row = take(close_panel(row, "2"));
    check(row.root.active == "4", "The next open panel must show");
    row = take(close_panel(row, "4"));
    check(row.root.active == "1" && row.root.closed == std::vector<std::string>{"2", "3", "4"},
          "The previous open panel must show after the last");
    row = take(close_panel(row, "1"));
    check(row.root.active.empty() && !row.root.displayed() && validate(row).empty() && dock_panels(row).empty(),
          "Every panel can close");
    check(take(activate_panel(row, "3")).root.open_panels() == std::vector<std::string>{"3"},
          "A panel must open alone in a closed stack");

    // A stack whose panels are all closed keeps its split for them, whatever the order.
    auto hidden = take(close_panel(take(close_panel(layout, "b")), "c"));
    check(!hidden.root.panes[1].displayed() && hidden.root.split() && hidden.root.size == 120,
          "A closed stack must keep its place");
    check(take(activate_panel(take(activate_panel(hidden, "b")), "c")) == layout,
          "Panels must return to their stack in order");

    // Moves pass closed panels by: only open panels move, onto stacks that show something.
    check(rejects(move_panel(hidden, {"b", "left"}), "dock_move") &&
              rejects(move_panel(hidden, {"a", "right"}), "dock_move") &&
              rejects(move_panel(closed, {"b", "right", DockPlacement::left, 10}), "dock_move"),
          "A closed panel, a closed target and the edge of a last open panel's stack must reject");
    const auto moved = take(move_panel(closed, {"b", "left", DockPlacement::center}));
    check(moved.root.panes[1].panels == std::vector<std::string>{"c"} && moved.root.panes[1].active.empty() &&
              validate(moved).empty() && take(activate_panel(moved, "c")).root.panes[1].active == "c",
          "A stack left with closed panels must keep their place");
    check(rejects(close_panel(closed, "c"), "dock_panel") && rejects(close_panel(layout, "z"), "dock_panel"),
          "Closing a closed or missing panel must reject");

    const auto added = take(add_panel(closed, "d", "right"));
    check(added.root.panes[1].panels == std::vector<std::string>{"b", "c", "d"} && added.root.panes[1].active == "d" &&
              validate(added).empty(),
          "An added panel must be the last tab and show");
    check(
        rejects(add_panel(closed, "c", "left"), "dock_panel") && rejects(add_panel(layout, "", "left"), "dock_panel") &&
            rejects(add_panel(layout, "d", "main"), "dock_panel") && rejects(add_panel(layout, "d", "z"), "dock_panel"),
        "A listed or empty panel and a missing stack must reject");

    auto invalid = closed;
    invalid.root.panes[1].active = "c";
    check(has(validate(invalid), "dock_layout", "/root/panes/1/active"), "A closed shown panel must reject");
    invalid = closed;
    invalid.root.panes[1].closed.push_back("c");
    check(has(validate(invalid), "dock_layout", "/root/panes/1/closed/1"), "A panel closed twice must reject");
    invalid = closed;
    invalid.root.panes[1].closed = {"a"};
    check(has(validate(invalid), "dock_layout", "/root/panes/1/closed/0"), "A closed unlisted panel must reject");
    invalid = hidden;
    invalid.root.panes[1].active = "b";
    check(has(validate(invalid), "dock_layout", "/root/panes/1/active"), "A closed stack must show nothing");
}

void storage() {
    const std::vector<std::string> known{"a", "b", "c"};
    auto layout = take(close_panel(two(), "b"));
    layout.root.size = 120.3f;
    layout.root.panes[0].key = "left \"1\"\n";
    const auto json = take(write_dock_layout(layout));
    const auto read = read_dock_layout(json, known);
    check(read && *read.value == layout && read.diagnostics.empty() && take(write_dock_layout(*read.value)) == json,
          "A stored layout must read back equal and write equal bytes");
    const auto all = take(close_panel(take(close_panel(layout, "a")), "c"));
    check(take(read_dock_layout(take(write_dock_layout(all)), known)) == all, "A wholly closed layout must read back");
    check(take(write_dock_layout({dock_stack("s", {"a"})})) ==
              R"({"root":{"active":"a","closed":[],"key":"s","panels":["a"]},"version":1})"
              "\n",
          "The stored form differs");

    // Panels the application no longer has leave, with the stacks and splits they empty.
    const auto without = [&](const DockLayout& stored, std::vector<std::string> panels) {
        return read_dock_layout(take(write_dock_layout(stored)), panels);
    };
    auto repaired = without(two(), {"a", "b"});
    check(repaired && repaired.value->root.panes[1].panels == std::vector<std::string>{"b"} &&
              repaired.value->root.panes[1].active == "b" && repaired.diagnostics.size() == 1 &&
              repaired.diagnostics[0].code == "dock_layout_panel" &&
              repaired.diagnostics[0].severity == Severity::warning &&
              repaired.diagnostics[0].path == "/root/panes/1/panels/1" && repaired.diagnostics[0].byte_offset,
          "An unknown shown panel must leave with a located warning and show its neighbor");
    repaired = without(two(), {"b", "c"});
    check(repaired && *repaired.value == DockLayout{dock_stack("right", {"b", "c"}, "c")},
          "An emptied stack must leave with its split");
    repaired = without(all, {"b"});
    check(repaired && repaired.value->root.key == "right" &&
              repaired.value->root.closed == std::vector<std::string>{"b"} && validate(*repaired.value).empty() &&
              repaired.diagnostics.size() == 2 && repaired.diagnostics[0].path == "/root/panes/0/panels/0",
          "Unknown closed panels must leave too, reported in order");
    const auto rejected = [&](std::string_view text, std::string_view code, std::string_view path) {
        const auto result = read_dock_layout(text, known);
        check(!result && has(result.diagnostics, code, path),
              std::string(code) + " at " + std::string(path) + " differs");
    };
    check(!without(two(), {"z"}) && has(without(two(), {}).diagnostics, "dock_layout_panels", "/root"),
          "A layout without a known panel must reject");

    rejected("", "json_syntax", "");
    const auto cut = read_dock_layout(std::string_view(json).substr(0, json.size() / 2), known);
    check(!cut && cut.diagnostics[0].code == "json_syntax" && cut.diagnostics[0].byte_offset,
          "A cut off file must reject where it ends");
    rejected("[]", "dock_layout_type", "");
    rejected(R"({"root":{}})", "missing_field", "/version");
    rejected(R"({"version":2,"shape":{}})", "unsupported_version", "/version");
    rejected(R"({"version":"1","root":{}})", "unsupported_version", "/version");
    const auto stack = [](std::string fields) { return R"({"version":1,"root":{)" + fields + "}}"; };
    rejected(stack(R"("key":"s","panels":["a"],"active":"a")"), "missing_field", "/root/closed");
    rejected(stack(R"("key":"s","panels":["a"],"active":"a","closed":[],"x":1)"), "unknown_field", "/root/x");
    rejected(stack(R"("key":"s","panels":[1],"active":"a","closed":[])"), "dock_layout_type", "/root/panels/0");
    rejected(stack(R"("key":"s","panels":["a","a"],"active":"a","closed":[])"), "dock_layout", "/root/panels/1");
    rejected(stack(R"("key":"s","axis":"diagonal","size":1,"panes":[])"), "dock_layout_axis", "/root/axis");
    rejected(stack(R"("key":"s","axis":"vertical","size":1,"panes":[])"), "dock_layout", "/root/panes");
    rejected(stack(R"("key":"s","axis":"vertical","size":1e300,"panes":[])"), "dock_layout", "/root/size");
    rejected(std::string(max_dock_layout_bytes + 1, ' '), "size_limit", "");
    std::string deep = R"({"version":1,"root":)";
    for (int i = 0; i < 100; ++i) deep += R"({"key":"k","axis":"vertical","size":1,"panes":[)";
    check(!read_dock_layout(deep, known), "Unfinished nesting must reject");
    DockLayout invalid{dock_stack("", {"a"})};
    check(!write_dock_layout(invalid), "An invalid layout must not be stored");
}

struct Fixture {
    ui::Session session;
    DockLayout layout = two();
    std::optional<Rect> indicator;
    bool shown = true;
    bool closable = false;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutResult layout_result;
    ValidationContext actions() const {
        return {{"dock.resize", "show.a", "show.b", "show.c", "content", "close.a", "close.b", "close.c"}};
    }
    std::vector<ui::DockPanel> panels() const {
        std::vector<ui::DockPanel> result;
        for (const auto* key : {"a", "b", "c"})
            result.push_back({key,
                              std::string("Panel ") + key,
                              std::string("show.") + key,
                              {ui::Button(std::string("Content ") + key, "content",
                                          {.node = {.id = std::string("content-") + key}})},
                              closable ? std::string("close.") + key : std::string()});
        return result;
    }
    ui::Element form() const {
        if (!shown) return ui::Column({ui::Text("Closed")}, {.id = "root"});
        return ui::Column({ui::DockSpace("Workspace", layout, panels(),
                                         {.node = {.id = "dock", .style = {.height = Dimension::points(300)}},
                                          .limits = {60, 60, 8},
                                          .resize_action = "dock.resize",
                                          .indicator = indicator})},
                          {.id = "root", .style = {.padding = Edges{10, 10, 10, 10}}});
    }
    void build() {
        const auto context = actions();
        auto authored = take(session.lower(form(), context));
        tree = take(UiTree::create(authored.document, context));
        const StyleSheet sheet;
        styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles}));
        layout_result = take(compute_layout({tree.get(), styles, {420, 320}, &text}));
        session.publish();
    }
    HitTestInput hit() const { return {tree.get(), styles, &layout_result}; }
    bool shows(std::string_view id) const { return tree->find(id).has_value(); }
    const Rect& box(std::string_view id) const {
        const auto target = *tree->find(id);
        return std::find_if(layout_result.boxes.begin(), layout_result.boxes.end(),
                            [&](const LayoutBox& box) { return box.node == target; })
            ->border_box;
    }
    Point at(std::string_view id, float fx = .5f, float fy = .5f) const {
        const auto& rect = box(id);
        return {rect.origin.x + rect.size.width * fx, rect.origin.y + rect.size.height * fy};
    }
    std::optional<DockDropTarget> target(std::string_view panel, Point point) const {
        return take(dock_drop_target(hit(), "dock", layout, panel, point));
    }
};

void composition() {
    Fixture f;
    f.build();
    check(f.shows("dock-split-main") && f.shows("dock-split-main-handle") && f.shows("dock-stack-left") &&
              f.shows("dock-stack-right-tab-b") && f.shows("dock-stack-right-tab-c") && f.shows("content-c") &&
              !f.shows("content-b") && f.shows("content-a") && !f.shows("dock-indicator"),
          "Splits, stacks, tabs and only shown panels must compose");
    const auto dock = f.box("dock");
    const auto left = f.box("dock-stack-left"), right = f.box("dock-stack-right");
    check(dock.size.height == 300 && left.size.width == 120 && left.size.height == 300 &&
              right.origin.x == left.origin.x + 128 && right.size.width == dock.size.width - 128,
          "Stacks must fill their panes");
    const auto panel = f.box("dock-stack-right-panel");
    check(panel.origin.y + panel.size.height == right.origin.y + right.size.height,
          "A stack's panel part must fill the rest of the stack");
    const auto semantics = take(build_semantic_tree({f.tree.get(), f.styles, &f.layout_result}));
    const auto named = [&](std::string_view name) {
        return std::any_of(semantics.nodes.begin(), semantics.nodes.end(),
                           [&](const auto& node) { return node.name == name; });
    };
    check(named("Panel b, Panel c") && named("Panel a") && named("Panel c"),
          "Tab lists must be named by their panels' titles and tabs by theirs");

    f.indicator = Rect{{4, 6}, {50, 60}};
    f.build();
    const auto indicator = f.box("dock-indicator");
    check(indicator.origin.x == dock.origin.x + 4 && indicator.origin.y == dock.origin.y + 6 &&
              indicator.size.width == 50 && indicator.size.height == 60,
          "The indicator must use DockSpace padding-box coordinates");
    check(take(hit_test(f.hit(), f.at("dock-indicator"))).target != f.tree->find("dock-indicator"),
          "The indicator must be transparent to pointer hits");

    // A single stack fills the DockSpace.
    f.layout = {dock_stack("only", {"a", "b", "c"}, "b")};
    f.indicator.reset();
    f.build();
    check(f.box("dock-stack-only").size.height == 300 && f.shows("content-b"),
          "A single stack must fill the DockSpace");

    // A closed panel has no tab; a closed stack leaves its space to the pane beside it.
    f.layout = take(close_panel(two(), "c"));
    f.build();
    check(f.shows("dock-stack-right-tab-b") && !f.shows("dock-stack-right-tab-c") && f.shows("content-b") &&
              !f.shows("dock-stack-right-close"),
          "A closed panel must compose neither tab nor content");
    f.layout = take(close_panel(f.layout, "b"));
    f.build();
    check(!f.shows("dock-stack-right") && !f.shows("dock-split-main") &&
              f.box("dock-stack-left").size == f.box("dock").size,
          "A closed stack must leave its space");
    f.layout = take(close_panel(f.layout, "a"));
    f.build();
    check(f.shows("dock") && !f.shows("dock-stack-left") && f.box("dock").size.height == 300,
          "A DockSpace with every panel closed must stay, empty");

    // With close commands, each stack has a button for its shown panel, beside the tabs.
    f.layout = two();
    f.closable = true;
    f.build();
    const auto described = take(build_semantic_tree({f.tree.get(), f.styles, &f.layout_result}));
    const auto button = std::find_if(described.nodes.begin(), described.nodes.end(), [&](const auto& node) {
        return node.node == *f.tree->find("dock-stack-right-close");
    });
    const auto bar = f.box("dock-stack-right-bar"), close = f.box("dock-stack-right-close");
    check(button != described.nodes.end() && button->role == SemanticRole::button && button->name == "Close Panel c" &&
              f.tree->get(button->node)->events.at("activate") == "close.c" &&
              close.origin.x + close.size.width == bar.origin.x + bar.size.width &&
              f.box("dock-stack-right-list").size.width < bar.size.width,
          "The close button must name and close the shown panel at the end of the tabs");
    check(f.target("a", f.at("dock-stack-right-close"))->placement == DockPlacement::center,
          "The close button must be part of the tab bar for a drop");

    ui::Session session;
    auto missing = ui::DockSpace("Workspace", two(), {}, {.node = {.id = "dock"}});
    auto result = session.lower(missing, f.actions());
    check(!result && has(result.diagnostics, "dock_space_panels", "/root"), "Missing panels must reject");
    auto extra = f.panels();
    extra.push_back({"z", "Z", "show.a", {}});
    result = session.lower(ui::DockSpace("Workspace", two(), extra, {.node = {.id = "dock"}}), f.actions());
    check(!result && has(result.diagnostics, "dock_space_panels", "/root"), "Unplaced panels must reject");
    result = session.lower(ui::DockSpace("Workspace", two(), f.panels()), f.actions());
    check(!result && has(result.diagnostics, "dock_space_id", "/root"), "A DockSpace without an ID must reject");
    auto invalid = two();
    invalid.root.size = -1;
    result = session.lower(ui::DockSpace("Workspace", invalid, f.panels(), {.node = {.id = "dock"}}), f.actions());
    check(!result && has(result.diagnostics, "dock_layout", "/root"), "An invalid layout must reject");
}

void targeting() {
    Fixture f;
    f.build();
    const auto dock = f.box("dock");
    const auto right = f.box("dock-stack-right");
    auto center = f.target("a", f.at("dock-stack-right", .5f, .5f));
    check(center && center->stack == "right" && center->placement == DockPlacement::center &&
              center->indicator.origin.x == right.origin.x - dock.origin.x && center->indicator.size == right.size &&
              center->size == 0,
          "The middle of a stack must target its center");
    auto edge = f.target("a", f.at("dock-stack-right", .5f, .95f));
    const float half = (right.size.height - 8) / 2;
    check(edge && edge->placement == DockPlacement::bottom && edge->size == half &&
              edge->indicator.origin.y == right.origin.y - dock.origin.y + right.size.height - half &&
              edge->indicator.size.height == half &&
              edge->move("a") == DockMove{"a", "right", DockPlacement::bottom, half},
          "Near the bottom edge must target a bottom split");
    edge = f.target("a", f.at("dock-stack-right", .9f, .5f));
    check(edge && edge->placement == DockPlacement::right && edge->size == (right.size.width - 8) / 2,
          "Near the right edge must target a right split");
    check(f.target("a", f.at("dock-stack-right-list", .5f, .5f))->placement == DockPlacement::center,
          "The tab list must target the center");
    check(!f.target("a", f.at("dock-stack-left", .5f, .5f)), "Center of the own stack must not target");
    check(!f.target("a", f.at("dock-stack-left", .05f, .5f)), "An edge of the own single-panel stack must not target");
    edge = f.target("b", f.at("dock-stack-right", .05f, .5f));
    check(edge && edge->placement == DockPlacement::left, "An edge of the own multi-panel stack must target");
    check(f.target("b", f.at("dock-stack-right", .5f, .5f)) == std::nullopt,
          "Center of the own multi-panel stack must not target");
    check(!f.target("a", f.at("dock-split-main-handle")) && !f.target("a", {1, 1}), "Outside stacks must not target");
    auto preview = take(dock_drop_preview(f.hit(), "dock", f.layout, "a", "right", DockPlacement::top));
    check(preview && preview->placement == DockPlacement::top &&
              preview->indicator.origin.y == right.origin.y - dock.origin.y,
          "A preview must report a named placement");
    check(!take(dock_drop_preview(f.hit(), "dock", f.layout, "a", "left", DockPlacement::center)) &&
              !take(dock_drop_preview(f.hit(), "dock", f.layout, "a", "main", DockPlacement::center)) &&
              !take(dock_drop_preview(f.hit(), "absent", f.layout, "a", "right", DockPlacement::center)),
          "Rejected, split and undisplayed previews must not target");
    check(has(dock_drop_target(f.hit(), "", f.layout, "a", {0, 0}).diagnostics, "invalid_identifier", "/id") &&
              has(dock_drop_target(f.hit(), "dock", f.layout, "a", {NAN, 0}).diagnostics, "invalid_position",
                  "/position") &&
              has(dock_drop_target(f.hit(), "dock", f.layout, "a", {0, 0}, 0).diagnostics, "dock_drag_options",
                  "/handle_size"),
          "Invalid targeting must reject");
}

std::chrono::microseconds clock{0};
InputEvent event(decltype(InputEvent::data) data) { return {clock += 1ms, std::move(data)}; }
InputEvent down(Point point, std::uint32_t pointer = 1) { return event(PointerDown{{pointer}, point}); }
InputEvent move(Point point, std::uint32_t pointer = 1) { return event(PointerMove{{pointer}, point}); }
InputEvent up(Point point, std::uint32_t pointer = 1) { return event(PointerUp{{pointer}, point}); }

void dragging() {
    Fixture f;
    f.build();
    DockDragDispatcher drag("dock");
    const auto tab = f.at("dock-stack-left-tab-a");
    auto result = take(drag.dispatch(f.hit(), f.layout, down(tab)));
    check(!result.consumed && drag.pressed() && !drag.dragging(), "A tab press must be observed, not consumed");
    result = take(drag.dispatch(f.hit(), f.layout, move({tab.x + 2, tab.y})));
    check(!result.consumed && !result.started, "Travel below the threshold must not drag");
    result = take(drag.dispatch(f.hit(), f.layout, up({tab.x + 2, tab.y})));
    check(!result.consumed && !result.ended && !drag.pressed(), "A click must end the press without a drag");

    const auto inside = f.at("dock-stack-right", .5f, .95f);
    take(drag.dispatch(f.hit(), f.layout, down(tab)));
    result = take(drag.dispatch(f.hit(), f.layout, move(f.at("dock-stack-left", .5f, .5f))));
    check(result.consumed && result.started && result.panel == "a" && !result.target && drag.panel() == "a",
          "A drag over its own stack must start without a target");
    result = take(drag.dispatch(f.hit(), f.layout, move(inside)));
    check(result.consumed && !result.started && result.target && result.target->placement == DockPlacement::bottom &&
              result.position == inside,
          "Moves must report the target and the pointer");
    // A replacement that shows the indicator keeps the drag and its target.
    f.indicator = result.target->indicator;
    f.build();
    result = take(drag.refresh(f.hit(), f.layout));
    check(result.target && result.target->placement == DockPlacement::bottom && result.position == inside &&
              drag.dragging(),
          "Refresh must keep the drag, recompute the target and report the last pointer");
    result = take(drag.dispatch(f.hit(), f.layout, up(inside)));
    check(result.consumed && result.ended && !result.canceled && result.drop && result.drop->stack == "right" &&
              !result.position && !drag.pressed(),
          "A release over a target must drop there");
    f.layout = take(move_panel(f.layout, result.drop->move("a")));
    f.indicator.reset();
    f.build();
    check(f.shows("dock-split-split-1") && f.shows("dock-stack-stack-1-tab-a") && !f.shows("dock-stack-left"),
          "The dropped layout must recompose");

    // Releasing without a target, Escape and capture loss cancel.
    const auto moved = f.at("dock-stack-stack-1-tab-a");
    take(drag.dispatch(f.hit(), f.layout, down(moved)));
    take(drag.dispatch(f.hit(), f.layout, move({moved.x, moved.y + 20})));
    result = take(drag.dispatch(f.hit(), f.layout, up({1, 1})));
    check(result.ended && result.canceled && !result.drop, "A release without a target must cancel");
    take(drag.dispatch(f.hit(), f.layout, down(moved)));
    take(drag.dispatch(f.hit(), f.layout, move(f.at("dock-stack-right"))));
    result = take(drag.dispatch(f.hit(), f.layout, event(KeyDown{Key::escape})));
    check(result.consumed && result.canceled && !drag.pressed(), "Escape must cancel and be consumed");
    take(drag.dispatch(f.hit(), f.layout, down(moved)));
    take(drag.dispatch(f.hit(), f.layout, move(f.at("dock-stack-right"))));
    result = take(drag.dispatch(f.hit(), f.layout, event(PointerCancel{{1}})));
    check(result.consumed && result.canceled && !drag.pressed(), "Capture loss must cancel");
    take(drag.dispatch(f.hit(), f.layout, down(moved)));
    take(drag.dispatch(f.hit(), f.layout, move(f.at("dock-stack-right"))));
    result = take(drag.dispatch(f.hit(), f.layout, event(FocusNext{})));
    check(!result.consumed && result.canceled, "Other input must cancel unconsumed");

    // A replacement that moves the dragged tab keeps the drag; one that removes it ends the drag.
    take(drag.dispatch(f.hit(), f.layout, down(moved)));
    take(drag.dispatch(f.hit(), f.layout, move(f.at("dock-stack-right"))));
    f.layout = {dock_stack("all", {"a", "b", "c"}, "b")};
    f.build();
    result = take(drag.refresh(f.hit(), f.layout));
    check(!result.ended, "A moved tab must keep its drag (ended)");
    check(drag.panel() == "a", "A moved tab must keep its drag (panel)");
    f.shown = false;
    f.build();
    result = take(drag.refresh(f.hit(), f.layout));
    check(result.ended && result.canceled && !drag.pressed(), "Removing the dragged tab must end the drag");
    f.shown = true;
    f.build();
    // Other pointers and secondary buttons pass through.
    const auto b = f.at("dock-stack-all-tab-b");
    check(!take(drag.dispatch(f.hit(), f.layout, event(PointerDown{{1}, b, PointerButton::secondary}))).consumed &&
              !drag.pressed(),
          "Secondary presses must not start a drag");
    check(!take(drag.dispatch(f.hit(), f.layout, down(f.at("content-b")))).consumed && !drag.pressed(),
          "Presses outside tabs must not start a drag");
    check(!drag.dispatch(f.hit(), f.layout, event(PointerDown{{1}, {NAN, 0}})) && !drag.pressed(),
          "Invalid input must reject");
    DockDragDispatcher invalid("dock", {.threshold = -1});
    check(has(invalid.dispatch(f.hit(), f.layout, down(b)).diagnostics, "dock_drag_options", "/threshold"),
          "Invalid options must reject");
}

void resizing() {
    Fixture f;
    f.build();
    SplitPaneDispatcher splitter("dock-split-main", 8);
    const auto handle = f.at("dock-split-main-handle");
    auto result = take(splitter.dispatch(f.hit(), down(handle)));
    check(result.handled, "A dock split handle must route through SplitPaneDispatcher");
    result = take(splitter.dispatch(f.hit(), move({handle.x + 30, handle.y})));
    check(result.size && std::abs(*result.size - 150) < 1e-4f && result.action &&
              result.action->action == "dock.resize",
          "Dragging a dock handle must request its resize action with a size");
    f.layout = take(resize_split(f.layout, "main", *result.size));
    f.build();
    check(f.box("dock-stack-left").size.width == 150, "The resized split must recompose");
}

} // namespace

int main() {
    try {
        model();
        moves();
        closing();
        storage();
        composition();
        targeting();
        dragging();
        resizing();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
