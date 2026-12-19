// The Button's widget look through the runtime: a Button without classes reads the widget tokens, written in C++
// or in a view alike; a theme restyles it without moving it; its states change its fill, border or text color; and
// application styles outrank it. Composite widgets that lower a Button for a disclosure toggle keep their own look.
#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include "../check.hpp"
#include <iostream>

using namespace kumihimo;
namespace ui = kumihimo::authoring;
using kumihimo::test::check;

namespace {
template<class T> T take(Result<T> result) {
    if (!result)
        throw std::runtime_error(result.diagnostics.front().code + " at " + result.diagnostics.front().path + ": " +
                                 result.diagnostics.front().message);
    return std::move(*result.value);
}
Color light(WidgetToken token) { return std::get<Color>(default_token_value(token)); }
Color dark(WidgetToken token) { return std::get<Color>(dark_token_value(token)); }

struct Fixture {
    PlaceholderTextShaper text;
    StyleSheet sheet;
    ui::Runtime app;
    ui::CommandHandle save;
    std::int64_t time = 0;
    explicit Fixture(StyleSheet styles = {})
        : sheet(std::move(styles)), app({.viewport = {320, 200}, .text = &text, .sheet = &sheet}),
          save(take(app.command(ui::Command("app.save", "Save").run([](ui::Change&) {})))) {}
    NodeHandle node(std::string_view id) {
        const auto found = app.presentation().tree.find(id);
        check(bool(found), "The presentation shows " + std::string(id));
        return *found;
    }
    const ResolvedStyle& style(std::string_view id) { return app.presentation().styles[node(id).index]; }
    Rect box(std::string_view id) { return app.presentation().layout.boxes[node(id).index].border_box; }
    Point center(std::string_view id) {
        const auto rect = box(id);
        return {rect.origin.x + rect.size.width / 2, rect.origin.y + rect.size.height / 2};
    }
    template<class Event> void send(Event event) {
        take(app.dispatch({std::chrono::microseconds(++time), std::move(event)}, CommandSource::pointer));
    }
};

ui::Element buttons(const ui::CommandHandle& save) {
    return ui::Column({ui::Button("Save", save).id("save"),
                       ui::Button("Off", save, {.node = {.id = "off"}, .disabled = true})})
        .id("root")
        .padding(8)
        .gap(8);
}

void default_look_and_theme_switch() {
    Fixture f;
    take(f.app.mount(buttons(f.save)));
    const auto& save = f.style("save");
    check(save.background == light(WidgetToken::control) && save.border_color == light(WidgetToken::border) &&
              save.color == light(WidgetToken::text) && save.border == Edges{1, 1, 1, 1} &&
              save.corner_radius == std::get<float>(default_token_value(WidgetToken::control_radius)) &&
              save.padding == std::get<Edges>(default_token_value(WidgetToken::control_padding)),
          "A Button without classes or a theme shows the default token values");
    check(f.style("off").color == light(WidgetToken::text_disabled), "A disabled Button shows the disabled text color");
    const auto before = f.box("save");
    const auto label_before = f.app.presentation().layout.boxes[f.node("save").index + 1].border_box;
    take(f.app.update([](ui::Change& change) { change.theme(dark_theme()); }));
    check(f.style("save").background == dark(WidgetToken::control) &&
              f.style("save").color == dark(WidgetToken::text) &&
              f.style("save").border_color == dark(WidgetToken::border) &&
              f.style("off").color == dark(WidgetToken::text_disabled),
          "The dark theme changes the Button's token values");
    check(f.box("save") == before &&
              f.app.presentation().layout.boxes[f.node("save").index + 1].border_box == label_before,
          "Switching themes moves neither the Button nor its label");
    take(f.app.update([](ui::Change& change) { change.theme(Theme{}); }));
    check(f.style("save").background == light(WidgetToken::control),
          "A theme without the tokens falls back to the default values");
}

void states() {
    Fixture f;
    take(f.app.mount(buttons(f.save)));
    f.send(PointerMove{{1}, f.center("save")});
    check(f.style("save").background == light(WidgetToken::control_hover), "Hover shows the hovered fill");
    f.send(PointerDown{{1}, f.center("save")});
    check(f.style("save").background == light(WidgetToken::control_pressed) &&
              f.style("save").border_color == light(WidgetToken::focus),
          "A press shows the pressed fill, and the focus it gives shows the focus border");
    f.send(PointerUp{{1}, f.center("save")});
    f.send(PointerMove{{1}, Point{300, 190}});
    check(f.style("save").background == light(WidgetToken::control) &&
              f.style("save").border_color == light(WidgetToken::focus),
          "Leaving the Button restores its fill and keeps its focus border");
    f.send(PointerMove{{1}, f.center("off")});
    check(f.style("off").background == light(WidgetToken::control), "A disabled Button shows no hover");
}

void precedence_and_view_parity() {
    constexpr Color brand{.1f, .5f, .4f, 1};
    // A host class rule replaces the look's fill, hover included, and leaves the rest of the look.
    Fixture styled({{{StyleSelector::of_class("Primary"), {.background = brand}}}});
    take(styled.app.mount(ui::Column({ui::Button("Save", styled.save).id("save").classes({"Primary"})}).id("root")));
    styled.send(PointerMove{{1}, styled.center("save")});
    check(styled.style("save").background == brand && styled.style("save").color == light(WidgetToken::text),
          "An application class rule outranks the look, its hover state included");
    // The same Button written in a view resolves and lays out as the C++ one.
    Fixture cpp, view;
    take(cpp.app.mount(buttons(cpp.save)));
    const auto loaded = take(ui::Runtime::load_view(R"(view V {
    Column {
        id: root
        padding: 8
        gap: 8
        Button { id: save  label: "Save"  on activate: app.save }
        Button { id: brand  label: "Brand"  on activate: app.save  style: Brand }
    }
}
style Brand {
    background: token(accent)
    hover { background: token(control_hover) }
}
token accent: color = #5558D9
token control_hover: color = #E5E5EB
)",
                                                    "buttons.kumihimo"));
    take(view.app.mount(loaded));
    check(view.style("save") == cpp.style("save") && view.box("save") == cpp.box("save"),
          "A view's Button shows the same look as a C++ Button");
    check(view.style("brand").background == light(WidgetToken::accent) &&
              view.style("brand").border_color == light(WidgetToken::border),
          "A view style reading a token outranks the look's fill and keeps its border");
    take(view.app.update([](ui::Change& change) { change.theme(dark_theme()); }));
    check(view.style("brand").background == dark(WidgetToken::accent) &&
              view.style("save").background == dark(WidgetToken::control),
          "One theme restyles the look and the view's token alike");
}

void narrow_label_and_plain_toggles() {
    Fixture f;
    const auto loaded = take(ui::Runtime::load_view(R"(view V {
    Column {
        id: root
        align: start
        Button { id: save  label: "Save every open document"  on activate: app.save  style: Narrow }
    }
}
style Narrow { part label { width: 70 } }
)",
                                                    "narrow.kumihimo"));
    take(f.app.mount(loaded));
    const auto button = f.box("save");
    const auto label = f.app.presentation().layout.boxes[f.node("save").index + 1].border_box;
    const auto padding = std::get<Edges>(default_token_value(WidgetToken::control_padding));
    check(label.size.height > 20 && button.size.height == label.size.height + padding.top + padding.bottom + 2 &&
              label.origin.x == button.origin.x + 1 + padding.left,
          "A narrow label wraps inside the Button's border and padding");
    // A TreeView's disclosure toggle lowers as a Button but keeps the plain look of the tree.
    Fixture tree;
    take(tree.app.mount(
        ui::Column(
            {ui::TreeView("Scene", std::nullopt,
                          {{"scene", "Scene", "app.save", "app.save", true, false, {{"cube", "Cube", "app.save"}}}},
                          {.node = {.id = "tree"}})})
            .id("root")));
    check(tree.style("tree-toggle-scene").background == Color{} && tree.style("tree-toggle-scene").padding == Edges{},
          "A tree's disclosure toggle has no Button look");
}
} // namespace

int main() {
    try {
        default_look_and_theme_switch();
        states();
        precedence_and_view_parity();
        narrow_label_and_plain_toggles();
        std::cout << "Widget look checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
