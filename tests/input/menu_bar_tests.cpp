#include <kumihimo/style/widget_tokens.hpp>
#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/input/popup.hpp>
#include <kumihimo/inspection/invariants.hpp>
#include <kumihimo/replay/replay_serialization.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/render/paint.hpp>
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
const ValidationContext actions{{"file.toggle", "edit.toggle", "help.toggle", "new", "open", "undo", "cut", "paste",
                                 "about", "edit", "recent.toggle", "more.toggle", "one", "two", "three"}};
struct Options {
    std::optional<std::string> open;
    bool editor = true;                // The control focused before the bar.
    bool help = false;                 // Enables the Help menu.
    bool cut = true;                   // Enables Cut.
    bool modal = false;                // Shows a Modal over the window.
    bool bar = true;                   // Composes the bar.
    bool file = true;                  // Enables the File menu.
    std::vector<std::string> submenus; // The open File submenu path.
    bool recent = true;                // Enables the Recent submenu item.
    bool open_file = true;             // Enables Open.
    bool grouped = false;              // Gives File shortcuts and separators.
    bool checkable = false;            // Gives File check and radio items.
};
constexpr std::string_view square_icon = R"(<svg viewBox="0 0 16 16"><rect x="2" y="2" width="12" height="12"/></svg>)";
std::vector<ui::MenuBarMenu> menus(const Options& options) {
    // File > Recent > More is two submenus deep.
    std::vector<ui::MenuBarItem> recent{{"one", "One", "one"},
                                        {"more", "More", "more.toggle", false, {{"two", "Two", "two"}}},
                                        {"three", "Three", "three"}};
    if (options.checkable)
        return {{"file",
                 "File",
                 "file.toggle",
                 {{.key = "new", .label = "New", .action = "new", .icon = std::string(square_icon)},
                  {.key = "grid", .label = "Grid", .action = "open", .shortcut = "G", .checked = true},
                  {.key = "axes", .label = "Axes", .action = "open", .checked = true},
                  {.separator = true},
                  {.key = "dense", .label = "Dense", .action = "cut", .checked = false, .radio = true},
                  {.key = "wide", .label = "Wide", .action = "paste", .checked = true, .radio = true},
                  {.key = "recent", .label = "Recent", .action = "recent.toggle", .items = std::move(recent)}}}};
    if (options.grouped)
        return {
            {"file",
             "File",
             "file.toggle",
             {{.separator = true},
              {.key = "new", .label = "New", .action = "new", .shortcut = "Ctrl+N"},
              {.separator = true},
              {.separator = true},
              {.key = "open", .label = "Open", .action = "open", .disabled = !options.open_file, .shortcut = "Ctrl+O"},
              {.key = "recent",
               .label = "Recent",
               .action = "recent.toggle",
               .items = std::move(recent),
               .shortcut = "Ctrl+R"},
              {.separator = true}}}};
    return {{"file",
             "File",
             "file.toggle",
             {{"new", "New", "new"},
              {"open", "Open", "open", !options.open_file},
              {"recent", "Recent", "recent.toggle", !options.recent, std::move(recent)}},
             !options.file},
            {"edit",
             "Edit",
             "edit.toggle",
             {{"undo", "Undo", "undo", true}, {"cut", "Cut", "cut", !options.cut}, {"paste", "Paste", "paste"}}},
            {"help", "Help", "help.toggle", {{"about", "About", "about"}}, !options.help}};
}
struct Fixture {
    ui::Session session;
    UiDocument document;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    PlaceholderTextShaper text;
    LayoutResult layout;
    Size viewport{320, 200};
    void build(Options options = {}) {
        auto parts = ui::MenuBar("Application", menus(options),
                                 {.node = {.id = "bar", .style = {.height = Dimension::points(24)}},
                                  .menu = {.style = {.background = Color{0, 0, 1, 1}}},
                                  .open = options.open,
                                  .submenus = options.submenus});
        std::vector<ui::Element> children;
        if (options.bar) children.push_back(std::move(parts.bar));
        if (options.editor) children.push_back(ui::Button("Editor", "edit", {.node = {.id = "editor"}}));
        children.push_back(ui::Button("Other", "edit", {.node = {.id = "other"}}));
        children.push_back(ui::Column({}, {.id = "space", .style = {.grow = 1.f}}));
        if (options.bar)
            for (auto& menu : parts.menus) children.push_back(std::move(menu));
        if (options.modal)
            children.push_back(
                ui::Dialog("Confirm", {ui::Button("OK", "edit")}, {.node = {.id = "dialog"}, .open = true}));
        auto authored = take(session.lower(
            ui::Column(std::move(children), {.id = "root", .style = {.overflow = Overflow::clip}}), actions));
        document = authored.document;
        presentation = std::move(authored);
        reload();
    }
    // Rebuilds the snapshot from `document`, as after a host edit to the lowered document.
    void reload() {
        tree = take(UiTree::create(document, actions));
        const StyleSheet sheet;
        styles = take(resolve_styles({tree.get(), &sheet, {}, presentation.styles, nullptr, presentation.defaults}));
        layout = take(compute_layout({tree.get(), styles, viewport, &text, {}}));
    }
    ui::Presentation presentation;
    HitTestInput hit() const { return {tree.get(), styles, &layout}; }
    SemanticInput semantic(std::optional<NodeHandle> focused = {}) const {
        return {tree.get(), styles, &layout, focused};
    }
    NodeHandle node(std::string_view id) const { return *tree->find(id); }
    const LayoutBox* box(std::string_view id) const {
        const auto target = tree->find(id);
        const auto at = std::find_if(layout.boxes.begin(), layout.boxes.end(),
                                     [&](const LayoutBox& box) { return box.node == target; });
        return at == layout.boxes.end() ? nullptr : &*at;
    }
    Point center(std::string_view id) const {
        const auto& rect = box(id)->border_box;
        return {rect.origin.x + rect.size.width / 2, rect.origin.y + rect.size.height / 2};
    }
};
const SemanticNode& entry(const SemanticTree& tree, std::string_view id) {
    const auto at =
        std::find_if(tree.nodes.begin(), tree.nodes.end(), [&](const SemanticNode& node) { return node.id == id; });
    check(at != tree.nodes.end(), "Missing menu bar semantic entry");
    return *at;
}
bool listed(const SemanticTree& tree, std::string_view id) {
    return std::any_of(tree.nodes.begin(), tree.nodes.end(), [&](const SemanticNode& node) { return node.id == id; });
}

void projection_and_codecs() {
    Fixture f;
    f.build({.open = "edit"});
    const auto semantics = take(build_semantic_tree(f.semantic()));
    const auto& bar = entry(semantics, "bar");
    check(bar.role == SemanticRole::menu_bar && bar.name == "Application" && bar.actions.empty(),
          "The bar must project a named menu_bar without actions");
    const auto& file = entry(semantics, "bar-file");
    const auto& edit = entry(semantics, "bar-edit");
    check(file.role == SemanticRole::button && file.name == "File" && file.expanded == false &&
              semantics.nodes[file.parent].id == "bar" && file.actions.size() == 1 &&
              file.actions[0].action == "file.toggle",
          "Triggers must be named buttons under the bar with their menu's closed state and action");
    check(edit.expanded == true, "The open menu's trigger must present it as expanded");
    const auto& help = entry(semantics, "bar-help");
    check(!help.enabled && help.actions.empty(), "A disabled menu's trigger exposes no action");
    const auto& menu = entry(semantics, "bar-edit-menu");
    check(menu.role == SemanticRole::menu && menu.name == "Edit", "The open menu must be named by its trigger label");
    check(!listed(semantics, "bar-file-menu") && !listed(semantics, "bar-edit-menu-title"),
          "Closed menus and the hidden menu title have no entries");
    const auto& cut = entry(semantics, "bar-edit-menu-item-cut");
    check(cut.role == SemanticRole::menu_item && cut.name == "Cut" && semantics.nodes[cut.parent].id == "bar-edit-menu",
          "Menu commands keep the ordinary menu item projection");
    check(entry(semantics, "bar-edit-menu-item-undo").actions.empty(), "Disabled commands expose no action");
    check(take(load_document(take(save_document(f.document, actions)), actions)) == f.document,
          "The menu bar role must survive UI JSON v1");
    const auto snapshot = take(capture_semantics(f.semantic(), 3));
    check(take(load_semantics(take(save_semantics(snapshot)))) == snapshot,
          "The menu_bar role must round trip in Semantic JSON v1");
    const auto inspection = take(capture_inspection({f.tree.get(), f.styles, &f.layout}));
    const SemanticTarget target{SemanticRole::menu_bar, "Application"};
    check(take(resolve_target(inspection, target)) == f.node("bar"), "Inspection must resolve menu_bar targets");
    const std::vector<UiInvariant> invariants{{"bar-name", SemanticNameInvariant{target, "Application"}}};
    check(take(evaluate_invariants({&inspection, invariants, f.viewport})).passed(),
          "Invariants must accept menu_bar targets");
    for (const auto version : {replay_version, replay_host_version}) {
        ReplayRecording recording;
        recording.version = version;
        recording.context = actions;
        recording.viewport = f.viewport;
        recording.document = f.document;
        recording.styles = f.styles;
        recording.steps = {ReplayFocus{SemanticTarget{SemanticRole::button, "File"}},
                           InputEvent{1us, Navigate{Direction::right}}, InputEvent{2us, Activate{}}};
        const auto restored = take(load_replay(take(save_replay(recording))));
        check(restored == recording, "Replay codecs must retain menu bar documents");
        const auto output = take(play_replay(restored, f.text));
        check(output.actions.size() == 1 && output.actions[0].action == "edit.toggle",
              "Replay must move between triggers as in a toolbar and activate the focused one");
    }
}

void placement_and_paint() {
    Fixture f;
    f.build();
    check(!f.box("bar-file-menu") && !f.box("bar-edit-menu"), "Closed menus take no layout");
    const auto file = f.box("bar-file")->border_box;
    const auto edit = f.box("bar-edit")->border_box;
    check(file.origin.y == edit.origin.y && edit.origin.x >= file.origin.x + file.size.width,
          "Triggers must sit side by side in menu order");
    f.build({.open = "edit"});
    const auto trigger = f.box("bar-edit")->border_box;
    const auto menu = f.box("bar-edit-menu")->border_box;
    check(menu.origin.x == trigger.origin.x && menu.origin.y == trigger.origin.y + trigger.size.height + 2 &&
              menu.size.width >= trigger.size.width,
          "The open menu must sit 2 units below its trigger and be at least as wide");
    check(f.styles[f.node("bar-edit").index].background ==
                  std::get<Color>(default_token_value(WidgetToken::control_hover)) &&
              f.styles[f.node("bar-file").index].background.a == 0,
          "Only the open menu's trigger takes the open fill from its look");
    for (auto& style : f.styles) style.color.a = 0;
    const auto paint = take(build_paint_list({f.tree.get(), f.styles, &f.layout, &f.text}));
    CpuFrameCapture frames;
    const auto image = take(frames.capture({0, {320, 200}, 1, {320, 200}, &paint}));
    // The middle of the menu's bottom edge, clear of its rounded corners.
    const auto x = static_cast<int>(menu.origin.x + menu.size.width / 2),
               y = static_cast<int>(menu.origin.y + menu.size.height - 2);
    const auto at = (y * 320 + x) * 4;
    check(image.pixels[at] == 0 && image.pixels[at + 2] == 255 && image.pixels[at + 3] == 255,
          "The open menu must paint above the content below the bar");
    const auto hit = take(hit_test(f.hit(), f.center("bar-edit-menu-item-paste"))).target;
    check(hit && hit->index >= f.node("bar-edit-menu").index, "The menu's commands must be the topmost hit");
}

void trigger_focus() {
    Fixture f;
    f.build();
    FocusDispatcher focus;
    (void)take(focus.focus(f.hit(), f.node("editor")));
    check(take(focus.dispatch(f.hit(), {1us, FocusPrevious{}})).focused == f.node("bar-file"),
          "Sequential focus must enter the bar at its first trigger");
    check(take(focus.dispatch(f.hit(), {2us, Navigate{Direction::right}})).focused == f.node("bar-edit"),
          "Right must move to the next trigger");
    check(take(focus.dispatch(f.hit(), {3us, Navigate{Direction::right}})).focused == f.node("bar-file"),
          "Right must wrap and skip a disabled menu");
    check(take(focus.dispatch(f.hit(), {4us, Navigate{Direction::left}})).focused == f.node("bar-edit") &&
              take(focus.dispatch(f.hit(), {5us, KeyDown{Key::home}})).focused == f.node("bar-file") &&
              take(focus.dispatch(f.hit(), {6us, KeyDown{Key::end}})).focused == f.node("bar-edit"),
          "Left, Home and End must move as in a toolbar");
    check(take(focus.dispatch(f.hit(), {7us, FocusNext{}})).focused == f.node("editor"),
          "The bar must be one sequential focus stop");
    const auto activated = take(focus.dispatch(f.hit(), {8us, FocusPrevious{}}));
    check(activated.focused == f.node("bar-file") && activated.actions.empty(),
          "Entering the bar again starts at its first trigger and requests nothing");
    const auto requests = take(focus.dispatch(f.hit(), {9us, Activate{}})).actions;
    check(requests.size() == 1 && requests[0].action == "file.toggle",
          "Activate on a trigger must request its menu's ordinary command");
}

void closed_bar() {
    Fixture f;
    f.build();
    MenuBarDispatcher bar("bar");
    check(take(bar.refresh(f.hit())) == MenuBarDispatchResult{}, "A closed bar requests nothing");
    auto result = take(bar.dispatch(f.hit(), {1us, KeyDown{Key::f10}}, f.node("editor")));
    check(result.consumed && result.focus == f.node("bar-file") && !result.open,
          "F10 must focus the first trigger without opening its menu");
    result = take(bar.dispatch(f.hit(), {2us, KeyDown{Key::f10}}, f.node("bar-file")));
    check(result.consumed && result.focus == f.node("editor"), "F10 in the bar must return to the origin");
    check(!take(bar.dispatch(f.hit(), {3us, KeyDown{Key::f10, {}, true}}, f.node("editor"))).consumed &&
              !take(bar.dispatch(f.hit(), {4us, KeyDown{Key::f10, {.shift = true}}}, f.node("editor"))).consumed,
          "Repeated and modified F10 stay ordinary input");
    result = take(bar.dispatch(f.hit(), {5us, Navigate{Direction::down}}, f.node("bar-edit")));
    check(result.consumed && result.open == "edit" && result.action &&
              *result.action == ActionRequest{"activate", "edit.toggle", f.node("bar-edit")},
          "Down on a trigger must request its menu through the trigger's command");
    result = take(bar.dispatch(f.hit(), {6us, KeyDown{Key::down}}, f.node("bar-file")));
    check(result.open == "file", "The Down key must open like Navigate down");
    check(!take(bar.dispatch(f.hit(), {7us, Navigate{Direction::down}}, f.node("editor"))).consumed,
          "Down outside the bar stays ordinary input");
    result = take(bar.dispatch(f.hit(), {8us, KeyDown{Key::escape}}, f.node("bar-file")));
    check(result.consumed && result.focus == f.node("editor"), "Escape on a trigger must return to the origin");
    check(!take(bar.dispatch(f.hit(), {9us, Navigate{Direction::right}}, f.node("bar-file"))).consumed &&
              !take(bar.dispatch(f.hit(), {10us, PointerDown{{1}, f.center("bar-file")}})).consumed,
          "Left/Right and trigger presses stay on the ordinary path while closed");
    f.build({.file = false});
    result = take(bar.dispatch(f.hit(), {11us, KeyDown{Key::f10}}, f.node("other")));
    check(result.focus == f.node("bar-edit"), "F10 must skip a disabled first menu");
    f.build({.modal = true});
    check(!take(bar.dispatch(f.hit(), {12us, KeyDown{Key::f10}})).consumed,
          "A bar behind a Modal has no trigger for F10");
}

void open_menu() {
    Fixture f;
    f.build();
    MenuBarDispatcher bar("bar");
    (void)take(bar.dispatch(f.hit(), {1us, KeyDown{Key::f10}}, f.node("editor")));
    f.build({.open = "edit"});
    auto result = take(bar.refresh(f.hit()));
    check(result.focus == f.node("bar-edit-menu-item-cut") && !result.dismiss,
          "Opening must focus the first enabled command");
    check(take(bar.refresh(f.hit())) == MenuBarDispatchResult{}, "Refresh must not repeatedly steal focus");
    FocusDispatcher focus;
    (void)take(focus.focus(f.hit(), f.node("bar-edit-menu-item-cut")));
    check(
        take(focus.dispatch(f.hit(), {1us, Navigate{Direction::down}})).focused == f.node("bar-edit-menu-item-paste") &&
            take(focus.dispatch(f.hit(), {2us, Navigate{Direction::down}})).focused == f.node("bar-edit-menu-item-cut"),
        "Up/Down stay with the menu's ordinary wrapping order");
    const auto cut = f.node("bar-edit-menu-item-cut");
    result = take(bar.dispatch(f.hit(), {10us, Navigate{Direction::right}}, cut));
    check(result.consumed && result.open == "file" && result.action->action == "file.toggle",
          "Right in an open menu must move to the next enabled menu, wrapping past a disabled one");
    result = take(bar.dispatch(f.hit(), {11us, KeyDown{Key::left}}, cut));
    check(result.consumed && result.open == "file", "Left must move to the previous enabled menu");
    f.build({.open = "edit", .help = true});
    (void)take(bar.refresh(f.hit()));
    check(take(bar.dispatch(f.hit(), {12us, Navigate{Direction::right}}, f.node("bar-edit-menu-item-cut"))).open ==
              "help",
          "An enabled menu takes part in Left/Right");
    result = take(bar.dispatch(f.hit(), {13us, PointerMove{{1}, f.center("bar-file")}}));
    check(!result.consumed && result.open == "file", "Hovering another trigger must switch menus");
    check(!take(bar.dispatch(f.hit(), {14us, PointerMove{{1}, f.center("bar-edit")}})).open,
          "Hovering the open trigger changes nothing");
    check(take(bar.dispatch(f.hit(), {15us, PointerMove{{1}, f.center("bar-edit-menu-item-paste")}})).focus ==
              f.node("bar-edit-menu-item-paste"),
          "Hovering a command must request its focus");
    check(!take(bar.dispatch(f.hit(), {16us, PointerMove{{1}, f.center("bar-edit-menu-item-undo")}})).focus,
          "Hovering a disabled command requests nothing");
    result = take(bar.dispatch(f.hit(), {17us, PointerDown{{1}, f.center("bar-help")}}));
    check(result.consumed && result.open == "help", "A primary press on another trigger must switch menus");
    check(!take(bar.dispatch(f.hit(), {18us, PointerDown{{1}, f.center("bar-edit-menu-item-paste")}})).consumed,
          "A press on a command stays ordinary input");
    // Switching menus focuses the new menu's first command.
    f.build({.open = "file"});
    check(take(bar.refresh(f.hit())).focus == f.node("bar-file-menu-item-new"),
          "Switching must focus the new menu's first command");
}

void dismissal() {
    Fixture f;
    MenuBarDispatcher bar("bar");
    std::chrono::microseconds now{0};
    const auto event = [&](auto data) { return InputEvent{++now, data}; };
    // Closed with the editor focused, then open on Edit.
    const auto open = [&] {
        f.build();
        (void)take(bar.refresh(f.hit()));
        (void)take(bar.dispatch(f.hit(), event(Cancel{}), f.node("editor")));
        f.build({.open = "edit"});
        (void)take(bar.refresh(f.hit()));
    };
    open();
    auto result = take(bar.dispatch(f.hit(), event(KeyDown{Key::escape}), f.node("bar-edit-menu-item-cut")));
    check(result.dismiss && result.consumed && result.focus == f.node("bar-edit"),
          "Escape must close and focus the trigger");
    f.build();
    check(take(bar.refresh(f.hit())).focus == f.node("bar-edit"), "The closed view after Escape keeps the trigger");
    open();
    result = take(bar.dispatch(f.hit(), event(Cancel{})));
    check(result.dismiss && result.consumed && result.focus == f.node("bar-edit"), "Cancel must close like Escape");
    open();
    result = take(bar.dispatch(f.hit(), event(FocusNext{}), f.node("bar-edit-menu-item-cut")));
    check(result.dismiss && !result.consumed && result.focus == f.node("bar-edit"),
          "Tab must close before the host forwards it from the trigger");
    open();
    result = take(bar.dispatch(f.hit(), event(PointerDown{{1}, f.center("bar-edit")})));
    check(result.dismiss && result.consumed && result.focus == f.node("editor"),
          "A press on the open trigger must close and return to the origin");
    open();
    result = take(bar.dispatch(f.hit(), event(PointerDown{{1}, {310, 190}})));
    check(result.dismiss && result.consumed && result.focus == f.node("editor"),
          "A press outside must close, prevent click-through and return to the origin");
    open();
    result = take(bar.dispatch(f.hit(), event(PointerDown{{1}, f.center("bar-file"), PointerButton::secondary})));
    check(result.dismiss && !result.open, "A secondary press on another trigger closes instead of switching");
    open();
    result = take(bar.dispatch(f.hit(), event(KeyDown{Key::f10}), f.node("bar-edit-menu-item-cut")));
    check(result.dismiss && result.consumed && result.focus == f.node("editor"), "F10 must leave the open bar");
    // An accepted command closes the menu in host state; the closed view returns to the origin.
    open();
    f.build();
    check(take(bar.refresh(f.hit())).focus == f.node("editor"), "Host closure must return to the origin");
    open();
    f.build({.editor = false});
    check(take(bar.refresh(f.hit())).focus == f.node("bar-edit"), "Without its origin, closure focuses the trigger");
    open();
    f.build({.open = "edit", .cut = false});
    check(!take(bar.refresh(f.hit())).dismiss, "Disabling one command keeps its menu open");
    f.build({.open = "edit", .modal = true});
    result = take(bar.refresh(f.hit()));
    check(result.dismiss, "A menu behind a Modal must be dismissed");
    open();
    f.build({.open = "edit", .bar = false});
    check(take(bar.refresh(f.hit())).dismiss, "A bar removed while open must be dismissed");
}

void rejection() {
    Fixture f;
    f.build({.open = "edit"});
    MenuBarDispatcher bar("bar");
    const auto stale = f.node("editor");
    check(take(bar.dispatch(f.hit(), {5us, Navigate{Direction::right}})).open == "file", "Dispatch must advance");
    f.build({.open = "edit"});
    check(has(bar.dispatch(f.hit(), {6us, Cancel{}}, stale).diagnostics, "stale_target", "/focused"),
          "Stale focus handles must be rejected");
    check(has(bar.dispatch(f.hit(), {4us, Cancel{}}).diagnostics, "event_order", "/timestamp"),
          "Out-of-order events must be rejected");
    check(take(bar.dispatch(f.hit(), {5us, Cancel{}})).dismiss, "A rejected call must not advance the event clock");
    check(has(MenuBarDispatcher("bar-file").refresh(f.hit()).diagnostics, "menu_bar_target", "/id") &&
              has(MenuBarDispatcher("").refresh(f.hit()).diagnostics, "invalid_identifier", "/id"),
          "Only a MenuBar can be dispatched");
    check(take(MenuBarDispatcher("missing").refresh(f.hit())) == MenuBarDispatchResult{},
          "An absent bar requests nothing");

    ui::Session session;
    const auto rejects = [&](std::vector<ui::MenuBarMenu> menus, ui::MenuBarProps props, std::string_view code,
                             std::string_view label = "Application") {
        if (!props.node.id) props.node.id = "bar";
        auto parts = ui::MenuBar(std::string(label), std::move(menus), std::move(props));
        std::vector<ui::Element> children{std::move(parts.bar)};
        for (auto& menu : parts.menus) children.push_back(std::move(menu));
        const auto lowered = session.lower(ui::Column(std::move(children)), actions);
        return std::any_of(lowered.diagnostics.begin(), lowered.diagnostics.end(),
                           [&](const Diagnostic& diagnostic) { return diagnostic.code == code; });
    };
    const ui::MenuBarMenu file{"file", "File", "file.toggle", {{"new", "New", "new"}}};
    check(rejects({file}, {.node = {.id = ""}}, "menu_bar_id"), "A MenuBar requires a stable ID");
    check(rejects({file}, {}, "menu_bar_label", ""), "A MenuBar requires a label");
    check(rejects({}, {}, "menu_bar_empty"), "A MenuBar requires a menu");
    check(rejects({file, file}, {}, "menu_bar_keys"), "Menu keys must be unique");
    check(rejects({{"file", "", "file.toggle", {{"new", "New", "new"}}}}, {}, "menu_bar_menu_label"),
          "Menu labels must be nonempty");
    check(rejects({{"file", "File", "", {{"new", "New", "new"}}}}, {}, "menu_bar_action"),
          "Menus require an open/close action");
    check(rejects({{"file", "File", "file.toggle", {}}}, {}, "menu_bar_items"), "Menus require commands");
    check(rejects({file}, {.open = "edit"}, "menu_bar_open"), "The open key must name a menu");
    check(rejects({{"file", "File", "file.toggle", {{"new", "New", "new"}}, true}}, {.open = "file"}, "menu_bar_open"),
          "A disabled menu cannot be open");
    check(rejects({file}, {.trigger = {.id = "t"}}, "menu_bar_trigger_id") &&
              rejects({file}, {.menu = {.id = "m"}}, "menu_bar_menu_id"),
          "Generated IDs cannot be overridden");

    auto malformed = f.document;
    auto& node = malformed.root.children.front();
    node.events["activate"] = "edit";
    check(has(validate(malformed, actions), "collection_action", "/root/children/0/events/activate"),
          "The bar itself takes no action");
    malformed = f.document;
    malformed.root.children.front().children[1].properties.erase("expanded");
    check(has(validate(malformed, actions), "menu_bar_child", "/root/children/0/children/1"),
          "Triggers must carry expansion state");
    malformed = f.document;
    malformed.root.children.front().children[1].events.clear();
    check(has(validate(malformed, actions), "menu_bar_child", "/root/children/0/children/1"),
          "Triggers must carry an action");
    malformed = f.document;
    malformed.root.children.front().children[1].properties["collection_role"] = std::string("toolbar");
    check(has(validate(malformed, actions), "menu_bar_child", "/root/children/0/children/1"),
          "A menu bar holds no nested collections");
}
UiNode* find_node(UiNode& node, std::string_view id) {
    if (node.id == id) return &node;
    for (auto& child : node.children)
        if (auto* found = find_node(child, id)) return found;
    return nullptr;
}

// File > Recent > More: composition, semantics, documents and placement.
void submenu_composition() {
    Fixture f;
    f.build({.open = "file"});
    auto semantics = take(build_semantic_tree(f.semantic()));
    const auto& recent = entry(semantics, "bar-file-menu-item-recent");
    check(recent.role == SemanticRole::menu_item && recent.name == "Recent" && recent.expanded == false &&
              recent.actions.size() == 1 && recent.actions[0].action == "recent.toggle",
          "A submenu item must be a named menu item with its closed state and its open/close action");
    check(!listed(semantics, "bar-file-menu-item-recent-menu") && !listed(semantics, "bar-file-menu-arrow-recent") &&
              !f.box("bar-file-menu-item-recent-menu"),
          "A closed submenu takes no layout or entry, and the arrow only presents its item");
    check(!entry(semantics, "bar-file-menu-item-new").expanded, "Commands have no expansion state");

    f.build({.open = "file", .submenus = {"recent", "more"}});
    semantics = take(build_semantic_tree(f.semantic()));
    check(entry(semantics, "bar-file-menu-item-recent").expanded == true, "An open submenu's item is expanded");
    const auto& menu = entry(semantics, "bar-file-menu-item-recent-menu");
    check(menu.role == SemanticRole::menu && menu.name == "Recent" && semantics.nodes[menu.parent].id == "root",
          "The submenu must be a root-level menu named by its item's label");
    const auto& more = entry(semantics, "bar-file-menu-item-recent-menu-item-more");
    check(more.expanded == true && more.name == "More" &&
              semantics.nodes[more.parent].id == "bar-file-menu-item-recent-menu" &&
              entry(semantics, "bar-file-menu-item-recent-menu-item-more-menu").name == "More" &&
              entry(semantics, "bar-file-menu-item-recent-menu-item-more-menu-item-two").role ==
                  SemanticRole::menu_item,
          "A nested submenu must open from its item in the submenu before it");
    check(take(load_document(take(save_document(f.document, actions)), actions)) == f.document,
          "Submenu items' expansion state must survive UI JSON v1");
    const auto snapshot = take(capture_semantics(f.semantic(), 3));
    check(take(load_semantics(take(save_semantics(snapshot)))) == snapshot,
          "Submenus must round trip in Semantic JSON v1");

    const auto item = f.box("bar-file-menu-item-recent")->border_box;
    const auto submenu = f.box("bar-file-menu-item-recent-menu")->border_box;
    check(submenu.origin.x == item.origin.x + item.size.width && submenu.origin.y == item.origin.y,
          "A submenu must open beside its item, on the right, level with its top");
    const auto nested = f.box("bar-file-menu-item-recent-menu-item-more-menu")->border_box;
    const auto nested_item = f.box("bar-file-menu-item-recent-menu-item-more")->border_box;
    check(nested.origin.x == nested_item.origin.x + nested_item.size.width && nested.origin.y == nested_item.origin.y,
          "A nested submenu must open beside its own item");
    const auto arrow = f.box("bar-file-menu-arrow-recent")->border_box;
    const auto label = f.box("bar-file-menu-label-recent")->border_box;
    check(arrow.origin.x >= label.origin.x + label.size.width &&
              arrow.origin.x + arrow.size.width == item.origin.x + item.size.width - 4,
          "The arrow must end the submenu item's row after its growing label");
    const auto two = f.center("bar-file-menu-item-recent-menu-item-more-menu-item-two");
    const auto hit = take(hit_test(f.hit(), two)).target;
    check(hit && hit->index >= f.node("bar-file-menu-item-recent-menu-item-more-menu").index,
          "The innermost submenu must be the topmost hit");

    // With more room on neither side, a submenu shifts inside the window over its menu.
    f.viewport = {100, 200};
    f.build({.open = "file", .submenus = {"recent"}});
    const auto shifted = f.box("bar-file-menu-item-recent-menu")->border_box;
    check(shifted.origin.x == 100 - shifted.size.width &&
              shifted.origin.y == f.box("bar-file-menu-item-recent")->border_box.origin.y,
          "A submenu without room on its right must shift inside the window");
}

void submenu_keyboard() {
    Fixture f;
    MenuBarDispatcher bar("bar");
    std::chrono::microseconds now{0};
    const auto event = [&](auto data) { return InputEvent{++now, data}; };
    f.build();
    (void)take(bar.refresh(f.hit()));
    (void)take(bar.dispatch(f.hit(), event(Cancel{}), f.node("editor")));
    f.build({.open = "file"});
    (void)take(bar.refresh(f.hit()));
    const auto recent = [&] { return f.node("bar-file-menu-item-recent"); };
    auto result = take(bar.dispatch(f.hit(), event(Navigate{Direction::right}), recent()));
    check(result.consumed && !result.open && !result.dismiss && result.action &&
              *result.action == ActionRequest{"activate", "recent.toggle", recent()},
          "Right on a submenu item must request its submenu through the item's action");
    f.build({.open = "file", .submenus = {"recent"}});
    result = take(bar.refresh(f.hit()));
    check(result.focus == f.node("bar-file-menu-item-recent-menu-item-one") && !result.dismiss,
          "Opening a submenu from the keyboard must focus its first command");
    check(take(bar.refresh(f.hit())) == MenuBarDispatchResult{}, "Refresh must not repeatedly move focus");
    FocusDispatcher focus;
    (void)take(focus.focus(f.hit(), f.node("bar-file-menu-item-recent-menu-item-one")));
    check(take(focus.dispatch(f.hit(), event(Navigate{Direction::down}))).focused ==
              f.node("bar-file-menu-item-recent-menu-item-more"),
          "Up/Down must move within the submenu");
    result = take(
        bar.dispatch(f.hit(), event(Navigate{Direction::right}), f.node("bar-file-menu-item-recent-menu-item-one")));
    check(result.consumed && result.open == "edit", "Right on a command in a submenu must move to the next menu");
    const auto more = [&] { return f.node("bar-file-menu-item-recent-menu-item-more"); };
    result = take(bar.dispatch(f.hit(), event(KeyDown{Key::right}), more()));
    check(result.consumed && result.action && result.action->action == "more.toggle",
          "The Right key must open a nested submenu");
    f.build({.open = "file", .submenus = {"recent", "more"}});
    check(take(bar.refresh(f.hit())).focus == f.node("bar-file-menu-item-recent-menu-item-more-menu-item-two"),
          "Opening a nested submenu must focus its first command");
    result = take(bar.dispatch(f.hit(), event(Navigate{Direction::left}),
                               f.node("bar-file-menu-item-recent-menu-item-more-menu-item-two")));
    check(result.consumed && !result.open && !result.dismiss && result.action->action == "more.toggle",
          "Left in a submenu must close it through its item's action");
    f.build({.open = "file", .submenus = {"recent"}});
    check(take(bar.refresh(f.hit())).focus == more(), "Closing a submenu from the keyboard must focus its item");
    result = take(bar.dispatch(f.hit(), event(KeyDown{Key::escape}), more()));
    check(result.consumed && !result.dismiss && result.action->action == "recent.toggle",
          "Escape must close the innermost submenu first");
    f.build({.open = "file"});
    check(take(bar.refresh(f.hit())).focus == recent(), "Escape from a submenu must return to its item");
    result = take(bar.dispatch(f.hit(), event(Navigate{Direction::left}), recent()));
    check(result.consumed && result.open == "edit", "Left in the bar menu must still move to the previous menu");
    result = take(bar.dispatch(f.hit(), event(Activate{}), recent()));
    check(result.consumed && result.action->action == "recent.toggle",
          "Activating a closed submenu item must open its submenu");
    f.build({.open = "file", .submenus = {"recent"}});
    (void)take(bar.refresh(f.hit()));
    result = take(bar.dispatch(f.hit(), event(Activate{}), recent()));
    check(result.consumed && !result.action && result.focus == f.node("bar-file-menu-item-recent-menu-item-one"),
          "Activating an open submenu's item must enter it");
    result = take(bar.dispatch(f.hit(), event(KeyDown{Key::right}), recent()));
    check(result.consumed && !result.action && result.focus == f.node("bar-file-menu-item-recent-menu-item-one"),
          "Right on an open submenu's item must enter it");
    result = take(bar.dispatch(f.hit(), event(KeyDown{Key::up}), recent()));
    check(!result.consumed && result.action->action == "recent.toggle",
          "Moving away from an open submenu's item must close it before the movement is routed");
    f.build({.open = "file"});
    check(!take(bar.refresh(f.hit())).focus, "A submenu closed by movement leaves focus to the movement");
    result = take(bar.dispatch(f.hit(), event(Activate{}), f.node("bar-file-menu-item-new")));
    check(!result.consumed && !result.action, "Commands keep the ordinary activation path");
    // An accepted command in a submenu closes every menu and returns to the origin.
    f.build({.open = "file", .submenus = {"recent"}});
    (void)take(bar.refresh(f.hit()));
    f.build();
    check(take(bar.refresh(f.hit())).focus == f.node("editor"), "Closing from a submenu must return to the origin");
    f.build({.open = "file", .submenus = {"recent"}});
    (void)take(bar.refresh(f.hit()));
    result = take(bar.dispatch(f.hit(), event(FocusNext{}), f.node("bar-file-menu-item-recent-menu-item-one")));
    check(result.dismiss && !result.consumed && result.focus == f.node("bar-file"),
          "Tab from a submenu must close every menu before it is forwarded");
}

void submenu_pointer() {
    Fixture f;
    MenuBarDispatcher bar("bar");
    std::chrono::microseconds now{0};
    const auto event = [&](auto data) { return InputEvent{++now, data}; };
    const auto hover = [&](std::string_view id) {
        return take(bar.dispatch(f.hit(), event(PointerMove{{1}, f.center(id)})));
    };
    f.build();
    (void)take(bar.refresh(f.hit()));
    (void)take(bar.dispatch(f.hit(), event(Cancel{}), f.node("editor")));
    f.build({.open = "file"});
    (void)take(bar.refresh(f.hit()));
    const auto recent = [&] { return f.node("bar-file-menu-item-recent"); };
    auto result = hover("bar-file-menu-item-recent");
    check(!result.consumed && result.focus == recent() && result.action->action == "recent.toggle",
          "Hovering a submenu item must focus it and show its submenu");
    f.build({.open = "file", .submenus = {"recent"}});
    check(take(bar.refresh(f.hit())) == MenuBarDispatchResult{}, "A submenu shown by hovering keeps the item's focus");
    result = hover("bar-file-menu-item-recent");
    check(result.focus == recent() && !result.action, "Hovering the open submenu's item changes nothing");
    result = hover("bar-file-menu-item-recent-menu-item-one");
    check(result.focus == f.node("bar-file-menu-item-recent-menu-item-one") && !result.action,
          "Hovering a submenu command must focus it");
    result = hover("bar-file-menu-item-recent-menu-item-more");
    check(result.action->action == "more.toggle", "Hovering a nested submenu item must show its submenu");
    f.build({.open = "file", .submenus = {"recent", "more"}});
    check(!take(bar.refresh(f.hit())).focus, "Nested submenus shown by hovering keep focus");
    result = hover("bar-file-menu-item-recent");
    check(result.focus == recent() && result.action->action == "more.toggle",
          "Hovering back over a submenu item must close the submenus below its own");
    result = hover("bar-file-menu-item-new");
    check(result.focus == f.node("bar-file-menu-item-new") && result.action->action == "recent.toggle",
          "Hovering another command must close the submenu open at its level");
    f.build({.open = "file", .submenus = {"recent"}});
    check(!take(bar.refresh(f.hit())).focus, "A submenu closed by hovering keeps the hovered item's focus");
    f.build({.open = "file", .submenus = {"recent"}, .open_file = false});
    (void)take(bar.refresh(f.hit()));
    result = hover("bar-file-menu-item-open");
    check(!result.focus && result.action->action == "recent.toggle",
          "Hovering a disabled command must close the submenu at its level without focusing it");
    f.build({.open = "file", .submenus = {"recent"}});
    (void)take(bar.refresh(f.hit()));
    result = take(bar.dispatch(f.hit(), event(PointerDown{{1}, f.center("bar-file-menu-item-recent")})));
    check(result.consumed && !result.action && !result.dismiss, "A press on an open submenu's item keeps it open");
    result = take(bar.dispatch(f.hit(), event(PointerDown{{1}, f.center("bar-file-menu-item-recent-menu-item-one")})));
    check(!result.consumed && !result.dismiss, "A press on a submenu command stays ordinary input");
    result = take(bar.dispatch(f.hit(), event(PointerDown{{1}, f.center("bar-edit")})));
    check(result.consumed && result.open == "edit", "A press on another trigger must switch menus");
    result = take(bar.dispatch(f.hit(), event(PointerDown{{1}, {310, 190}})));
    check(result.dismiss && result.consumed && result.focus == f.node("editor"),
          "A press outside every open menu must close them all");
    f.build({.open = "file"});
    (void)take(bar.refresh(f.hit()));
    result = take(bar.dispatch(f.hit(), event(PointerDown{{1}, f.center("bar-file-menu-item-recent")})));
    check(result.consumed && result.action->action == "recent.toggle", "A press on a submenu item must open it");
    f.build({.open = "file", .modal = true, .submenus = {"recent"}});
    check(take(bar.refresh(f.hit())).dismiss, "Submenus behind a Modal must be dismissed");
    // A host edit that disables an open submenu's item leaves it unusable: refresh dismisses the menus.
    f.build({.open = "file", .submenus = {"recent"}});
    (void)take(bar.refresh(f.hit()));
    find_node(f.document.root, "bar-file-menu-item-recent")->properties["disabled"] = true;
    f.reload();
    check(take(bar.refresh(f.hit())).dismiss, "An open submenu whose item became disabled must be dismissed");
}

// Shortcuts end their rows without joining the names, and separators divide commands without taking input.
void shortcuts_and_separators() {
    Fixture f;
    f.build({.open = "file", .open_file = false, .grouped = true});
    const auto semantics = take(build_semantic_tree(f.semantic()));
    const auto& created = entry(semantics, "bar-file-menu-item-new");
    check(created.role == SemanticRole::menu_item && created.name == "New", "A shortcut must not join its item's name");
    const auto row = f.box("bar-file-menu-item-new")->border_box, label = f.box("bar-file-menu-label-new")->border_box;
    const auto shortcut = f.box("bar-file-menu-shortcut-new")->border_box;
    const auto other = f.box("bar-file-menu-shortcut-open")->border_box;
    const auto right = [](const Rect& box) { return box.origin.x + box.size.width; };
    check(shortcut.origin.x >= right(label) + 20 && right(shortcut) == right(row) - 4 &&
              right(other) == right(shortcut),
          "Shortcuts must line up at the end of their rows, apart from the labels");
    check(!f.tree->find("bar-file-menu-shortcut-recent") && f.box("bar-file-menu-arrow-recent"),
          "A submenu item must end in its arrow alone");
    const auto color = [&](std::string_view id) { return f.styles[f.node(id).index].color; };
    check(color("bar-file-menu-shortcut-open") == color("bar-file-menu-label-open") &&
              color("bar-file-menu-shortcut-new") != color("bar-file-menu-label-new"),
          "A shortcut must be muted, and disabled with its row");

    const auto* menu = find_node(f.document.root, "bar-file-menu");
    std::vector<std::size_t> lines;
    for (std::size_t i = 0; i < menu->children.size(); ++i)
        if (menu->children[i].properties.contains("separator")) lines.push_back(i);
    // The title and New come before the only separator with a command on each side.
    check(lines == std::vector<std::size_t>{2} && menu->children.size() == 5,
          "One separator must show between two commands, and none at an end of the menu");
    const auto next = f.box("bar-file-menu-item-open")->border_box;
    const auto gap = next.origin.y - (row.origin.y + row.size.height);
    check(gap == 9, "A separator must be a line of 1 unit with 4 units on each side");
    const auto line = std::ranges::find(semantics.nodes, SemanticRole::separator, &SemanticNode::role);
    check(line != semantics.nodes.end() && line->actions.empty() && semantics.nodes[line->parent].id == "bar-file-menu",
          "A separator must be a static separator of its menu");

    FocusDispatcher focus;
    (void)take(focus.focus(f.hit(), f.node("bar-file-menu-item-new")));
    check(take(focus.dispatch(f.hit(), {1us, Navigate{Direction::down}})).focused ==
              f.node("bar-file-menu-item-recent"),
          "Down must skip the separator and the disabled item");
    MenuBarDispatcher bar("bar");
    (void)take(bar.refresh(f.hit()));
    const Point on_line{row.origin.x + row.size.width / 2, row.origin.y + row.size.height + gap / 2};
    const auto hovered =
        take(bar.dispatch(f.hit(), {1us, PointerMove{{1}, on_line}}, f.node("bar-file-menu-item-new")));
    const auto pressed =
        take(bar.dispatch(f.hit(), {2us, PointerDown{{1}, on_line}}, f.node("bar-file-menu-item-new")));
    check(!hovered.focus && !pressed.dismiss && !pressed.action, "The pointer must find nothing on a separator");

    check(take(load_document(take(save_document(f.document, actions)), actions)) == f.document,
          "Shortcuts and separators must survive UI JSON v1");
    auto malformed = f.document;
    find_node(malformed.root, "bar-file-menu")->children[2].properties["focusable"] = true;
    check(std::ranges::any_of(validate(malformed, actions),
                              [](const Diagnostic& error) { return error.code == "menu_child"; }),
          "A menu's separator must not take focus");
}

// Check and radio items report their own roles and state, and every row of their menu keeps room for the mark.
void checkable_items() {
    Fixture f;
    f.build({.open = "file", .submenus = {"recent"}, .checkable = true});
    const auto semantics = take(build_semantic_tree(f.semantic()));
    const auto item = [&](const std::string& key) -> const SemanticNode& {
        return entry(semantics, "bar-file-menu-item-" + key);
    };
    check(item("new").role == SemanticRole::menu_item && !item("new").selected &&
              item("recent").role == SemanticRole::menu_item && !item("recent").selected && item("recent").expanded,
          "An item without a checked state must report none");
    check(item("grid").role == SemanticRole::menu_item_checkbox && item("grid").selected == true &&
              item("axes").selected == true && item("grid").name == "Grid" && item("grid").actions.size() == 1,
          "Check items must report their state, each by itself");
    check(item("dense").role == SemanticRole::menu_item_radio && item("dense").selected == false &&
              item("wide").role == SemanticRole::menu_item_radio && item("wide").selected == true,
          "Radio items must be distinguishable from check items");
    check(entry(semantics, "bar-file-menu-item-recent-menu-item-one").role == SemanticRole::menu_item,
          "A submenu must be apart from its menu's checked items");

    const auto left = [&](const std::string& key) { return f.box("bar-file-menu-label-" + key)->border_box.origin.x; };
    const auto start = f.box("bar-file-menu-item-grid")->border_box.origin.x + 4 + 16 + 4;
    check(left("grid") == start && left("axes") == start && left("dense") == start && left("wide") == start &&
              left("recent") == start && left("new") == start + 20,
          "Every row must keep room for the mark, before an icon");
    check(f.box("bar-file-menu-item-recent-menu-label-one")->border_box.origin.x ==
              f.box("bar-file-menu-item-recent-menu-item-one")->border_box.origin.x + 4,
          "A menu without checkable items must keep no room");
    const auto mark = [&](const std::string& key) {
        const auto& row = *find_node(f.document.root, "bar-file-menu-item-" + key);
        const auto image = row.children.front().properties.find("vector_image");
        return image == row.children.front().properties.end() ? std::string() : std::get<std::string>(image->second);
    };
    check(mark("dense").empty() && mark("recent").empty() && !mark("grid").empty() && mark("grid") == mark("axes") &&
              !mark("wide").empty() && mark("wide") != mark("grid"),
          "Only checked items must show a mark, and the chosen radio item another one");

    FocusDispatcher focus;
    (void)take(focus.focus(f.hit(), f.node("bar-file-menu-item-recent")));
    check(take(focus.dispatch(f.hit(), {1us, Navigate{Direction::up}})).focused == f.node("bar-file-menu-item-wide") &&
              take(focus.dispatch(f.hit(), {2us, Navigate{Direction::up}})).focused ==
                  f.node("bar-file-menu-item-dense"),
          "Up must move through radio items");
    (void)take(focus.focus(f.hit(), f.node("bar-file-menu-item-new")));
    check(
        take(focus.dispatch(f.hit(), {3us, Navigate{Direction::up}})).focused == f.node("bar-file-menu-item-recent") &&
            take(focus.dispatch(f.hit(), {4us, Navigate{Direction::down}})).focused == f.node("bar-file-menu-item-new"),
        "The arrows must wrap in a menu with checkable items");
    MenuBarDispatcher bar("bar");
    f.build({.open = "file", .checkable = true});
    (void)take(bar.refresh(f.hit()));
    const auto row = f.box("bar-file-menu-item-axes")->border_box;
    const auto hovered = take(bar.dispatch(f.hit(), {1us, PointerMove{{1}, {row.origin.x + 30, row.origin.y + 8}}},
                                           f.node("bar-file-menu-item-new")));
    check(hovered.focus == f.node("bar-file-menu-item-axes"), "Hovering a check item must request its focus");

    check(take(load_document(take(save_document(f.document, actions)), actions)) == f.document,
          "Checkable items must survive UI JSON v1");
    const auto snapshot = take(capture_semantics(f.semantic(), 1));
    check(take(load_semantics(take(save_semantics(snapshot)))) == snapshot,
          "Checkable items must survive Semantic JSON v1");
    const auto refused = [&](const std::string& key, std::string_view role, bool selected, std::string_view code) {
        auto malformed = f.document;
        auto& node = *find_node(malformed.root, "bar-file-menu-item-" + key);
        node.properties["collection_role"] = std::string(role);
        if (!selected) node.properties.erase("selected");
        return std::ranges::any_of(validate(malformed, actions),
                                   [&](const Diagnostic& error) { return error.code == code; });
    };
    check(refused("grid", "menu_item", true, "collection_state") &&
              refused("grid", "menu_item_checkbox", false, "menu_item_checked"),
          "Checkable items alone must carry a checked state");
}

void submenu_rejection() {
    ui::Session session;
    const auto rejects = [&](std::vector<ui::MenuBarMenu> menus, ui::MenuBarProps props, std::string_view code) {
        props.node.id = "bar";
        auto parts = ui::MenuBar("Application", std::move(menus), std::move(props));
        std::vector<ui::Element> children{std::move(parts.bar)};
        for (auto& menu : parts.menus) children.push_back(std::move(menu));
        const auto lowered = session.lower(ui::Column(std::move(children)), actions);
        return std::any_of(lowered.diagnostics.begin(), lowered.diagnostics.end(),
                           [&](const Diagnostic& diagnostic) { return diagnostic.code == code; });
    };
    const ui::MenuBarMenu file{
        "file",
        "File",
        "file.toggle",
        {{"new", "New", "new"}, {"recent", "Recent", "recent.toggle", false, {{"one", "One", "one"}}}}};
    check(!rejects({file}, {.open = "file", .submenus = {"recent"}}, "menu_bar_submenu"), "A valid path is accepted");
    check(rejects({file}, {.submenus = {"recent"}}, "menu_bar_submenu"), "Submenus need an open menu");
    check(rejects({file}, {.open = "file", .submenus = {"new"}}, "menu_bar_submenu"),
          "The path must name submenu items");
    check(rejects({file}, {.open = "file", .submenus = {"missing"}}, "menu_bar_submenu"),
          "The path must name items of the open menu");
    check(rejects({file}, {.open = "file", .submenus = {"recent", "one"}}, "menu_bar_submenu"),
          "The path cannot continue past a command");
    auto disabled = file;
    disabled.items[1].disabled = true;
    check(rejects({disabled}, {.open = "file", .submenus = {"recent"}}, "menu_bar_submenu"),
          "A disabled submenu item cannot be open");
    auto checked = file;
    checked.items[1].checked = true;
    check(rejects({checked}, {}, "menu_item_checked"), "A submenu item cannot be checked");
    checked = file;
    checked.items[0].radio = true;
    check(rejects({checked}, {}, "menu_item_checked"), "A radio item must say whether it is chosen");
    check(rejects({{"file", "File", "file.toggle", {{.separator = true}}}}, {}, "menu_bar_items"),
          "A menu needs a command beside its separators");
    auto duplicate = file;
    duplicate.items[1].items.push_back({"one", "Again", "one"});
    check(rejects({duplicate}, {}, "collection_keys"), "Submenu keys must be unique within their submenu");
    ui::MenuBarItem deep{"deep", "Deep", "more.toggle", false, {{"one", "One", "one"}}};
    for (int level = 0; level < 8; ++level) deep = ui::MenuBarItem{"deep", "Deep", "more.toggle", false, {deep}};
    check(rejects({{"file", "File", "file.toggle", {deep}}}, {}, "menu_bar_depth"), "Submenus are limited to 8 levels");

    Fixture f;
    f.build({.open = "file", .submenus = {"recent"}});
    check(validate(f.document, actions).empty(), "A submenu item's expansion state is valid UI JSON");
    auto malformed = f.document;
    find_node(malformed.root, "bar-file-menu-item-recent")->events["expand"] = "recent.toggle";
    check(has(validate(malformed, actions), "collection_event", "/root/children/4/children/3/events/expand"),
          "Submenu items take no expand binding");
}
} // namespace

int main() {
    try {
        projection_and_codecs();
        placement_and_paint();
        trigger_focus();
        closed_bar();
        open_menu();
        dismissal();
        rejection();
        submenu_composition();
        submenu_keyboard();
        submenu_pointer();
        shortcuts_and_separators();
        checkable_items();
        submenu_rejection();
        std::cout << "MenuBar composition, placement, trigger focus, menu switching, dismissal, semantics, submenu, "
                     "shortcut, separator, checkable item and rejection checks passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
