#include <tessera/ui/authoring.hpp>
#include <tessera/input/popup.hpp>
#include <tessera/inspection/invariants.hpp>
#include <tessera/replay/replay_serialization.hpp>
#include <tessera/render/cpu_renderer.hpp>
#include <tessera/render/paint.hpp>
#include "../check.hpp"
#include <algorithm>
#include <iostream>

using namespace tessera;
using tessera::test::check;
using tessera::test::has;
using namespace std::chrono_literals;
namespace ui = tessera::authoring;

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
const ValidationContext actions{
    {"file.toggle", "edit.toggle", "help.toggle", "new", "open", "undo", "cut", "paste", "about", "edit"}};
struct Options {
    std::optional<std::string> open;
    bool editor = true; // The control focused before the bar.
    bool help = false;  // Enables the Help menu.
    bool cut = true;    // Enables Cut.
    bool modal = false; // Shows a Modal over the window.
    bool bar = true;    // Composes the bar.
    bool file = true;   // Enables the File menu.
};
std::vector<ui::MenuBarMenu> menus(const Options& options) {
    return {{"file", "File", "file.toggle", {{"new", "New", "new"}, {"open", "Open", "open"}}, !options.file},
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
                                  .open = options.open});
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
        tree = take(UiTree::create(document, actions));
        const StyleSheet sheet;
        styles = take(resolve_styles({tree.get(), &sheet, {}, authored.styles}));
        layout = take(compute_layout({tree.get(), styles, viewport, &text, {}}));
    }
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
    check(f.styles[f.node("bar-edit").index].background == Color{.88f, .93f, 1, 1} &&
              f.styles[f.node("bar-file").index].background.a == 0,
          "Only the open menu's trigger takes the open style");
    for (auto& style : f.styles) style.color.a = 0;
    const auto paint = take(build_paint_list({f.tree.get(), f.styles, &f.layout, &f.text}));
    CpuFrameCapture frames;
    const auto image = take(frames.capture({0, {320, 200}, 1, {320, 200}, &paint}));
    const auto x = static_cast<int>(menu.origin.x + 2), y = static_cast<int>(menu.origin.y + menu.size.height - 2);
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
        std::cout << "MenuBar composition, placement, trigger focus, menu switching, dismissal, semantics and "
                     "rejection checks passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
