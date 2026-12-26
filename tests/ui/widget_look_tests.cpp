// The Button's widget look through the runtime: a Button without classes reads the widget tokens, written in C++
// or in a view alike; its geometry and text follow the geometry tokens and the ui font role; a color theme restyles
// it without moving it; its states change its fill, border or text color; and
// application styles outrank it. Composite widgets that lower a Button for a disclosure toggle keep their own look.
#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include "../check.hpp"
#include <algorithm>
#include <cmath>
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
    // A display-none node has no box, so boxes are found by node rather than by index.
    Rect box(std::string_view id) {
        const auto& boxes = app.presentation().layout.boxes;
        const auto target = node(id);
        return std::find_if(boxes.begin(), boxes.end(), [&](const LayoutBox& box) { return box.node == target; })
            ->border_box;
    }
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

// The look's geometry and type: at least the control height with its label centered, the ui role's size and weight
// in place of an inherited size, an icon at the control gap; a theme's role and geometry variables restyle them.
void geometry_and_type() {
    Fixture f;
    const auto svg = std::string(R"(<svg viewBox="0 0 16 16"><rect width="16" height="16"/></svg>)");
    take(f.app.mount(ui::Column({ui::Button("Save", f.save).id("save"),
                                 ui::Button("Open", f.save, {.node = {.id = "open"}, .icon = svg})})
                         .id("root")
                         .font_size(20)
                         .align(Align::start)));
    const auto label = [&](std::string_view id, std::size_t child = 1) {
        return f.app.presentation().layout.boxes[f.node(id).index + child].border_box;
    };
    const auto middle = [](Rect r) { return r.origin.y + r.size.height / 2; };
    check(f.box("save").size.height == 32 && middle(label("save")) == middle(f.box("save")) &&
              f.style("save").text.size == 14 && f.style("save").text.weight == 400 &&
              label("save").size.height == 17.5f,
          "A Button is the control height with its label centered in the ui role's text, whatever its parent's size");
    check(label("open", 2).origin.x == label("open", 1).origin.x + 16 + 6,
          "An icon Button separates its icon from its label by the control gap");
    auto theme = default_theme();
    set_token(theme, WidgetToken::control_height, 40.f);
    set_token(theme, WidgetToken::control_gap, 10.f);
    set_font_roles(theme, {.ui = FontRoleStyle{{}, 16, 500}});
    take(f.app.update([&](ui::Change& change) { change.theme(theme); }));
    check(f.box("save").size.height == 40 && f.style("save").text.size == 16 && f.style("save").text.weight == 500 &&
              label("open", 2).origin.x == label("open", 1).origin.x + 16 + 10,
          "A theme's geometry tokens and ui role restyle every Button");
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
// A Slider's rail, fill and thumb read the tokens: a 6-unit control_pressed rail holding the accent fill, under a
// 16-unit knob thumb with a border edge and a soft shadow centered on it. A dark switch restyles them without moving
// the thumb, which stays light, a disabled Slider mutes its fill and the thumb's edge, focus rings the thumb, and a
// rule on a part replaces its look.
void slider_look() {
    const auto sliders = [](StyleSheet sheet = {}) {
        auto f = std::make_unique<Fixture>(std::move(sheet));
        take(f->app.mount(
            ui::Column(
                {ui::Slider("Volume", 30, {0, 100, 10}, "app.save", {.node = {.id = "volume", .classes = {"Hud"}}}),
                 ui::Slider("Locked", 30, {0, 100, 10}, "app.save", {.node = {.id = "locked"}, .disabled = true})})
                .id("root")));
        return f;
    };
    auto f = sliders();
    check(f->style("volume-rail").background == light(WidgetToken::control_pressed) &&
              f->style("volume-fill").background == light(WidgetToken::accent) &&
              f->style("volume-thumb").background == light(WidgetToken::knob) &&
              f->style("volume-thumb").border_color == light(WidgetToken::border) &&
              f->style("volume-thumb").border == Edges{1, 1, 1, 1} && f->style("volume-thumb").box_shadow &&
              f->style("volume-track").background == Color{} &&
              f->style("volume").gap == std::get<float>(default_token_value(WidgetToken::gap_small)),
          "A Slider shows the rail, accent fill and edged knob thumb tokens and the small gap");
    const auto rail = f->box("volume-rail"), thumb = f->box("volume-thumb"), fill = f->box("volume-fill");
    const auto middle = [](Rect r) { return r.origin.y + r.size.height / 2; };
    check(rail.size.height == 6 && thumb.size.width == 16 && thumb.size.height == 16 &&
              f->box("volume-track").size.height == 16 && middle(thumb) == middle(rail) &&
              fill.origin.x + fill.size.width == thumb.origin.x + thumb.size.width / 2,
          "The thumb is centered on the 6-unit rail and the fill reaches its center");
    check(f->style("locked-fill").background == light(WidgetToken::text_disabled) &&
              f->style("locked-thumb").border_color == light(WidgetToken::text_disabled) &&
              f->style("locked-rail").background == light(WidgetToken::control_pressed),
          "A disabled Slider mutes its fill and the thumb's edge");
    check(!f->style("volume-thumb").outline, "The thumb has no focus ring at rest");
    take(f->app.update([](ui::Change& change) { change.focus("volume"); }));
    check(f->style("volume-thumb").outline && f->style("volume-thumb").outline->color == light(WidgetToken::focus) &&
              f->style("volume-thumb").outline->offset == 2 && !f->style("volume-track").outline &&
              !f->style("volume").outline && f->box("volume-thumb") == thumb,
          "Focus rings the thumb, below the track's unnamed thumb row, without moving it");
    take(f->app.update([](ui::Change& change) { change.theme(dark_theme()); }));
    check(f->style("volume-fill").background == dark(WidgetToken::accent) &&
              f->style("volume-rail").background == dark(WidgetToken::control_pressed) &&
              f->style("volume-thumb").background == dark(WidgetToken::knob) && f->box("volume-thumb") == thumb,
          "The dark theme changes the Slider's tokens and keeps its light thumb in place");
    auto ruled = sliders({{{StyleSelector::of_class("Hud::fill"), {.background = Color{1, 0, 0, 1}}}}});
    check(ruled->style("volume-fill").background == Color{1, 0, 0, 1} &&
              ruled->style("locked-fill").background == light(WidgetToken::text_disabled),
          "A rule on the fill part replaces its look");
}
// A SplitPane handle reads the border token and strengthens under the pointer, turns to the focus color when focused
// and to the accent while dragged, without moving; a rule on the handle part replaces the look.
void split_handle_look() {
    ui::Session session;
    const ValidationContext actions{{"resize"}};
    const auto lowered = [&](std::vector<std::string> classes) {
        return take(session.lower(ui::HorizontalSplitPane(ui::Column({}), ui::Column({}), 120, "resize",
                                                          {.node = {.id = "panes", .classes = std::move(classes)}}),
                                  actions));
    };
    const auto authored = lowered({"Workspace"});
    const auto tree = take(UiTree::create(authored.document, actions));
    const auto handle = *tree->find("panes-handle");
    const auto resolve = [&](InteractionState state, const Theme* theme = nullptr, StyleSheet sheet = {}) {
        return take(resolve_styles(
            {tree.get(), &sheet, std::move(state), authored.styles, theme, authored.defaults}))[handle.index];
    };
    check(resolve({}).background == light(WidgetToken::border) &&
              resolve({.hovered = {handle}}).background == light(WidgetToken::border_strong) &&
              resolve({.focused = handle}).background == light(WidgetToken::focus) &&
              resolve({.hovered = {handle}, .active = {handle}, .focused = handle}).background ==
                  light(WidgetToken::accent),
          "The handle shows the border token, a stronger border on hover, focus, and the accent while dragged");
    const auto dark_theme_value = dark_theme();
    check(resolve({}, &dark_theme_value).background == dark(WidgetToken::border) &&
              resolve({}, &dark_theme_value).width == resolve({}).width,
          "The dark theme changes the handle's color and keeps its size");
    check(resolve({}, nullptr, {{{StyleSelector::of_class("Workspace::handle"), {.background = Color{1, 0, 0, 1}}}}})
                  .background == Color{1, 0, 0, 1},
          "A rule on the handle part replaces its look");
    check(tree->get(*tree->find("panes-first"))->classes == std::vector<std::string>{"Workspace::first"} &&
              tree->get(*tree->find("panes-second"))->classes == std::vector<std::string>{"Workspace::second"} &&
              tree->get(handle)->classes == std::vector<std::string>{"Workspace::handle"},
          "The panes and the handle are parts");
}
// A scrollbar's track and thumb read the tokens: the thumb darkens under the pointer and while dragged, turns to the
// focus color when focused, and starts there when the host passes hover or focus as props; a dark switch keeps its
// box and a rule on the thumb part replaces the look.
void scrollbar_look() {
    ui::Session session;
    const ValidationContext actions{{"scroll"}};
    const auto lowered = [&](ui::ScrollbarProps props) {
        props.node = {.id = "bar", .classes = {"Quiet"}};
        props.target = "list";
        return take(session.lower(
            ui::Column({ui::VerticalScrollbar("List", 100, {.extent = {10, 400}}, "scroll", std::move(props))}),
            actions));
    };
    const auto styled = [&](const ui::Presentation& authored, InteractionState state = {}, const Theme* theme = nullptr,
                            StyleSheet sheet = {}) {
        const auto tree = take(UiTree::create(authored.document, actions));
        const auto thumb = *tree->find("bar-thumb");
        for (auto& handle : state.hovered) handle = thumb;
        for (auto& handle : state.active) handle = thumb;
        if (state.focused) state.focused = thumb;
        const auto styles =
            take(resolve_styles({tree.get(), &sheet, std::move(state), authored.styles, theme, authored.defaults}));
        return std::pair{styles[tree->find("bar")->index], styles[thumb.index]};
    };
    const auto plain = lowered({});
    const auto [track, thumb] = styled(plain);
    check(track.background == light(WidgetToken::control) && thumb.background == light(WidgetToken::border_strong) &&
              thumb.corner_radius == 3.f,
          "A scrollbar shows the control track and a rounded border_strong thumb");
    const NodeHandle any{};
    check(styled(plain, {.hovered = {any}}).second.background == light(WidgetToken::text_muted) &&
              styled(plain, {.hovered = {any}, .active = {any}}).second.background ==
                  light(WidgetToken::text_secondary) &&
              styled(plain, {.focused = any}).second.background == light(WidgetToken::focus),
          "The thumb darkens on hover and drag and shows focus");
    check(styled(lowered({.hovered = true})).second.background == light(WidgetToken::text_muted) &&
              styled(lowered({.focused = true})).second.background == light(WidgetToken::focus),
          "Hover and focus props start the thumb at the hovered and focus colors");
    const auto dark_theme_value = dark_theme();
    check(styled(plain, {}, &dark_theme_value).first.background == dark(WidgetToken::control) &&
              styled(plain, {}, &dark_theme_value).second.background == dark(WidgetToken::border_strong),
          "The dark theme changes the scrollbar's tokens");
    check(styled(plain, {}, nullptr, {{{StyleSelector::of_class("Quiet::thumb"), {.background = Color{1, 0, 0, 1}}}}})
                  .second.background == Color{1, 0, 0, 1},
          "A rule on the thumb part replaces its look");
}

// A TextInput's field part reads the field tokens and shows the input's hover and focus, which the input and not the
// field takes; its label sits gap_small above; the value inherits the input's text color; a SearchBox carries the
// look itself with a text_muted placeholder; the dark theme recolors without moving; a part rule replaces the look.
void text_field_look() {
    ui::Session session;
    const ValidationContext actions{{"edit"}};
    const auto state = take(make_text_edit_state(1, "Cube"));
    const auto empty = take(make_text_edit_state(2, ""));
    const auto authored = take(session.lower(
        ui::Column({ui::TextInput("Name", state, "edit", {.node = {.id = "name", .classes = {"Form"}}}),
                    ui::TextInput("Off", state, "edit", {.node = {.id = "off"}, .disabled = true}),
                    ui::SearchBox("Search", empty, "edit", {.node = {.id = "search"}, .placeholder = "Find"})}),
        actions));
    const auto tree = take(UiTree::create(authored.document, actions));
    const auto resolved = [&](InteractionState state = {}, const Theme* theme = nullptr, StyleSheet sheet = {}) {
        return take(resolve_styles({tree.get(), &sheet, std::move(state), authored.styles, theme, authored.defaults}));
    };
    const auto at = [&](std::string_view id) { return tree->find(id)->index; };
    const auto name = *tree->find("name");
    auto styles = resolved();
    const auto& field = styles[at("name-field")];
    check(field.background == light(WidgetToken::surface) && field.border == Edges{1, 1, 1, 1} &&
              field.border_color == light(WidgetToken::border) && field.corner_radius == 6.f &&
              field.min_height == 32.f && field.padding == Edges{5, 12, 5, 12} && styles[at("name")].gap == 4.f,
          "A TextInput boxes its value in a surface field under its label");
    check(tree->get(*tree->find("name-field"))->classes == std::vector<std::string>{"Form::field"} &&
              tree->get(*tree->find("name-value"))->classes == std::vector<std::string>{"Form::value"} &&
              tree->get(*tree->find("name-label"))->classes == std::vector<std::string>{"Form::label"},
          "The label, field and value are parts of the input");
    check(resolved({.hovered = {name}})[at("name-field")].border_color == light(WidgetToken::border_strong) &&
              resolved({.focused = name})[at("name-field")].border_color == light(WidgetToken::focus) &&
              resolved({.focused = *tree->find("name-field")})[at("name-field")].border_color ==
                  light(WidgetToken::border),
          "The field shows the input's hover and focus, not its own");
    check(styles[at("off-field")].color == light(WidgetToken::text_disabled) &&
              styles[at("off-value")].color == light(WidgetToken::text_disabled),
          "A disabled input dims its value");
    const auto& search = styles[at("search")];
    check(search.background == light(WidgetToken::surface) && search.border_color == light(WidgetToken::border) &&
              search.min_height == 32.f && styles[at("search-placeholder")].color == light(WidgetToken::text_muted) &&
              resolved({.focused = *tree->find("search")})[at("search")].border_color == light(WidgetToken::focus),
          "A SearchBox carries the field look itself, with a muted placeholder");
    const auto theme = dark_theme();
    const auto darker = resolved({}, &theme);
    check(darker[at("name-field")].background == dark(WidgetToken::surface) &&
              darker[at("name-field")].border_color == dark(WidgetToken::border) &&
              darker[at("search-placeholder")].color == dark(WidgetToken::text_muted) &&
              darker[at("name-field")].padding == field.padding && darker[at("name-field")].min_height == 32.f,
          "The dark theme recolors the fields without changing their geometry");
    const Color red{1, 0, 0, 1};
    check(resolved({}, nullptr, {{{StyleSelector::of_class("Form"), {.color = red}}}})[at("name-value")].color == red,
          "A rule on the input colors its value through the field");
    check(resolved({}, nullptr, {{{StyleSelector::of_class("Form::field"), {.background = red}}}})[at("name-field")]
                  .background == red,
          "A rule on the field part replaces its look");
}

// Each tab reads the tab tokens: a transparent underline with a secondary label, an accent underline and text label
// when selected, a text label on hover and a dimmed disabled label; the dark theme recolors without moving; the
// parts take the Tabs' classes; a part rule replaces the indicator.
void tab_look() {
    ui::Session session;
    const ValidationContext actions{{"pick"}};
    const auto authored = take(session.lower(
        ui::Column(
            {ui::Tabs("Sections", "general",
                      {{"general", "General", "pick"}, {"display", "Display", "pick"}, {"off", "Off", "pick", true}},
                      {ui::Text("Panel")}, {.node = {.id = "sections", .classes = {"Pane"}}})}),
        actions));
    const auto tree = take(UiTree::create(authored.document, actions));
    const auto resolved = [&](InteractionState state = {}, const Theme* theme = nullptr, StyleSheet sheet = {}) {
        return take(resolve_styles({tree.get(), &sheet, std::move(state), authored.styles, theme, authored.defaults}));
    };
    const auto at = [&](std::string_view id) { return tree->find(id)->index; };
    auto styles = resolved();
    const auto& selected = styles[at("sections-tab-general")];
    const auto& other = styles[at("sections-tab-display")];
    check(selected.border == Edges{0, 0, 2, 0} && selected.padding == Edges{4, 10, 4, 10} &&
              selected.border_color == light(WidgetToken::accent) && selected.color == light(WidgetToken::text) &&
              styles[at("sections-label-general")].color == light(WidgetToken::text),
          "The selected tab underlines in accent with a text label");
    check(other.border == selected.border && other.border_color == Color{0, 0, 0, 0} &&
              other.color == light(WidgetToken::text_secondary),
          "Other tabs keep the underline's space, transparent, with a secondary label");
    check(resolved({.hovered = {*tree->find("sections-label-display")}})[at("sections-tab-display")].color ==
                  light(WidgetToken::text) &&
              styles[at("sections-tab-off")].color == light(WidgetToken::text_disabled),
          "Hover brings a label to text and a disabled tab dims");
    const auto theme = dark_theme();
    const auto darker = resolved({}, &theme);
    check(darker[at("sections-tab-general")].border_color == dark(WidgetToken::accent) &&
              darker[at("sections-tab-display")].color == dark(WidgetToken::text_secondary) &&
              darker[at("sections-tab-general")].padding == selected.padding,
          "The dark theme recolors the tabs without moving them");
    check(tree->get(*tree->find("sections-list"))->classes == std::vector<std::string>{"Pane::list"} &&
              tree->get(*tree->find("sections-tab-general"))->classes == std::vector<std::string>{"Pane::tab"} &&
              tree->get(*tree->find("sections-label-general"))->classes == std::vector<std::string>{"Pane::label"} &&
              tree->get(*tree->find("sections-panel"))->classes == std::vector<std::string>{"Pane::panel"},
          "The list, tabs, labels and panel are parts of the Tabs");
    const Color red{1, 0, 0, 1};
    check(resolved({}, nullptr,
                   {{{StyleSelector::of_class("Pane::tab", {.selected = true}),
                      {.border_color = red}}}})[at("sections-tab-general")]
                  .border_color == red,
          "A selected rule on the tab part replaces the underline");
}

// ListView, TreeView and virtual rows fill when selected, with the selection token in either palette, and add no
// marker, so selecting moves no label; hover fills a row with control and leaves a selected row's selection; list rows
// are divided and tree rows are not; rows name their parts after the collection's classes, and a selected rule on the
// row part replaces the fill.
void selectable_row_look() {
    ui::Session session;
    const ValidationContext actions{{"pick"}};
    const std::vector<ui::TreeItem> tree{{.key = "scene",
                                          .label = "Scene",
                                          .action = "pick",
                                          .toggle_action = "pick",
                                          .expanded = true,
                                          .children = {{.key = "cube", .label = "Cube", .action = "pick"}}}};
    const auto authored =
        take(session.lower(ui::Column({ui::ListView("Layers", std::string("normal"),
                                                    {{"normal", "Normal", "pick"},
                                                     {"overlay", "Overlay", "pick"},
                                                     {"starred", "\u203B Starred", "pick"},
                                                     {"off", "Off", "pick", true}},
                                                    {.node = {.id = "list", .classes = {"Outline"}}}),
                                       ui::TreeView("Scene", std::string("cube"), tree, {.node = {.id = "tree"}}),
                                       ui::ListView("Items", std::string("b"), {{"a", "A", "pick"}, {"b", "B", "pick"}},
                                                    {.node = {.id = "virtual"}, .virtual_rows = ui::VirtualRows{}})}),
                           actions));
    const auto tree_nodes = take(UiTree::create(authored.document, actions));
    const auto resolved = [&](const Theme* theme = nullptr, StyleSheet sheet = {}) {
        return take(resolve_styles({tree_nodes.get(), &sheet, {}, authored.styles, theme, authored.defaults}));
    };
    const auto at = [&](std::string_view id) { return tree_nodes->find(id)->index; };
    auto styles = resolved();
    check(styles[at("list-item-normal")].background == light(WidgetToken::selection) &&
              styles[at("list-item-overlay")].background == Color{} &&
              styles[at("tree-item-cube")].background == light(WidgetToken::selection) &&
              styles[at("tree-item-scene")].background == Color{} &&
              styles[at("virtual-item-b")].background == light(WidgetToken::selection),
          "Only the selected rows fill with selection");
    check(styles[at("list-item-normal")].border == Edges{0, 0, 1, 0} &&
              styles[at("list-item-overlay")].border == Edges{0, 0, 1, 0} &&
              styles[at("list-item-normal")].border_color == light(WidgetToken::border) &&
              styles[at("tree-item-cube")].border == Edges{} && styles[at("tree-item-scene")].border == Edges{},
          "List rows draw a border divider in every state; tree rows draw none");
    const auto hover = [&](std::string_view id) {
        const StyleSheet none;
        return take(resolve_styles({tree_nodes.get(),
                                    &none,
                                    {.hovered = {*tree_nodes->find(id)}},
                                    authored.styles,
                                    nullptr,
                                    authored.defaults}))[at(id)];
    };
    check(hover("list-item-overlay").background == light(WidgetToken::control) &&
              hover("list-item-normal").background == light(WidgetToken::selection) &&
              light(WidgetToken::control) != light(WidgetToken::selection),
          "Hover fills an unselected row with control and a hovered selected row keeps selection");
    check(styles[at("list-item-off")].color == light(WidgetToken::text_disabled),
          "A disabled row's text is text_disabled");
    const auto texts = [&](std::string_view id) {
        std::vector<std::string> found;
        for (const auto child : tree_nodes->children(*tree_nodes->find(id)))
            if (const auto text = tree_nodes->get(child)->properties.find("text");
                text != tree_nodes->get(child)->properties.end())
                found.push_back(std::get<std::string>(text->second));
        return found;
    };
    check(texts("list-item-normal") == std::vector<std::string>{"Normal"} &&
              texts("tree-item-cube") == std::vector<std::string>{"Cube"} &&
              texts("list-item-starred") == std::vector<std::string>{"\u203B Starred"},
          "A selected row adds no marker, and a label's own marks show as written");
    PlaceholderTextShaper shaper;
    const auto layout = take(compute_layout({tree_nodes.get(), styles, {320, 640}, &shaper}));
    const auto box = [&](std::string_view id) {
        return std::find_if(layout.boxes.begin(), layout.boxes.end(),
                            [&](const LayoutBox& box) { return box.node == tree_nodes->find(id); })
            ->border_box;
    };
    check(box("list-label-normal").origin.x == box("list-label-overlay").origin.x &&
              box("list-item-normal").size.height == box("list-item-overlay").size.height &&
              box("tree-label-cube").origin.x == box("tree-toggle-scene").origin.x + 16 + 4 + 16,
          "A selected label sits where an unselected one does, and a leaf's label lines up past the disclosure");
    const auto theme = dark_theme();
    check(resolved(&theme)[at("list-item-normal")].background == dark(WidgetToken::selection),
          "The dark theme recolors the selected row");
    const auto classes = [&](std::string_view id) { return tree_nodes->get(*tree_nodes->find(id))->classes; };
    check(classes("list-item-normal") == std::vector<std::string>{"Outline::row"} &&
              classes("list-label-normal") == std::vector<std::string>{"Outline::label"},
          "Rows and their labels are parts of the collection");
    const Color red{1, 0, 0, 1};
    check(resolved(nullptr, {{{StyleSelector::of_class("Outline::row", {.selected = true}),
                               {.background = red}}}})[at("list-item-normal")]
                  .background == red,
          "A selected rule on the row part replaces the fill");
}

// Disclosure and choice marks are 16-unit vector icons in text_secondary, text_disabled while disabled: a tree
// branch's triangle and an Accordion's chevron turn with expansion, a Dropdown's chevron with its open state, and a
// submenu item ends in a right chevron. A chosen option of a Dropdown, ComboBox or SearchableComboBox shows an accent
// check icon, the others an empty check column, and no mark is Text. A tree disclosure is named Expand or Collapse; a
// Dropdown trigger and its options by their text alone.
void disclosure_marks() {
    Fixture f;
    const auto tree = [&](bool expanded) {
        return ui::TreeView(
            "Scene", std::nullopt,
            {{"scene", "Scene", "app.save", "app.save", expanded, false, {{"cube", "Cube", "app.save"}}}},
            {.node = {.id = expanded ? "open" : "shut"}});
    };
    take(f.app.mount(ui::Column({tree(true), tree(false),
                                 ui::Accordion({{"general", "General", "app.save", true, false, {ui::Text("Body")}},
                                                {"advanced", "Advanced", "app.save", false, true, {}}},
                                               {.node = {.id = "help"}}),
                                 ui::Dropdown("Theme", "light", {{"light", "Light", "app.save"}}, "app.save",
                                              {.node = {.id = "theme"}})})
                         .id("root")));
    Fixture choices;
    const auto marks = [&] {
        auto combo = ui::ComboBox("Density", "standard",
                                  {{"compact", "Compact", "app.save"}, {"standard", "Standard", "app.save"}},
                                  "app.save", {.node = {.id = "density"}, .open = true});
        auto font = ui::SearchableComboBox("Font", take(choices.app.text_edit_state("Inter")), "inter",
                                           {{"inter", "Inter", "app.save"}, {"mono", "Mono", "app.save"}},
                                           {"app.save", "app.save"}, {.node = {.id = "font"}, .open = true});
        auto menus = ui::MenuBar("Application",
                                 {{"file",
                                   "File",
                                   "app.save",
                                   {{"recent", "Open Recent", "app.save", false, {{"a", "a.kumihimo", "app.save"}}}}}},
                                 {.node = {.id = "bar"}, .open = "file"});
        std::vector<ui::Element> children{ui::Dropdown("Mode", "dark",
                                                       {{"light", "Light", "app.save"}, {"dark", "Dark", "app.save"}},
                                                       "app.save", {.node = {.id = "mode"}, .expanded = true}),
                                          std::move(combo.field),
                                          std::move(font.field),
                                          std::move(menus.bar),
                                          std::move(combo.list),
                                          std::move(font.list)};
        for (auto& menu : menus.menus) children.push_back(std::move(menu));
        return ui::Column(std::move(children)).id("marks");
    };
    take(choices.app.mount(marks()));
    {
        const auto& nodes = choices.app.presentation().tree;
        const auto& resolved = choices.app.presentation().styles;
        // The check column that starts an option, and whether it holds the check icon.
        const auto check_of = [&](std::string_view option) { return nodes.children(choices.node(option)).front(); };
        const auto checked = [&](std::string_view option) {
            const auto mark = check_of(option);
            return nodes.get(mark)->properties.contains("vector_image") &&
                   resolved[mark.index].color == light(WidgetToken::accent) && choices.box(option).size.height >= 16;
        };
        const auto empty = [&](std::string_view option) {
            const auto mark = check_of(option);
            return !nodes.get(mark)->properties.contains("vector_image") &&
                   !nodes.get(mark)->properties.contains("text");
        };
        check(checked("mode-option-dark") && empty("mode-option-light") &&
                  take(choices.app.semantic("mode-option-dark")).name == "Dark",
              "A Dropdown's chosen option shows an accent check icon and keeps its name");
        check(checked("density-option-standard") && empty("density-option-compact"),
              "A ComboBox's chosen option shows an accent check icon");
        check(checked("font-option-inter") && empty("font-option-mono"),
              "A SearchableComboBox's chosen option shows an accent check icon");
        const auto arrow = choices.node("bar-file-menu-arrow-recent");
        check(nodes.get(arrow)->properties.contains("vector_image") && !nodes.get(arrow)->properties.contains("text") &&
                  resolved[arrow.index].color == light(WidgetToken::text_secondary),
              "A submenu item ends in a chevron icon");
    }
    const auto& tree_nodes = f.app.presentation().tree;
    const auto icon = [&](std::string_view owner) {
        const auto children = tree_nodes.children(f.node(owner));
        const auto found = std::find_if(children.begin(), children.end(), [&](NodeHandle child) {
            return tree_nodes.get(child)->properties.contains("vector_image");
        });
        check(found != children.end(), "The mark of " + std::string(owner) + " is a vector icon");
        return *found;
    };
    const auto svg = [&](NodeHandle node) {
        return std::get<std::string>(tree_nodes.get(node)->properties.at("vector_image"));
    };
    const auto& styles = f.app.presentation().styles;
    const auto open = icon("open-toggle-scene"), shut = icon("shut-toggle-scene");
    check(svg(open) != svg(shut) && styles[open.index].color == light(WidgetToken::text_secondary) &&
              f.box("open-toggle-scene").size.width == 16,
          "A tree's disclosure is a 16-unit text_secondary triangle that turns with expansion");
    check(take(f.app.semantic("open-toggle-scene")).name == "Collapse" &&
              take(f.app.semantic("shut-toggle-scene")).name == "Expand",
          "A tree's disclosure is named for what it does");
    const auto general = f.node("help-marker-general"), advanced = f.node("help-marker-advanced");
    check(svg(general) != svg(advanced) && !tree_nodes.get(general)->properties.contains("text") &&
              styles[general.index].color == light(WidgetToken::text_secondary) &&
              styles[advanced.index].color == light(WidgetToken::text_disabled) &&
              f.box("help-marker-general").size.width == 16,
          "An Accordion marker is a chevron that turns with expansion and dims while disabled");
    const auto trigger = take(f.app.semantic("theme-trigger"));
    check(trigger.name == "Theme: Light" && trigger.expanded == false &&
              styles[icon("theme-trigger").index].color == light(WidgetToken::text_secondary),
          "A Dropdown trigger names its label and value, reports its state and shows a chevron");
}

// A Breadcrumb's ancestor steps read accent text in 4-unit corners that fill on hover and press, its separators
// text_muted; the dark theme recolors them; host item styles still replace the look.
void breadcrumb_look() {
    ui::Session session;
    const ValidationContext actions{{"go"}};
    const auto lowered = [&](ui::BreadcrumbProps props) {
        props.node.id = "path";
        return take(session.lower(
            ui::Column({ui::Breadcrumb("Path", {{"scene", "Scene", "go"}, {"cube", "Cube", ""}}, std::move(props))}),
            actions));
    };
    const auto plain = lowered({});
    const auto tree = take(UiTree::create(plain.document, actions));
    const auto resolved = [&](const ui::Presentation& authored, InteractionState state = {},
                              const Theme* theme = nullptr) {
        // The plain presentation resolves against `tree`, whose handles the states name; others get their own.
        const auto own = &authored == &plain ? nullptr : take(UiTree::create(authored.document, actions));
        StyleSheet sheet;
        return take(resolve_styles(
            {own ? own.get() : tree.get(), &sheet, std::move(state), authored.styles, theme, authored.defaults}));
    };
    const auto step = tree->find("path-scene")->index;
    const auto separator = tree->children(*tree->find("path"))[2].index;
    auto styles = resolved(plain);
    check(styles[step].color == light(WidgetToken::accent) && styles[step].corner_radius == 4.f &&
              styles[step].background == Color{} && styles[separator].color == light(WidgetToken::text_muted),
          "Ancestor steps read accent in rounded corners and separators read text_muted");
    check(resolved(plain, {.hovered = {*tree->find("path-scene")}})[step].background ==
                  light(WidgetToken::control_hover) &&
              resolved(plain, {.hovered = {*tree->find("path-scene")}, .active = {*tree->find("path-scene")}})[step]
                      .background == light(WidgetToken::control_pressed),
          "A step fills under the pointer and while pressed");
    const auto theme = dark_theme();
    check(resolved(plain, {}, &theme)[step].color == dark(WidgetToken::accent) &&
              resolved(plain, {}, &theme)[separator].color == dark(WidgetToken::text_muted),
          "The dark theme recolors the steps and separators");
    const Color green{0, .5f, 0, 1};
    check(resolved(lowered({.item = {.style = {.color = green}}}))[step].color == green,
          "Item styles replace the step look");
}

// A ColorPicker's trigger carries the field look with a border_strong swatch edge, its open panel is a surface card,
// the dark theme recolors both, the trigger's parts take its classes, and panel styles still replace the card.
void color_picker_look() {
    ui::Session session;
    const ValidationContext actions{{"pick"}};
    const auto lowered = [&](ui::ColorPickerProps props) {
        props.node = {.id = "tint", .classes = {"Swatch"}};
        props.open = true;
        auto parts = ui::ColorPicker("Tint", HsvColor{200, .5, .8}, {"pick", "pick", "pick"}, std::move(props));
        return take(session.lower(ui::Column({std::move(parts.field), std::move(parts.panel)}), actions));
    };
    const auto plain = lowered({});
    const auto tree = take(UiTree::create(plain.document, actions));
    const auto resolved = [&](const ui::Presentation& authored, InteractionState state = {},
                              const Theme* theme = nullptr) {
        const auto own = &authored == &plain ? nullptr : take(UiTree::create(authored.document, actions));
        StyleSheet sheet;
        return take(resolve_styles(
            {own ? own.get() : tree.get(), &sheet, std::move(state), authored.styles, theme, authored.defaults}));
    };
    const auto at = [&](std::string_view id) { return tree->find(id)->index; };
    auto styles = resolved(plain);
    const auto& trigger = styles[at("tint")];
    check(trigger.background == light(WidgetToken::surface) && trigger.border_color == light(WidgetToken::border) &&
              trigger.min_height == 32.f && trigger.corner_radius == 6.f &&
              styles[at("tint-swatch")].border_color == light(WidgetToken::border_strong),
          "The trigger is a boxed field with a border_strong swatch edge");
    check(resolved(plain, {.focused = *tree->find("tint")})[at("tint")].border_color == light(WidgetToken::focus),
          "A focused trigger shows the focus border");
    const auto& panel = styles[at("tint-panel")];
    check(panel.background == light(WidgetToken::surface) && panel.border == Edges{1, 1, 1, 1} &&
              panel.border_color == light(WidgetToken::border) && panel.corner_radius == 8.f &&
              panel.padding == Edges{8, 8, 8, 8} && panel.box_shadow.has_value(),
          "The open panel is a padded surface card with a shadow");
    const auto theme = dark_theme();
    const auto darker = resolved(plain, {}, &theme);
    check(darker[at("tint")].background == dark(WidgetToken::surface) &&
              darker[at("tint-panel")].background == dark(WidgetToken::surface) &&
              darker[at("tint-swatch")].border_color == dark(WidgetToken::border_strong),
          "The dark theme recolors the trigger, swatch and panel");
    check(tree->get(*tree->find("tint-swatch"))->classes == std::vector<std::string>{"Swatch::swatch"} &&
              tree->get(*tree->find("tint-value"))->classes == std::vector<std::string>{"Swatch::value"},
          "The swatch and value are parts of the trigger");
    const Color red{1, 0, 0, 1};
    check(resolved(lowered({.panel = {.style = {.background = red}}}))[at("tint-panel")].background == red,
          "A panel style replaces the card");
}

// Overlays read the surface tokens: a Popup and a Dialog panel are bordered surface cards with a shadow, a Tooltip is
// a smaller caption card, menu items fill under the pointer and focus and mute when disabled, separators read the
// border token, the dark theme recolors them, menu items are parts of the menu, and instance styles still win.
void popup_look() {
    ui::Session session;
    const ValidationContext actions{{"one"}};
    const auto lowered = [&](ui::PopupProps menu) {
        menu.node.id = "menu";
        menu.node.classes = {"Commands"};
        menu.open = true;
        return take(session.lower(
            ui::Column({ui::Button("Open", "one", {.node = {.id = "anchor"}}),
                        ui::Popup("anchor", {ui::Text("Body")}, {.node = {.id = "popup"}, .open = true}),
                        ui::Tooltip("anchor", "Help", {.node = {.id = "tip"}, .open = true}),
                        ui::Menu("Commands", "anchor", {{"one", "First", "one"}, {"off", "Unavailable", "one", true}},
                                 std::move(menu)),
                        ui::HorizontalSeparator({.id = "rule"}),
                        ui::Dialog("Confirm", {ui::Text("Sure?")}, {.node = {.id = "dialog"}, .open = true})}),
            actions));
    };
    const auto plain = lowered({});
    const auto tree = take(UiTree::create(plain.document, actions));
    const auto resolved = [&](const ui::Presentation& authored, InteractionState state = {},
                              const Theme* theme = nullptr) {
        const auto own = &authored == &plain ? nullptr : take(UiTree::create(authored.document, actions));
        StyleSheet sheet;
        return take(resolve_styles(
            {own ? own.get() : tree.get(), &sheet, std::move(state), authored.styles, theme, authored.defaults}));
    };
    const auto at = [&](std::string_view id) { return tree->find(id)->index; };
    auto styles = resolved(plain);
    const auto card = [&](const ResolvedStyle& style, float radius, Edges padding) {
        return style.background == light(WidgetToken::surface) && style.border == Edges{1, 1, 1, 1} &&
               style.border_color == light(WidgetToken::border) && style.corner_radius == radius &&
               style.padding == padding && style.box_shadow.has_value();
    };
    check(card(styles[at("popup")], 8.f, Edges{4, 4, 4, 4}) && card(styles[at("menu")], 8.f, Edges{4, 4, 4, 4}),
          "Popups and menus are padded surface cards with a shadow");
    check(card(styles[at("tip")], 6.f, Edges{4, 8, 4, 8}) && styles[at("tip")].color == light(WidgetToken::text),
          "A Tooltip is a smaller surface card in body text");
    check(card(styles[at("dialog-panel")], 8.f, styles[at("dialog-panel")].padding),
          "A Dialog panel is a surface card");
    check(styles[at("rule")].background == light(WidgetToken::border), "Separators read the border token");
    const auto item = tree->find("menu-item-one");
    check(styles[item->index].background == Color{} &&
              resolved(plain, {.hovered = {*item}})[item->index].background == light(WidgetToken::control_hover) &&
              resolved(plain, {.focused = *item})[item->index].background == light(WidgetToken::control_hover) &&
              styles[at("menu-item-off")].color == light(WidgetToken::text_disabled),
          "Menu items fill under the pointer and focus and mute when disabled");
    const auto theme = dark_theme();
    const auto darker = resolved(plain, {}, &theme);
    check(darker[at("popup")].background == dark(WidgetToken::surface) &&
              darker[at("tip")].background == dark(WidgetToken::surface) &&
              darker[at("dialog-panel")].background == dark(WidgetToken::surface) &&
              darker[at("rule")].background == dark(WidgetToken::border),
          "The dark theme recolors the overlays and separators");
    check(tree->get(*item)->classes == std::vector<std::string>{"Commands::item"}, "Menu items are parts of the menu");
    const Color red{1, 0, 0, 1};
    check(resolved(lowered({.node = {.style = {.background = red}}}))[at("menu")].background == red,
          "A menu style replaces the card");
}

// A Surface is a panel on the canvas: a surface fill with surface_radius corners, surface_padding, the group gap and
// body text, without a border; a Card adds a 1-unit border in border and its title, in the heading role, is its part.
// A Center centers its children on both axes. The dark theme recolors the surface and border without moving a box, a
// class rule and an instance style replace the look, and a view writes the same three kinds alike.
void surface_and_card_look() {
    const auto screen = [] {
        return ui::Column({ui::Center({ui::Text("Hi").id("hi")}).id("center").height(80),
                           ui::Surface({ui::Text("One").id("one"), ui::Text("Two").id("two")}).id("surface"),
                           ui::Card({ui::Text("Body").id("body")},
                                    {.node = {.id = "card", .classes = {"Recent"}}, .title = "Recent"}),
                           ui::Card({ui::Text("Untitled")}, {.node = {.id = "plain"}})})
            .id("root");
    };
    Fixture f;
    take(f.app.mount(screen()));
    const auto padding = std::get<Edges>(default_token_value(WidgetToken::surface_padding));
    const auto radius = std::get<float>(default_token_value(WidgetToken::surface_radius));
    const auto gap = std::get<float>(default_token_value(WidgetToken::gap));
    const auto& surface = f.style("surface");
    check(surface.background == light(WidgetToken::surface) && surface.corner_radius == radius &&
              surface.padding == padding && surface.gap == gap && surface.color == light(WidgetToken::text) &&
              surface.border == Edges{},
          "A Surface is a padded surface fill with surface_radius corners and no border");
    const auto& card = f.style("card");
    check(card.background == light(WidgetToken::surface) && card.border == Edges{1, 1, 1, 1} &&
              card.border_color == light(WidgetToken::border) && card.padding == padding && card.gap == gap,
          "A Card is a Surface inside a 1-unit border");
    check(f.style("card-title").text.size == 18 && f.style("card-title").text.weight == 600 &&
              f.app.presentation().tree.get(f.node("card-title"))->classes == std::vector<std::string>{"Recent::title"},
          "A Card's title takes the heading role and is the Card's title part");
    check(f.box("body").origin.y >= f.box("card-title").origin.y + f.box("card-title").size.height + gap,
          "A Card's title sits above its children, the gap apart");
    check(!f.app.presentation().tree.find("plain-title"), "A Card without a title holds only its children");
    const auto middle = [&](std::string_view id) {
        const auto box = f.box(id);
        return Point{box.origin.x + box.size.width / 2, box.origin.y + box.size.height / 2};
    };
    check(std::abs(middle("hi").x - middle("center").x) < .5f && std::abs(middle("hi").y - middle("center").y) < .5f &&
              f.box("hi").size.width < f.box("center").size.width,
          "A Center centers its child on both axes");
    const auto before = f.box("card");
    take(f.app.update([](ui::Change& change) { change.theme(dark_theme()); }));
    check(f.style("surface").background == dark(WidgetToken::surface) &&
              f.style("card").border_color == dark(WidgetToken::border) && f.box("card") == before,
          "The dark theme recolors a Surface and a Card without moving them");

    constexpr Color brand{.1f, .5f, .4f, 1};
    Fixture styled({{{StyleSelector::of_class("Recent"), {.background = brand}},
                     {StyleSelector::of_class("Recent::title"), {.color = brand}}}});
    take(styled.app.mount(screen()));
    check(styled.style("card").background == brand && styled.style("card").border == Edges{1, 1, 1, 1} &&
              styled.style("card-title").color == brand,
          "Class and part rules replace the Card's look and keep the rest");
    Fixture own;
    take(own.app.mount(ui::Surface({}).id("surface").padding(4).background(brand)));
    check(own.style("surface").background == brand && own.style("surface").padding == Edges{4, 4, 4, 4},
          "A Surface's own style replaces its look");

    Fixture view;
    take(view.app.mount(take(ui::Runtime::load_view(R"(view V {
    Column {
        id: root
        Center { id: center  height: 80  Text { id: hi  text: "Hi" } }
        Surface { id: surface  Text { id: one  text: "One" }  Text { id: two  text: "Two" } }
        Card { id: card  classes: "Recent"  title: "Recent"  Text { id: body  text: "Body" } }
        Card { id: plain  Text { text: "Untitled" } }
    }
}
)",
                                                    "cards.kumihimo"))));
    Fixture cpp;
    take(cpp.app.mount(screen()));
    for (const auto* id : {"root", "center", "hi", "surface", "one", "two", "card", "card-title", "body", "plain"})
        check(view.style(id) == cpp.style(id) && view.box(id) == cpp.box(id),
              std::string("A view's ") + id + " shows what the C++ composition shows");
}

// A Checkbox marker is a surface box with a border_strong edge whose check stays transparent until checked, when it
// fills with accent and paints the check in on_accent; a radio marker gives its edge and dot accent instead; the
// owner's hover and focus recolor the edge; a Switch track reads border_strong off and accent on around a knob
// thumb; disabled keeps the checked look at half opacity; the dark theme recolors them, and the markers are parts.
void toggle_look() {
    ui::Session session;
    const ValidationContext actions{{"pick", "flip"}};
    const auto lowered = [&](bool on, bool disabled) {
        return take(
            session.lower(ui::Column({ui::Checkbox("Feature", on, "flip",
                                                   {.node = {.id = "box", .classes = {"Fancy"}}, .disabled = disabled}),
                                      ui::Switch("Snap", on, "flip", {.node = {.id = "snap"}, .disabled = disabled}),
                                      ui::RadioGroup("Mode", "b", {{"a", "A", "pick"}, {"b", "B", "pick"}},
                                                     {.node = {.id = "mode", .classes = {"Fancy"}}})}),
                          actions));
    };
    const auto resolve = [&](const ui::Presentation& authored, const UiTree& tree, InteractionState state = {},
                             const Theme* theme = nullptr) {
        StyleSheet sheet;
        return take(resolve_styles({&tree, &sheet, std::move(state), authored.styles, theme, authored.defaults}));
    };
    const auto off = lowered(false, false);
    const auto off_tree = take(UiTree::create(off.document, actions));
    const auto at = [&](const UiTree& tree, std::string_view id) { return tree.find(id)->index; };
    auto styles = resolve(off, *off_tree);
    const auto& box = styles[at(*off_tree, "box-marker")];
    check(box.background == light(WidgetToken::surface) && box.border == Edges{1, 1, 1, 1} &&
              box.border_color == light(WidgetToken::border_strong) && box.corner_radius == 4.f && box.color.a == 0.f &&
              styles[at(*off_tree, "snap-track")].background == light(WidgetToken::border_strong) &&
              styles[at(*off_tree, "snap-thumb")].background == light(WidgetToken::knob),
          "An unchecked marker is an empty surface box and an off Switch track reads border_strong");
    const auto owner = *off_tree->find("box");
    check(resolve(off, *off_tree, {.hovered = {owner}})[at(*off_tree, "box-marker")].border_color ==
                  light(WidgetToken::text_muted) &&
              resolve(off, *off_tree, {.focused = owner})[at(*off_tree, "box-marker")].border_color ==
                  light(WidgetToken::focus),
          "The owner's hover and focus recolor the marker edge");
    const auto& a = styles[at(*off_tree, "mode-marker-a")];
    const auto& b = styles[at(*off_tree, "mode-marker-b")];
    check(a.corner_radius == 8.f && a.color.a == 0.f && a.border_color == light(WidgetToken::border_strong) &&
              b.color == light(WidgetToken::accent) && b.border_color == light(WidgetToken::accent) &&
              b.background == light(WidgetToken::surface),
          "A selected radio marker gives its edge and dot accent on the surface");

    const auto on = lowered(true, false);
    const auto on_tree = take(UiTree::create(on.document, actions));
    styles = resolve(on, *on_tree);
    check(styles[at(*on_tree, "box-marker")].background == light(WidgetToken::accent) &&
              styles[at(*on_tree, "box-marker")].color == light(WidgetToken::on_accent) &&
              styles[at(*on_tree, "snap-track")].background == light(WidgetToken::accent),
          "A checked marker fills with accent around an on_accent check and an on Switch track reads accent");
    const auto theme = dark_theme();
    const auto darker = resolve(on, *on_tree, {}, &theme);
    check(darker[at(*on_tree, "box-marker")].background == dark(WidgetToken::accent) &&
              darker[at(*on_tree, "snap-track")].background == dark(WidgetToken::accent) &&
              darker[at(*on_tree, "mode-marker-a")].background == dark(WidgetToken::surface) &&
              darker[at(*on_tree, "snap-thumb")].background == dark(WidgetToken::knob),
          "The dark theme recolors the markers and track and keeps the Switch thumb light");
    const auto disabled = lowered(true, true);
    const auto disabled_tree = take(UiTree::create(disabled.document, actions));
    styles = resolve(disabled, *disabled_tree);
    check(styles[at(*disabled_tree, "box-marker")].background == light(WidgetToken::accent) &&
              styles[at(*disabled_tree, "box-marker")].opacity == .5f &&
              styles[at(*disabled_tree, "snap-track")].opacity == .5f,
          "A disabled marker and track keep their checked look at half opacity");
    check(off_tree->get(*off_tree->find("box-marker"))->classes == std::vector<std::string>{"Fancy::marker"} &&
              off_tree->get(*off_tree->find("mode-marker-a"))->classes == std::vector<std::string>{"Fancy::marker"} &&
              off_tree->get(*off_tree->find("mode-option-a"))->classes == std::vector<std::string>{"Fancy::option"},
          "Checkbox and radio markers and options are parts");
}

// Every control shows focus with a 2-unit focus-colored outline, which takes no layout space: a focusable element
// without a look of its own takes it one unit outside, a Button beside its focus border, selectable rows at their
// edge, and a Checkbox or Switch around its marker or track rather than its row. The dark theme recolors it and a
// focus rule clears it.
void focus_ring_look() {
    ui::Session session;
    const ValidationContext actions{{"go", "flip", "open"}};
    const auto plain = [&] {
        std::vector<ui::Element> children{
            ui::Dropdown("Theme", "a", {{"a", "A", "go"}}, "open", {.node = {.id = "theme"}}),
            ui::Button("Save", "go", {.node = {.id = "save"}}),
            ui::Checkbox("Feature", true, "flip", {.node = {.id = "box"}}),
            ui::Switch("Snap", false, "flip", {.node = {.id = "snap"}}),
            ui::ListView("Items", std::nullopt, {{"one", "One", "go"}}, {.node = {.id = "list"}})};
        return take(session.lower(ui::Column(std::move(children)), actions));
    }();
    const auto tree = take(UiTree::create(plain.document, actions));
    const auto at = [&](std::string_view id) { return tree->find(id)->index; };
    const auto focused = [&](std::string_view id, const Theme* theme = nullptr, const StyleSheet& sheet = {}) {
        return take(
            resolve_styles({tree.get(), &sheet, {.focused = *tree->find(id)}, plain.styles, theme, plain.defaults}));
    };
    const auto ring = [](const ResolvedStyle& style, float offset, Color color) {
        return style.outline && style.outline->width == 2.f && style.outline->offset == offset &&
               style.outline->color == color;
    };
    const StyleSheet none;
    const auto rest = take(resolve_styles({tree.get(), &none, {}, plain.styles, nullptr, plain.defaults}));
    for (const auto* id : {"theme-trigger", "save", "box", "box-marker", "snap-track", "list-item-one"})
        check(!rest[at(id)].outline, std::string("Nothing has a focus ring at rest: ") + id);
    const auto focus = light(WidgetToken::focus);
    check(ring(focused("theme-trigger")[at("theme-trigger")], 1, focus),
          "A focusable element without a look of its own takes the focus ring");
    const auto save = focused("save")[at("save")];
    check(ring(save, 1, focus) && save.border_color == focus, "A Button shows the focus border and the focus ring");
    const auto box = focused("box");
    check(!box[at("box")].outline && ring(box[at("box-marker")], 1, focus) &&
              ring(focused("snap")[at("snap-track")], 1, focus) && !focused("snap")[at("snap")].outline,
          "A Checkbox and a Switch ring their marker and track, not their row");
    check(ring(focused("list-item-one")[at("list-item-one")], 0, focus), "A selectable row rings at its edge");
    const auto theme = dark_theme();
    check(ring(focused("theme-trigger", &theme)[at("theme-trigger")], 1, dark(WidgetToken::focus)),
          "The dark theme recolors the focus ring");
    const StyleSheet cleared{
        {{StyleSelector::of_id("theme-trigger", {.focus = true}), {.outline = std::optional<Outline>{}}, {}}}};
    check(!focused("theme-trigger", nullptr, cleared)[at("theme-trigger")].outline, "A focus rule clears the ring");
}
} // namespace

int main() {
    try {
        default_look_and_theme_switch();
        geometry_and_type();
        states();
        precedence_and_view_parity();
        narrow_label_and_plain_toggles();
        slider_look();
        split_handle_look();
        scrollbar_look();
        text_field_look();
        tab_look();
        selectable_row_look();
        disclosure_marks();
        breadcrumb_look();
        color_picker_look();
        popup_look();
        toggle_look();
        surface_and_card_look();
        focus_ring_look();
        std::cout << "Widget look checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
