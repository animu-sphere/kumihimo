#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/ui/serialization.hpp>
#include "../check.hpp"
#include <cmath>
#include <iostream>
#include <limits>

using namespace kumihimo;
using namespace kumihimo::authoring;
using kumihimo::test::check;
using kumihimo::test::has;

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

// A scene that leaves the pointer to the host, a button over it and a panel at the right, which holds a button, a field
// and a tall body.
struct Screen {
    PlaceholderTextShaper text;
    Runtime app{{.viewport = {400, 300}, .text = &text}};
    Signal<bool> open = app.state("open", true);
    Signal<bool> closable = app.state("closable", true);
    Signal<bool> menu = app.state("menu", false);
    Signal<bool> nested = app.state("nested", false);
    Signal<bool> modal = app.state("modal", false);
    Signal<TextEditState> name = app.state("name", take(app.text_edit_state("Ada")));
    int rebuilt = 0;
    std::int64_t time = 0;

    Screen() {
        const auto closes = [&](const char* id, Signal<bool> state) {
            take(app.command(Command(id, id).run([state](Change& change) { change.set(state, false); })));
        };
        closes("panel.close", open);
        closes("menu.close", menu);
        closes("nested.close", nested);
        closes("modal.close", modal);
        take(app.command(Command("app.act", "Act")));
        take(app.mount([this] {
            ++rebuilt;
            std::vector<Element> body{
                Button("Reload", "app.act").id("reload"),
                kumihimo::authoring::TextInput("Name", name, "app.act", {.node = {.id = "name"}}),
                Spacer({.id = "tall", .style = {.height = Dimension::points(300), .shrink = 0.f}})};
            if (nested.read())
                body.push_back(FloatingPanel("Inner", {Button("Deep", "app.act").id("deep")},
                                             {.node = {.id = "inner"}, .open = true, .close = "nested.close"}));
            if (modal.read())
                body.push_back(Dialog("Sure?", {Button("Yes", "app.act").id("yes")},
                                      {.node = {.id = "sure"}, .open = true, .close = "modal.close"}));
            std::vector<Element> root;
            root.push_back(Button("Scene", "app.act").id("scene"));
            root.push_back(
                Popup("scene", {Button("Item", "app.act").id("item")},
                      {.node = {.id = "popup", .style = {.width = Dimension::points(380)}}, .open = menu.read()}));
            root.push_back(FloatingPanel("Pass log", std::move(body),
                                         {.node = {.id = "panel",
                                                   .style = {.width = Dimension::points(160),
                                                             .height = Dimension::points(200),
                                                             .top = std::optional<float>{20.f},
                                                             .right = std::optional<float>{10.f}}},
                                          .open = open.read(),
                                          .close = closable.read() ? "panel.close" : ""}));
            root.push_back(Button("After", "app.act").id("after"));
            return Column(std::move(root),
                          {.id = "root",
                           .style = {.width = Dimension::percent(100), .height = Dimension::percent(100)},
                           .pointer_through = true});
        }));
    }
    const InspectionElement& element(std::string_view id) {
        const auto& snapshot = app.inspection();
        return snapshot.elements[take(resolve_target(snapshot, AuthorIdTarget{std::string(id)})).index];
    }
    Rect box(std::string_view id) { return element(id).geometry->border_box; }
    Point center(std::string_view id) {
        const auto rect = box(id);
        return {rect.origin.x + rect.size.width / 2, rect.origin.y + rect.size.height / 2};
    }
    RuntimeUpdate send(auto event) {
        return take(app.dispatch({std::chrono::microseconds(++time), event}, CommandSource::pointer));
    }
    void press(Point at) {
        send(PointerDown{{1}, at});
        send(PointerUp{{1}, at});
    }
    bool at(Point corner) { return box("panel").origin == corner; }
    bool set(Signal<bool> state, bool value) {
        return bool(app.update([&](Change& change) { change.set(state, value); }));
    }
};

// The panel is a named dialog that is not modal: input beside it is the host's and what is under it is covered.
void beside() {
    Screen screen;
    auto& app = screen.app;
    check(!app.focused() && screen.at({230, 20}), "A panel must open where its offsets say and leave focus alone");
    const auto panel = take(app.semantic("panel"));
    check(panel.role == SemanticRole::dialog && panel.name == "Pass log" &&
              take(app.semantic("panel-close")).name == "Close",
          "A panel must be a dialog named by its title, with a named close button");
    const Point world{100, 200};
    check(!screen.send(Scroll{world, {0, 20}}).claimed && !screen.send(PointerDown{{1}, world}).claimed &&
              !screen.send(PointerMove{{1}, screen.center("reload")}).claimed &&
              !screen.send(PointerUp{{1}, screen.center("reload")}).claimed && !screen.send(KeyDown{Key::w}).claimed &&
              !screen.send(Cancel{}).claimed && screen.open.read(),
          "The wheel, a drag, keys and Cancel beside a panel must stay the host's");
    check(screen.send(Scroll{screen.center("panel-body"), {0, 20}}).claimed &&
              app.scroll("panel-body")->geometry.offset.y == 20,
          "The wheel over a panel must scroll its body");
    std::string order;
    for (int i = 0; i < 6; ++i) {
        screen.send(FocusNext{});
        order += app.focused().value_or("-") + " ";
    }
    check(order == "scene panel-close reload name after scene ", "Tab must reach a panel's controls in document order");
}

void drags() {
    Screen screen;
    auto& app = screen.app;
    take(app.update([](Change& change) { change.focus("scene"); }));
    const auto from = screen.center("panel-title");
    const auto down = screen.send(PointerDown{{1}, from});
    check(down.claimed && app.captured() == "panel" && app.focused() == "scene" && !app.panel_position("panel"),
          "A press on the title must take the pointer and move neither focus nor the panel");
    const auto moved = screen.send(PointerMove{{1}, {from.x - 50, from.y + 30}});
    check(moved.replaced && moved.claimed && screen.at({180, 50}) && app.panel_position("panel") == Point{180, 50},
          "The panel must follow the pointer");
    screen.send(PointerMove{{2}, {0, 0}});
    check(screen.at({180, 50}), "Another pointer must not move it");
    screen.send(PointerMove{{1}, {-500, 900}});
    check(screen.at({0, 100}), "The panel must stay inside the window");
    const auto up = screen.send(PointerUp{{1}, {from.x - 100, from.y + 60}});
    check(up.claimed && screen.at({130, 80}) && !app.captured() && !screen.send(PointerMove{{1}, {390, 290}}).claimed &&
              screen.at({130, 80}),
          "The release must leave the panel there");

    // A window made smaller moves the panel inside without forgetting where it was.
    take(app.resize({200, 220}));
    check(screen.at({40, 20}) && app.panel_position("panel") == Point{130, 80},
          "A panel must stay in a smaller window");
    take(app.resize({100, 120}));
    check(screen.box("panel").origin == Point{} && screen.box("panel").size.width <= 160,
          "A panel larger than the window must start at its corner");
    take(app.resize({400, 300}));
    check(screen.at({130, 80}), "A panel must return with the window");

    // Closing keeps the place, and the host can set and clear it, also while the panel is closed.
    check(screen.set(screen.open, false) && screen.set(screen.open, true) && screen.at({130, 80}),
          "A reopened panel must be where it was");
    screen.set(screen.open, false);
    take(app.update([](Change& change) { change.place_panel("panel", Point{60, 70}); }));
    screen.set(screen.open, true);
    check(screen.at({60, 70}), "The host must be able to place a closed panel");
    take(app.update([](Change& change) { change.place_panel("panel", std::nullopt); }));
    check(screen.at({230, 20}) && !app.panel_position("panel"), "Without a place the offsets must decide");
    check(has(app.update([](Change& change) {
                     change.place_panel("panel", Point{std::numeric_limits<float>::quiet_NaN(), 0});
                 })
                  .diagnostics,
              "runtime_panel_position", ""),
          "A place must be finite");

    // What ends a drag: Escape, which does not close the panel, a cancelled pointer and the panel closing.
    const auto grab = [&] { screen.send(PointerDown{{1}, screen.center("panel-title")}); };
    grab();
    check(screen.send(KeyDown{Key::escape}).consumed && !app.captured() && screen.open.read(),
          "Escape must end a drag");
    grab();
    check(screen.send(PointerCancel{{1}}).claimed && !app.captured(), "A cancelled pointer must end a drag");
    grab();
    screen.set(screen.open, false);
    check(!app.captured(), "A panel that closes must end its drag");
    screen.set(screen.open, true);
    screen.send(PointerDown{{1}, screen.center("panel-body")});
    check(!app.captured(), "Only the header must move a panel");
    screen.send(PointerUp{{1}, screen.center("panel-body")});

    // A command update between moves keeps the drag.
    grab();
    const auto start = screen.center("panel-title");
    screen.set(screen.menu, true);
    screen.send(PointerMove{{1}, {start.x - 10, start.y}});
    check(screen.at({220, 20}), "A drag must go on over a replacement");
    screen.send(PointerUp{{1}, {start.x - 10, start.y}});
}

void closing() {
    Screen screen;
    auto& app = screen.app;
    const auto focus = [&](std::string id) { take(app.update([&](Change& change) { change.focus(id); })); };
    focus("scene");
    focus("reload");
    check(screen.send(KeyDown{Key::escape}).executions.size() == 1 && !screen.open.read() && app.focused() == "scene",
          "Escape inside must close the panel and return focus");
    screen.set(screen.open, true);
    screen.press(screen.center("panel-close"));
    check(!screen.open.read() && app.focused() == "scene", "The close button must return focus to where it was");
    screen.set(screen.open, true);
    focus("after");
    focus("name");
    focus("reload");
    screen.set(screen.open, false);
    check(app.focused() == "after", "Moving within the panel must keep what had focus before it");
    // A host whose own surface had focus gets it back.
    Screen world;
    world.press(world.center("panel-close"));
    check(!world.open.read() && !world.app.focused(), "Without focus before the panel there must be none after it");

    screen.set(screen.open, true);
    screen.set(screen.closable, false);
    check(!screen.app.inspection().elements.empty() && !screen.app.semantic("panel-close"),
          "A panel without a close command must have no close button");
    focus("reload");
    check(screen.send(KeyDown{Key::escape}).executions.empty() && screen.open.read(),
          "A panel without a close command must leave Escape alone");
}

// Popups and Modals are above the panels, and Escape closes the innermost of them that holds focus.
void stacking() {
    Screen screen;
    auto& app = screen.app;
    screen.set(screen.menu, true);
    const auto over = screen.box("popup");
    const auto panel = screen.box("panel");
    const Point both{std::max(over.origin.x, panel.origin.x) + 6, std::max(over.origin.y, panel.origin.y) + 3};
    const auto target = [&](Point at) {
        const auto& snapshot = app.inspection();
        return snapshot.elements[take(resolve_target(snapshot, PointTarget{at})).index].id.value_or("");
    };
    check(target(both).starts_with("popup") || target(both) == "item", "A popup must be above a panel after it");
    const auto held = app.press_target(both);
    check(!held || !held->starts_with("panel"), "A press must reach the popup above a panel");
    screen.set(screen.menu, false);
    screen.set(screen.nested, true);
    take(app.update([](Change& change) { change.focus("reload"); }));
    take(app.update([](Change& change) { change.focus("deep"); }));
    screen.send(KeyDown{Key::escape});
    check(!screen.nested.read() && screen.open.read() && app.focused() == "reload",
          "Escape must close the inner panel first");
    screen.set(screen.modal, true);
    check(app.focused() == "yes" && screen.send(Scroll{{100, 200}, {0, 5}}).claimed,
          "A Modal in a panel must be modal");
    screen.send(KeyDown{Key::escape});
    check(!screen.modal.read() && screen.open.read() && app.focused() == "reload",
          "Escape must close the Modal inside a panel before the panel");
}

void replays() {
    Screen screen;
    auto& app = screen.app;
    check(app.record({}).empty(), "Recording must start");
    const auto from = screen.center("panel-title");
    screen.send(PointerDown{{1}, from});
    screen.send(PointerMove{{1}, {from.x - 40, from.y + 10}});
    screen.send(PointerUp{{1}, {from.x - 60, from.y + 20}});
    screen.press(screen.center("panel-close"));
    const auto played = take(play_replay(take(app.stop_recording()), screen.text));
    check(!played.generations.empty(), "A panel's drag must play back");
}

void rejects() {
    PlaceholderTextShaper text;
    const auto mount = [&](FloatingPanelProps props) {
        Runtime app{{.viewport = {200, 100}, .text = &text}};
        return app.mount([&] { return Column({FloatingPanel("P", {}, props)}).id("root"); }).diagnostics;
    };
    check(has(mount({.open = true}), "floating_panel_id", "/root/children/0"), "A panel must need its ID");
    check(!mount({.node = {.id = "p"}, .open = true, .close = "missing"}).empty(), "A panel must need its command");

    const auto document = [](std::map<std::string, Property, std::less<>> properties, bool named = true) {
        UiDocument made;
        UiNode child;
        if (named) child.id = "panel";
        child.properties = std::move(properties);
        made.root.children.push_back(std::move(child));
        return validate(made);
    };
    const Property on = true;
    check(document({{"portal", on}, {"floating", on}}).empty() &&
              document({{"portal", on}, {"floating", on}, {"floating_x", 4.0}, {"floating_y", -4.0}}).empty(),
          "A floating Portal must be valid with and without a place");
    check(has(document({{"floating", on}}), "floating_layer", "/root/children/0"), "Only a Portal can float");
    check(has(document({{"portal", on}, {"floating", on}}, false), "floating_id", "/root/children/0/id"),
          "A floating panel must have an ID");
    check(has(document({{"portal", on}, {"floating", on}, {"floating_x", 4.0}}), "floating_position",
              "/root/children/0/properties") &&
              has(document({{"portal", on}, {"floating_x", 4.0}, {"floating_y", 4.0}}), "floating_position",
                  "/root/children/0/properties") &&
              has(document({{"portal", on}, {"floating", on}, {"floating_x", 1e300}, {"floating_y", 4.0}}),
                  "floating_position", "/root/children/0/properties/floating_x"),
          "A place must be a pair within range on a floating panel");
    check(has(document({{"portal", on}, {"floating", on}, {"collection_role", std::string("toolbar")}}),
              "floating_role", "/root/children/0"),
          "A floating panel must have no other role");
}
} // namespace

int main() {
    try {
        beside();
        drags();
        closing();
        stacking();
        replays();
        rejects();
        std::cout << "Floating panel tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
