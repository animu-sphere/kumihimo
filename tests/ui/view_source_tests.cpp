#include <kumihimo/ui/view_source.hpp>
#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/replay/replay.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include "../check.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>
#include <tuple>

using namespace kumihimo;
using namespace kumihimo::authoring;
using kumihimo::test::check;
using kumihimo::test::has;
using namespace std::chrono_literals;

namespace {
template<class T> T take(Result<T> result) {
    if (!result) throw std::runtime_error(result.diagnostics.front().code + ": " + result.diagnostics.front().message);
    return std::move(*result.value);
}
std::string read(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("Cannot read " + path);
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}
const std::string first_app_view = KUMIHIMO_EXAMPLES_DIR "/first-app/first-app.kumihimo";

// The first app as examples/first-app/main.cpp composes it in C++.
Element Field(std::string label, std::vector<Element> children) {
    return Row({Text(std::move(label)), Column(std::move(children))}).gap(12);
}
Element FirstApp(Binding<bool> enabled, Value<std::string> summary) {
    return Column({Text("My first app"),
                   Field("Feature", {Checkbox("Enable feature", enabled)
                                         .id("toggle")
                                         .padding(4, 8)
                                         .background(Color{0.8f, 0.9f, 1, 1})}),
                   Text(summary).id("summary")})
        .id("app")
        .padding(12)
        .gap(12)
        .background(Color{0.95f, 0.95f, 0.95f, 1});
}

// One runtime running the first app from C++ or from its view source, whose names resolve to the runtime's own.
struct FirstAppRun {
    PlaceholderTextShaper text;
    Runtime app{{.viewport = {480, 180}, .text = &text}};
    Signal<bool> enabled = app.state("enabled", false);
    Computed<std::string> summary = app.computed("summary", [state = enabled] {
        return state.read() ? std::string("Feature enabled") : std::string("Feature disabled");
    });
    explicit FirstAppRun(bool from_view) {
        if (!from_view) {
            take(app.mount(FirstApp(bind(enabled), summary)));
            return;
        }
        const auto view = take(Runtime::load_view(read(first_app_view), "first-app.kumihimo"));
        check(view.name() == "FirstApp" && view.file() == "first-app.kumihimo", "A loaded view must keep its name");
        take(app.mount(view));
    }
};

// The semantic tree without the tree identity in its handles, which differs between runtimes.
SemanticTree semantics(const Runtime& runtime) {
    auto tree = runtime.inspection().semantics;
    for (auto& node : tree.nodes) {
        node.node.tree = 0;
        if (node.labelled_by) node.labelled_by->tree = 0;
    }
    return tree;
}
// What the two compositions must agree on: the semantic tree, every element's kind, ID, style and geometry, and
// the frame.
void same(const Runtime& a, const Runtime& b, const char* message) {
    const auto& x = a.inspection().elements;
    const auto& y = b.inspection().elements;
    bool equal = semantics(a) == semantics(b) && x.size() == y.size() && a.frame() == b.frame();
    for (std::size_t i = 0; equal && i < x.size(); ++i)
        equal =
            x[i].kind == y[i].kind && x[i].id == y[i].id && x[i].geometry == y[i].geometry && x[i].style == y[i].style;
    check(equal, message);
}

// The rules a file's styles lower to where a host's sheet gives plain classes the same declarations.
StyleSheet owned_by(const std::string& file, StyleSheet sheet) {
    for (auto& rule : sheet.rules) {
        rule.selector.name = file + "#" + rule.selector.name;
        rule.scoped = true;
    }
    return sheet;
}

void first_app_parity() {
    FirstAppRun cpp(false), view(true);
    same(cpp.app, view.app, "The first app's view must present what its C++ composition presents");
    const auto composed = take(view.app.activate("toggle"));
    check(composed.executions.size() == 1 && composed.executions[0].invocation.command == "state.enabled" &&
              view.enabled.read() && take(view.app.semantic("summary")).name == "Feature enabled",
          "The view's bound Checkbox must toggle its state through the generated command");
    (void)take(cpp.app.activate("toggle"));
    same(cpp.app, view.app, "Both compositions must present the toggled state alike");
    // Each node composed from the view is located in it.
    const auto& elements = view.app.inspection().elements;
    const auto toggle = take(resolve_target(view.app.inspection(), AuthorIdTarget{"toggle"}));
    const auto& source = elements[toggle.index].source;
    const auto text = read(first_app_view);
    check(source && source->invocation && source->invocation->file == "first-app.kumihimo" &&
              text.substr(source->invocation->span.begin, 8) == "Checkbox" &&
              text[source->invocation->span.end - 1] == '}',
          "A composed node must carry its element's span in the view");
}

// One section of the Settings starter's form, as examples/settings-starter/main.cpp composes it without its
// scrollbar, written as a view.
constexpr std::string_view settings_view = R"view(
view SettingsForm {
    Column {
        id: settings
        classes: "form"
        Text { text: "Settings" }
        HorizontalSplitPane {
            id: "settings-panes"
            label: "Resize sidebar"
            size: bind(sidebar)
            min_first: 96
            min_second: 240
            handle_size: 8
            height: 144
            ScrollView {
                id: categories
                height: 64
                gap: 12
                Button { id: "section-account" label: "* account" classes: "control" on activate: app.account }
                Button { id: "section-about" label: "about" classes: "control" on activate: app.about }
            }
            ScrollView {
                id: "settings-form"
                height: 144
                gap: 12
                grow: 1
                Text { id: "selected-section" text: "Section account" classes: "status" }
                Row {
                    gap: 12
                    Text { text: "Account" }
                    Column {
                        TextInput { id: username label: "Username" value: bind(username) classes: "control" }
                    }
                }
                Row {
                    gap: 12
                    Text { text: "About" }
                    Column {
                        Tabs {
                            id: about
                            label: "About"
                            selected: bind(about)
                            Tab { key: help label: "Help" Text { id: "section-help" text: "Apply saves the whole draft." } }
                            Tab { key: version label: "Version" Text { id: "section-version" text: "Settings starter 1.0" } }
                        }
                    }
                }
                Dropdown {
                    id: theme
                    label: "Theme"
                    selected: bind(theme)
                    open: bind(theme_open)
                    classes: "control"
                    Option { key: system label: "System" }
                    Option { key: light label: "Light" }
                    Option { key: dark label: "Dark" }
                }
                Text { id: summary text: summary classes: "status" }
                Row {
                    gap: 12
                    Button {
                        id: apply
                        label: "Apply"
                        classes: "control"
                        background: rgb(0.6, 0.75, 0.95)
                        on activate: app.apply
                    }
                    Button { id: cancel label: "Cancel" classes: "control" on activate: app.cancel }
                }
                Slider { id: volume label: "Volume" value: bind(volume) min: 0 max: 100 step: 5 classes: "control" }
                Slider { id: scale label: "Scale" value: bind(scale) min: 0.75 max: 2 step: 0.25 classes: "control" }
                ComboBox {
                    id: density
                    label: "Density"
                    selected: bind(density)
                    open: bind(density_open)
                    classes: "control"
                    Option { key: compact label: "Compact" }
                    Option { key: comfortable label: "Comfortable" }
                    Option { key: spacious label: "Spacious" }
                }
            }
        }
    }
}
)view";

StyleSheet settings_styles() {
    return {
        {{StyleSelector::of_class("control"), {.padding = Edges{4, 8, 4, 8}, .background = Color{0.8f, 0.9f, 1, 1}}},
         {StyleSelector::of_class("status"), {.color = Color{0.25f, 0.3f, 0.4f, 1}}}}};
}

// The same section composed in C++, again for each replacement so the About panel follows the selected tab.
struct SettingsRun {
    PlaceholderTextShaper text;
    StyleSheet sheet = settings_styles();
    Runtime app{{.viewport = {640, 240}, .text = &text, .sheet = &sheet}};
    Signal<TextEditState> username = app.state("username", take(make_text_edit_state(1, "Ada")));
    Signal<std::string> theme = app.state("theme", std::string("system"));
    Signal<bool> theme_open = app.state("theme_open", false);
    Signal<int> volume = app.state("volume", 50);
    Signal<float> scale = app.state("scale", 1.f);
    Signal<std::string> density = app.state("density", std::string("comfortable"));
    Signal<bool> density_open = app.state("density_open", false);
    Signal<std::string> about = app.state("about", std::string("help"));
    Signal<float> sidebar = app.state("sidebar", 140.f);
    Computed<std::string> summary =
        app.computed("summary", [username = username] { return "User " + username.read().text; });
    int commands = 0;
    std::int64_t time = 0; // Microseconds of the last dispatched input.

    explicit SettingsRun(bool from_view) {
        std::map<std::string, CommandHandle> handles;
        for (const auto* id : {"app.account", "app.about", "app.apply", "app.cancel"})
            handles.emplace(id, take(app.command(Command(id, id).run([this](Change&) { ++commands; }))));
        if (from_view) {
            take(app.mount(take(Runtime::load_view(settings_view, "settings.kumihimo"))));
            return;
        }
        take(app.mount([this, handles] {
            const auto control = [](Element element) { return element.classes({"control"}); };
            const auto field = [](std::string label, std::vector<Element> children) {
                return Row({Text(std::move(label)), Column(std::move(children))}).gap(12);
            };
            auto combo = ComboBox("Density", bind(density),
                                  {{"compact", "Compact"}, {"comfortable", "Comfortable"}, {"spacious", "Spacious"}},
                                  bind(density_open), {.node = {.id = "density", .classes = {"control"}}});
            std::vector<Element> rows{
                Text("Section account").id("selected-section").classes({"status"}),
                field("Account", {control(authoring::TextInput("Username", bind(username)).id("username"))}),
                field("About", {Tabs("About", bind(about), {{"help", "Help"}, {"version", "Version"}},
                                     {about.read() == "help" ? Text("Apply saves the whole draft.").id("section-help")
                                                             : Text("Settings starter 1.0").id("section-version")})
                                    .id("about")}),
                control(Dropdown("Theme", bind(theme), {{"system", "System"}, {"light", "Light"}, {"dark", "Dark"}},
                                 bind(theme_open))
                            .id("theme")),
                Text(summary).id("summary").classes({"status"}),
                Row({control(Button("Apply", handles.at("app.apply")).id("apply"))
                         .background(Color{0.6f, 0.75f, 0.95f, 1}),
                     control(Button("Cancel", handles.at("app.cancel")).id("cancel"))})
                    .gap(12),
                control(Slider("Volume", bind(volume), SliderRange{0, 100, 5}).id("volume")),
                control(Slider("Scale", bind(scale), NumberRange{.75, 2, .25}).id("scale")),
                std::move(combo.field)};
            return Column(
                       {Text("Settings"),
                        HorizontalSplitPane(
                            ScrollView({control(Button("* account", handles.at("app.account")).id("section-account")),
                                        control(Button("about", handles.at("app.about")).id("section-about"))})
                                .id("categories")
                                .height(64)
                                .gap(12),
                            ScrollView(std::move(rows)).id("settings-form").height(144).gap(12).grow(1), bind(sidebar),
                            {.limits = {96, 240, 8}, .label = "Resize sidebar"})
                            .id("settings-panes")
                            .height(144),
                        std::move(combo.list)})
                .id("settings")
                .classes({"form"});
        }));
    }
};

void settings_form_parity() {
    SettingsRun cpp(false), view(true);
    same(cpp.app, view.app, "The Settings view must present what its C++ composition presents");
    // Each step drives both runtimes alike, and they must agree afterwards.
    const auto both = [&](auto step, const char* message) {
        step(cpp);
        step(view);
        same(cpp.app, view.app, message);
    };
    both([](SettingsRun& run) { (void)take(run.app.activate("about-tab-version")); },
         "Selecting a tab must show its panel alike");
    check(view.about.read() == "version" && view.app.semantic("section-version") && !view.app.semantic("section-help"),
          "The view's Tabs must show the selected tab's panel");
    both(
        [](SettingsRun& run) {
            (void)take(run.app.activate("theme-trigger"));
            (void)take(run.app.activate("theme-option-dark"));
        },
        "Choosing a Dropdown option must present alike");
    both(
        [](SettingsRun& run) {
            (void)take(run.app.activate("volume"));
            (void)take(run.app.activate("scale"));
        },
        "Stepping both Sliders must present alike");
    // Keyboard input reaches controls the form scrolls into view as focus moves to them.
    const auto send = [](SettingsRun& run, decltype(InputEvent::data) data) {
        (void)take(run.app.dispatch({std::chrono::microseconds(++run.time), std::move(data)}, CommandSource::keyboard));
    };
    const auto seek = [&](SettingsRun& run, std::string_view id) {
        for (int i = 0; i < 24 && run.app.focused() != id; ++i) send(run, FocusNext{});
        check(run.app.focused() == id, "Focus must reach the control");
    };
    both(
        [&](SettingsRun& run) {
            seek(run, "density");
            send(run, Activate{});
            send(run, Navigate{Direction::down, false});
            send(run, Activate{});
        },
        "Choosing a ComboBox option must present alike");
    both(
        [&](SettingsRun& run) {
            seek(run, "username");
            send(run, kumihimo::TextInput{"!"});
        },
        "Typing into the bound TextInput must present alike");
    check(view.theme.read() == "dark" && view.volume.read() == 55 && view.scale.read() == 1.25f &&
              view.density.read() == "spacious" && !view.density_open.read() && view.username.read().text == "Ada!" &&
              take(view.app.semantic("summary")).name == "User Ada!",
          "The view's controls must change their bound states");
    both([](SettingsRun& run) { (void)take(run.app.activate("apply")); }, "A Button must request its command alike");
    check(view.commands == 1 && cpp.commands == 1, "The view's Button must request its registered command");
}

constexpr const char* tree_icon = "<svg viewBox=\"0 0 8 8\"><path d=\"M1 0 8 4 1 8Z\"/></svg>";

Result<Element> load(std::string_view source, const ViewScope& scope = {}) {
    return load_view(source, "test.kumihimo", scope);
}
// The diagnostic's code and the source text its span covers.
template<class T>
bool reports(const Result<T>& result, std::string_view code, std::string_view source, std::string_view covered) {
    for (const auto& error : result.diagnostics) {
        if (error.code != code || !error.source || error.source->location.file != "test.kumihimo") continue;
        const auto& span = error.source->location.span;
        if (error.byte_offset == span.begin && source.substr(span.begin, span.end - span.begin) == covered) return true;
    }
    return false;
}

// check_view reports the Grid track declarations that layout rejects whatever the host supplies, at the Grid, and
// leaves a Grid with classes, which a host rule can give tracks, to mount. A file without a view says how to check it.
void checked_grid_tracks() {
    const auto checked = [](const std::string& source) {
        return Result<bool>{std::nullopt, check_view(take(LoadedView::parse(source, "test.kumihimo")))};
    };
    const auto view = [](const std::string& grid) {
        return "view V {\n    input scene: string\n    Grid { " + grid +
               "\n        Text { text: \"Scene\" } Text { text: scene }\n    }\n}";
    };
    const auto rowless = view("id: identity grid_columns: auto 1fr column_gap: 12 row_gap: 4");
    const auto rowless_problems = checked(rowless);
    check(rowless_problems.diagnostics.size() == 1 && reports(rowless_problems, "grid_tracks", rowless, "Grid"),
          "check_view must report a Grid without rows at the Grid");
    const auto filled = view("id: g grid_fill_columns: 80");
    check(reports(checked(filled), "grid_tracks", filled, "Grid"),
          "check_view must report fill columns without auto rows");
    const auto columnless = view("id: g grid_rows: auto");
    check(reports(checked(columnless), "grid_tracks", columnless, "Grid"),
          "check_view must report a Grid without columns");
    check(checked(view("id: g grid_columns: auto 1fr grid_auto_rows: auto")).diagnostics.empty() &&
              checked(view("id: g grid_columns: auto 1fr grid_rows: auto auto")).diagnostics.empty(),
          "Declared rows must pass the check");
    check(checked(view("id: g classes: \"Form\" grid_columns: auto 1fr")).diagnostics.empty(),
          "A Grid with classes must be left to mount, where a host rule can give its tracks");

    const auto theme =
        LoadedView::parse("token accent: color = #4466FF\nstyle Muted { color: #808080 }\n", "theme.kumihimo");
    check(!theme && theme.diagnostics.front().code == "view_syntax" &&
              theme.diagnostics.front().message.find("declares no view") != std::string::npos,
          "A file of styles and tokens must say that a view imports it, not that it is broken");
}

// check_view reports an empty label written where composition rejects one, at the label and with composition's code,
// and leaves a label the host may fill to composition.
void checked_labels() {
    const auto checked = [](const std::string& source) {
        return Result<bool>{std::nullopt, check_view(take(LoadedView::parse(source, "test.kumihimo")))};
    };
    const auto view = [](const std::string& element) {
        return "view V {\n    input rows: list<record>\n    input title: string\n    binding choice: string\n"
               "    binding open: bool\n    Column { id: root\n        " +
               element + "\n    }\n}";
    };
    const auto table = [](const std::string& label, const std::string& column) {
        return "Table { id: t label: " + label +
               " rows: rows row_key: \"key\" TableColumn { key: \"name\" label: " + column + " } }";
    };
    const auto choice = [](const std::string& kind, const std::string& label, const std::string& entry) {
        return kind + " { id: w label: " + label + " selected: bind(choice) " +
               (kind == "ComboBox" ? "open: bind(open) " : "") + (kind == "Tabs" ? "Tab" : "Option") +
               " { key: a label: " + entry + " } }";
    };
    const std::string empty = "\"\"", given = "\"A\"";
    const std::pair<std::string, const char*> rejected[] = {
        {table(empty, given), "table_label"},
        {table(given, empty), "table_column_label"},
        {choice("RadioGroup", empty, given), "radio_group_label"},
        {choice("RadioGroup", given, empty), "radio_group_option_label"},
        {choice("ComboBox", empty, given), "combobox_label"},
        {choice("ComboBox", given, empty), "combobox_option_label"},
        {choice("Tabs", empty, given), "tabs_label"},
        {choice("Tabs", given, empty), "tabs_tab_label"},
        {"Accordion { id: w Section { key: a label: \"\" expanded: bind(open) } }", "accordion_label"},
        {"ExternalTextureView { id: w label: \"\" texture: \"scene\" }", "external_texture_label"},
    };
    for (const auto& [element, code] : rejected) {
        const auto source = view(element);
        const auto problems = checked(source);
        check(problems.diagnostics.size() == 1 && reports(problems, code, source, empty),
              "check_view must report an empty label once, where it is written, as composition names it");
    }
    const std::string dropdown =
        "Dropdown { id: w label: \"\" selected: bind(choice) open: bind(open) Option { key: a label: \"\" } }";
    for (const auto& element : {table(given, given), table("title", "title"), choice("Tabs", "title", given), dropdown})
        check(checked(view(element)).diagnostics.empty(),
              "A label composition takes, or the host supplies, must pass the check");
}

// A style module loads without a view into the rules a view importing it takes, so C++ elements with its classes
// present what the view's elements do; anything but styles and tokens is rejected where it stands.
void style_modules() {
    const std::string module = "import \"tokens.kumihimo\"\n"
                               "style Primary {\n    background: token(accent)\n    padding: 4 8\n"
                               "    hover { background: #000000 }\n    variant quiet { color: token(accent) }\n}\n";
    std::map<std::string, std::string, std::less<>> files{
        {"tokens.kumihimo", "token accent: color = #4466FF\nstyle Plain { gap: 3 }\n"},
        {"app.style.kumihimo", module},
        {"parts.kumihimo", "style S { gap: 1 }\nexport component Part { Text { text: \"A\" } }\n"},
        {"cycle.kumihimo", "import \"loop.kumihimo\"\n"},
    };
    const ViewSources sources = [&](std::string_view file) -> std::optional<std::string> {
        const auto found = files.find(file);
        return found == files.end() ? std::nullopt : std::optional(found->second);
    };
    const auto styles = take(LoadedStyles::parse(module, "app.style.kumihimo", sources));
    check(styles.file() == "app.style.kumihimo" &&
              styles.files() == std::vector<std::string>{"app.style.kumihimo", "tokens.kumihimo"} &&
              check_styles(styles).empty(),
          "A style module must load with the files it imports and pass its check");
    const auto view = take(LoadedView::parse("import \"app.style.kumihimo\"\nview V { Column { id: root  style: Primary"
                                             "  variant: quiet  Text { text: \"A\" } } }",
                                             "view.kumihimo", sources));
    const auto sheet = take(styles.sheet());
    PlaceholderTextShaper text;
    Runtime from_view({.viewport = {200, 100}, .text = &text}),
        cpp({.viewport = {200, 100}, .text = &text, .sheet = &sheet});
    take(from_view.mount(view));
    take(cpp.mount(Column({Text("A")})
                       .id("root")
                       .classes({take(styles.style_class("Primary")), take(styles.style_class("Primary", "quiet"))})));
    const auto same = [&] {
        const auto left = from_view.presentation(), right = cpp.presentation();
        return std::equal(left.styles.begin(), left.styles.end(), right.styles.begin(), right.styles.end());
    };
    check(same() && cpp.presentation().styles.front().background == Color{0x44 / 255.f, 0x66 / 255.f, 1, 1} &&
              cpp.presentation().styles.front().padding == Edges{4, 8, 4, 8},
          "A C++ element with a style module's classes must take what a view's element does");
    check(take(view.style_class("Primary")) == take(styles.style_class("Primary")) &&
              styles.style_class("Missing").diagnostics.front().code == "view_name" &&
              styles.style_class("Primary", "loud").diagnostics.front().code == "view_name",
          "A view must name an imported style's class alike, and an unknown style or variant must be reported");
    // A theme's variable replaces the token's default in both.
    const Theme theme{{{"accent", Color{1, 0, 0, 1}}}, {}};
    take(from_view.update([&](Change& change) { change.theme(theme); }));
    take(cpp.update([&](Change& change) { change.theme(theme); }));
    check(same() && cpp.presentation().styles.front().background == Color{1, 0, 0, 1},
          "A theme must restyle a style module's tokens in both");

    const auto rejects = [&](const std::string& source, const char* code, const std::string& at, const char* file,
                             const char* message) {
        const auto loaded = LoadedStyles::parse(source, "app.style.kumihimo", sources);
        const auto& text_of = std::string_view(file) == "app.style.kumihimo" ? source : files.at(file);
        check(!loaded && loaded.diagnostics.front().code == code && loaded.diagnostics.front().source &&
                  loaded.diagnostics.front().source->location.file == file &&
                  loaded.diagnostics.front().byte_offset == text_of.find(at),
              message);
    };
    rejects("style S { gap: 1 }\nview V { Column { } }", "view_styles", "view V", "app.style.kumihimo",
            "A style module must reject a view");
    rejects("record R { a: string }", "view_styles", "record", "app.style.kumihimo",
            "A style module must reject a record");
    rejects("import \"parts.kumihimo\"", "view_styles", "export component", "parts.kumihimo",
            "A style module must reject an imported component");
    rejects("import \"missing.kumihimo\"", "view_import", "import", "app.style.kumihimo",
            "A style module must report a missing import");
    rejects("import { Plain } from \"tokens.kumihimo\"\nstyle Plain { gap: 1 }", "view_import", "Plain { gap",
            "app.style.kumihimo", "A style module must report a style it declares and lists under one name");
    files["loop.kumihimo"] = "import \"cycle.kumihimo\"\n";
    rejects("import \"loop.kumihimo\"", "view_import", "import", "cycle.kumihimo",
            "A style module must report an import cycle");

    const std::string wrong = "token size: number = #FFFFFF\nstyle S { font: serif  background: token(missing) }";
    const auto broken = take(LoadedStyles::parse(wrong, "app.style.kumihimo"));
    const auto problems = check_styles(broken);
    check(problems.size() == 2 && problems[0].code == "view_value" &&
              problems[0].byte_offset == wrong.find("#FFFFFF") && problems[1].code == "view_name" &&
              problems[1].byte_offset == wrong.find("token(missing)"),
          "check_styles must locate a wrong token default and an unknown token, and leave a host's font unchecked");
    check(!broken.sheet(), "A style module's sheet must report what its check does");
}

// A theme file gives tokens their values, over a palette, to a C++ UI and a view alike, and switching between its themes
// changes both the same way. A missing, cyclic or wrongly typed token rejects the theme where it is written.
void authored_themes() {
    std::map<std::string, std::string, std::less<>> files{
        {"app.style.kumihimo", "token brand: color = #4466FF\ntoken inset: edges = 4\n"
                               "style Panel { background: token(brand)  padding: token(inset) }\n"},
        {"themes.kumihimo",
         "import \"app.style.kumihimo\"\n"
         "theme Day { accent: token(brand) }\n"
         "theme Night from dark { brand: #102030  accent: token(focus)  focus: token(brand)  inset: 8 }\n"},
    };
    const ViewSources sources = [&](std::string_view file) -> std::optional<std::string> {
        const auto found = files.find(file);
        return found == files.end() ? std::nullopt : std::optional(found->second);
    };
    const auto module = take(LoadedStyles::parse(files.at("themes.kumihimo"), "themes.kumihimo", sources));
    const auto styles = take(LoadedStyles::parse(files.at("app.style.kumihimo"), "app.style.kumihimo", sources));
    const auto view = take(LoadedView::parse("import \"app.style.kumihimo\"\nimport \"themes.kumihimo\"\n"
                                             "view V { Column { id: root  style: Panel  Text { text: \"A\" } } }",
                                             "view.kumihimo", sources));
    check(module.themes() == std::vector<std::string>{"Day", "Night"} && view.themes() == module.themes() &&
              check_styles(module).empty(),
          "A theme file must load as a style module and list its themes, for a view that imports it too");
    const auto night = take(module.theme("Night"));
    check(night == take(view.theme("Night")), "A view and a style module must give the same theme");
    const auto literal = [](const Theme& theme, std::string_view name) -> std::optional<ThemeValue> {
        for (const auto& variable : theme.variables)
            if (variable.name == name)
                if (const auto* value = std::get_if<ThemeValue>(&variable.value)) return *value;
        return std::nullopt;
    };
    check(literal(night, "surface") == dark_token_value(WidgetToken::surface) &&
              literal(take(module.theme("Day")), "surface") == default_token_value(WidgetToken::surface),
          "A theme must keep the values of its palette it does not replace");

    const auto sheet = take(styles.sheet());
    PlaceholderTextShaper text;
    Runtime from_view({.viewport = {200, 100}, .text = &text}),
        cpp({.viewport = {200, 100}, .text = &text, .sheet = &sheet});
    const auto button = [] { return Text("A").classes({"probe"}); };
    take(from_view.mount(view));
    take(cpp.mount(Column({button()}).id("root").classes({take(styles.style_class("Panel"))})));
    const auto root = [](Runtime& app) { return app.presentation().styles.front(); };
    for (const auto& [name, background, padding] :
         {std::tuple{"Night", Color{0x10 / 255.f, 0x20 / 255.f, 0x30 / 255.f, 1}, 8.f},
          std::tuple{"Day", Color{0x44 / 255.f, 0x66 / 255.f, 1, 1}, 4.f}}) {
        const auto theme = take(module.theme(name));
        take(from_view.update([&](Change& change) { change.theme(theme); }));
        take(cpp.update([&](Change& change) { change.theme(theme); }));
        check(root(from_view) == root(cpp) && root(cpp).background == background &&
                  root(cpp).padding == Edges{padding, padding, padding, padding},
              "Switching authored themes must restyle a view and a C++ UI alike, a token left out keeping its default");
    }
    // A shadow token, declared or a widget's, and `box_shadow` take a written shadow, a token or none.
    const std::string shadowed = "token lift: shadow = shadow(0 2, 6, #00000080)\n"
                                 "style Up { box_shadow: token(lift)  hover { box_shadow: none } }\n"
                                 "theme Flat { lift: none  elevation_floating: none }\n"
                                 "theme Deep { elevation_raised: shadow(1 -2, 8, rgba(0, 0, 0, 0.25))  "
                                 "elevation_floating: token(elevation_raised) }\n";
    const auto shadows = take(LoadedStyles::parse(shadowed, "shadows.kumihimo"));
    const auto rules = take(shadows.sheet()).rules;
    const std::optional<BoxShadow> lift = BoxShadow{{0, 2}, 6, {0, 0, 0, 0x80 / 255.f}}, none;
    check(rules.size() == 2 && rules[0].variables.size() == 1 && rules[0].variables[0].property == "box_shadow" &&
              rules[0].variables[0].variable == ThemeReference{"lift", ThemeValue{lift}} &&
              rules[1].declarations.box_shadow && !*rules[1].declarations.box_shadow,
          "`box_shadow` must bind a shadow token and take none");
    const auto flat = take(shadows.theme("Flat")), deep = take(shadows.theme("Deep"));
    check(literal(flat, "lift") == ThemeValue{none} && literal(flat, "elevation_floating") == ThemeValue{none} &&
              literal(deep, "elevation_raised") ==
                  ThemeValue{std::optional<BoxShadow>{BoxShadow{{1, -2}, 8, {0, 0, 0, .25f}}}},
          "A theme must give shadow tokens a shadow or none");
    // A Popup takes its shadow from the theme alone, whatever the palette, and no box moves.
    const auto popup_shadow = [&](const Theme* theme) {
        Runtime app({.viewport = {200, 100}, .text = &text, .theme = theme});
        take(app.mount([] {
            return Column(
                       {Text("B").id("anchor"), Popup("anchor", {Text("A")}, {.node = {.id = "popup"}, .open = true})})
                .id("root");
        }));
        const auto inspection = app.inspection();
        for (const auto& element : inspection.elements)
            if (element.id == "popup") return std::pair{element.style.box_shadow, element.geometry->border_box};
        throw std::runtime_error("The popup is missing");
    };
    const auto dark = dark_theme();
    const auto plain = popup_shadow(nullptr), under_dark = popup_shadow(&dark), under_flat = popup_shadow(&flat),
               under_deep = popup_shadow(&deep);
    check(plain.first && ThemeValue{plain.first} == default_token_value(WidgetToken::elevation_floating) &&
              ThemeValue{under_dark.first} == dark_token_value(WidgetToken::elevation_floating) &&
              under_dark.first != plain.first && !under_flat.first && under_deep.first->softness == 8 &&
              plain.second == under_dark.second && plain.second == under_flat.second,
          "A theme must change a floating card's shadow through its token without moving it");
    check(take(format_view("style S{box_shadow:shadow( 0 -2 ,6,rgba(0,0,0,0.5) )}", "s.kumihimo")) ==
              "style S {\n    box_shadow: shadow(0 -2, 6, rgba(0, 0, 0, 0.5))\n}\n",
          "format_view must write a shadow as one call");

    // Aliases resolve through each other: a rule reading `accent` shows the brand color.
    const StyleSheet reads{{{StyleSelector::of_class("probe"), {}, {{"color", {"accent", std::nullopt}}}}}};
    Runtime aliased({.viewport = {200, 100}, .text = &text, .sheet = &reads, .theme = &night});
    take(aliased.mount(Column({button()}).id("root")));
    check(aliased.presentation().styles[1].color == Color{0x10 / 255.f, 0x20 / 255.f, 0x30 / 255.f, 1},
          "A theme's alias of an alias must take the value it ends at");

    const auto rejects = [&](const std::string& body, const char* code, std::string_view at, const char* message) {
        const auto source = "import \"app.style.kumihimo\"\ntoken gap: edges = 1\n" + body;
        const auto loaded = take(LoadedStyles::parse(source, "bad.kumihimo", sources));
        const auto theme = loaded.theme("T");
        const auto checked = check_styles(loaded);
        check(!theme && theme.diagnostics.size() == 1 && checked.size() == 1 &&
                  theme.diagnostics.front().code == code && checked.front().code == code &&
                  theme.diagnostics.front().source &&
                  theme.diagnostics.front().source->location.file == "bad.kumihimo" &&
                  theme.diagnostics.front().byte_offset == source.find(at),
              message);
    };
    rejects("theme T { acent: #FFFFFF }", "view_name", "acent", "A theme must report a token no file declares");
    rejects("theme T { accent: token(missing) }", "view_name", "token(missing)", "A theme must report a missing alias");
    rejects("theme T { accent: 4 }", "view_value", "4 }", "A theme must report a value of another type");
    rejects("theme T { accent: token(inset) }", "view_value", "token(inset)", "A theme must report an alias's type");
    rejects("theme T { control_radius: -1 }", "view_value", "-1", "A theme must report a value no field takes");
    rejects("theme T { elevation_raised: #000000 }", "view_value", "#000000",
            "A theme must report a color as a shadow");
    rejects("theme T { elevation_raised: token(accent) }", "view_value", "token(accent)",
            "A theme must report a color token as a shadow");
    rejects("theme T { gap: 4 }", "view_value", "gap: 4",
            "A theme must report a declaration that retypes a widget token");
    rejects("theme T { brand: #FFFFFF  brand: #000000 }", "view_property", "brand: #000000",
            "A theme must report a token it sets twice");
    rejects("theme T { knob: token(accent)  accent: token(focus)  focus: token(accent) }", "theme_cycle",
            "token(focus)", "A theme must report a cycle once, at a token in it");
    rejects("theme T { accent: token(accent) }", "theme_cycle", "token(accent)", "A theme must report a self alias");
    check(module.theme("Noon").diagnostics.front().code == "view_name", "An unknown theme must be reported");
    const auto syntax = [&](const std::string& source, const char* code, std::size_t at, const char* message) {
        const auto loaded = LoadedStyles::parse(source, "bad.kumihimo", sources);
        check(!loaded && loaded.diagnostics.front().code == code && loaded.diagnostics.front().byte_offset == at,
              message);
    };
    syntax("theme T { elevation_raised: shadow(0 1, -3, #000000) }", "view_value", 40,
           "A softness must not be negative");
    syntax("theme T { elevation_raised: shadow(0 1, 3) }", "view_syntax", 41, "A shadow must have a color");
    syntax("theme T from dusk { }", "view_syntax", 13, "A theme must start from a known palette");
    syntax("theme T { }\ntheme T { }", "view_syntax", 18, "A file must declare a theme once");
    syntax("import \"themes.kumihimo\"\ntheme Day { }", "view_import", 31, "Two files must not declare one theme");
}

// A row's align and its children's align_self written in a view present what their C++ modifiers present.
void alignment_parity() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {320, 160}, .text = &text}), view({.viewport = {320, 160}, .text = &text});
    take(cpp.mount(Row({Text("Name").align_self(AlignSelf::baseline), Column({}).id("mark").width(20).height(10),
                        Column({}).id("rule").width(2).align_self(AlignSelf::stretch),
                        Column({}).id("end").width(20).height(10).align_self(AlignSelf::end)})
                       .id("row")
                       .height(40)
                       .gap(4)
                       .align(Align::center)));
    take(view.mount(take(load(R"view(
view Aligned {
    Row {
        id: row
        height: 40
        gap: 4
        align: center
        Text { text: "Name" align_self: baseline }
        Column { id: mark width: 20 height: 10 }
        Column { id: rule width: 2 align_self: stretch }
        Column { id: end width: 20 height: 10 align_self: end }
    }
}
)view"))));
    same(cpp, view, "A view's align and align_self must present what the C++ modifiers present");
    const auto& elements = view.inspection().elements;
    const auto rect = [&](std::string_view id) {
        return elements[take(resolve_target(view.inspection(), AuthorIdTarget{std::string(id)})).index]
            .geometry->border_box;
    };
    check(rect("mark").origin.y == 15 && rect("rule").size.height == 40 && rect("end").origin.y == 30,
          "Children must take the row's alignment unless they override it");
}

// A Box's style chooses its layout: a wrapping row, a Stack and a Grid, written on an element or in a style, present
// what the same C++ Box declarations present, and Row, Stack and Grid lower to the same nodes as the Box they
// shorten. A shorthand that is given the layout it chooses, a Grid property under its old name and a grid Box without
// tracks are reported.
void box_parity() {
    PlaceholderTextShaper text;
    const auto chip = [](std::string id) { return Column({}).id(std::move(id)).width(120).height(20); };
    const StyleDeclarations cards{.display = Display::grid,
                                  .grid_columns =
                                      std::vector<GridTrack>{GridTrack::fraction(1), GridTrack::fraction(1)},
                                  .grid_auto_rows = std::optional<GridTrack>{GridTrack{}},
                                  .column_gap = 8.f,
                                  .row_gap = 4.f};
    const StyleSheet sheet{{{StyleSelector::of_class("Cards"), cards, {}}}};
    Runtime cpp({.viewport = {320, 240}, .text = &text, .sheet = &sheet}),
        view({.viewport = {320, 240}, .text = &text});
    take(cpp.mount(Box({Box({chip("a"), chip("b"), chip("c")})
                            .id("wrapped")
                            .style({.direction = FlexDirection::row,
                                    .flex_wrap = FlexWrap::wrap,
                                    .align_content = AlignContent::center,
                                    .gap = 4.f})
                            .height(80),
                        Box({Text("Back").id("back"), Text("Front").id("front")})
                            .id("layered")
                            .style({.display = Display::stack})
                            .height(30),
                        Box({chip("one"), chip("two"), chip("three")}).id("cards").classes({"Cards"})})
                       .id("root")));
    take(view.mount(take(Runtime::load_view(R"view(
style Cards {
    display: grid
    grid_columns: 1fr 1fr
    grid_auto_rows: auto
    column_gap: 8
    row_gap: 4
}
view Boxes {
    Box {
        id: root
        Box {
            id: wrapped
            direction: row
            flex_wrap: wrap
            align_content: center
            gap: 4
            height: 80
            Column { id: a width: 120 height: 20 }
            Column { id: b width: 120 height: 20 }
            Column { id: c width: 120 height: 20 }
        }
        Box {
            id: layered
            display: stack
            height: 30
            Text { id: back text: "Back" }
            Text { id: front text: "Front" }
        }
        Box {
            id: cards
            style: Cards
            Column { id: one width: 120 height: 20 }
            Column { id: two width: 120 height: 20 }
            Column { id: three width: 120 height: 20 }
        }
    }
}
)view",
                                            "boxes.kumihimo"))));
    // The view's style is its class rule, after the host's sheet; the C++ side gives the same rule in its sheet, so
    // the class name is the only difference the two compositions may have.
    same(cpp, view, "A view's Box layouts must present what the same C++ Box declarations present");
    const auto rect = [&](std::string_view id) {
        return view.inspection()
            .elements[take(resolve_target(view.inspection(), AuthorIdTarget{std::string(id)})).index]
            .geometry->border_box;
    };
    check(rect("c").origin.y > rect("a").origin.y && rect("b").origin.y == rect("a").origin.y,
          "The wrapping row must break its third child onto a second line");
    check(rect("back").origin == rect("front").origin, "A stack Box must overlap its children");
    check(rect("two").origin.y == rect("one").origin.y && rect("three").origin.y > rect("one").origin.y,
          "A grid Box must place its children in its style's two columns");

    // Row, Stack and Grid lower to the node the Box they shorten lowers to.
    Runtime shorthand({.viewport = {320, 240}, .text = &text}), boxes({.viewport = {320, 240}, .text = &text});
    take(shorthand.mount(
        Column({Row({chip("r")}).id("row"), Stack({chip("s")}).id("stack"),
                Grid({chip("g")})
                    .id("grid")
                    .style({.grid_columns = std::vector<GridTrack>{GridTrack{}}, .grid_auto_rows = GridTrack{}})})
            .id("root")));
    take(boxes.mount(Box({Box({chip("r")}).id("row").style({.direction = FlexDirection::row}),
                          Box({chip("s")}).id("stack").style({.display = Display::stack}),
                          Box({chip("g")})
                              .id("grid")
                              .style({.display = Display::grid,
                                      .grid_columns = std::vector<GridTrack>{GridTrack{}},
                                      .grid_auto_rows = GridTrack{}})})
                         .style({.direction = FlexDirection::column})
                         .id("root")));
    same(shorthand, boxes, "Row, Column, Stack and Grid must present what the Box they shorten presents");

    for (const auto& [source, covered] : std::vector<std::pair<std::string, std::string>>{
             {R"(view V { Row { direction: column } })", "direction: column"},
             {R"(view V { Column { direction: row } })", "direction: row"},
             {R"(view V { Stack { display: grid } })", "display: grid"},
             {R"(view V { Grid { display: stack } })", "display: stack"},
             {R"(view V { Center { justify: start } })", "justify: start"},
             {R"(view V { Center { align: end } })", "align: end"},
         })
        check(reports(load(source), "view_property", source, covered),
              "A shorthand given the layout it chooses must be reported: " + source);
    const std::string old = R"(view V { Grid { columns: auto rows: auto } })";
    const auto renamed = load(old);
    check(reports(renamed, "view_property", old, "columns: auto") &&
              std::any_of(renamed.diagnostics.begin(), renamed.diagnostics.end(),
                          [](const Diagnostic& error) {
                              return error.message.find("`grid_columns` now") != std::string::npos;
                          }),
          "A Grid property under its old name must be reported with its C++ name");
    const std::string styled = "style S { auto_rows: auto }\nview V { Grid { style: S grid_columns: auto } }";
    const auto styled_load = load(styled);
    check(std::any_of(
              styled_load.diagnostics.begin(), styled_load.diagnostics.end(),
              [](const Diagnostic& error) { return error.message.find("`grid_auto_rows` now") != std::string::npos; }),
          "A style's Grid property under its old name must be reported with its C++ name");
    const auto checked = [](const std::string& source) {
        return Result<bool>{std::nullopt, check_view(take(LoadedView::parse(source, "test.kumihimo")))};
    };
    const std::string trackless = R"(view V { input scene: string Box { display: grid Text { text: scene } } })";
    check(reports(checked(trackless), "grid_tracks", trackless, "Box"),
          "check_view must report a grid Box without tracks at the Box");
    check(checked("style S { display: grid grid_columns: auto grid_auto_rows: auto }\n"
                  "view V { input scene: string Box { style: S Text { text: scene } } }")
              .diagnostics.empty(),
          "A grid Box whose style gives its tracks must pass the check");
}

bool mentions(const std::vector<Diagnostic>& diagnostics, std::string_view code, std::string_view text);

// Every property layout reads has one name and meaning in both authoring paths: written on a `.kumihimo` Box or in a
// style under its StyleDeclarations field's name, it presents what the C++ Box given that one declaration presents,
// and it changes the resolved style. Width layouts, written as blocks, have their own parity check below.
void layout_property_parity() {
    PlaceholderTextShaper text;
    using Tracks = std::vector<GridTrack>;
    const auto none = std::numeric_limits<float>::infinity();
    struct Row {
        std::string_view name;
        std::string_view written;
        StyleDeclarations declared;
    };
    const Row rows[] = {
        {"display", "stack", {.display = Display::stack}},
        {"direction", "row", {.direction = FlexDirection::row}},
        {"flex_wrap", "wrap", {.flex_wrap = FlexWrap::wrap}},
        {"align_content", "center", {.align_content = AlignContent::center}},
        {"justify", "center", {.justify = Justify::center}},
        {"align", "center", {.align = Align::center}},
        {"align_self", "end", {.align_self = AlignSelf::end}},
        {"overflow", "clip", {.overflow = Overflow::clip}},
        {"width", "50%", {.width = Dimension::percent(50)}},
        {"height", "40", {.height = Dimension::points(40)}},
        {"min_width", "30", {.min_width = 30.f}},
        {"min_height", "20", {.min_height = 20.f}},
        {"max_width", "200", {.max_width = 200.f}},
        {"max_height", "100", {.max_height = 100.f}},
        {"aspect_ratio", "2", {.aspect_ratio = 2.f}},
        {"margin", "1 2 3 4", {.margin = Edges{1, 2, 3, 4}}},
        {"border", "1", {.border = Edges{1, 1, 1, 1}}},
        {"padding", "4 8", {.padding = Edges{4, 8, 4, 8}}},
        {"gap", "6", {.gap = 6.f}},
        {"grow", "1", {.grow = 1.f}},
        {"shrink", "1", {.shrink = 1.f}},
        {"stack_horizontal", "center", {.stack_horizontal = Align::center}},
        {"stack_vertical", "end", {.stack_vertical = Align::end}},
        {"grid_columns", "clamp(40, 1fr, 120) auto", {.grid_columns = Tracks{GridTrack::fraction(1, 40, 120), {}}}},
        {"grid_rows", "20 1fr", {.grid_rows = Tracks{GridTrack::points(20), GridTrack::fraction(1)}}},
        {"grid_auto_rows",
         "clamp(10, auto, none)",
         {.grid_auto_rows = std::optional<GridTrack>{GridTrack{GridTrack::Kind::automatic, 0, 10, none}}}},
        {"grid_auto_columns", "30", {.grid_auto_columns = std::optional<GridTrack>{GridTrack::points(30)}}},
        {"grid_auto_flow", "dense", {.grid_auto_flow = GridAutoFlow::dense}},
        {"grid_fill_columns",
         "clamp(80, 1fr, 160)",
         {.grid_fill_columns = std::optional<GridTrack>{GridTrack::fraction(1, 80, 160)}}},
        {"column_gap", "5", {.column_gap = 5.f}},
        {"row_gap", "3", {.row_gap = 3.f}},
        {"grid_horizontal", "center", {.grid_horizontal = Align::center}},
        {"grid_vertical", "end", {.grid_vertical = Align::end}},
        {"grid_column_span", "2", {.grid_column_span = std::uint16_t{2}}},
        {"grid_row_span", "3", {.grid_row_span = std::uint16_t{3}}},
        {"grid_column", "1", {.grid_column = std::optional<std::uint16_t>{1}}},
        {"grid_row", "2", {.grid_row = std::optional<std::uint16_t>{2}}},
        {"position", "absolute", {.position = Position::absolute}},
        {"left", "4", {.left = std::optional<float>{4.f}}},
        {"top", "5", {.top = std::optional<float>{5.f}}},
        {"right", "6", {.right = std::optional<float>{6.f}}},
        {"bottom", "7", {.bottom = std::optional<float>{7.f}}},
        {"containing", "positioned", {.containing = Containing::positioned}},
        {"positioned", "true", {.positioned = true}},
        {"z_index", "-2", {.z_index = -2}},
    };
    const auto probe = [](const Runtime& runtime) -> const ResolvedStyle& {
        return runtime.inspection()
            .elements[take(resolve_target(runtime.inspection(), AuthorIdTarget{"probe"})).index]
            .style;
    };
    for (const auto& row : rows) {
        const std::string name(row.name), written(row.written);
        check(find_view_widget("Box") && std::any_of(view_element_properties().begin(), view_element_properties().end(),
                                                     [&](const auto& property) { return property.name == name; }),
              "Every element must list the layout property `" + name + "`");
        const StyleSheet sheet{{{StyleSelector::of_class("S"), row.declared, {}}}};
        Runtime plain({.viewport = {320, 240}, .text = &text}), cpp({.viewport = {320, 240}, .text = &text}),
            styled_cpp({.viewport = {320, 240}, .text = &text, .sheet = &sheet}),
            view({.viewport = {320, 240}, .text = &text}), styled({.viewport = {320, 240}, .text = &text});
        take(plain.mount(Box({Box({}).id("probe")}).id("root")));
        take(cpp.mount(Box({Box({}).id("probe").style(row.declared)}).id("root")));
        take(styled_cpp.mount(Box({Box({}).id("probe").classes({"S"})}).id("root")));
        take(view.mount(take(load("view V { Box { id: root  Box { id: probe  " + name + ": " + written + " } } }"))));
        take(styled.mount(take(Runtime::load_view("style S { " + name + ": " + written +
                                                      " }\nview V { Box { id: root  Box { id: probe  style: S } } }",
                                                  "test.kumihimo"))));
        same(cpp, view, ("A Box's `" + name + "` must present what the C++ declaration presents").c_str());
        same(styled_cpp, styled, ("A style's `" + name + "` must present what the C++ rule presents").c_str());
        check(!(probe(view) == probe(plain)), "`" + name + "` must change the resolved style");
    }

    // `pointer_through` leaves the box itself out of hits, as Props::pointer_through does, and follows a state.
    Runtime through({.viewport = {320, 240}, .text = &text});
    const auto open = through.state("open", true);
    take(through.mount(
        take(Runtime::load_view("view V { input open: bool  Stack { id: root  pointer_through: open  width: 100%  "
                                "height: 100%  Box { id: child  width: 20  height: 20 } } }",
                                "test.kumihimo"))));
    const auto hit = [&](Point at) { return take(hit_test(through.presentation().hit(), at)).target.has_value(); };
    check(hit({5, 5}) && !hit({100, 100}), "A view's pointer_through box must take no hit, unlike its child");
    take(through.update([&](Change& c) { c.set(open, false); }));
    check(hit({100, 100}), "A pointer_through box must take hits again when its value says so");

    // `none` leaves a maximum unbounded, replacing a style's.
    Runtime unbounded({.viewport = {320, 240}, .text = &text});
    take(unbounded.mount(
        take(Runtime::load_view("style S { max_width: 100 max_height: 50 }\n"
                                "view V { Box { id: root  Box { id: probe  style: S  max_width: none } } }",
                                "test.kumihimo"))));
    check(probe(unbounded).max_width == none && probe(unbounded).max_height == 50,
          "`max_width: none` must leave the width unbounded over a style's maximum");

    for (const auto& [source, covered] : std::vector<std::pair<std::string, std::string>>{
             {"view V { Box { grid_columns: clamp(-1, 1fr, 10) } }", "clamp(-1, 1fr, 10)"},
             {"view V { Box { grid_columns: auto clamp(20, 1fr, 10) } }", "clamp(20, 1fr, 10)"},
         })
        check(reports(load(source), "view_value", source, covered),
              "A Grid track whose limits conflict must be reported at its clamp: " + source);
    for (const auto& source :
         {"view V { Box { grid_columns: clamp(10, 1fr) } }", "view V { Box { grid_columns: clamp(10%, 1fr, 20) } }",
          "view V { Box { grid_columns: clamp(10, 1fr, auto) } }"})
        check(mentions(load(source).diagnostics, "view_syntax", "clamp") ||
                  mentions(load(source).diagnostics, "view_syntax", "Grid track"),
              std::string("A malformed clamp must be a syntax error: ") + source);
    check(mentions(load("view V { Box { containing: root } }").diagnostics, "view_value", "parent or positioned"),
          "`containing` must take parent or positioned");
    check(mentions(load("view V { Box { z_index: 1.5 } }").diagnostics, "view_value", "whole number"),
          "`z_index` must take a whole number");
}

// `width_layout` blocks, on an element and in a style, declare the width layouts C++ declares, under the same names:
// a row that stacks as a column below 200 units and becomes a three-column grid from 400, presenting alike at each
// width and rearranging as the window resizes. A misplaced, empty-ranged, foreign or excess block is reported.
void width_layout_parity() {
    PlaceholderTextShaper text;
    const auto chip = [](std::string id) { return Column({}).id(std::move(id)).width(60).height(20); };
    const StyleDeclarations adaptive{
        .direction = FlexDirection::row,
        .gap = 8.f,
        .width_layouts =
            std::vector<WidthLayout>{
                WidthLayout{.below = 200, .direction = FlexDirection::column, .gap = 4.f},
                WidthLayout{.at_least = 400,
                            .display = Display::grid,
                            .column_gap = 8.f,
                            .grid_columns = std::vector<GridTrack>{GridTrack::fraction(1), GridTrack::fraction(1),
                                                                   GridTrack::fraction(1)}}},
        .grid_auto_rows = std::optional<GridTrack>{GridTrack{}}};
    const StyleSheet sheet{{{StyleSelector::of_class("Adaptive"), adaptive, {}}}};
    Runtime cpp({.viewport = {320, 200}, .text = &text}), view({.viewport = {320, 200}, .text = &text}),
        styled_cpp({.viewport = {320, 200}, .text = &text, .sheet = &sheet}),
        styled({.viewport = {320, 200}, .text = &text});
    take(cpp.mount(Box({Box({chip("a"), chip("b"), chip("c")}).id("probe").style(adaptive)}).id("root")));
    take(styled_cpp.mount(Box({Box({chip("a"), chip("b"), chip("c")}).id("probe").classes({"Adaptive"})}).id("root")));
    const std::string body = R"(
    direction: row
    gap: 8
    grid_auto_rows: auto
    width_layout { below: 200  direction: column  gap: 4 }
    width_layout {
        at_least: 400
        display: grid
        grid_columns: 1fr 1fr 1fr
        column_gap: 8
    }
)";
    const std::string chips = R"(
            Column { id: a  width: 60  height: 20 }
            Column { id: b  width: 60  height: 20 }
            Column { id: c  width: 60  height: 20 }
)";
    const std::string close = "        }\n    }\n}\n";
    take(view.mount(take(Runtime::load_view(
        "view V {\n    Box {\n        id: root\n        Box {\n            id: probe\n" + body + chips + close,
        "test.kumihimo"))));
    take(styled.mount(take(Runtime::load_view("style Adaptive {" + body +
                                                  "}\nview V {\n    Box {\n        id: root\n        Box {\n"
                                                  "            id: probe\n            style: Adaptive\n" +
                                                  chips + close,
                                              "test.kumihimo"))));
    const auto rect = [](const Runtime& runtime, std::string_view id) {
        return runtime.inspection()
            .elements[take(resolve_target(runtime.inspection(), AuthorIdTarget{std::string(id)})).index]
            .geometry->border_box;
    };
    for (const float width : {320.f, 150.f, 480.f}) {
        for (auto* runtime : {&cpp, &view, &styled_cpp, &styled}) take(runtime->resize({width, 200}));
        const auto at = std::to_string(int(width));
        same(cpp, view, ("A Box's width layouts must present what C++ presents at " + at).c_str());
        same(styled_cpp, styled, ("A style's width layouts must present what C++ presents at " + at).c_str());
        const auto a = rect(view, "a"), b = rect(view, "b"), c = rect(view, "c");
        if (width == 150.f)
            check(b.origin.x == a.origin.x && b.origin.y == a.origin.y + 24, "Below 200 the row must stack by 4");
        else if (width == 320.f)
            check(b.origin.y == a.origin.y && b.origin.x == a.origin.x + 68, "From 200 the row must keep its gap");
        else
            check(b.origin.y == a.origin.y && c.origin.y == a.origin.y && b.origin.x - a.origin.x > 140,
                  "From 400 the box must be a three-column grid");
    }

    for (const auto& [source, covered] : std::vector<std::pair<std::string, std::string>>{
             {"view V { Box { width_layout { at_least: 200  below: 100 } } }", "width_layout"},
             {"view V { Box { width_layout { display: none } } }", "width_layout"},
             {"view V { Box { width_layout { at_least: -1 } } }", "width_layout"},
         })
        check(reports(load(source), "view_value", source, covered),
              "A width layout with an empty range or no display must be reported: " + source);
    for (const auto& [source, covered] : std::vector<std::pair<std::string, std::string>>{
             {"view V { Box { width_layout { padding: 4 } } }", "padding: 4"},
             {"view V { Box { width_layout { gap: 1  gap: 2 } } }", "gap: 2"},
             {R"(view V { Box { width_layout { Text { text: "x" } } } })", R"(Text { text: "x" })"},
             {"view V { Box { if true { width_layout { gap: 2 } } } }", "width_layout { gap: 2 }"},
         })
        check(reports(load(source), "view_property", source, covered),
              "A misplaced or foreign width layout property must be reported: " + source);
    std::string many = "view V { Box { ";
    for (int i = 0; i < 17; ++i) many += "width_layout { at_least: " + std::to_string(i * 10) + " } ";
    many += "} }";
    check(mentions(load(many).diagnostics, "view_property", "at most 16"), "A 17th width layout must be reported");
    check(mentions(take(Runtime::load_view("token g: number = 4\nstyle S { width_layout { gap: token(g) } }\n"
                                           "view V { Box { style: S } }",
                                           "test.kumihimo"))
                       .sheet()
                       .diagnostics,
                   "view_value", "takes no token"),
          "A token in a width layout must be reported");
    check(load(R"(view V { Text { text: "a"  width_layout { below: 100 } } })").diagnostics.empty(),
          "A kind that holds no children still takes width layouts");
}

// Justify, opacity, composition, backdrop blur and antialiasing, written in a style or on an element, present what
// the same declarations present from C++.
void composition_parity() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {320, 160}, .text = &text}), view({.viewport = {320, 160}, .text = &text});
    const StyleDeclarations glass{.opacity = .7f,
                                  .background = Color{1, 1, 1, .25f},
                                  .corner_radius = 6.f,
                                  .composition = Composition::layer,
                                  .backdrop_blur = 6.f,
                                  .blur = 1.5f,
                                  .background_antialias = true};
    const StyleDeclarations pill{.opacity = .5f, .composition = Composition::direct, .background_antialias = false};
    take(cpp.mount(Column({Column({Text("Faded")}).id("glass").width(80).height(30).style(glass),
                           Column({}).id("pill").width(20).height(10).style(pill)})
                       .id("screen")
                       .justify(Justify::center)));
    take(view.mount(take(Runtime::load_view(R"view(
style Glass {
    opacity: 0.7
    background: rgba(1, 1, 1, 0.25)
    corner_radius: 6
    composition: layer
    backdrop_blur: 6
    blur: 1.5
    antialias: true
}
view Faded {
    Column {
        id: screen
        justify: center
        Column { id: glass  style: Glass  width: 80  height: 30  Text { text: "Faded" } }
        Column { id: pill  width: 20  height: 10  opacity: 0.5  composition: direct  antialias: false }
    }
}
)view",
                                            "faded.kumihimo"))));
    same(cpp, view,
         "A view's justify, opacity, composition, backdrop blur and antialiasing must present what C++ declares");
    const auto& elements = view.inspection().elements;
    const auto& glassed = elements[take(resolve_target(view.inspection(), AuthorIdTarget{"glass"})).index];
    check(glassed.geometry->border_box.origin.y == 60 && glassed.style.composition == Composition::layer &&
              glassed.style.backdrop_blur == 6 && glassed.style.blur == 1.5f && glassed.style.background_antialias,
          "The style must center the column's children and give the glass its layer, blur and smooth edges");
}

// A width or height written as a percentage presents what Dimension::percent presents.
void percent_parity() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {320, 160}, .text = &text}), view({.viewport = {320, 160}, .text = &text});
    take(cpp.mount(Column({Column({}).id("half").width(Dimension::percent(50)).height(Dimension::percent(25))})
                       .id("frame")
                       .width(200)
                       .height(80)));
    take(view.mount(take(load(R"view(
view Sized {
    Column {
        id: frame
        width: 200
        height: 80
        Column { id: half width: 50% height: 25% }
    }
}
)view"))));
    same(cpp, view, "A view's percentages must present what Dimension::percent presents");
    const auto index = take(resolve_target(view.inspection(), AuthorIdTarget{"half"})).index;
    check(view.inspection().elements[index].geometry->border_box.size == Size{100, 20},
          "A view's percentage must resolve against its parent");
}

// Intrinsic widths written in a view present what the Dimension kinds present.
void intrinsic_parity() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {320, 160}, .text = &text}), view({.viewport = {320, 160}, .text = &text});
    take(cpp.mount(Column({Text("abcd").id("most").width(Dimension::max_content()),
                           Text("abcd").id("least").width(Dimension::min_content()),
                           Text("abcd").id("fit").width(Dimension::fit_content())})
                       .id("frame")));
    take(view.mount(take(load(R"view(
view Intrinsic {
    Column {
        id: frame
        Text { id: most text: "abcd" width: max_content }
        Text { id: least text: "abcd" width: min_content }
        Text { id: fit text: "abcd" width: fit_content }
    }
}
)view"))));
    same(cpp, view, "A view's intrinsic widths must present what the Dimension kinds present");
    const auto width = [&](const char* id) {
        const auto index = take(resolve_target(view.inspection(), AuthorIdTarget{id})).index;
        return view.inspection().elements[index].geometry->border_box.size.width;
    };
    check(width("most") == 32 && width("least") == 8 && width("fit") == 32,
          "A view's intrinsic widths must size the text without stretching");
}

// An aspect ratio written in a view presents what the C++ modifier presents.
void aspect_ratio_parity() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {320, 160}, .text = &text}), view({.viewport = {320, 160}, .text = &text});
    take(cpp.mount(Column({Column({}).id("wide").aspect_ratio(4)}).id("frame").width(200)));
    take(view.mount(take(load(R"view(
view Ratio {
    Column {
        id: frame
        width: 200
        Column { id: wide aspect_ratio: 4 }
    }
}
)view"))));
    same(cpp, view, "A view's aspect ratio must present what the C++ modifier presents");
    const auto index = take(resolve_target(view.inspection(), AuthorIdTarget{"wide"})).index;
    check(view.inspection().elements[index].geometry->border_box.size == Size{200, 50},
          "A view's aspect ratio must give the height from the stretched width");
}

// `font: <name>` selects the FontId the host registered under that name, as the C++ style does.
void fonts() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {320, 160}, .text = &text}), view({.viewport = {320, 160}, .text = &text});
    take(cpp.mount(Column({Text("Ready").id("title").style({.text = {.font = FontId{3}}}),
                           Text("16.67 ms").id("timing").style({.text = {.font = FontId{4}, .size = 13.0f}})})
                       .id("frame")));
    view.font("ui", FontId{3});
    view.font("mono", FontId{4});
    const auto source = R"view(
component Timing {
    prop face: string
    Text { id: timing text: "16.67 ms" font: face font_size: 13 }
}
view Fonts {
    Column {
        id: frame
        Text { id: title text: "Ready" font: ui }
        Timing { face: "mono" }
    }
}
)view";
    take(view.mount(take(Runtime::load_view(source, "fonts.kumihimo"))));
    same(cpp, view, "A view's font must present what the C++ style presents");
    const auto font_of = [](const Runtime& runtime, std::string_view id) {
        const auto& inspection = runtime.inspection();
        return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index]
            .style.text.font;
    };
    check(font_of(view, "title") == FontId{3} && font_of(view, "timing") == FontId{4},
          "A view's font names must resolve to the registered FontIds");

    // What the view binds hides the runtime's font of that name.
    Runtime bound({.viewport = {320, 160}, .text = &text});
    bound.font("ui", FontId{3});
    bound.font("mono", FontId{4});
    auto loaded = take(Runtime::load_view(source, "fonts.kumihimo"));
    loaded.font("ui", FontId{7});
    take(bound.mount(loaded));
    check(font_of(bound, "title") == FontId{7}, "A view's own font must take precedence over the runtime's");

    // A name the host did not register is reported where the view writes it, not replaced by the default font.
    const std::string missing = "view V { Text { text: \"A\" font: serif } }";
    check(reports(load(missing, ViewScope().font("ui", FontId{3})), "view_name", missing, "serif"),
          "An unregistered font must be reported at its name");
    const std::string numeric = "view V { Text { text: \"A\" font: 3 } }";
    check(reports(load(numeric), "view_value", numeric, "3"), "A font must be a name, not a FontId");
    // check_view has no host, so it leaves font names unchecked.
    const auto checked = take(
        LoadedView::parse("view V { input caption: string\n Text { text: caption font: serif } }", "test.kumihimo"));
    check(checked.declares_interface() && check_view(checked).empty(), "check_view must not report a host font");
}

// `font_role: <role>` names the theme font role the C++ font_role modifier names, whatever the property order.
void font_roles() {
    PlaceholderTextShaper text;
    Theme theme;
    set_font_roles(theme, default_font_roles(FontId{2}, FontId{3}));
    Runtime cpp({.viewport = {320, 160}, .text = &text, .theme = &theme}),
        view({.viewport = {320, 160}, .text = &text, .theme = &theme});
    take(cpp.mount(Column({Text("Settings").id("title").classes({"title"}).font_role(FontRole::heading),
                           Text("16.67 ms").id("timing").font_role(FontRole::numeric).font_size(15)})
                       .id("frame")));
    take(view.mount(take(Runtime::load_view(R"view(
view Roles {
    Column {
        id: frame
        Text { id: title font_role: heading classes: "title" text: "Settings" }
        Text { id: timing text: "16.67 ms" font_role: numeric font_size: 15 }
    }
}
)view",
                                            "roles.kumihimo"))));
    same(cpp, view, "A view's font role must present what the C++ modifier presents");
    const auto element = [&](std::string_view id) -> const InspectionElement& {
        const auto& inspection = view.inspection();
        return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index];
    };
    check(element("title").style.text == TextStyle{FontId{2}, 18, std::nullopt, 600},
          "A role must give its theme font, size and weight");
    check(element("timing").style.text == TextStyle{FontId{3}, 15, std::nullopt, 400},
          "An element's own font size must replace its role's");

    // The role lowers as its class after the element's classes, once; a later role replaces an earlier one.
    Session session;
    const auto lowered =
        take(session.lower(Column({Text("A").id("a").classes({"font-caption"}).font_role(FontRole::caption),
                                   Text("B").id("b").font_role(FontRole::ui).font_role(FontRole::mono)})
                               .id("root")));
    const auto& children = lowered.document.root.children;
    check(children[0].classes == std::vector<std::string>{"font-caption"} &&
              children[1].classes == std::vector<std::string>{"font-mono"},
          "A role must lower as one class, the last role named");

    const std::string unknown = "view V { Text { text: \"A\" font_role: body } }";
    check(reports(load(unknown), "view_value", unknown, "body"), "An undeclared role must be reported at its word");
    const std::string quoted = "view V { Text { text: \"A\" font_role: \"heading\" } }";
    check(reports(load(quoted), "view_value", quoted, "\"heading\""), "A role must be a bare word");
}

void diagnostics() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 160}, .text = &text});
    const auto on = app.state("on", false);
    const auto name = app.state("name", std::string("Ada"));
    const auto count = app.state("count", 1);
    int pressed = 0;
    const auto press = take(app.command(Command("app.press", "Press").run([&](Change&) { ++pressed; })));
    const auto scope = ViewScope().state("on", on).state("name", name).state("count", count).command(press);
    const auto expect = [&](std::string_view source, std::string_view code, std::string_view covered,
                            const char* message) {
        check(reports(load(source, scope), code, source, covered), message);
    };

    expect("view V { Column { gap: 1 } } extra", "view_syntax", "extra", "Trailing text must be a syntax error");
    expect("view V { Column { gap 1 } }", "view_syntax", "1", "A property without `:` must be a syntax error");
    expect("view V { Text { text: \"open } }", "view_syntax", "\"open } }",
           "An unterminated string must be a syntax error");
    expect("view V { Column { background: #12345 } }", "view_syntax", "#12345", "A short color must be rejected");
    expect("component V { Column {} }", "view_syntax", "component", "A source must start with a view");
    expect("view V { Grille { } }", "view_kind", "Grille { }", "An unknown kind must be rejected at its span");
    expect("view V { Column { spacing: 4 } }", "view_property", "spacing: 4", "An unknown property must be rejected");
    expect("view V { Column { gap: 1 gap: 2 } }", "view_property", "gap: 2", "A repeated property must be rejected");
    expect("view V { Text { } }", "view_property", "Text { }", "A Text without text must be rejected");
    expect("view V { Text { text: \"a\" Text { text: \"b\" } } }", "view_property", "Text { text: \"b\" }",
           "A Text must hold no children");
    expect("view V { Column { padding: 1 2 3 } }", "view_value", "1 2 3", "Three paddings must be rejected");
    expect("view V { Column { background: rgb(1, 2, 0) } }", "view_value", "2",
           "A color channel past 1 must be rejected");
    expect("view V { Text { text: missing } }", "view_name", "missing", "An unknown name must be rejected");
    expect("view V { Text { text: count } }", "view_name", "count", "A text must not read an int state");
    expect("view V { Checkbox { id: c label: \"C\" checked: bind(name) } }", "view_name", "bind(name)",
           "`checked` must bind a bool state");
    expect("view V { Checkbox { id: c label: \"C\" checked: on } }", "view_value", "on",
           "`checked` must be bound, not read");
    expect("view V { Button { label: \"Go\" on activate: app.missing } }", "view_name", "app.missing",
           "An unregistered command must be rejected");
    expect("view V { Button { label: \"Go\" on press: app.press } }", "view_property", "on press: app.press",
           "An event other than activate must be rejected");
    expect("view V { Text { text: \"a\" \"b\" } }", "view_value", "\"a\" \"b\"", "A text must be one string");
    expect("view V { Column { classes: control } }", "view_value", "control", "Classes must be strings");
    expect("view V { Row { align: middle } }", "view_value", "middle", "An unknown alignment must be rejected");
    expect("view V { Column { gap: 50% } }", "view_value", "50%", "Only sizes must take a percentage");
    expect("view V { Column { aspect_ratio: \"wide\" } }", "view_value", "\"wide\"",
           "An aspect ratio must be a number");
    expect("view V { Column { padding: 4 50% } }", "view_syntax", "50%", "A percentage must stand alone");
    expect("view V { Row { Column { align_self: \"end\" } } }", "view_value", "\"end\"",
           "An alignment must be a bare keyword");
    expect("view V { Column { justify: stretch } }", "view_value", "stretch", "Justify must not take stretch");
    expect("view V { Column { opacity: 1.5 } }", "view_value", "1.5", "An opacity must be at most 1");
    expect("view V { Column { composition: group } }", "view_value", "group",
           "An unknown composition must be rejected");
    expect("view V { Column { backdrop_blur: 65 } }", "view_value", "65", "A backdrop blur must be at most 64");
    expect("view V { Column { blur: -1 } }", "view_value", "-1", "A blur must be at least 0");
    expect("view V { Column { antialias: \"yes\" } }", "view_value", "\"yes\"", "Antialiasing must be a bool");
    expect("view V { Option { key: a label: \"A\" } }", "view_kind", "Option { key: a label: \"A\" }",
           "An Option outside a Dropdown or ComboBox must be rejected");
    expect("view V { Tabs { id: t label: \"T\" selected: bind(name) Text { text: \"x\" } } }", "view_kind",
           "Text { text: \"x\" }", "Tabs must hold only Tab elements");
    expect("view V { Column { Tabs { id: t label: \"T\" selected: bind(name) Tab { key: a } } } }", "view_property",
           "Tab { key: a }", "A Tab without a label must be rejected");
    expect("view V { Dropdown { id: d label: count selected: bind(name) open: bind(on) } }", "view_name", "count",
           "A Dropdown's label must be a string");
    expect("view V { TextInput { id: t label: \"T\" value: bind(name) } }", "view_name", "bind(name)",
           "A TextInput must bind a text edit state");
    expect("view V { Slider { id: s label: \"S\" value: bind(name) } }", "view_name", "bind(name)",
           "A Slider must bind an int, float or double state");
    expect("view V { Slider { id: s label: \"S\" value: bind(count) step: 0.5 } }", "view_value", "0.5",
           "An integer Slider's step must be whole");
    expect("view V { HorizontalSplitPane { id: s size: bind(count) Column { } Column { } } }", "view_name",
           "bind(count)", "A SplitPane must bind a float state");
    expect("view V { Column { VerticalSplitPane { id: s size: bind(count) Column { } } } }", "view_property",
           "VerticalSplitPane { id: s size: bind(count) Column { } }", "A SplitPane must hold two panes");
    expect(
        "view V { ComboBox { id: c label: \"C\" selected: bind(name) open: bind(on) Option { key: a label: \"A\" } } }",
        "view_property",
        "ComboBox { id: c label: \"C\" selected: bind(name) open: bind(on) Option { key: a label: \"A\" } }",
        "A ComboBox's list needs a root that holds children");

    // Every problem in the composition is reported, not only the first.
    const std::string several = "view V { Column { spacing: 4 Text { text: missing } } }";
    const auto many = load(several, scope);
    check(reports(many, "view_property", several, "spacing: 4") && reports(many, "view_name", several, "missing"),
          "Composition problems must all be reported");

    std::string deep = "view V { ";
    for (std::size_t i = 0; i <= max_document_depth; ++i) deep += "Column { ";
    check(has(load(deep, scope).diagnostics, "view_depth", ""), "Nesting past the document depth must be rejected");
    check(has(load(std::string(1u << 20, ' ') + " ", scope).diagnostics, "view_size", ""),
          "A source over 1 MiB must be rejected");

    // A view composes ordinary elements: a string state reads as text, and a Button requests its command.
    const std::string button = "view V { Column { Text { id: greeting text: name } Button { id: go label: \"Go\" "
                               "on activate: app.press } } }";
    take(app.mount(take(load(button, scope))));
    check(take(app.semantic("greeting")).name == "Ada" && take(app.activate("go")).executions.size() == 1 &&
              pressed == 1,
          "A view's Text must read a string state and its Button must request the command");

    // A rejection while the runtime lowers the view names the element's span in the view.
    const std::string unnamed = "view V { Column { Checkbox { label: \"C\" checked: bind(on) } } }";
    Runtime other({.viewport = {320, 160}, .text = &text});
    const auto flag = other.state("on", false);
    const auto mounted = other.mount(take(load(unnamed, ViewScope().state("on", flag))));
    bool located = false;
    for (const auto& error : mounted.diagnostics)
        if (error.source && error.source->location.file == "test.kumihimo") {
            const auto& span = error.source->location.span;
            located = unnamed.substr(span.begin, span.end - span.begin).starts_with("Checkbox {");
        }
    check(!mounted && located, "A lowering rejection must name the view's span");
}

// A loaded view's names resolve when it is mounted: to what the view binds, else to the runtime's own.
void runtime_names() {
    PlaceholderTextShaper text;
    const std::string source = "view Names { Column { Text { id: label text: caption } Checkbox { id: flag label: "
                               "\"Flag\" checked: bind(on) } Button { id: go label: \"Go\" on activate: app.go } } }";
    {
        // The runtime's names: a state created after loading, a computed text and a command by its ID.
        Runtime app({.viewport = {320, 160}, .text = &text});
        const auto view = take(Runtime::load_view(source, "names.kumihimo"));
        const auto on = app.state("on", false);
        const auto caption = app.computed("caption", [on] { return std::string(on.read() ? "On" : "Off"); });
        int pressed = 0;
        (void)take(app.command(Command("app.go", "Go").run([&](Change&) { ++pressed; })));
        take(app.mount(view));
        (void)take(app.activate("flag"));
        (void)take(app.activate("go"));
        check(on.read() && take(app.semantic("label")).name == "On" && pressed == 1,
              "A view's names must resolve to the runtime's state, computed value and command");
        check(has(app.mount(view).diagnostics, "runtime_mounted", ""), "A second mount must be rejected");
    }
    {
        // What the view binds hides the runtime's names, and a command can take a name of the view's own.
        Runtime app({.viewport = {320, 160}, .text = &text});
        const auto on = app.state("on", false);
        const auto other = app.state("other", false);
        (void)app.state("caption", std::string("Runtime"));
        int pressed = 0;
        const auto press = take(app.command(Command("app.press", "Press").run([&](Change&) { ++pressed; })));
        // `on activate: apply` names the command the view binds under its own name.
        auto applied = source;
        applied.replace(applied.find("app.go"), 6, "apply");
        auto view = take(Runtime::load_view(applied, "names.kumihimo"));
        view.bind("on", other).value("caption", Value<std::string>("Bound")).command("apply", press);
        take(app.mount(view));
        (void)take(app.activate("flag"));
        (void)take(app.activate("go"));
        check(!on.read() && other.read() && take(app.semantic("label")).name == "Bound" && pressed == 1,
              "A view's own bindings must take precedence over the runtime's names");
    }
    {
        // A text the view binds under a name hides the runtime's bool state of that name, whatever its kind.
        Runtime app({.viewport = {320, 160}, .text = &text});
        (void)app.state("on", false);
        (void)app.state("caption", std::string("Caption"));
        (void)take(app.command(Command("app.go", "Go")));
        auto view = take(Runtime::load_view(source, "names.kumihimo"));
        view.value("on", Value<std::string>("shadow"));
        check(has(app.mount(view).diagnostics, "view_name", ""),
              "A value the view binds must hide a state of the same name");
    }
    {
        // Names are checked with their types, every problem is reported, and nothing is mounted.
        Runtime app({.viewport = {320, 160}, .text = &text});
        (void)app.state("on", 0);
        (void)app.state("caption", false);
        const auto view = take(Runtime::load_view(source, "names.kumihimo"));
        const auto rejected = app.mount(view);
        const auto located = [&](std::string_view covered) {
            for (const auto& error : rejected.diagnostics) {
                if (error.code != "view_name" || !error.source) continue;
                const auto& span = error.source->location.span;
                if (source.substr(span.begin, span.end - span.begin) == covered) return true;
            }
            return false;
        };
        check(!rejected && located("caption") && located("bind(on)") && located("app.go"),
              "Names of the wrong type or missing from the runtime must be rejected at their spans");
        auto fixed = view;
        const auto flag = app.state("flag", false);
        (void)take(app.command(Command("app.go", "Go")));
        fixed.bind("on", flag).value("caption", Value<std::string>("Fixed"));
        take(app.mount(fixed));
        check(take(app.semantic("label")).name == "Fixed" && take(app.activate("go")).executions.size() == 1,
              "A rejected view must leave the runtime unmounted");
    }
    check(has(Runtime::load_view("view V { Column { gap 1 } }", "names.kumihimo").diagnostics, "view_syntax", ""),
          "Loading must report syntax errors before any name is bound");
}
// A mounted view reloaded after its source was edited: an accepted edit keeps the states, focus and requested scroll
// offsets by author ID and is composed from then on; a rejected one keeps the accepted view and presentation.
void reload() {
    PlaceholderTextShaper text;
    const std::string original = R"(view Edited {
    ScrollView {
        id: form
        height: 80
        Column {
            Text { id: title  text: "Before"  height: 40 }
            Checkbox { id: first  label: "First"  checked: bind(first)  height: 40 }
            Checkbox { id: second  label: "Second"  checked: bind(second)  height: 40 }
            Checkbox { id: third  label: "Third"  checked: bind(third)  height: 40 }
            if first { Text { id: shown  text: "First is on" } }
        }
    }
})";
    // The original source with each `from` replaced by its `to`.
    const auto edited = [&](std::vector<std::pair<std::string_view, std::string_view>> edits) {
        auto source = original;
        for (const auto& [from, to] : edits) source.replace(source.find(from), from.size(), to);
        return take(Runtime::load_view(source, "edited.kumihimo"));
    };
    {
        Runtime app({.viewport = {320, 200}, .text = &text});
        check(
            has(app.reload(take(Runtime::load_view(original, "edited.kumihimo"))).diagnostics, "runtime_unmounted", ""),
            "Reloading before mount must be rejected");
    }
    Runtime app({.viewport = {320, 200}, .text = &text});
    const auto first = app.state("first", false);
    const auto third = app.state("third", false);
    (void)app.state("second", false);
    take(app.mount(take(Runtime::load_view(original, "edited.kumihimo"))));
    check(app.record().empty(), "Recording must start");
    // The host focuses the last Checkbox, which scrolls the form, and turns the first on.
    (void)take(app.update([&](Change& change) {
        change.focus("third");
        change.set(first, true);
    }));
    const auto scrolled = app.scroll("form")->geometry.offset;
    check(app.focused() == "third" && scrolled.y > 0 && app.semantic("shown"), "The form must scroll to its focus");

    // An accepted edit: new text, a new bound control and the conditional kept.
    const auto fourth = app.state("fourth", false);
    const auto accepted = app.reload(
        edited({{"\"Before\"", "\"After\""},
                {"if first", "Checkbox { id: fourth  label: \"Fourth\"  checked: bind(fourth) }\nif first"}}));
    check(accepted && accepted.value->replaced && take(app.semantic("title")).name == "After" &&
              app.focused() == "third" && app.scroll("form")->geometry.offset == scrolled && first.read() &&
              app.semantic("shown"),
          "An accepted reload must keep the states, focus and scroll offsets by author ID");
    (void)take(app.activate("fourth"));
    check(fourth.read(), "A control the reloaded view shows first must bring its generated command");
    // Later replacements compose the reloaded view.
    (void)take(app.update([&](Change& change) { change.set(first, false); }));
    check(!app.semantic("shown") && take(app.semantic("title")).name == "After",
          "A replacement after a reload must compose the reloaded view");
    const auto frame = app.frame();
    const auto requested = app.scroll("form")->geometry.offset;

    // Rejected edits: a missing name, and a control that lowering rejects. The view accepted last stays.
    const auto missing = app.reload(edited({{"bind(second)", "bind(missing)"}}));
    const auto named = std::any_of(missing.diagnostics.begin(), missing.diagnostics.end(), [](const auto& error) {
        return error.code == "view_name" && error.source && error.source->location.file == "edited.kumihimo";
    });
    const auto unnamed = app.reload(edited({{"Checkbox { id: second  ", "Checkbox { "}}));
    const auto located = std::any_of(unnamed.diagnostics.begin(), unnamed.diagnostics.end(), [](const auto& error) {
        return error.source && error.source->location.file == "edited.kumihimo";
    });
    check(!missing && named && !unnamed && located && app.frame() == frame && app.focused() == "third" &&
              app.scroll("form")->geometry.offset == requested && !first.read(),
          "A rejected reload must keep the accepted presentation, focus and offsets, with located diagnostics");
    (void)take(app.update([&](Change& change) { change.set(first, true); }));
    (void)take(app.activate("third"));
    check(third.read() && app.semantic("shown") && take(app.semantic("title")).name == "After" &&
              app.semantic("fourth"),
          "After a rejected reload the accepted view must keep composing and taking input");

    // An edit that removes the focused control is accepted like any replacement without it.
    check(app.reload(edited({{"Checkbox { id: third  label: \"Third\"  checked: bind(third)  height: 40 }", ""}})) &&
              !app.semantic("third") && take(app.semantic("title")).name == "Before" && app.focused() != "third",
          "A reload that removes the focused control must be accepted and move focus");
    // Playback reaches every presentation the reloads accepted.
    const auto played = take(play_replay(take(app.recording()), text));
    check(played.generations.back().paint == app.frame(), "Replay must reach the reloaded presentation");
}
// `for` over records reads each record's fields as `<item>.<field>`, and `key` tells the repeated elements apart:
// reordering the records keeps focus and the scroll offset with the row whose author ID the key builds.
void records() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 200}, .text = &text});
    const auto row = [](std::string id, std::string label, bool done, double size) {
        return ViewRecord{{"id", std::move(id)}, {"label", std::move(label)}, {"done", done}, {"size", size}};
    };
    const auto rows = app.state("rows", std::vector<ViewRecord>{row("a", "Alpha", false, 1), row("b", "Beta", true, 2),
                                                                row("c", "Gamma", false, 3)});
    const auto total = app.computed("total", [rows] { return std::to_string(rows.read().size()) + " rows"; });
    std::vector<std::string> opened;
    for (const std::string id : {"a", "b", "c", "d"})
        (void)take(
            app.command(Command("app.open." + id, "Open " + id).run([&, id](Change&) { opened.push_back(id); })));
    const std::string source = R"(view Rows {
    Column {
        Text { id: total  text: total }
        ScrollView {
            id: list
            height: 80
            for row in rows {
                Row {
                    key: row.id
                    id: "row-" + row.id
                    height: 40
                    Text { id: "label-" + row.id  text: row.label }
                    if row.done { Text { id: "done-" + row.id  text: "done" } }
                    Button { id: "open-" + row.id  label: "Open " + row.label  on activate: "app.open." + row.id }
                }
                Text { key: row.size  id: "size-" + row.id  text: "size" }
            }
        }
    }
})";
    take(app.mount(take(Runtime::load_view(source, "rows.kumihimo"))));
    (void)take(app.activate("open-b"));
    check(take(app.semantic("label-a")).name == "Alpha" && take(app.semantic("open-b")).name == "Open Beta" &&
              app.semantic("done-b") && !app.semantic("done-a") && take(app.semantic("total")).name == "3 rows" &&
              opened == std::vector<std::string>{"b"},
          "`for` over records must read each record's string, bool and number fields");

    // Focus the last row, which scrolls the list, then reverse the records: focus and the offset stay with their
    // author IDs, and the rows present in the new order.
    (void)take(app.update([&](Change& change) { change.focus("open-c"); }));
    const auto scrolled = app.scroll("list")->geometry.offset;
    const auto y = [&](std::string_view id) {
        const auto& elements = app.inspection().elements;
        return elements[take(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)})).index]
            .geometry->border_box.origin.y;
    };
    check(scrolled.y > 0 && y("row-a") < y("row-c"), "Focusing the last row must scroll the list");
    (void)take(app.update([&](Change& change) {
        change.set(rows, std::vector<ViewRecord>{row("c", "Gamma", false, 3), row("b", "Beta", true, 2),
                                                 row("a", "Alpha", false, 1)});
    }));
    check(app.focused() == "open-c" && y("row-c") < y("row-a") && take(app.semantic("label-c")).name == "Gamma",
          "Reordering records must keep focus with the keyed row's author ID");
    // A record that leaves takes its row with it, and one that comes back is a new row.
    (void)take(app.update([&](Change& change) {
        change.set(rows, std::vector<ViewRecord>{row("b", "Beta", true, 2), row("d", "Delta", false, 4)});
    }));
    check(!app.semantic("row-c") && app.focused() != "open-c" && take(app.semantic("total")).name == "2 rows" &&
              take(app.semantic("label-d")).name == "Delta",
          "Removing the focused record must remove its row and move focus");
    (void)take(app.activate("open-d"));
    check(opened == std::vector<std::string>{"b", "d"}, "A new record's row must request its own command");

    // A key that repeats rejects the replacement with its located diagnostic and keeps the presentation.
    const auto frame = app.frame();
    const auto repeated = app.update([&](Change& change) {
        change.set(rows, std::vector<ViewRecord>{row("b", "Beta", true, 2), row("b", "Bis", false, 5)});
    });
    const auto located = std::any_of(repeated.diagnostics.begin(), repeated.diagnostics.end(), [&](const auto& error) {
        if (error.code != "view_value" || !error.source || error.source->location.file != "rows.kumihimo") return false;
        const auto& span = error.source->location.span;
        return source.substr(span.begin, span.end - span.begin) == "row.id";
    });
    check(!repeated && located && app.frame() == frame && take(app.semantic("label-d")).name == "Delta",
          "Records whose keys repeat must be rejected at the key and keep the presentation");

    // A view can bind records of its own, and keys may repeat across different `for`s.
    auto view = take(Runtime::load_view(R"(view Own {
    Column {
        for item in mine { Text { key: item.name  id: "first-" + item.name  text: item.name } }
        for item in mine { Text { key: item.name  id: "second-" + item.name  text: item.name } }
    }
})",
                                        "own.kumihimo"));
    view.list("mine", Value<std::vector<ViewRecord>>({{{"name", std::string("x")}}, {{"name", std::string("y")}}}));
    Runtime own({.viewport = {320, 160}, .text = &text});
    take(own.mount(view));
    check(take(own.semantic("first-y")).name == "y" && take(own.semantic("second-x")).name == "x",
          "A view must compose records it binds itself, and keys may repeat across `for`s");
}

// Records' fields and keys are checked where they are written.
void record_diagnostics() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 160}, .text = &text});
    const auto rows = app.state("rows", std::vector<ViewRecord>{{{"id", std::string("a")}, {"done", false}},
                                                                {{"id", std::string("b")}, {"done", true}}});
    const auto items = app.state("items", std::vector<std::string>{"a", "b"});
    const auto scope = ViewScope().list("rows", rows).list("items", items);
    const auto expect = [&](std::string_view source, std::string_view code, std::string_view covered,
                            const char* message) {
        check(reports(load(source, scope), code, source, covered), message);
    };
    expect("view V { Column { for r in rows { Text { text: r.id } } } }", "view_property", "Text { text: r.id }",
           "An element repeated over records must take a key");
    expect("view V { Column { for r in rows { Text { key: r.missing  text: r.id } } } }", "view_name", "r.missing",
           "A missing field must be reported at its name");
    expect("view V { Column { for r in rows { Text { key: r.id  text: r } } } }", "view_value", "r",
           "A record must not be read as a value");
    expect("view V { Column { for r in rows { Text { key: r.done  text: r.id } } } }", "view_value", "r.done",
           "A key must be a string or a number");
    expect("view V { Column { for r in rows { Text { key: \"same\"  text: r.id } } } }", "view_value", "\"same\"",
           "Keys must not repeat within one `for`");
    expect("view V { Column { for r in rows { Text { key: r.id  text: r.id } Text { key: r.id  text: r.id } } } }",
           "view_value", "r.id", "Keys of the elements one item repeats must differ too");
    expect("view V { Column { key: 1 Text { text: \"a\" } } }", "view_property", "key: 1",
           "Only a repeated element must take a key");
    expect("view V { Column { for r in rows { Column { key: r.id Text { key: r.id  text: r.id } } } } }",
           "view_property", "key: r.id", "A child of a repeated element must not take the `for`'s key");
    expect("component C { Column { key: 1 } } view V { Column { for r in rows { C { key: r.id } } } }", "view_property",
           "key: 1", "A component's body must not take its invocation's key");
    check(static_cast<bool>(
              load("component C { prop label: string  Text { text: label } }\n"
                   "view V { Column { for r in rows { if r.done { C { key: r.id  label: r.id } } "
                   "else { C { key: r.id  label: \"open \" + r.id } } } for i in items { Text { text: i } } } }",
                   scope)),
          "A key on a component invocation, and none over strings, must compose");
}
// A card in C++: a title with named header content beside it, the default body below, and a Button requesting the
// command it is given.
Element Tile(std::string title, std::vector<Element> header, std::vector<Element> body, const CommandHandle& go,
             std::string id) {
    std::vector<Element> top{Text(std::move(title))};
    for (auto& element : header) top.push_back(std::move(element));
    return Column({Row(std::move(top)).gap(8), Column(std::move(body)), Button("Go", go).id(std::move(id))}).gap(4);
}
// A component with a named slot, a default slot and a command prop presents what the same C++ function presents,
// and its Button requests the command the invocation names.
void slot_parity() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {320, 200}, .text = &text}), view({.viewport = {320, 200}, .text = &text});
    std::vector<std::string> ran;
    const auto commands = [&](Runtime& app) {
        return std::pair{
            take(app.command(Command("app.first", "First").run([&](Change&) { ran.push_back("first"); }))),
            take(app.command(Command("app.second", "Second").run([&](Change&) { ran.push_back("second"); })))};
    };
    const auto [first, second] = commands(cpp);
    take(cpp.mount(Column({Tile("First", {Text("new").id("badge")}, {Text("Body").id("body")}, first, "go-first"),
                           Tile("Second", {}, {}, second, "go-second")})));
    const auto [view_first, view_second] = commands(view);
    auto loaded = take(Runtime::load_view(R"view(
component Tile {
    prop title: string
    prop name: string
    prop go: command
    Column {
        gap: 4
        Row { gap: 8  Text { text: title }  Slot { name: header } }
        Column { Slot { } }
        Button { id: name  label: "Go"  on activate: go }
    }
}
view Cards {
    Column {
        Tile {
            title: "First"
            name: "go-first"
            on go: app.first
            slot header { Text { id: badge  text: "new" } }
            Text { id: body  text: "Body" }
        }
        Tile { title: "Second"  name: "go-second"  on go: second }
    }
}
)view",
                                          "cards.kumihimo"));
    loaded.command("second", view_second);
    take(view.mount(loaded));
    same(cpp, view, "Named slots, a default slot and a command prop must present what the C++ function presents");
    (void)take(view.activate("go-second"));
    (void)take(view.activate("go-first"));
    check((ran == std::vector<std::string>{"second", "first"}),
          "A command prop must request the command its invocation names, under the view's own name or its ID");

    // A component forwards its own slots and command prop to another, and a named slot it is not given stays empty.
    Runtime forwarded({.viewport = {320, 200}, .text = &text});
    const auto [forward_first, forward_second] = commands(forwarded);
    take(forwarded.mount(take(Runtime::load_view(R"view(
component Tile {
    prop go: command
    Column { Row { Slot { name: header } } Column { Slot { } } Button { id: "go"  label: "Go"  on activate: go } }
}
component Panel {
    prop title: string
    prop act: command
    Tile { on go: act  slot header { Text { id: "title"  text: title } Slot { name: extra } } Slot { } }
}
view Forwarded { Column { Panel { title: "Panel"  on act: app.second  slot extra { Text { id: extra  text: "+" } } Text { id: inside  text: "in" } } } }
)view",
                                                 "forward.kumihimo"))));
    (void)take(forwarded.activate("go"));
    check(take(forwarded.semantic("title")).name == "Panel" && take(forwarded.semantic("extra")).name == "+" &&
              take(forwarded.semantic("inside")).name == "in" && ran.back() == "second",
          "A component must forward its named slots, default slot and command prop to another");
}

// Named slots and command props are checked where they are written.
void slot_diagnostics() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 160}, .text = &text});
    const auto go = take(app.command(Command("app.go", "Go")));
    const auto scope = ViewScope().command(go);
    const std::string card =
        "component Tile { prop label: string = \"x\"  prop go: command  "
        "Column { Slot { name: header } Slot { } Button { id: b  label: label  on activate: go } } }\n";
    const auto expect = [&](std::string_view view, std::string_view code, std::string_view covered,
                            const char* message) {
        const auto source = card + std::string(view);
        check(reports(load(source, scope), code, source, covered), message);
    };
    expect("view V { Column { Tile { go: app.go } } }", "view_property", "go: app.go",
           "A command prop must be given with `on`");
    expect("view V { Column { Tile { on go: app.go  on label: app.go } } }", "view_property", "on label: app.go",
           "A value prop must not be given with `on`");
    expect("view V { Column { Tile { } } }", "view_property", "Tile { }", "A command prop must be given");
    expect("view V { Column { Tile { on go: missing } } }", "view_name", "missing",
           "A command prop must name a command the view reaches");
    expect("view V { Column { Tile { on go: app.go  slot footer { Text { text: \"f\" } } } } }", "view_property",
           "slot footer { Text { text: \"f\" } }", "A fill must name a slot the component declares");
    expect("view V { Column { Tile { on go: app.go  slot header { } slot header { } } } }", "view_property",
           "slot header { }", "A slot must be filled once");
    expect("view V { Column { slot header { } } }", "view_kind", "slot header { }",
           "A fill must stand inside an invocation");
    expect("view V { Column { Tile { on go: app.go  slot header { slot header { } } } } }", "view_kind",
           "slot header { }", "A fill's content must not fill the same invocation");
    const auto own = [&](std::string_view source, std::string_view code, std::string_view covered,
                         const char* message) { check(reports(load(source, scope), code, source, covered), message); };
    own("component C { prop go: command  Text { text: go } } view V { Column { C { on go: app.go } } }", "view_value",
        "go", "A command prop must not be read as a value");
    own("component C { Column { Slot { name: \"h\" } } } view V { Column { C { } } }", "view_value", "\"h\"",
        "A slot name must be a bare name");
    own("component C { Column { Slot { label: h } } } view V { Column { C { } } }", "view_property", "label: h",
        "A Slot must take only a name");
    own("component C { Column { if false { Slot { name: h } } } } view V { Column { C { slot h { Text { text: \"t\" } } } } }",
        "view_property", "slot h { Text { text: \"t\" } }", "A fill no Slot places must be reported");
    check(has(load("component C { prop go: command = app.go  Column { } } view V { Column { } }", scope).diagnostics,
              "view_syntax", ""),
          "A command prop must take no default");
}
// A component's binding props bind the states their invocations pass, with no state of their own: a view of two
// Level components presents what the same C++ Sliders and Checkbox present, its controls change the caller's states
// and a component passes a binding prop on to another.
void binding_prop_parity() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {320, 200}, .text = &text}), view({.viewport = {320, 200}, .text = &text});
    const auto cpp_volume = cpp.state("volume", 40);
    const auto cpp_scale = cpp.state("scale", 1.0f);
    const auto cpp_muted = cpp.state("muted", false);
    take(cpp.mount(
        Column({Column({Text("Volume"), Slider("Volume", bind(cpp_volume), SliderRange{0, 100, 5}).id("volume")}),
                Column({Text("Scale"), Slider("Scale", bind(cpp_scale), NumberRange{.5f, 2, .25f}).id("scale"),
                        Checkbox("Muted", bind(cpp_muted)).id("muted")})})
            .id("root")));
    const auto volume = view.state("volume", 40);
    const auto scale = view.state("scale", 1.0f);
    const auto muted = view.state("muted", false);
    take(view.mount(take(Runtime::load_view(R"view(
component Level {
    prop name: string
    prop label: string
    prop value: binding<number>
    prop min: number
    prop max: number
    prop step: number
    Column {
        Text { text: label }
        Slider { id: name  label: label  value: bind(value)  min: min  max: max  step: step }
        Slot { }
    }
}
component Toggle {
    prop label: string
    prop checked: binding<bool>
    Checkbox { id: muted  label: label  checked: bind(checked) }
}
component Muted {
    prop on: binding<bool>
    Toggle { label: "Muted"  checked: bind(on) }
}
view Levels {
    Column {
        id: root
        Level { name: "volume"  label: "Volume"  value: bind(volume)  min: 0  max: 100  step: 5 }
        Level {
            name: "scale"
            label: "Scale"
            value: bind(scale)
            min: 0.5
            max: 2
            step: 0.25
            Muted { on: bind(muted) }
        }
    }
}
)view",
                                            "levels.kumihimo"))));
    same(cpp, view, "Binding props must present what the same C++ controls present");
    std::int64_t time = 0;
    for (const auto* id : {"volume", "scale"})
        for (auto* app : {&cpp, &view}) {
            (void)take(app->update([&](Change& change) { change.focus(id); }));
            (void)take(
                app->dispatch({std::chrono::microseconds(++time), KeyDown{Key::right}}, CommandSource::keyboard));
        }
    for (auto* app : {&cpp, &view}) (void)take(app->activate("muted"));
    same(cpp, view, "Controls bound through binding props must present alike after input");
    check(volume.read() == 45 && scale.read() == 1.25f && muted.read(),
          "A control bound through a binding prop, directly or passed on, must change the caller's state");

    // A binding prop reads its state's value too, and the text follows the state.
    Runtime read({.viewport = {320, 80}, .text = &text});
    const auto name = read.state("name", std::string("Ada"));
    take(read.mount(take(Runtime::load_view(
        "component Name { prop value: binding<string>  Text { id: shown  text: value } }\n"
        "component Greeting { prop value: binding<string>  Text { id: greeting  text: \"Hi \" + value } }\n"
        "view V { Column { Name { value: bind(name) } Greeting { value: bind(name) } } }",
        "read.kumihimo"))));
    (void)take(read.update([&](Change& change) { change.set(name, std::string("Grace")); }));
    check(take(read.semantic("shown")).name == "Grace" && take(read.semantic("greeting")).name == "Hi Grace",
          "A binding prop must read its state's current value");
}

// Binding props are checked where they are declared and where they are given.
void binding_prop_diagnostics() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 160}, .text = &text});
    const auto on = app.state("on", false);
    const auto count = app.state("count", 3);
    const auto go = take(app.command(Command("app.go", "Go")));
    const auto scope = ViewScope().state("on", on).state("count", count).command(go);
    const std::string toggle =
        "component T { prop checked: binding<bool>  Checkbox { id: c  label: \"C\"  checked: bind(checked) } }\n";
    const auto expect = [&](std::string_view view, std::string_view code, std::string_view covered,
                            const char* message) {
        const auto source = toggle + std::string(view);
        check(reports(load(source, scope), code, source, covered), message);
    };
    expect("view V { Column { T { checked: on } } }", "view_value", "on", "A binding prop must be given with bind()");
    expect("view V { Column { T { checked: bind(count) } } }", "view_name", "bind(count)",
           "A binding prop must be given a state of its type");
    expect("view V { Column { T { checked: bind(missing) } } }", "view_name", "bind(missing)",
           "A binding prop must be given a state the view reaches");
    expect("view V { Column { T { } } }", "view_property", "T { }", "A binding prop must be given");
    const auto own = [&](std::string_view source, std::string_view code, std::string_view covered,
                         const char* message) { check(reports(load(source, scope), code, source, covered), message); };
    own("component C { prop n: binding<number>  Checkbox { id: c  label: \"C\"  checked: bind(n) } }\n"
        "view V { Column { C { n: bind(count) } } }",
        "view_name", "bind(n)", "A binding prop's state must suit what the body binds it to, located in the body");
    own("component C { prop label: string  Checkbox { id: c  label: label  checked: bind(label) } }\n"
        "view V { Column { C { label: \"x\" } } }",
        "view_value", "bind(label)", "A value prop must not be bound");
    own("component C { prop b: binding<bool>  Button { id: c  label: \"C\"  on activate: b } }\n"
        "view V { Column { C { b: bind(on) } } }",
        "view_value", "b", "A binding prop must not be requested as a command");
    own("component C { prop b: binding<bool>  Column { } }\ncomponent D { prop label: string  C { b: bind(label) } }\n"
        "view V { Column { D { label: \"x\" } } }",
        "view_value", "bind(label)", "A value prop must not be passed as a binding prop");
    own("component C { prop b: binding<bool>  Column { } }\nview V { input on: bool  Column { C { b: bind(on) } } }",
        "view_name", "bind(on)", "A binding prop must be given a state the view's interface declares as a binding");
    check(has(load("component C { prop b: binding<bool> = on  Column { } } view V { Column { } }", scope).diagnostics,
              "view_syntax", ""),
          "A binding prop must take no default");
    check(has(load("component C { prop b: binding<vector>  Column { } } view V { Column { } }", scope).diagnostics,
              "view_syntax", ""),
          "A binding prop must name a state type");
}
// A card in C++ whose Button's author ID is qualified by the card's own, as a view qualifies a component's IDs.
Element OwnedCard(std::string title, const CommandHandle& go, const std::string& owner, bool named) {
    auto card = Column({Text(std::move(title)), Button("Go", go).id(owner + "/press")});
    return named ? card.id(owner) : card;
}
// Whether a mounted element has this author ID.
bool has_id(const Runtime& app, std::string_view id) {
    return static_cast<bool>(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)}));
}
// An invocation's `id`, or the key its `for` gives it, qualifies the IDs its component's body writes as
// `<owner>/<id>`, so several instances never collide: they present what the same C++ IDs present, requests reach
// each instance's own command, owners nest, reordering keeps focus with the keyed instance and a Scrollbar's target
// in a body names its own instance's scroll box.
void scoped_ids() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {320, 320}, .text = &text}), view({.viewport = {320, 320}, .text = &text});
    std::vector<std::string> ran;
    const auto row = [](std::string id, std::string label) {
        return ViewRecord{{"id", std::move(id)}, {"label", std::move(label)}};
    };
    const auto register_commands = [&](Runtime& app) {
        std::map<std::string, CommandHandle> made;
        for (const std::string id : {"first", "second", "a", "b"})
            made.emplace(id, take(app.command(
                                 Command("app.go." + id, "Go " + id).run([&, id](Change&) { ran.push_back(id); }))));
        return made;
    };
    const auto cpp_commands = register_commands(cpp);
    take(cpp.mount(Column({OwnedCard("First", cpp_commands.at("first"), "first", true),
                           OwnedCard("Second", cpp_commands.at("second"), "second", true),
                           OwnedCard("Alpha", cpp_commands.at("a"), "a", false),
                           OwnedCard("Beta", cpp_commands.at("b"), "b", false)})
                       .id("root")));
    (void)register_commands(view);
    const auto rows = view.state("rows", std::vector<ViewRecord>{row("a", "Alpha"), row("b", "Beta")});
    take(view.mount(take(Runtime::load_view(R"view(
component Tile {
    prop title: string
    prop go: command
    Column {
        Text { text: title }
        Button { id: press  label: "Go"  on activate: go }
    }
}
view Cards {
    Column {
        id: root
        Tile { id: first  title: "First"  on go: app.go.first }
        Tile { id: second  title: "Second"  on go: app.go.second }
        for row in rows {
            Tile { key: row.id  title: row.label  on go: "app.go." + row.id }
        }
    }
}
)view",
                                            "cards.kumihimo"))));
    same(cpp, view, "Instances of one component must present what the same C++ qualified IDs present");
    for (const auto* id : {"second/press", "first/press", "b/press"}) (void)take(view.activate(id));
    check((ran == std::vector<std::string>{"second", "first", "b"}) && has_id(view, "first") && !has_id(view, "a") &&
              !has_id(view, "press"),
          "A qualified ID must request its own instance's command, and only a named invocation names its root");

    (void)take(view.update([&](Change& change) { change.focus("b/press"); }));
    (void)take(view.update(
        [&](Change& change) { change.set(rows, std::vector<ViewRecord>{row("b", "Beta"), row("a", "Alpha")}); }));
    check(view.focused() == "b/press", "Reordering keyed instances must keep focus with the instance's qualified ID");

    // Owners nest: an invocation in a component's body is qualified by its caller's owners too.
    Runtime nested({.viewport = {320, 320}, .text = &text});
    (void)register_commands(nested);
    take(nested.mount(take(Runtime::load_view(R"view(
component Tile {
    prop go: command
    Column { Button { id: press  label: "Go"  on activate: go } }
}
component Pair {
    Row {
        Tile { id: left  on go: app.go.first }
        Tile { id: right  on go: app.go.second }
    }
}
view Pairs { Column { Pair { id: top } Pair { id: bottom } } }
)view",
                                              "pairs.kumihimo"))));
    ran.clear();
    (void)take(nested.activate("bottom/left/press"));
    (void)take(nested.activate("top/right/press"));
    check((ran == std::vector<std::string>{"first", "second"}) && has_id(nested, "top") && has_id(nested, "top/left") &&
              has_id(nested, "bottom/right"),
          "Nested invocations must qualify IDs by every owner, outermost first");

    // A Scrollbar's target in a body names the scroll box of its own instance.
    Runtime panes({.viewport = {320, 320}, .text = &text});
    (void)take(panes.command(Command("app.scroll", "Scroll")));
    take(panes.mount(take(Runtime::load_view(R"view(
component Pane {
    prop more: bool
    Row {
        ScrollView {
            id: box
            height: 40
            Text { text: "1" }
            Text { text: "2" }
            Text { text: "3" }
            if more { Text { text: "4" }  Text { text: "5" }  Text { text: "6" } }
        }
        VerticalScrollbar { id: bar  label: "Scroll"  target: box  on activate: app.scroll }
    }
}
view Panes { Column { Pane { id: short  more: false } Pane { id: long  more: true } } }
)view",
                                             "panes.kumihimo"))));
    const auto range = [&](std::string_view id) { return take(panes.semantic(std::string(id) + "/bar-thumb")).name; };
    check(panes.scroll("short/box") && panes.scroll("long/box") && range("short") != range("long"),
          "Each instance's Scrollbar must present its own scroll box");
}

// Invocation IDs are checked where they are written.
void scoped_id_diagnostics() {
    const std::string card = "component C { Column { Text { id: t  text: \"x\" } } }\n";
    const auto syntax = [](std::string_view source, const char* message) {
        check(has(load(source).diagnostics, "view_syntax", ""), message);
    };
    syntax("component C { prop id: string  Column { } } view V { Column { } }", "A prop must not be named `id`");
    syntax("component C { prop key: string  Column { } } view V { Column { } }", "A prop must not be named `key`");
    const auto source = card + "view V { Column { C { id: \"\" } } }";
    check(reports(load(source), "view_value", source, "\"\""), "An invocation's ID must not be empty");
    const auto mounts = [](const std::string& view) {
        PlaceholderTextShaper text;
        Runtime app({.viewport = {320, 160}, .text = &text});
        return static_cast<bool>(app.mount(take(Runtime::load_view(view, "test.kumihimo"))));
    };
    check(!mounts(card + "view V { Column { C { } C { } } }"),
          "Two unnamed instances writing one ID must still be rejected as duplicate author IDs");
    check(mounts(card + "view V { Column { C { id: a } C { id: b } } }"),
          "Two named instances writing one ID must mount");
}
// Registers `app.remove`, which takes a row's `id` and an optional `undo`, recording what each request removes.
CommandHandle removing(Runtime& app, std::vector<std::string>& removed) {
    return take(app.command(
        Command("app.remove", "Remove")
            .parameter({.name = "id", .type = CommandParameterType::string})
            .parameter(
                {.name = "undo", .type = CommandParameterType::boolean, .required = false, .default_value = true})
            .run([&](Change& change) {
                removed.push_back(std::get<std::string>(change.arguments().at("id")) +
                                  (std::get<bool>(change.arguments().at("undo")) ? "" : "!"));
            })));
}
// A view requests one registered command with named arguments, `app.remove(id: row.id)`, from every row: it
// presents what the same C++ Buttons given `remove.with(...)` present, and each row's activation runs the command
// with its own validated arguments, also through a command prop an invocation gives with arguments.
void command_argument_parity() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {320, 200}, .text = &text}), view({.viewport = {320, 200}, .text = &text});
    std::vector<std::string> cpp_removed, removed;
    const auto cpp_remove = removing(cpp, cpp_removed);
    take(cpp.mount(Column({Button("Remove Alpha", cpp_remove.with({{"id", std::string("a")}})).id("remove-a"),
                           Button("Remove Beta", cpp_remove.with({{"id", std::string("b")}})).id("remove-b"),
                           Button("Clear", cpp_remove.with({{"id", std::string("all")}, {"undo", false}})).id("clear"),
                           Button("Go", cpp_remove.with({{"id", std::string("x")}})).id("go-x")})
                       .id("root")));
    (void)removing(view, removed);
    const auto row = [](std::string id, std::string label) {
        return ViewRecord{{"id", std::move(id)}, {"label", std::move(label)}};
    };
    const auto rows = view.state("rows", std::vector<ViewRecord>{row("a", "Alpha"), row("b", "Beta")});
    take(view.mount(take(Runtime::load_view(R"view(
component Action {
    prop name: string
    prop go: command
    Button { id: name  label: "Go"  on activate: go }
}
view Rows {
    input rows: list<record>
    command app.remove(id: string, undo: bool)
    Column {
        id: root
        for row in rows {
            Button { key: row.id  id: "remove-" + row.id  label: "Remove " + row.label  on activate: app.remove(id: row.id) }
        }
        Button { id: clear  label: "Clear"  on activate: app.remove(id: "all", undo: false) }
        Action { name: "go-x"  on go: app.remove(id: "x") }
    }
}
)view",
                                            "rows.kumihimo"))));
    same(cpp, view, "Buttons requesting a command with arguments must present what the same C++ Buttons present");
    std::int64_t time = 0;
    const auto center = [&](const Runtime& app, std::string_view id) {
        const auto& inspection = app.inspection();
        const auto box = inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index]
                             .geometry->border_box;
        return Point{box.origin.x + box.size.width / 2, box.origin.y + box.size.height / 2};
    };
    for (auto* app : {&cpp, &view}) {
        (void)take(app->dispatch({std::chrono::microseconds(++time), PointerDown{{1}, center(*app, "remove-b")}},
                                 CommandSource::pointer));
        (void)take(app->dispatch({std::chrono::microseconds(++time), PointerUp{{1}, center(*app, "remove-b")}},
                                 CommandSource::pointer));
        for (const auto* id : {"remove-a", "clear", "go-x"}) (void)take(app->activate(id));
    }
    check((removed == std::vector<std::string>{"b", "a", "all!", "x"}) && removed == cpp_removed,
          "Each row must request the shared command with its own arguments, as the C++ Buttons do");
}

// A command's named arguments are checked where they are written, against the host's parameters, and an interface
// that declares a command's parameters is checked against the host's command at its declaration.
void command_argument_diagnostics() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 160}, .text = &text});
    std::vector<std::string> removed;
    const auto remove = removing(app, removed);
    const auto plain = take(app.command(Command("app.go", "Go")));
    const auto scope = ViewScope().command(remove).command(plain);
    const auto expect = [&](std::string_view source, std::string_view code, std::string_view covered,
                            const char* message) {
        check(reports(load(source, scope), code, source, covered), message);
    };
    expect("view V { Button { id: b  label: \"B\"  on activate: app.remove(nope: 1, id: \"a\") } }", "view_property",
           "nope: 1", "An argument the command does not take must be reported");
    expect("view V { Button { id: b  label: \"B\"  on activate: app.remove(id: 3) } }", "view_value", "3",
           "An argument of the wrong type must be reported at its value");
    expect("view V { Button { id: b  label: \"B\"  on activate: app.remove(undo: true) } }", "view_property",
           "app.remove(undo: true)", "A missing required argument must be reported at the call");
    expect("view V { Button { id: b  label: \"B\"  on activate: app.remove(id: \"a\", id: \"b\") } }", "view_property",
           "id: \"b\"", "An argument must be given once");
    expect("view V { Button { id: b  label: \"B\"  on activate: app.remove } }", "view_property", "app.remove",
           "A command with a required parameter must not be requested without arguments");
    expect("view V { Button { id: b  label: \"B\"  on activate: app.missing(id: \"a\") } }", "view_name",
           "app.missing(id: \"a\")", "A call must name a command the view reaches");
    expect("view V { Text { text: app.remove(id: \"a\") } }", "view_value", "app.remove(id: \"a\")",
           "A call must not be read as a value");
    expect("component C { prop go: command  Button { id: b  label: \"B\"  on activate: go(id: \"a\") } }\n"
           "view V { Column { C { on go: app.remove(id: \"x\") } } }",
           "view_value", "go(id: \"a\")", "A command prop must not be given arguments where it is requested");
    check(static_cast<bool>(load("view V { Column { ScrollView { id: s  Text { text: \"t\" } } VerticalScrollbar { "
                                 "id: v  label: \"S\"  target: s  on activate: app.remove(id: \"a\") } } }",
                                 scope)),
          "A scrollbar must request its command with arguments as a Button does");
    check(static_cast<bool>(load("view V { Button { id: b  label: \"B\"  on activate: app.go() } }", scope)),
          "A call without arguments must request a command without parameters");

    // An interface's parameters are checked against the host's command at their declaration.
    expect("view V { command app.remove(id: string, nope: bool)  Column { } }", "view_interface", "nope: bool",
           "A declared parameter the host's command does not take must be reported");
    expect("view V { command app.remove(id: number)  Column { } }", "view_interface", "id: number",
           "A declared parameter of another type must be reported");
    expect("view V { command app.remove(undo: bool)  Column { } }", "view_interface", "command app.remove(undo: bool)",
           "A required parameter the declaration leaves out must be reported");
    check(static_cast<bool>(load("view V { command app.remove(id: string)  Column { } }", scope)),
          "A declaration may leave out a parameter with a default");
    check(has(load("view V { command app.x.*(id: string)  Column { } }", scope).diagnostics, "view_syntax", ""),
          "A family must declare no parameters");

    // check_view checks calls against the declared parameters without a host.
    const auto checked = [](const std::string& source) {
        return Result<bool>{std::nullopt, check_view(take(LoadedView::parse(source, "test.kumihimo")))};
    };
    const std::string declared = "view V {\n    command app.remove(id: string)\n    Column {\n";
    const auto call = [&](const std::string& button) { return declared + "        " + button + "\n    }\n}"; };
    for (const auto& [button, code, covered, message] :
         {std::tuple{std::string("Button { id: b  label: \"B\"  on activate: app.remove(id: 3) }"), "view_value",
                     std::string("3"), "check_view must report an argument of the wrong type"},
          std::tuple{std::string("Button { id: b  label: \"B\"  on activate: app.remove(id: \"a\", undo: true) }"),
                     "view_property", std::string("undo: true"),
                     "check_view must report an argument the declaration does not name"}}) {
        const auto source = call(button);
        check(reports(checked(source), code, source, covered), message);
    }
    check(check_view(take(LoadedView::parse(call("Button { id: b  label: \"B\"  on activate: app.remove(id: \"a\") }"),
                                            "test.kumihimo")))
              .empty(),
          "check_view must accept a call that matches the declaration");
}
// `record` declarations type a view's lists and its commands' record, list and optional parameters: a `for` item is
// given as a record and a list the view reaches as a list, each converted by the host's parameters, and the
// declarations, the host's records and the fields a view reads are checked.
void structured_types() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 200}, .text = &text});
    const CommandParameter row{.name = "row",
                               .type = CommandParameterType::record,
                               .fields = {{.name = "id", .type = CommandParameterType::object_id},
                                          {.name = "weight", .type = CommandParameterType::number},
                                          {.name = "note", .type = CommandParameterType::string, .required = false}}};
    auto rows_parameter = CommandParameter{.name = "rows", .type = CommandParameterType::list, .fields = {row}};
    rows_parameter.fields.front().name = "item";
    std::vector<CommandArguments> requested;
    const auto keep = [&](Change& change) { requested.push_back(change.arguments()); };
    const auto pick = take(app.command(Command("app.pick", "Pick").parameter(row).run(keep)));
    const auto move =
        take(app.command(Command("app.move", "Move")
                             .parameter(rows_parameter)
                             .parameter({.name = "tags",
                                         .type = CommandParameterType::list,
                                         .required = false,
                                         .fields = {{.name = "tag", .type = CommandParameterType::string}}})
                             .run(keep)));
    check(app.objects(CommandObjectIds{"a", "b"}).empty(), "The fixture publishes its object IDs");
    const auto rows = app.state(
        "rows", std::vector<ViewRecord>{{{"id", std::string("a")}, {"weight", 2.0}},
                                        {{"id", std::string("b")}, {"weight", 3.0}, {"note", std::string("n")}}});
    (void)app.state("tags", std::vector<std::string>{"x", "y"});
    const std::string source = R"view(
record Row {
    id: string
    weight: number
    note: optional<string>
}

view Moves {
    input rows: list<Row>
    input tags: list<string>
    command app.pick(row: Row)
    command app.move(rows: list<Row>, tags: optional<list<string>>)
    Column {
        id: root
        for row in rows {
            Button { key: row.id  id: "pick-" + row.id  label: row.id  on activate: app.pick(row: row) }
        }
        Button { id: all  label: "All"  on activate: app.move(rows: rows, tags: tags) }
    }
}
)view";
    take(app.mount(take(Runtime::load_view(source, "moves.kumihimo"))));
    for (const auto* id : {"pick-a", "pick-b", "all"}) (void)take(app.activate(id));
    const auto a = CommandValue{CommandRecord{{{"id", CommandObjectId{"a"}}, {"weight", 2.0}}}};
    const auto b =
        CommandValue{CommandRecord{{{"id", CommandObjectId{"b"}}, {"weight", 3.0}, {"note", std::string("n")}}}};
    check(requested.size() == 3 && requested[0] == CommandArguments{{"row", a}} &&
              requested[1] == CommandArguments{{"row", b}} &&
              requested[2] == CommandArguments{{"rows", CommandList{{a, b}}},
                                               {"tags", CommandList{{std::string("x"), std::string("y")}}}},
          "A `for` item must be given as a record and a list as a list, each converted by the host's parameters");
    check(take(format_view(source, "moves.kumihimo")) == source.substr(1), "A record must format canonically");
    (void)rows;
    (void)pick;
    (void)move;

    const auto scope = ViewScope().command(pick).command(move).list(
        "rows", Value<std::vector<ViewRecord>>(std::vector<ViewRecord>{{{"id", std::string("a")}, {"weight", 1.0}}}));
    const auto heavy = ViewScope().list("rows", Value<std::vector<ViewRecord>>(std::vector<ViewRecord>{
                                                    {{"id", std::string("a")}, {"weight", std::string("heavy")}}}));
    const auto expect = [&](std::string_view written, std::string_view code, std::string_view covered,
                            const char* message) {
        check(reports(load(written, scope), code, written, covered), message);
    };
    const std::string row_record = "record Row { id: string  weight: number  note: optional<string> }\n";
    expect("view V { input rows: list<Missing>  Column { } }", "view_name", "Missing",
           "A list of an undeclared record must be reported");
    expect("record R { a: string  a: number }\nview V { Column { } }", "view_syntax", "a",
           "A field must be declared once");
    expect("record R { a: list<string> }\nview V { Column { } }", "view_syntax", "list",
           "A record's field must be a string, bool, number or an optional one");
    expect("record R { a: string }\nview V { command app.pick(row: R)  Column { } }", "view_interface", "row: R",
           "A record without a field the host requires must be reported");
    expect("record R { id: string  weight: number  extra: bool }\nview V { command app.pick(row: R)  Column { } }",
           "view_interface", "row: R", "A record field the host does not take must be reported");
    expect(row_record + "view V { command app.pick(row: optional<Row>)  Column { } }", "view_interface",
           "row: optional<Row>", "An optional declaration of a required parameter must be reported");
    expect(row_record + "view V { command app.move(rows: list<string>)  Column { } }", "view_interface",
           "rows: list<string>", "A list of another item type must be reported");
    expect(row_record +
               "view V { input rows: list<Row>  Column { for row in rows { Text { key: row.id  text: row.nope } } } }",
           "view_name", "row.nope", "Reading a field the record does not declare must be reported");
    const auto mistyped = row_record + "view V { input rows: list<Row>  Column { for row in rows { Text { key: row.id  "
                                       "text: row.id } } } }";
    check(reports(load(mistyped, heavy), "view_value", mistyped, "rows"),
          "A host record whose field has another type must be reported at the list");
    expect(row_record + "view V { input rows: list<Row>  command app.pick(row: Row)  Column { for row in rows { "
                        "Button { key: row.id  id: row.id  label: \"P\"  on activate: app.pick(row: \"a\") } } } }",
           "view_value", "\"a\"", "A record parameter must be given a record item");

    // check_view reads a typed list's declared fields and checks calls against the declared parameters.
    const auto checked = [](const std::string& written) {
        return Result<bool>{std::nullopt, check_view(take(LoadedView::parse(written, "test.kumihimo")))};
    };
    const auto typed = row_record + "view V {\n    input rows: list<Row>\n    command app.pick(row: Row)\n"
                                    "    Column { for row in rows { Button { key: row.id  id: row.id  label: ";
    check(
        check_view(take(LoadedView::parse(typed + "row.id  on activate: app.pick(row: row) } } }\n}", "test.kumihimo")))
            .empty(),
        "check_view must accept reads of declared fields and a record given to a record parameter");
    const auto misspelled = typed + "row.nmae  on activate: app.pick(row: row) } } }\n}";
    check(reports(checked(misspelled), "view_name", misspelled, "row.nmae"),
          "check_view must report a field the record does not declare");
}
// Components with props and a Slot, `if`/`else if`/`else`, `for` over a list, and expressions, composed again for
// every replacement once mounted.
void composition() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 240}, .text = &text});
    const auto mode = app.state("mode", std::string("a"));
    const auto items = app.state("items", std::vector<std::string>{"x", "y"});
    const auto shown = app.state("shown", true);
    int pressed = 0;
    (void)take(app.command(Command("app.press", "Press").run([&](Change&) { ++pressed; })));
    (void)take(app.command(Command("app.x", "X").run([&](Change&) { pressed += 10; })));
    const std::string view_source = R"(
component Labelled {
    prop label: string
    prop strong: bool = false
    Row { Text { id: "label." + label text: label } if strong { Text { id: "strong." + label text: "!" } } Slot { } }
}
view Composed {
    Column {
        id: root
        Labelled { label: "A" strong: mode == "a" Text { id: inner text: "inner" } }
        if mode == "a" { Text { id: chosen text: "first" } }
        else if !shown { Text { id: chosen text: "second" } }
        else { Text { id: chosen text: "third: " + mode } }
        for item in items {
            if item == "x" { Button { id: "go." + item label: "Go " + item on activate: app.x } }
            else { Button { id: "go." + item label: "Go " + item on activate: app.press } }
        }
    }
})";
    take(app.mount(take(Runtime::load_view(view_source, "composed.kumihimo"))));
    check(take(app.semantic("label.A")).name == "A" && take(app.semantic("strong.A")).name == "!" &&
              take(app.semantic("inner")).name == "inner" && take(app.semantic("chosen")).name == "first",
          "A component must take its props and place its content at its Slot, and `if` must choose its arm");
    (void)take(app.activate("go.x"));
    (void)take(app.activate("go.y"));
    check(pressed == 11 && take(app.semantic("go.y")).name == "Go y", "`for` must repeat its body for every item");

    // The mounted view composes again when the states its `if` and `for` read change.
    (void)take(app.update([&](Change& change) {
        change.set(mode, std::string("b"));
        change.set(items, std::vector<std::string>{"y", "z"});
    }));
    check(take(app.semantic("chosen")).name == "third: b" && !app.semantic("strong.A") && !app.semantic("go.x") &&
              take(app.semantic("go.z")).name == "Go z",
          "A mounted view must follow the states its conditions and lists read");
    (void)take(app.update([&](Change& change) { change.set(shown, false); }));
    check(take(app.semantic("chosen")).name == "second", "`else if` must choose its arm");

    // A replacement whose composition fails is rejected with the view's diagnostics.
    const auto rejected = app.update([&](Change& change) { change.set(items, std::vector<std::string>{"y", "y"}); });
    const auto repeated = std::any_of(rejected.diagnostics.begin(), rejected.diagnostics.end(), [](const auto& error) {
        return error.code == "view_value" && error.source && error.source->location.file == "composed.kumihimo";
    });
    check(!rejected && repeated && take(app.semantic("go.z")).name == "Go z",
          "A replacement whose list repeats an item must be rejected and keep the presentation");
}

void composition_diagnostics() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 160}, .text = &text});
    const auto on = app.state("on", false);
    const auto name = app.state("name", std::string("Ada"));
    const auto count = app.state("count", 1);
    const auto keys = app.state("keys", std::vector<std::string>{"a", "a"});
    const auto scope = ViewScope().state("on", on).state("name", name).state("count", count).list("keys", keys);
    const auto expect = [&](std::string_view source, std::string_view code, std::string_view covered,
                            const char* message) {
        check(reports(load(source, scope), code, source, covered), message);
    };
    expect("view V { Column { } } view W { Column { } }", "view_syntax", "view", "A source must hold one view");
    expect("component C { Column { } } component C { Row { } } view V { C { } }", "view_syntax", "C",
           "A component must be defined once");
    expect("component C { prop p: size Column { } } view V { C { } }", "view_syntax", "size",
           "A prop must have a known type");
    expect("view V { Column { Text { text: \"a\" + 1 } } }", "view_value", "\"a\" + 1", "Only strings must join");
    expect("view V { Column { if count { Column { } } } }", "view_value", "count", "An `if` must test a bool");
    expect("view V { Column { if name == count { Column { } } } }", "view_value", "name == count",
           "A comparison must take values of one type");
    expect("view V { Column { if !name { Column { } } } }", "view_value", "!name", "`!` must negate a bool");
    expect("view V { Column { for k in name { Column { } } } }", "view_name", "name", "`for` must repeat over a list");
    expect("view V { Column { for k in keys { Column { } } } }", "view_value", "keys",
           "`for` must repeat over distinct items");
    expect("view V { Column { Slot { } } }", "view_kind", "Slot { }", "A Slot must stand inside a component");
    expect("component C { prop p: string Column { } } view V { Column { C { } } }", "view_property", "C { }",
           "A prop without a default must be given");
    expect("component C { prop p: string Column { } } view V { Column { C { p: count } } }", "view_value", "count",
           "A prop must be given a value of its type");
    expect("component C { Column { } } view V { Column { C { q: 1 } } }", "view_property", "q: 1",
           "An undeclared prop must be rejected");
    expect("component C { Column { } } view V { Column { C { Text { text: \"a\" } } } }", "view_property",
           "Text { text: \"a\" }", "Content for a component without a Slot must be rejected");
    expect("component C { Column { D { } } } component D { Column { C { } } } view V { Column { C { } } }", "view_kind",
           "C { }", "A component must not use itself");
    expect("component Outer { prop p: string Column { Inner { } } } component Inner { Column { Text { text: p } } } "
           "view V { Column { Outer { p: \"x\" } } }",
           "view_name", "p", "A component's body must not reach its caller's props");
    expect("view V { Column { VerticalScrollbar { id: s label: \"S\" target: list on activate: app.missing } } }",
           "view_name", "app.missing", "A scrollbar must request a registered command");

    // Repetition is bounded by the composed element count.
    std::vector<std::string> many;
    for (int i = 0; i < 6000; ++i) many.push_back(std::to_string(i));
    const auto wide = ViewScope().list("many", Value<std::vector<std::string>>(many));
    const std::string repeated = "view V { Column { for a in many { Column { } Column { } } } }";
    check(has(load(repeated, wide).diagnostics, "view_size", ""), "Repetition past the element bound must be rejected");
}

// Imported files supply components, each file using its own and those it imports, located in their own files.
// A runtime holding a name of every type a built-in widget reads, so each kind's smallest source composes.
struct SchemaRun {
    PlaceholderTextShaper text;
    Runtime app{{.viewport = {480, 240}, .text = &text}};
    SchemaRun() {
        (void)app.state("on", false);
        (void)app.state("name", std::string("a"));
        (void)app.state("count", 5);
        (void)app.state("scale", 120.0f);
        (void)app.state("draft", take(make_text_edit_state(1, "Ada")));
        (void)app.state("tint", HsvColor{120, 0.5, 0.5});
        (void)app.state("dragged", std::optional<Point>{});
        (void)app.state("at", Point{4, 4});
        (void)app.state("scene", share_rows(std::vector<TreeItem>{{.key = "a",
                                                                   .label = "A",
                                                                   .action = "app.press",
                                                                   .toggle_action = "app.press",
                                                                   .icon = tree_icon,
                                                                   .unloaded_children = true}}));
        (void)app.state("stage", share_rows(std::vector<TreeTableRow>{{.key = "a",
                                                                       .cells = {{"A"}},
                                                                       .action = "app.press",
                                                                       .toggle_action = "app.press",
                                                                       .unloaded_children = true}}));
        (void)app.state("frames", std::vector<PlotSeries>{{.key = "cpu", .label = "CPU", .values = {4, 6, 5}}});
        (void)app.state("uploads", std::vector<ViewRecord>{{{"kind", std::string("mesh")}, {"count", 2.0}}});
        (void)take(app.command(Command("app.press", "Press")));
    }
    Result<RuntimeUpdate> mount(const std::string& source) {
        auto view = take(Runtime::load_view(source, "test.kumihimo"));
        return app.mount(view.element("panel", [] { return Text("Host").id("w"); }));
    }
};
// The smallest valid element of a built-in kind: its required properties and the children it needs.
std::string smallest(std::string_view kind) {
    const std::map<std::string_view, std::string> bodies{
        {"Text", "text: \"T\""},
        {"Icon", "id: w source: \"\""},
        {"Grid", "id: w grid_columns: auto grid_rows: auto"},
        {"Dialog", "id: w title: \"D\" open: on on close: app.press"},
        {"FloatingPanel", "id: w title: \"F\" open: on"},
        {"Tooltip", "id: w anchor: root text: \"T\""},
        {"Toolbar", "id: w label: \"T\""},
        {"MenuBar", "id: w label: \"M\" MenuBarMenu { key: a label: \"A\" on activate: app.press "
                    "MenuItem { key: b label: \"B\" on activate: app.press MenuItem { key: c label: \"C\" "
                    "on activate: app.press } } }"},
        {"Menu", "id: w label: \"M\" anchor: root open: on on close: app.press "
                 "MenuItem { key: a label: \"A\" on activate: app.press }"},
        {"ContextMenu", "id: w label: \"M\" target: root at: at open: on on close: app.press "
                        "MenuItem { key: a label: \"A\" on activate: app.press }"},
        {"DragPreview", "id: w drag: dragged"},
        {"VirtualGrid", "id: w label: \"V\" for upload in uploads { Text { key: upload.kind text: upload.kind } }"},
        {"Button", "id: w label: \"B\" on activate: app.press"},
        {"Checkbox", "id: w label: \"C\" checked: bind(on)"},
        {"Switch", "id: w label: \"S\" on: bind(on)"},
        {"TextInput", "id: w label: \"T\" value: bind(draft)"},
        {"SearchBox", "id: w label: \"S\" value: bind(draft)"},
        {"TreeView", "id: w label: \"T\" rows: scene height: 80"},
        {"TreeTable", "id: w label: \"T\" rows: stage height: 80 TableColumn { key: name label: \"Name\" }"},
        {"NumberInput", "id: w label: \"N\" draft: bind(draft) value: bind(scale)"},
        {"VectorInput", "id: w label: \"V\" Component { key: x label: \"X\" draft: bind(draft) value: bind(scale) } "
                        "Component { key: y label: \"Y\" draft: bind(draft) value: bind(scale) }"},
        {"Slider", "id: w label: \"S\" value: bind(count)"},
        {"Tabs", "id: w label: \"T\" selected: bind(name) Tab { key: a label: \"A\" }"},
        {"Accordion", "id: w Section { key: a label: \"A\" expanded: bind(on) }"},
        {"Dropdown", "id: w label: \"D\" selected: bind(name) open: bind(on) Option { key: a label: \"A\" }"},
        {"ComboBox", "id: w label: \"D\" selected: bind(name) open: bind(on) Option { key: a label: \"A\" }"},
        {"RadioGroup", "id: w label: \"R\" selected: bind(name) Option { key: a label: \"A\" }"},
        {"HorizontalSplitPane", "id: w size: bind(scale) Column { } Column { }"},
        {"VerticalSplitPane", "id: w size: bind(scale) Column { } Column { }"},
        {"VerticalScrollbar", "id: w label: \"V\" target: box on activate: app.press"},
        {"HorizontalScrollbar", "id: w label: \"H\" target: box on activate: app.press"},
        {"HostElement", "element: panel"},
        {"ProgressBar", "id: w label: \"P\" value: 0.5"},
        {"Notice", "id: w message: \"N\""},
        {"LinePlot", "id: w label: \"P\" series: frames"},
        {"ExternalTextureView", "id: w label: \"E\" texture: \"scene\""},
        {"ColorPicker", "id: w label: \"C\" value: bind(tint) open: bind(on)"},
        {"Table", "id: w label: \"T\" rows: uploads row_key: kind TableColumn { key: count label: \"C\" }"},
    };
    const auto found = bodies.find(kind);
    return std::string(kind) + " { " + (found == bodies.end() ? std::string("id: w") : found->second) + " }";
}
std::string in_view(const std::string& element) { return "view V { Column { id: root " + element + " } }"; }
bool mentions(const std::vector<Diagnostic>& diagnostics, std::string_view code, std::string_view text) {
    return std::any_of(diagnostics.begin(), diagnostics.end(), [&](const Diagnostic& diagnostic) {
        return diagnostic.code == code && diagnostic.message.find(text) != std::string::npos;
    });
}

// The published descriptors are what the loader accepts: each kind's smallest source composes, each required
// property is needed, each written default presents what its absence presents, and every element takes the
// properties every element takes.
void schema() {
    const auto everywhere = view_element_properties();
    const auto takes_everywhere = [&](std::string_view name) {
        return std::any_of(everywhere.begin(), everywhere.end(),
                           [&](const ViewPropertyDescriptor& property) { return property.name == name; });
    };
    check(view_widgets().size() == 46 && find_view_widget("Box") == &view_widgets().front() &&
              find_view_widget("LinePlot") == &view_widgets().back() && find_view_widget("TreeTable") &&
              !find_view_widget("DataGrid") && !find_view_widget("slider"),
          "The schema must list each built-in kind once, found by its exact name");
    check(view_entry_properties().size() == 3 && view_entry_properties()[0].required &&
              view_entry_properties()[1].required && view_entry_properties()[2].name == "disabled" &&
              view_entry_properties()[2].fallback == "false",
          "An entry must need its key and label, and be enabled unless `disabled` says otherwise");
    check(view_column_properties().size() == 5 && view_column_properties()[2].fallback == "1fr" &&
              view_column_properties()[3].name == "wrap" && view_column_properties()[3].fallback == "true",
          "A TableColumn must default its width to one share and wrap its text");
    const auto names = [](std::span<const ViewPropertyDescriptor> properties) {
        std::vector<std::string> made;
        for (const auto& property : properties)
            made.push_back((property.required ? "" : "?") + std::string(property.event ? "on " : "") +
                           std::string(property.name));
        return made;
    };
    check(names(view_menu_properties()) == std::vector<std::string>{"key", "label", "on activate", "?disabled"} &&
              names(view_menu_item_properties()) == std::vector<std::string>{"key", "label", "on activate", "?icon",
                                                                             "?shortcut", "?checked", "?radio",
                                                                             "?disabled"},
          "A menu and its items must need their key, label and command");
    check(view_section_properties().size() == 4 &&
              std::all_of(view_section_properties().begin(), view_section_properties().begin() + 3,
                          [](const ViewPropertyDescriptor& property) { return property.required; }) &&
              view_section_properties()[3].name == "disabled" && view_section_properties()[3].fallback == "false",
          "A Section must need its key, label and expanded state, and be enabled unless `disabled` says otherwise");
    check(view_component_properties().size() == 4 &&
              std::all_of(view_component_properties().begin(), view_component_properties().end(),
                          [](const ViewPropertyDescriptor& property) { return property.required; }),
          "A Component must need its key, label, draft and value");
    for (const auto& widget : view_widgets()) {
        const std::string kind(widget.kind);
        const auto base = smallest(kind);
        SchemaRun reference;
        const auto mounted = reference.mount(in_view(base));
        check(mounted.diagnostics.empty(),
              kind + "'s smallest source must compose" +
                  (mounted.diagnostics.empty() ? "" : ": " + mounted.diagnostics[0].message));
        for (const auto& property : widget.properties) {
            const auto key = (property.event ? "on " : "") + std::string(property.name);
            const auto named = kind + " `" + key + "`";
            check(!takes_everywhere(property.name), named + " must not hide a property every element takes");
            check(property.type != ViewValueType::numbers && property.type != ViewValueType::strings &&
                      property.type != ViewValueType::size,
                  named + " must use a type its lowering converts");
            check(!property.required || property.fallback.empty(), named + " must not both be required and default");
            // A Checkbox's `checked` and a Switch's `on` bind a state or read a bool.
            const bool either = property.type == ViewValueType::boolean && property.required &&
                                (kind == "Checkbox" || kind == "Switch");
            check((property.type == ViewValueType::state || either) == (property.states != ViewStateTypes::none),
                  named + " must list the states it binds exactly when it binds one");
            check(property.event == (property.type == ViewValueType::command),
                  named + " must be an event if a command");
            check(!property.accepts.empty(), named + " must say what it takes");
            if (property.required) {
                // The smallest source without the property.
                auto source = base;
                const auto at = source.find(" " + key + ": ");
                check(at != std::string::npos, named + " must be in the smallest source");
                source.erase(at, source.find(' ', at + key.size() + 3) - at);
                SchemaRun without;
                check(mentions(without.mount(in_view(source)).diagnostics, "view_property", "needs `" + key + "`"),
                      named + " must be needed");
            }
            if (!property.fallback.empty()) {
                auto source = base;
                source.insert(kind.size() + 3, key + ": " + std::string(property.fallback) + " ");
                SchemaRun written;
                check(written.mount(in_view(source)).diagnostics.empty(), named + "'s default must compose");
                same(reference.app, written.app,
                     (named + "'s written default must present what its absence presents").c_str());
            }
        }
        // Every part the kind generates is listed, so a style's part block can name it: each class a styled element
        // gives a generated node names the style, then a listed part, by its path when it is inside another.
        SchemaRun styled;
        auto probe = base;
        probe.insert(kind.size() + 3, "style: Probe ");
        const auto restyled = styled.mount("style Probe { } " + in_view(probe));
        if (kind == "HostElement") {
            check(mentions(restyled.diagnostics, "view_property", "put it in a Box"),
                  "A HostElement must leave its element's style to the host");
            continue;
        }
        check(restyled.diagnostics.empty(), kind + " must take a style");
        for (const auto& element : styled.app.inspection().elements)
            for (const auto& name : element.classes) {
                if (!name.starts_with("Probe::")) continue;
                const auto part = std::string_view(name).substr(7);
                check(std::find(widget.parts.begin(), widget.parts.end(), part) != widget.parts.end(),
                      kind + " must list its generated part `" + std::string(part) + "`");
            }
        // A property the kind does not take, which tooling would not offer either.
        SchemaRun unknown;
        auto source = base;
        source.insert(kind.size() + 3, "undeclared: 1 ");
        check(mentions(unknown.mount(in_view(source)).diagnostics, "view_property", "has no `undeclared`"),
              kind + " must reject a property its descriptor does not list");
    }
    for (const auto& property : everywhere) {
        if (property.name == "key") continue; // Only an element a `for` repeats takes it.
        std::string sample = property.type == ViewValueType::identifier ? "x"
                             : property.type == ViewValueType::strings  ? "\"a\""
                             : property.type == ViewValueType::color || property.type == ViewValueType::fill ||
                                     property.type == ViewValueType::paint
                                 ? "#102030"
                             : property.type == ViewValueType::keyword
                                 ? std::string(property.accepts.substr(0, property.accepts.find(',')))
                             : property.type == ViewValueType::shape    ? "S { }"
                             : property.type == ViewValueType::effect   ? "none"
                             : property.type == ViewValueType::shadow   ? "shadow(0 1, 2, #102030)"
                             : property.type == ViewValueType::gradient ? "linear(0 0, 0 1, #102030, #10203000)"
                             : property.type == ViewValueType::matrix   ? "saturation(0.5)"
                             : property.type == ViewValueType::timings  ? "{ }"
                             : property.type == ViewValueType::boolean  ? "true"
                             : property.name.ends_with("span")          ? "2"
                                                                        : "1";
        // `style` names a style the file declares, `variant` one of its variants, and `shape` a shape shader the file
        // imports.
        const bool variant = property.name == "variant";
        const auto source = std::string(property.name == "style" ? "style x { } " : "") +
                            (variant ? "style x { variant x { } } " : "") +
                            (property.type == ViewValueType::shape ? "import shader \"s.slang\" as S\n" : "") +
                            "view V { Box { " + (variant ? "style: x  " : "") + std::string(property.name) +
                            (property.type == ViewValueType::timings ? " " : ": ") + sample + " } }";
        const auto shape = [](std::string_view) {
            return std::optional<ViewShader>(ViewShader{"test.shape", {ShaderProfile::sdf_v1, {}}});
        };
        // `font` names a font the host registered; the sample registers the name it writes.
        check(load_view(source, "test.kumihimo", ViewScope().font("x", FontId{1}).shaders(shape)).diagnostics.empty(),
              "Every element must take `" + std::string(property.name) + "`");
    }
}

// `style` declarations lower to scoped rules for the classes of their file and names, resolved after the host's sheet:
// a view whose Button takes a style presents what a C++ Button with the same scoped rules in the host's sheet presents,
// hovered and pressed, and a reload applies an edited style.
void styles() {
    PlaceholderTextShaper text;
    const Color red{1, 0, 0, 1}, blue{0, 0, 1, 1}, primary{0x44 / 255.0f, 0x66 / 255.0f, 1, 1},
        lighter{0x55 / 255.0f, 0x77 / 255.0f, 1, 1}, darker{0x33 / 255.0f, 0x55 / 255.0f, 0xdd / 255.0f, 1};
    // The host's rules for a class of its own: a base rule and a focus rule, both of which the view's style replaces.
    const std::vector<StyleRule> host_rules{
        {StyleSelector::of_class("Primary"), {.background = red, .corner_radius = 3.0f}, {}},
        {StyleSelector::of_class("Primary", {.focus = true}), {.background = blue}, {}},
    };
    // The same host rules followed by what the view's style declares.
    // A view's background color declares the whole fill, as the C++ fill modifier does.
    auto rules = host_rules;
    auto base = Solid(primary).declarations();
    base.padding = Edges{8, 16, 8, 16};
    base.text.font = FontId{4};
    const std::string scoped = "styled.kumihimo#Primary";
    rules.push_back({StyleSelector::of_class(scoped), base, {}, true});
    rules.push_back({StyleSelector::of_class(scoped, {.hover = true}), Solid(lighter).declarations(), {}, true});
    rules.push_back({StyleSelector::of_class(scoped, {.active = true}), Solid(darker).declarations(), {}, true});
    const StyleSheet host{host_rules}, combined{rules};
    Runtime cpp({.viewport = {320, 120}, .text = &text, .sheet = &combined}),
        view({.viewport = {320, 120}, .text = &text, .sheet = &host});
    int applied = 0;
    const auto apply = [&](Runtime& app) {
        return take(app.command(Command("app.apply", "Apply").run([&](Change&) { ++applied; })));
    };
    const auto cpp_apply = apply(cpp);
    (void)apply(view);
    view.font("mono", FontId{4});
    take(cpp.mount(Column({Button("Apply", cpp_apply).id("apply").classes({"wide", "Primary", scoped}),
                           Button("Other", cpp_apply).id("other")})
                       .id("root")
                       .gap(4)));
    const std::string source = R"view(
style Primary {
    padding: 8 16
    background: #4466FF
    font: mono
    hover { background: #5577FF }
    active { background: #3355DD }
}
view Styled {
    Column {
        id: root
        gap: 4
        Button { id: apply  style: Primary  classes: "wide" "Primary"  label: "Apply"  on activate: app.apply }
        Button { id: other  label: "Other"  on activate: app.apply }
    }
}
)view";
    const auto loaded = take(Runtime::load_view(source, "styled.kumihimo"));
    const auto sheet = take(loaded.sheet(ViewScope().font("mono", FontId{4})));
    check(sheet.rules.size() == 3 && sheet.rules[0] == rules[2] && sheet.rules[1] == rules[3] &&
              sheet.rules[2] == rules[4],
          "A style must lower to a rule for its class and one for each state block, in source order");
    take(view.mount(loaded));
    same(cpp, view, "A view's style must present what the same rules in the host's sheet present");
    const auto element = [](const Runtime& app, std::string_view id) -> const InspectionElement& {
        const auto& inspection = app.inspection();
        return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index];
    };
    check(element(view, "apply").style.background == primary && element(view, "apply").style.corner_radius == 3 &&
              element(view, "other").style.background != primary,
          "A view's style must replace the host's values it declares and keep the others");
    std::int64_t time = 0;
    const auto center = [&](const Runtime& app, std::string_view id) {
        const auto box = element(app, id).geometry->border_box;
        return Point{box.origin.x + box.size.width / 2, box.origin.y + box.size.height / 2};
    };
    const auto send = [&](Runtime& app, decltype(InputEvent::data) data) {
        (void)take(app.dispatch({std::chrono::microseconds(++time), std::move(data)}, CommandSource::pointer));
    };
    for (auto* app : {&cpp, &view}) send(*app, PointerMove{{1}, center(*app, "apply")});
    same(cpp, view, "A hovered view style must present what the hovered host rules present");
    check(element(view, "apply").style.background == lighter, "A style's hover block must apply on hover");
    for (auto* app : {&cpp, &view}) send(*app, PointerDown{{1}, center(*app, "apply")});
    same(cpp, view, "A pressed view style must present what the pressed host rules present");
    check(element(view, "apply").style.background == darker, "A style's active block must apply while pressed");
    for (auto* app : {&cpp, &view}) send(*app, PointerUp{{1}, center(*app, "apply")});
    check(applied == 2, "A styled Button must request its command");
    // The host's focus rule, though a state rule, precedes the view's base rule.
    for (auto* app : {&cpp, &view}) {
        send(*app, PointerMove{{1}, {300, 110}});
        (void)take(app->update([](Change& change) { change.focus("apply"); }));
    }
    same(cpp, view, "A focused view style must present what the focused host rules present");
    check(element(view, "apply").style.background == primary, "A view's base rule must outrank a host's state rule");

    // A sheet the host gives later keeps the view's styles after it; the old sheet's radius gives way to the Button look's.
    (void)take(view.update([&](Change& change) {
        change.focus("other");
        change.sheet(StyleSheet{{{StyleSelector::of_class("Primary"), {.border_color = red}, {}}}});
    }));
    check(element(view, "apply").style.background == primary && element(view, "apply").style.border_color == red &&
              element(view, "apply").style.corner_radius == 6,
          "A replaced host sheet must keep the view's styles after it");

    // A reload applies an edited style; a rejected one keeps the accepted styles.
    auto edited = source;
    edited.replace(edited.find("background: #4466FF"), 19, "background: #FF0000");
    check(static_cast<bool>(view.reload(take(Runtime::load_view(edited, "styled.kumihimo")))) &&
              element(view, "apply").style.background == red,
          "A reload must apply an edited style");
    auto broken = source;
    broken.replace(broken.find("font: mono"), 10, "font: serif");
    const auto rejected = view.reload(take(Runtime::load_view(broken, "styled.kumihimo")));
    check(!rejected &&
              std::any_of(rejected.diagnostics.begin(), rejected.diagnostics.end(),
                          [](const Diagnostic& error) {
                              return error.code == "view_name" && error.message.find("serif") != std::string::npos;
                          }) &&
              element(view, "apply").style.background == red,
          "A reload whose style names an unregistered font must be rejected and keep the accepted styles");
    auto unstyled = edited;
    unstyled.replace(unstyled.find("style: Primary  "), 16, "");
    check(static_cast<bool>(view.reload(take(Runtime::load_view(unstyled, "styled.kumihimo")))) &&
              element(view, "apply").style.background != red,
          "A reload whose element no longer names the style must stop applying it");

    // Diagnostics: what a style cannot declare, an undeclared state, a repeated block or property, an undeclared
    // style and a repeated style.
    const auto expect = [&](const std::string& written, std::string_view code, std::string_view covered,
                            const char* message) {
        check(reports(load(written, ViewScope().font("mono", FontId{4})), code, written, covered), message);
    };
    const std::string plain = " view V { Column { Text { text: \"A\"  style: S } } }";
    expect("style S { label: \"x\" }" + plain, "view_property", "label: \"x\"",
           "A style must reject a property that does not style");
    expect("style S { id: s }" + plain, "view_property", "id: s", "A style must reject `id`");
    expect("style S { pressed { color: #000000 } }" + plain, "view_property", "pressed { color: #000000 }",
           "A style must reject a block that is not a state");
    expect("style S { hover { } hover { } }" + plain, "view_property", "hover { }",
           "A style must reject a repeated state block");
    expect("style S { gap: 1 gap: 2 }" + plain, "view_property", "gap: 2", "A style must reject a repeated property");
    expect("style S { gap: \"wide\" }" + plain, "view_value", "\"wide\"", "A style must check its values");
    expect("style S { font: serif }" + plain, "view_name", "serif", "A style must reject an unregistered font");
    expect("style T { }" + plain, "view_name", "S", "An element must name a declared style");
    expect("style S { } style S { }" + plain, "view_syntax", "S", "A style must be declared once");
    expect("style S { hover { focus { } } }" + plain, "view_syntax", "{", "A state block must not nest blocks");
    const std::string misdeclared = "style S { label: \"x\" }" + plain;
    check(reports(take(LoadedView::parse(misdeclared, "test.kumihimo")).sheet(), "view_property", misdeclared,
                  "label: \"x\""),
          "LoadedView::sheet must report what a style cannot declare");
    // check_view reports a style's problems, and leaves a font it cannot know unchecked.
    const auto checked = take(LoadedView::parse(
        "style S { font: serif  label: \"x\" }\nview V { input caption: string\n Text { text: caption  style: S } }",
        "test.kumihimo"));
    const auto problems = check_view(checked);
    check(problems.size() == 1 && problems[0].code == "view_property", "check_view must report a style's problems");

    // A file uses its own styles and those of the files it imports.
    std::map<std::string, std::string, std::less<>> files{
        {"theme.kumihimo", "style Muted { color: #808080 }\n"},
        {"label.kumihimo", "component Label {\n    Text { text: \"A\"  style: Muted }\n}\n"},
        {"themed.kumihimo",
         "import \"theme.kumihimo\"\ncomponent Label {\n    Text { text: \"A\"  style: Muted }\n}\n"},
    };
    const ViewSources sources = [&](std::string_view file) -> std::optional<std::string> {
        const auto found = files.find(file);
        return found == files.end() ? std::nullopt : std::optional(found->second);
    };
    const auto compose = [&](const std::string& written) {
        auto parsed = LoadedView::parse(written, "test.kumihimo", sources);
        if (!parsed) return Result<Element>{std::nullopt, std::move(parsed.diagnostics)};
        return parsed.value->compose();
    };
    const std::string imported = "import \"themed.kumihimo\"\nview V { Column { Label { } } }";
    check(static_cast<bool>(compose(imported)), "A component must use the styles of the files its file imports");
    const auto unimported = compose("import \"theme.kumihimo\"\nimport \"label.kumihimo\"\nview V { Label { } }");
    check(std::any_of(unimported.diagnostics.begin(), unimported.diagnostics.end(),
                      [](const Diagnostic& error) {
                          return error.code == "view_name" && error.source &&
                                 error.source->location.file == "label.kumihimo";
                      }),
          "A file must not use a style of a file it does not import");
}

// Margins, borders, corner radii, overflow and absolute placement written in a view, on an element and in a style,
// present what the same C++ style declarations present.
void box_style_parity() {
    PlaceholderTextShaper text;
    const Color edge{0.2f, 0.3f, 0.4f, 1};
    Runtime cpp({.viewport = {320, 200}, .text = &text}), view({.viewport = {320, 200}, .text = &text});
    for (auto* app : {&cpp, &view}) (void)take(app->command(Command("app.tool", "Tool").run([](Change&) {})));
    const StyleDeclarations toolbar{.border = Edges{1, 2, 1, 2},
                                    .padding = Edges{4, 4, 4, 4},
                                    .border_color = edge,
                                    .corner_radius = 6.0f,
                                    .position = Position::absolute,
                                    .left = std::optional<float>{8.0f},
                                    .top = std::optional<float>{-4.0f}};
    take(
        cpp.mount(Column({Column({}).id("scene").style({.height = Dimension::points(120), .margin = Edges{4, 8, 4, 8}}),
                          Row({Button("Orbit", "app.tool").id("orbit").style({.corner_radius = 3.0f})})
                              .id("toolbar")
                              .classes({"Toolbar"})
                              .style(toolbar),
                          Text("Status").id("status").style({.position = Position::absolute,
                                                             .right = std::optional<float>{0.0f},
                                                             .bottom = std::optional<float>{0.0f}})})
                      .id("root")
                      .style({.overflow = Overflow::clip})));
    const std::string source = R"view(
style Toolbar {
    position: absolute
    left: 8
    top: -4
    border: 1 2
    border_color: rgb(0.2, 0.3, 0.4)
    corner_radius: 6
    padding: 4
}
view Boxes {
    Column {
        id: root
        overflow: clip
        Column { id: scene  margin: 4 8  height: 120 }
        Row { id: toolbar  style: Toolbar  Button { id: orbit  label: "Orbit"  corner_radius: 3  on activate: app.tool } }
        Text { id: status  text: "Status"  position: absolute  right: 0  bottom: 0  left: auto }
    }
}
)view";
    take(view.mount(take(Runtime::load_view(source, "boxes.kumihimo"))));
    same(cpp, view, "A view's box styles must present what the same C++ declarations present");

    const auto expect = [&](const std::string& written, std::string_view covered, const char* message) {
        check(reports(load(written), "view_value", written, covered), message);
    };
    expect("view V { Column { border: -1 } }", "-1", "A negative border must be reported at its value");
    expect("view V { Column { margin: 1 2 3 } }", "1 2 3", "Three margins must be reported");
    expect("view V { Column { padding: 4 -2 } }", "4 -2", "A negative padding must be reported at its value");
    expect("view V { Column { corner_radius: -3 } }", "-3", "A negative corner radius must be reported");
    expect("view V { Column { overflow: hidden } }", "hidden", "An undeclared overflow must be reported");
    expect("view V { Column { position: fixed } }", "fixed", "An undeclared position must be reported");
    expect("view V { Column { left: \"8\" } }", "\"8\"", "A quoted offset must be reported");
    expect("view V { Column { top: 10% } }", "10%", "A percentage offset must be reported");
}

// A style's `part label` block styles the label a Button composes: a narrow label wraps inside its centered Button and
// takes the part's color, as the same rules in the host's sheet present it, and a Button of another style keeps its
// label as it was.
void button_parts() {
    PlaceholderTextShaper text;
    const Color red{1, 0, 0, 1};
    const auto source = [](std::string_view header, std::string_view styled) {
        return std::string(header) + R"view(
view Menu {
    Column {
        id: root
        Button { id: start  )view" +
               std::string(styled) + R"view(  label: "Start Game"  on activate: app.press }
        Button { id: quit  label: "Quit Game"  on activate: app.press }
    }
}
)view";
    };
    const std::string styled = source(R"view(
style MenuButton {
    align: center
    part label {
        width: 40
        color: #FF0000
    }
}
)view",
                                      "style: MenuButton");
    const std::string classed = source("", "classes: \"MenuButton\"");
    const StyleSheet host{{
        {StyleSelector::of_class("MenuButton"), {.align = Align::center}, {}},
        {StyleSelector::of_class("MenuButton::label"), {.width = Dimension::points(40), .color = red}, {}},
    }};
    struct Run {
        Runtime app;
        Run(PlaceholderTextShaper& text, const StyleSheet* sheet, const std::string& source)
            : app({.viewport = {320, 240}, .text = &text, .sheet = sheet}) {
            take(app.command(Command("app.press", "Press")));
            take(app.mount(take(Runtime::load_view(source, "menu.kumihimo"))));
        }
    };
    Run view(text, nullptr, styled), cpp(text, &host, classed);
    check(take(take(Runtime::load_view(styled, "menu.kumihimo")).sheet()) == owned_by("menu.kumihimo", host),
          "A Button's part block must lower to a rule for the class `<style>::label`");
    same(cpp.app, view.app, "A view's Button label part must present what the same rules in the host's sheet present");
    const auto& inspection = view.app.inspection();
    const auto label = [&](std::string_view id) -> const InspectionElement& {
        return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index + 1];
    };
    const auto& start = label("start");
    // Two lines of the Button look's 14-unit ui text, each 1.25 em.
    check(start.style.color == red && start.geometry->border_box.size == Size{40, 35},
          "The styled label must take its part's color and wrap to two lines at its part's width");
    check(label("quit").style.color != red && label("quit").geometry->border_box.size.height == 17.5f,
          "A Button without the style must keep its label on one line in its own color");
}

// A style's `part <name>` blocks style the parts a widget composes, each lowering to a rule for the class
// `<style>::<part>`: a view whose Dropdown, Checkbox and Accordion take a style with parts presents what the same view
// presents with those rules in the host's sheet, and the Dropdown's value takes its part's color, not its label.
void parts() {
    PlaceholderTextShaper text;
    const Color red{1, 0, 0, 1}, blue{0, 0, 1, 1};
    const auto with_style = [](std::string_view header, std::string_view styled) {
        return std::string(header) + R"view(
view Parts {
    Column {
        id: root
        Dropdown { id: quality  )view" +
               std::string(styled) + R"view(  label: "Quality"  selected: bind(choice)  open: bind(open)
            Option { key: low  label: "Low" }
            Option { key: high  label: "High" }
        }
        Checkbox { id: enable  )view" +
               std::string(styled) + R"view(  label: "Enable"  checked: bind(on) }
        Accordion { id: help  )view" +
               std::string(styled) + R"view(
            Section { key: tips  label: "Tips"  expanded: bind(on)  Text { id: tip  text: "Tip" } }
        }
    }
}
)view";
    };
    const std::string styled = with_style(R"view(
style Value {
    part value { color: #FF0000  font: mono }
    part marker {
        font: mono
        hover { color: #0000FF }
    }
}
)view",
                                          "style: Value");
    const std::string classed = with_style("", "classes: \"Value\"");
    const StyleSheet host{{
        {StyleSelector::of_class("Value"), {}, {}},
        {StyleSelector::of_class("Value::value"), {.text = {.font = FontId{4}}, .color = red}, {}},
        {StyleSelector::of_class("Value::marker"), {.text = {.font = FontId{4}}}, {}},
        {StyleSelector::of_class("Value::marker", {.hover = true}), {.color = blue}, {}},
    }};
    struct Run {
        Runtime app;
        Run(PlaceholderTextShaper& text, const StyleSheet* sheet, const std::string& source)
            : app({.viewport = {320, 240}, .text = &text, .sheet = sheet}) {
            (void)app.state("choice", std::string("high"));
            (void)app.state("open", false);
            (void)app.state("on", true);
            app.font("mono", FontId{4});
            take(app.mount(take(Runtime::load_view(source, "parts.kumihimo"))));
        }
    };
    Run view(text, nullptr, styled), cpp(text, &host, classed);
    const auto sheet =
        take(take(Runtime::load_view(styled, "parts.kumihimo")).sheet(ViewScope().font("mono", FontId{4})));
    check(sheet == owned_by("parts.kumihimo", host),
          "Part blocks must lower to rules for the classes `<style>::<part>`, after the style's own");
    same(cpp.app, view.app, "A view's parts must present what the same rules in the host's sheet present");
    const auto& inspection = view.app.inspection();
    const auto trigger = take(resolve_target(inspection, AuthorIdTarget{"quality-trigger"})).index;
    const auto& label = inspection.elements[trigger + 1].style;
    const auto& value = inspection.elements[trigger + 2].style;
    check(value.color == red && value.text.font == FontId{4} && label.color != red && label.text.font != FontId{4},
          "A Dropdown's value part must take its rule without its label");
    const auto tip = take(resolve_target(inspection, AuthorIdTarget{"tip"})).index;
    check(inspection.elements[tip].style.color != red, "Content an Accordion places must not take its parts' rules");
    // Hovering the Checkbox's marker applies the part's hover block.
    std::int64_t time = 0;
    const auto box = [&](const Runtime& app) {
        const auto& elements = app.inspection().elements;
        const auto owner = take(resolve_target(app.inspection(), AuthorIdTarget{"enable"})).index;
        const auto geometry = elements[owner + 1].geometry->border_box;
        return Point{geometry.origin.x + geometry.size.width / 2, geometry.origin.y + geometry.size.height / 2};
    };
    for (auto* run : {&cpp, &view})
        (void)take(run->app.dispatch({std::chrono::microseconds(++time), PointerMove{{1}, box(run->app)}},
                                     CommandSource::pointer));
    same(cpp.app, view.app, "A hovered part must present what the hovered host rules present");
    const auto marker = take(resolve_target(view.app.inspection(), AuthorIdTarget{"enable"})).index + 1;
    check(view.app.inspection().elements[marker].style.color == blue, "A part's hover block must apply on hover");

    // Diagnostics: a part no element composes, a repeated part block and a part block inside a part block.
    const auto expect = [&](const std::string& written, std::string_view code, std::string_view covered,
                            const char* message) { check(reports(load(written), code, written, covered), message); };
    const std::string plain = " view V { Text { text: \"A\"  style: S } }";
    expect("style S { part knob { gap: 1 } }" + plain, "view_property", "part knob { gap: 1 }",
           "A part no element composes must be reported");
    expect("style S { part value { } part value { } }" + plain, "view_property", "part value { }",
           "A repeated part block must be reported");
    expect("style S { part value { pressed { } } }" + plain, "view_property", "pressed { }",
           "A part's block must be a state");
    expect("style S { part value { part label { } } }" + plain, "view_property", "part label { }",
           "A part no element composes in that part must be reported");
    expect("style S { part component { part field { part value { } } } }" + plain, "view_syntax", "part",
           "A nested part block must not hold another");
    check(find_view_widget("Dropdown")->parts.size() == 4 && find_view_widget("Checkbox")->parts.size() == 2 &&
              find_view_widget("Accordion")->parts.size() == 5 && find_view_widget("Slider")->parts.size() == 7 &&
              find_view_widget("Button")->parts.size() == 2 && find_view_widget("Text")->parts.empty(),
          "The schema must list each kind's parts");
}

// A style's variant blocks lower to rules for the class `<style>.<variant>` after the style's own rules, so they replace
// what the style declares, and `variant:` gives an element that class after the style's: a bare name, a string and a
// component prop choose alike, and an empty string chooses none.
void variants() {
    PlaceholderTextShaper text;
    const Color red{1, 0, 0, 1}, green{0, 1, 0, 1}, blue{0, 0, 1, 1};
    const std::string chip = R"view(
style Chip {
    padding: 4
    background: #00FF00
    part marker { color: #00FF00 }
    variant danger {
        background: #FF0000
        hover { background: #0000FF }
        part marker { color: #0000FF }
    }
    variant plain { }
}
)view";
    const auto chips = [](std::string_view header, std::string_view a, std::string_view b, std::string_view c) {
        return std::string(header) + R"view(
view Chips {
    Column {
        Checkbox { id: a  )view" +
               std::string(a) + R"view(  label: "A"  checked: bind(on) }
        Checkbox { id: b  )view" +
               std::string(b) + R"view(  label: "B"  checked: bind(on) }
        Checkbox { id: c  )view" +
               std::string(c) + R"view(  label: "C"  checked: bind(on) }
    }
}
)view";
    };
    const auto styled =
        chips(chip, "style: Chip  variant: danger", "style: Chip  variant: \"plain\"", "style: Chip  variant: \"\"");
    const auto classed =
        chips("", "classes: \"Chip\" \"Chip.danger\"", "classes: \"Chip\" \"Chip.plain\"", "classes: \"Chip\"");
    auto base = Solid(green).declarations();
    base.padding = Edges{4, 4, 4, 4};
    const StyleSheet host{{
        {StyleSelector::of_class("Chip"), base, {}},
        {StyleSelector::of_class("Chip::marker"), {.color = green}, {}},
        {StyleSelector::of_class("Chip.danger"), Solid(red).declarations(), {}},
        {StyleSelector::of_class("Chip.danger", {.hover = true}), Solid(blue).declarations(), {}},
        {StyleSelector::of_class("Chip.danger::marker"), {.color = blue}, {}},
        {StyleSelector::of_class("Chip.plain"), {}, {}},
    }};
    struct Run {
        Runtime app;
        Run(PlaceholderTextShaper& text, const StyleSheet* sheet, const std::string& source)
            : app({.viewport = {320, 240}, .text = &text, .sheet = sheet}) {
            (void)app.state("on", true);
            take(app.mount(take(Runtime::load_view(source, "chips.kumihimo"))));
        }
    };
    const auto sheet = take(take(Runtime::load_view(styled, "chips.kumihimo")).sheet());
    check(sheet == owned_by("chips.kumihimo", host),
          "Variant blocks must lower to rules for the classes `<style>.<variant>`, after the style's own");
    Run view(text, nullptr, styled), cpp(text, &host, classed);
    same(cpp.app, view.app, "A view's variants must present what the same classes and rules in C++ present");
    const auto element = [](const Runtime& app, std::string_view id, std::size_t offset = 0) {
        const auto& inspection = app.inspection();
        return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index + offset]
            .style;
    };
    check(element(view.app, "a").background == red && element(view.app, "b").background == green &&
              element(view.app, "c").background == green,
          "A variant's base rule must replace the style's, and `plain` and an empty string must keep the style's");
    check(element(view.app, "a", 1).color == blue && element(view.app, "b", 1).color == green,
          "A variant's part block must replace the style's part rule");
    std::int64_t time = 0;
    const auto centre = [&](const Runtime& app) {
        const auto& elements = app.inspection().elements;
        const auto geometry =
            elements[take(resolve_target(app.inspection(), AuthorIdTarget{"a"})).index].geometry->border_box;
        return Point{geometry.origin.x + geometry.size.width / 2, geometry.origin.y + geometry.size.height / 2};
    };
    for (auto* run : {&cpp, &view})
        (void)take(run->app.dispatch({std::chrono::microseconds(++time), PointerMove{{1}, centre(run->app)}},
                                     CommandSource::pointer));
    same(cpp.app, view.app, "A hovered variant must present what the hovered host rules present");
    check(element(view.app, "a").background == blue, "A variant's hover block must apply on hover");

    // A component prop chooses the variant of its invocation, and an expression chooses one too.
    const auto tagged = [](std::string_view header, std::string_view chosen) {
        return std::string(header) + R"view(
component Tagged {
    prop tone: string
    Checkbox { id: tagged  )view" +
               std::string(chosen) +
               R"view(  label: "T"  checked: bind(on) }
}
view Tags { Column { Tagged { tone: "danger" } } }
)view";
    };
    Run prop(text, nullptr, tagged(chip, "style: Chip  variant: tone")),
        prop_cpp(text, &host, tagged("", "classes: \"Chip\" \"Chip.danger\""));
    same(prop_cpp.app, prop.app, "A component prop must choose a variant as a bare name does");
    Run joined(text, nullptr, tagged(chip, "style: Chip  variant: \"dan\" + \"ger\""));
    same(prop_cpp.app, joined.app, "An expression must choose a variant as a bare name does");

    // Diagnostics, from load_view and check_view alike where the value is written out.
    const auto expect = [&](const std::string& written, std::string_view code, std::string_view covered,
                            const char* message) { check(reports(load(written), code, written, covered), message); };
    const std::string plain = " view V { Text { text: \"A\"  style: S } }";
    expect("style S { variant v { } variant v { } }" + plain, "view_property", "variant v { }",
           "A repeated variant block must be reported");
    expect("style S { variant v { pressed { } } }" + plain, "view_property", "pressed { }",
           "A variant's block must be a state or a part");
    expect("style S { variant v { part knob { } } }" + plain, "view_property", "part knob { }",
           "A variant's part block must name a part some element composes");
    expect("style S { variant v { variant w { } } }" + plain, "view_syntax", "variant",
           "A variant block must not hold another");
    expect("style S { part value { variant v { } } }" + plain, "view_syntax", "variant",
           "A part block must not hold a variant");
    expect("style S { variant: v }" + plain, "view_property", "variant: v",
           "A style must not set `variant` as a property");
    const std::string without = "view V { Text { text: \"A\"  variant: v } }";
    expect(without, "view_property", "variant: v", "`variant` without `style` must be reported");
    const std::string undeclared = "style S { variant v { } } view V { Text { text: \"A\"  style: S  variant: w } }";
    expect(undeclared, "view_name", "w", "A variant the style does not declare must be reported");
    const auto checked = [](const std::string& source) {
        return Result<bool>{std::nullopt, check_view(take(LoadedView::parse(source, "test.kumihimo")))};
    };
    const auto declared = [](std::string_view header, std::string_view element) {
        return std::string(header) + "view V {\n    input title: string\n    " + std::string(element) + "\n}";
    };
    const auto unknown = declared("style S { variant v { } } ", "Text { text: title  style: S  variant: w }");
    const auto bare = declared("", "Text { text: title  variant: v }");
    check(reports(checked(unknown), "view_name", unknown, "w") &&
              reports(checked(bare), "view_property", bare, "variant: v"),
          "check_view must report a written-out variant the style does not declare, and one without a style");
    check(check_view(take(LoadedView::parse(declared(chip, "Text { text: title  style: Chip  variant: danger }"),
                                            "test.kumihimo")))
              .empty(),
          "check_view must accept a declared variant");
    const auto formatted =
        take(format_view("style S{variant v{background:#FF0000 part marker{color:#0000FF}}}", "test.kumihimo"));
    check(formatted == "style S {\n    variant v { background: #FF0000  part marker { color: #0000FF } }\n}\n",
          "format_view must print a variant block as a part block");
}

// One Slider behavior in two presentations: a Settings Slider with the widget's look and a HUD Slider whose style's
// track, fill and thumb parts replace it take the same values from presses at the same fractions of their tracks,
// from drags and from keys.
void hud_slider() {
    PlaceholderTextShaper text;
    const auto source = [](std::string_view header, std::string_view styled) {
        return std::string(header) + R"view(
view Volume {
    Column {
        id: root
        padding: 8
        Slider { id: volume  )view" +
               std::string(styled) + R"view(  label: "Volume"  value: bind(volume)  min: 0  max: 100  step: 5 }
    }
}
)view";
    };
    struct Run {
        Runtime app;
        Signal<int> volume;
        Run(PlaceholderTextShaper& text, const std::string& written)
            : app({.viewport = {480, 160}, .text = &text}), volume(app.state("volume", 50)) {
            take(app.mount(take(Runtime::load_view(written, "volume.kumihimo"))));
        }
    };
    Run settings(text, source("", "")), hud(text, source(R"view(
style Hud {
    part caption { gap: 12 }
    part value { color: #44CCFF }
    part track { width: 320  padding: 0 6 }
    part rail { height: 24  background: #102030  corner_radius: 12 }
    part fill { background: #44CCFF  corner_radius: 12 }
    part thumb {
        width: 24
        height: 24
        corner_radius: 12
        background: #FFFFFF
        hover { background: #DDEEFF }
    }
}
)view",
                                                         "style: Hud"));
    const auto box = [](const Runtime& app, std::string_view id) {
        const auto& inspection = app.inspection();
        return *inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index].geometry;
    };
    check(box(hud.app, "volume-track").border_box.size.width == 320 &&
              box(hud.app, "volume-thumb").border_box.size.width == 24 &&
              box(settings.app, "volume-track").border_box.size.width == 200,
          "A HUD style's parts must replace the Slider's look");
    // The thumb sits at the value in both: its center at the value's fraction of the room it travels.
    const auto center = [&](const Runtime& app) {
        const auto thumb = box(app, "volume-thumb").border_box;
        return thumb.origin.x + thumb.size.width / 2;
    };
    const auto at = [&](const Runtime& app, double fraction) {
        const auto track = box(app, "volume-track");
        const auto thumb = box(app, "volume-thumb").border_box.size.width;
        const auto& content = track.content_box;
        return Point{static_cast<float>(content.origin.x + thumb / 2 + fraction * (content.size.width - thumb)),
                     track.border_box.origin.y + track.border_box.size.height / 2};
    };
    check(std::abs(center(settings.app) - at(settings.app, .5).x) < .01f &&
              std::abs(center(hud.app) - at(hud.app, .5).x) < .01f,
          "Each Slider's thumb must sit at its value");
    std::int64_t time = 0;
    const auto send = [&](Runtime& app, decltype(InputEvent::data) data) {
        (void)take(app.dispatch({std::chrono::microseconds(++time), std::move(data)}, CommandSource::pointer));
    };
    for (const double fraction : {.2, .85, 0., 1.}) {
        for (auto* run : {&settings, &hud}) {
            send(run->app, PointerDown{{1}, at(run->app, fraction)});
            send(run->app, PointerUp{{1}, at(run->app, fraction)});
        }
        check(settings.volume.read() == hud.volume.read() &&
                  settings.volume.read() == static_cast<int>(std::lround(fraction * 20)) * 5,
              "Presses at the same fraction of either track must take the same value");
    }
    // A drag from the thumb, and keys, change both alike.
    for (auto* run : {&settings, &hud}) {
        send(run->app, PointerDown{{1}, at(run->app, 1.)});
        send(run->app, PointerMove{{1}, at(run->app, .4)});
        send(run->app, PointerUp{{1}, at(run->app, .4)});
    }
    check(settings.volume.read() == 40 && hud.volume.read() == 40, "A drag must take the same value on either track");
    for (auto* run : {&settings, &hud}) {
        (void)take(run->app.update([](Change& change) { change.focus("volume"); }));
        (void)take(
            run->app.dispatch({std::chrono::microseconds(++time), KeyDown{Key::right}}, CommandSource::keyboard));
    }
    check(settings.volume.read() == 45 && hud.volume.read() == 45, "A key must step either Slider alike");
    const auto value_color = [&](const Runtime& app) {
        const auto& inspection = app.inspection();
        return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{"volume"})).index + 3].style.color;
    };
    check(value_color(hud.app) == Color{0x44 / 255.0f, 0xcc / 255.0f, 1, 1} &&
              value_color(settings.app) != value_color(hud.app),
          "A HUD Slider's value part must take its rule");
}

// A Slang fill written in a view requests what the same C++ Shader requests and follows the host values its
// parameters read. Each composition checks it against the declaration the host resolves now, so a reloaded shader
// the view's values do not satisfy is rejected at the value while the accepted paint stays.
void shaders() {
    PlaceholderTextShaper text;
    const ShaderParameters aurora{
        ShaderProfile::fill_v1,
        {{"intensity", ProceduralValueKind::number},
         {"tint", ProceduralValueKind::color},
         {"center", ProceduralValueKind::point},
         {"speed", ProceduralValueKind::number, ShaderParameterEditorMetadata{.default_value = ProceduralValue{.4f}}}}};
    ViewShader current{"test.aurora", aurora};
    const ViewShaders shaders = [&](std::string_view file) -> std::optional<ViewShader> {
        if (file == "shaders/aurora.slang") return current;
        return std::nullopt;
    };
    ShaderCatalog catalog;
    catalog.fills.emplace("test.aurora", aurora);
    const std::string hud = R"view(import shader "../shaders/aurora.slang" as Aurora

view Hud {
    Column {
        id: root
        Column {
            id: card
            width: 40
            height: 40
            background: Aurora {
                intensity: level
                tint: tint
                center: 0.25 0.75
                time: 1.5
                time_rate: 0.5
                opacity: 0.75
                fallback: #FF0000
            }
        }
    }
}
)view";
    const HsvColor teal{180, .5, .8};
    Runtime cpp({.viewport = {160, 80}, .text = &text, .shaders = &catalog}),
        view({.viewport = {160, 80}, .text = &text, .shaders = &catalog});
    const auto level = view.state("level", .3f);
    const auto tint = view.state("tint", teal);
    take(cpp.mount(Column({Column({}).id("card").width(40.f).height(40.f).fill(Shader("test.aurora")
                                                                                   .param("intensity", .3f)
                                                                                   .param("tint", to_color(teal))
                                                                                   .param("center", Point{.25f, .75f})
                                                                                   .param("speed", .4f)
                                                                                   .time(1.5f)
                                                                                   .time_rate(.5f)
                                                                                   .opacity(.75f)
                                                                                   .fallback(Color{1, 0, 0, 1}))})
                       .id("root")));
    view.view_shaders(shaders);
    const auto loaded = take(Runtime::load_view(hud, "hud/hud.kumihimo"));
    check(loaded.shader_files() == std::vector<std::string>{"shaders/aurora.slang"},
          "A view must name the shader files it imports, by identity");
    take(view.mount(loaded));
    same(cpp, view,
         "A view's shader fill, with its time, rate, opacity and fallback, must request what the same C++ "
         "Shader requests");
    const auto requested = [](const Runtime& app) {
        for (const auto& command : app.frame().commands)
            if (const auto* rect = std::get_if<DrawRect>(&command); rect && rect->procedural)
                return *rect->procedural->named_parameters;
        throw std::runtime_error("The shader fill is missing from paint");
    };
    const HsvColor amber{30, 1, 1};
    take(view.update([&](Change& change) {
        change.set(level, .9f);
        change.set(tint, amber);
    }));
    check(requested(view).at("intensity") == ProceduralValue{.9f} &&
              requested(view).at("tint") == ProceduralValue{to_color(amber)},
          "A shader parameter must follow the host value it reads");
    // A reload that renames a parameter rejects the view at the value it gives and at the instance missing the new
    // one, and keeps the accepted paint.
    const auto at = [&](const auto& result, std::string_view code, std::string_view covered) {
        return std::any_of(result.diagnostics.begin(), result.diagnostics.end(), [&](const Diagnostic& error) {
            if (error.code != code || !error.source || error.source->location.file != "hud/hud.kumihimo") return false;
            const auto& span = error.source->location.span;
            return std::string_view(hud).substr(span.begin, span.end - span.begin) == covered;
        });
    };
    const auto frame = view.frame();
    auto reloaded = catalog;
    current.parameters.parameters[0].name = "strength";
    reloaded.fills["test.aurora"] = current.parameters;
    const auto rejected = view.update([&](Change& change) { change.shaders(reloaded); });
    check(!rejected && at(rejected, "view_property", "intensity: level") && at(rejected, "view_value", "Aurora") &&
              view.frame() == frame,
          "A reloaded shader the view's values do not satisfy must be rejected at them, keeping the accepted paint");
    current.parameters = aurora;
    current.parameters.parameters[1].editor = ShaderParameterEditorMetadata{.label = "Tint"};
    reloaded.fills["test.aurora"] = current.parameters;
    check(take(view.update([&](Change& change) { change.shaders(reloaded); })).replaced,
          "A compatible reloaded shader must be accepted");

    current.parameters = aurora;
    const auto scope = ViewScope().shaders(shaders).state("level", level).state("tint", tint);
    const std::string header = "import shader \"shaders/aurora.slang\" as Aurora\n";
    const auto expect = [&](std::string_view fill, std::string_view code, std::string_view covered, const char* message,
                            const ViewScope* given = nullptr) {
        const auto source = header + "view V { Column { background: " + std::string(fill) + " } }";
        check(reports(load(source, given ? *given : scope), code, source, covered), message);
    };
    const std::string tinted = "tint: #FFFFFF  center: 0 0";
    expect("Nope { }", "view_name", "Nope", "A shader instance must name an imported shader");
    expect("Aurora { intensity: 1  " + tinted + "  glow: 1 }", "view_property", "glow: 1",
           "A parameter the shader does not declare must be rejected");
    expect("Aurora { intensity: \"high\"  " + tinted + " }", "view_value", "\"high\"",
           "A number parameter must take a number");
    expect("Aurora { intensity: 1  tint: 0.5  center: 0 0 }", "view_value", "0.5",
           "A color parameter must take a color");
    expect("Aurora { intensity: 1  tint: #FFFFFF  center: 7 }", "view_value", "7",
           "A point parameter must take two numbers");
    expect("Aurora { intensity: 1  tint: level  center: 0 0 }", "view_name", "level",
           "A color parameter must not read a number state");
    expect("Aurora { intensity: 1  center: 0 0 }", "view_value", "Aurora",
           "A parameter without a default must be given");
    expect("Aurora { intensity: 1  intensity: 2  " + tinted + " }", "view_property", "intensity: 2",
           "A parameter must be given once");
    expect("Aurora { intensity: \"x\"  intensity: 2  " + tinted + " }", "view_property", "intensity: 2",
           "A parameter whose first value is wrong must still be given once");
    expect("Aurora { intensity: 1  " + tinted + "  opacity: 2 }", "view_value", "2",
           "A fill's opacity must be from 0 to 1");
    expect("Aurora { intensity: 1  " + tinted + "  fallback: 1 }", "view_value", "1",
           "A fill's fallback must be a color");
    expect("Aurora { intensity: 1  " + tinted + "  time_rate: \"fast\" }", "view_value", "\"fast\"",
           "A fill's time rate must be a number");
    expect("Aurora { intensity: 1  " + tinted + "  time: 1  time: 2 }", "view_property", "time: 2",
           "A fill's setting must be given once");
    const auto unresolved = ViewScope();
    expect("Aurora { intensity: 1  " + tinted + " }", "view_import", header.substr(0, header.size() - 1),
           "A view without the host's shaders must be rejected at its import", &unresolved);
    {
        const auto source = std::string("import shader \"shaders/other.slang\" as Aurora\n") +
                            "view V { Column { background: Aurora { } } }";
        check(reports(load(source, scope), "view_import", source, "import shader \"shaders/other.slang\" as Aurora"),
              "A shader the host does not have must be rejected at its import");
    }
    current = {"test.faded", {ShaderProfile::fill_v1, {{"opacity", ProceduralValueKind::number}}}};
    expect("Aurora { }", "view_value", "Aurora", "A shader must not declare a name the fill's own settings take");
    current = {"test.blob", {ShaderProfile::sdf_v1, {{"radius", ProceduralValueKind::number}}}};
    expect("Aurora { radius: 1 }", "view_value", "Aurora", "A shape shader must not fill a background");
    current = {"test.mosaic", {ShaderProfile::fill_texture_v1, {{"tiles", ProceduralValueKind::texture}}}};
    expect("Aurora { tiles: 1 }", "view_value", "1", "A texture parameter must take an image");
    current = {"test.aurora", aurora};
    // A style gives the fill with written-out values, its hover block another, as an element's own fill would.
    {
        const std::string styled_source = header + R"view(style Glow {
    background: Aurora { intensity: 1  tint: #FFFFFF  center: 0 0  time_rate: 0.5 }
    hover { background: Aurora { intensity: 2  tint: #FFFFFF  center: 0 0  time_rate: 0.5 } }
}
view V { Column { id: root  Column { id: card  width: 40  height: 40  style: Glow } } }
)view";
        Runtime styled({.viewport = {160, 80}, .text = &text, .shaders = &catalog});
        styled.view_shaders(shaders);
        take(styled.mount(take(Runtime::load_view(styled_source, "test.kumihimo"))));
        const auto expected = [&](float intensity) {
            return *Shader("test.aurora")
                        .param("intensity", intensity)
                        .param("tint", Color{1, 1, 1, 1})
                        .param("center", Point{0, 0})
                        .param("speed", .4f)
                        .time_rate(.5f)
                        .request()
                        .named_parameters;
        };
        check(requested(styled) == expected(1), "A style's shader fill must request what the same C++ Shader requests");
        (void)take(styled.dispatch({std::chrono::microseconds(1), PointerMove{{1}, {20, 20}}}, CommandSource::pointer));
        check(requested(styled) == expected(2), "A style's hover block must give its own shader fill");
        const auto in_style = [&](std::string_view fill) {
            const auto source = header + "style S { background: " + std::string(fill) + " }\nview V { Column { } }";
            return std::pair{take(LoadedView::parse(source, "test.kumihimo")).sheet(scope), source};
        };
        const auto [named, named_source] = in_style("Aurora { intensity: level  " + tinted + " }");
        check(reports(named, "view_value", named_source, "level"), "A style's shader value must not read a name");
        const auto [checked_kind, kind_source] = in_style("Aurora { intensity: 1  tint: 0.5  center: 0 0 }");
        check(reports(checked_kind, "view_value", kind_source, "0.5"),
              "A style's shader values must be checked against the declaration");
        const auto [loose, loose_source] = in_style("Aurora { intensity: 1  " + tinted + " }");
        check(loose.diagnostics.empty() && reports(take(LoadedView::parse(loose_source, "test.kumihimo")).sheet(),
                                                   "view_import", loose_source, header.substr(0, header.size() - 1)),
              "A style's shader fill must resolve through the host's shaders");
    }
    {
        const std::string glsl = "import shader \"aurora.glsl\" as Aurora\nview V { Column { } }";
        check(reports(load(glsl), "view_import", glsl, "import shader \"aurora.glsl\" as Aurora"),
              "A shader import must name a .slang file");
        const std::string twice =
            "import shader \"a.slang\" as A\nimport shader \"b.slang\" as A\nview V { Column { } }";
        check(reports(load(twice), "view_import", twice, "A"), "One file must import one shader of an alias");
        const std::string unnamed = "import shader \"a.slang\" A\nview V { Column { } }";
        check(reports(load(unnamed), "view_syntax", unnamed, "A"), "A shader import must name its alias with `as`");
    }
    // Checked without a host, a view's shader instance checks only its alias.
    const auto checked = [](std::string_view fill) {
        return check_view(take(LoadedView::parse("import shader \"a.slang\" as A\nview V {\n    input title: string\n"
                                                 "    Column { background: " +
                                                     std::string(fill) + "  Text { text: title } }\n}\n",
                                                 "check.kumihimo")));
    };
    check(checked("A { anything: 1  fallback: #000000 }").empty() && has(checked("B { }"), "view_name", ""),
          "A host-free check must check a shader instance's alias only");
    // Given the shaders, a check checks each instance against its declaration, in an element and in a style, and
    // reports an import they do not resolve. A fill without a fallback, or with a transparent one, paints nothing
    // where no backend draws its shader, which the check warns of.
    {
        const auto source = [&](std::string_view fill, std::string_view styled) {
            return header +
                   "import shader \"shaders/other.slang\" as Other\nstyle S { background: " + std::string(styled) +
                   " }\nview V {\n    input level: number\n    Column { background: " + std::string(fill) +
                   "  Column { style: S } }\n}\n";
        };
        const auto checked_with = [&](const std::string& text, const ViewShaders& given) {
            return Result<bool>{std::nullopt, check_view(take(LoadedView::parse(text, "test.kumihimo")), given)};
        };
        const auto good = source("Aurora { intensity: level  " + tinted + "  fallback: #000000 }",
                                 "Aurora { intensity: 1  " + tinted + "  fallback: #000000 }");
        check(checked_with(good, shaders).diagnostics.empty() && checked_with(good, {}).diagnostics.empty(),
              "A check must accept instances its shaders declare, with or without them");
        const auto wrong = source("Aurora { intensity: level  " + tinted + "  glow: 1  fallback: #000000 }",
                                  "Aurora { intensity: \"high\"  " + tinted + "  fallback: #000000 }");
        const auto found = checked_with(wrong, shaders);
        check(reports(found, "view_property", wrong, "glow: 1") && reports(found, "view_value", wrong, "\"high\"") &&
                  checked_with(wrong, {}).diagnostics.empty(),
              "A check given the shaders must check an element's and a style's instance against the declaration");
        const auto other = header + "import shader \"shaders/other.slang\" as Other\nview V {\n    input level: "
                                    "number\n    Column { background: Other { fallback: #000000 } }\n}\n";
        check(reports(checked_with(other, shaders), "view_import", other,
                      "import shader \"shaders/other.slang\" as Other"),
              "A check given the shaders must report an import they do not resolve");
        for (const auto* fallback : {"", "  fallback: #00000000"}) {
            const auto bare = source("Aurora { intensity: 1  " + tinted + fallback + " }",
                                     "Aurora { intensity: 1  " + tinted + "  fallback: #000000 }");
            const auto warned = checked_with(bare, {});
            check(warned.diagnostics.size() == 1 && warned.diagnostics[0].severity == Severity::warning &&
                      reports(warned, "shader_fallback", bare, "Aurora"),
                  "A check must warn of a fill that paints nothing where no backend draws its shader");
        }
    }
}

// A font a view imports selects the FontId the host's fonts resolve its file to, as a font the host registers by
// name does, ahead of a registered font of the same name, in an element and in a style.
void font_imports() {
    PlaceholderTextShaper text;
    std::map<std::string, FontId, std::less<>> faces{{"fonts/display.ttf", FontId{12}}};
    const ViewFonts fonts = [&](std::string_view file) -> std::optional<FontId> {
        if (const auto found = faces.find(file); found != faces.end()) return found->second;
        return std::nullopt;
    };
    const auto title = [](std::string_view header, std::string_view font) {
        return std::string(header) + "style Title { font: " + std::string(font) +
               " }\nview V {\n    Column {\n        id: root\n        Text { id: plain  text: \"A\"  font: " +
               std::string(font) + " }\n        Text { id: styled  text: \"B\"  style: Title }\n    }\n}\n";
    };
    Runtime named({.viewport = {160, 80}, .text = &text}), imported({.viewport = {160, 80}, .text = &text});
    named.font("display", FontId{12});
    take(named.mount(take(Runtime::load_view(title("", "display"), "ui/title.kumihimo"))));
    // The import's alias hides the font registered under the same name.
    imported.font("Display", FontId{3});
    imported.view_fonts(fonts);
    const auto loaded = take(
        Runtime::load_view(title("import font \"../fonts/display.ttf\" as Display\n", "Display"), "ui/title.kumihimo"));
    check(loaded.font_files() == std::vector<std::string>{"fonts/display.ttf"},
          "A view must name the font files it imports, by identity");
    take(imported.mount(loaded));
    same(named, imported, "An imported font must select what the same font registered by name selects");

    const auto scope = ViewScope().fonts(fonts);
    const auto expect = [&](const std::string& source, std::string_view code, std::string_view covered,
                            const char* message, const ViewScope& given) {
        check(reports(load(source, given), code, source, covered), message);
    };
    const std::string missing = "import font \"fonts/missing.otf\" as Missing\nview V { Text { text: \"A\"  font: "
                                "Missing } }";
    expect(missing, "view_import", "import font \"fonts/missing.otf\" as Missing",
           "A font the host does not have must be rejected at its import", scope);
    const std::string unresolved = "import font \"fonts/display.ttf\" as Display\nview V { Text { text: \"A\"  font: "
                                   "Display } }";
    expect(unresolved, "view_import", "import font \"fonts/display.ttf\" as Display",
           "A view without the host's fonts must be rejected at its import", ViewScope());
    for (const auto& [source, covered] :
         {std::pair<std::string, std::string>{"import font \"fonts/display.png\" as D\nview V { Column { } }",
                                              "import font \"fonts/display.png\" as D"},
          {"import font \"../display.ttf\" as D\nview V { Column { } }", "import font \"../display.ttf\" as D"},
          {"import image \"d.png\" as D\nimport font \"d.ttf\" as D\nview V { Column { } }", "D"}})
        expect(source, "view_import", covered,
               "A font import must name a font file within the root, under an alias "
               "of its own",
               scope);
    check(check_view(take(LoadedView::parse("import font \"d.ttf\" as D\nview V {\n    input t: string\n    Text { "
                                            "text: t  font: D }\n}\n",
                                            "test.kumihimo")))
              .empty(),
          "A host-free check must accept an imported font");
}

// Gradients written in a view paint what the same C++ fills paint, as a background and as a shader fill's
// fallback, and a state that gives a color hides a base rule's gradient, as the C++ fill modifier declares it.
void gradients() {
    PlaceholderTextShaper text;
    const auto hex = [](unsigned rgb) {
        return Color{((rgb >> 16) & 0xff) / 255.0f, ((rgb >> 8) & 0xff) / 255.0f, (rgb & 0xff) / 255.0f, 1};
    };
    const ShaderParameters aurora{ShaderProfile::fill_v1, {{"intensity", ProceduralValueKind::number}}};
    const ViewShaders shaders = [&](std::string_view file) -> std::optional<ViewShader> {
        if (file == "shaders/aurora.slang") return ViewShader{"test.aurora", aurora};
        return std::nullopt;
    };
    const std::string source = R"view(import shader "shaders/aurora.slang" as Aurora

view Panels {
    Column {
        id: root
        Column { id: linear  height: 20  background: linear(0 0, 0 1, #203040, #000000) }
        Column { id: radial  height: 20  background: radial(0.5 0.5, 0.5 0.25, #FF0000 0, #00FF00 0.25, #0000FF 1) }
        Column { id: conic  height: 20  background: conic(0.5 0.5, 90, #FF0000, rgb(0, 1, 0), #0000FF) }
        Column {
            id: shaded
            height: 20
            background: Aurora { intensity: 1  fallback: linear(0 0, 1 1, #203040, #405060) }
        }
    }
}
)view";
    Runtime cpp({.viewport = {160, 120}, .text = &text}), view({.viewport = {160, 120}, .text = &text});
    const auto r = hex(0xff0000), g = hex(0x00ff00), b = hex(0x0000ff);
    take(cpp.mount(
        Column({Column({}).id("linear").height(20.f).fill(LinearGradient{{0, 0}, {0, 1}, hex(0x203040), hex(0), {}}),
                Column({}).id("radial").height(20.f).fill(
                    RadialGradient{{.5f, .5f}, {.5f, .25f}, {}, {}, {{0, r}, {.25f, g}, {1, b}}}),
                Column({}).id("conic").height(20.f).fill(
                    ConicGradient{{.5f, .5f}, 90, {}, {}, {{0, r}, {.5f, g}, {1, b}}}),
                Column({}).id("shaded").height(20.f).fill(
                    Shader("test.aurora")
                        .param("intensity", 1.f)
                        .fallback(LinearGradient{{0, 0}, {1, 1}, hex(0x203040), hex(0x405060), {}}))})
            .id("root")));
    view.view_shaders(shaders);
    take(view.mount(take(Runtime::load_view(source, "panels.kumihimo"))));
    same(cpp, view, "A view's gradients must paint what the same C++ fills paint");

    // A hover block's color hides the base rule's gradient.
    {
        const std::string styled = R"view(style Panel {
    background: linear(0 0, 0 1, #203040, #000000)
    hover { background: #FF0000 }
}
view V { Column { id: root  Column { id: panel  width: 40  height: 40  style: Panel } } }
)view";
        Runtime app({.viewport = {160, 80}, .text = &text});
        take(app.mount(take(Runtime::load_view(styled, "test.kumihimo"))));
        const auto panel = [&] {
            const auto& inspection = app.inspection();
            return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{"panel"})).index].style;
        };
        check(panel().background_gradient.has_value(), "A style's gradient must paint its background");
        (void)take(app.dispatch({std::chrono::microseconds(1), PointerMove{{1}, {20, 20}}}, CommandSource::pointer));
        check(!panel().background_gradient && panel().background == r,
              "A state's color must hide the base rule's gradient");
    }

    const auto expect = [&](std::string_view fill, std::string_view code, std::string_view covered,
                            const char* message) {
        const auto text = "view V { Column { background: " + std::string(fill) + " } }";
        check(reports(load(text), code, text, covered), message);
    };
    expect("linear(0 0, 2 1, #000000, #FFFFFF)", "view_value", "2 1", "A gradient's point must be within the box");
    expect("linear(0 0, 0 0, #000000, #FFFFFF)", "view_value", "0 0", "A linear gradient's points must differ");
    expect("radial(0.5 0.5, 0 1, #000000, #FFFFFF)", "view_value", "0 1", "A radial gradient's radii must be positive");
    expect("linear(0 0, 0 1, #000000)", "view_value", "#000000", "A gradient must have two stops");
    expect("linear(0 0, 0 1, #000000 0, #FFFFFF)", "view_value", "#FFFFFF", "Every stop must have an offset, or none");
    expect("linear(0 0, 0 1, #000000 0.5, #FFFFFF 0.25)", "view_value", "0.25", "Offsets must not decrease");
    expect("linear(0 0, 0 1, #000000 0, #FFFFFF 2)", "view_value", "2", "An offset must be from 0 to 1");
    expect("linear(0 0 0 1, #000000, #FFFFFF)", "view_syntax", "0", "A gradient's arguments must be separated");
    expect("linear(0 0, 0 1, \"red\", #FFFFFF)", "view_syntax", "\"red\"", "A stop must be a color");
    expect("linear(0 0, 0 1, red, #FFFFFF)", "view_name", "red", "A stop's color must be a name the view reads");
    expect("linear(0 0, 0 1, token(sky), #FFFFFF)", "view_syntax", "token", "A stop must not take a token");
    expect("linear(0 0, 0 1, #000000, #FFFFFF 50%)", "view_syntax", "50%", "An offset must be a plain number");
    {
        const std::string text = "view V { Column { color: linear(0 0, 0 1, #000000, #FFFFFF) } }";
        check(reports(load(text), "view_value", text, "linear(0 0, 0 1, #000000, #FFFFFF)"),
              "A text color must not take a gradient");
    }
    check(take(format_view("view V { Column { background: linear( 0 0 ,0 1,#203040 0 , rgb(0,0,0) 1 ) } }",
                           "a.kumihimo")) ==
              "view V {\n    Column { background: linear(0 0, 0 1, #203040 0, rgb(0, 0, 0) 1) }\n}\n",
          "format_view must write a gradient as one call");
}

// `border_color` takes a gradient written out, read from the view or from a token; a color and a gradient replace each
// other, also through tokens.
void border_gradients() {
    PlaceholderTextShaper text;
    const std::string source = R"view(token dawn: gradient = linear(0 0, 1 0, #FF0000, #0000FF)
token plain: color = #00FF00

style Written {
    border_color: linear(0 0, 1 0, #FF0000, #0000FF)
    hover { border_color: #00FF00 }
}
style Token {
    border_color: token(dawn)
    hover { border_color: token(plain) }
}

view V {
    input share: float
    Column {
        id: root
        Column { id: written  height: 20  border: 2  style: Written }
        Column { id: token  height: 20  border: 2  style: Token }
        Column { id: ring  height: 20  border: 3  border_color: conic(0.5 0.5, 0, #FF0000 0, #FF0000 share, #00000000 share, #00000000 1) }
    }
}
)view";
    Runtime app({.viewport = {160, 120}, .text = &text});
    auto share = app.state("share", .25f);
    take(app.mount(take(Runtime::load_view(source, "borders.kumihimo"))));
    const auto style = [&](std::string_view id) {
        const auto& inspection = app.inspection();
        return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index].style;
    };
    const Color red{1, 0, 0, 1}, green{0, 1, 0, 1}, blue{0, 0, 1, 1};
    const std::optional<Gradient> dawn = LinearGradient{{0, 0}, {1, 0}, red, blue, {}};
    check(style("written").border_gradient == dawn && style("token").border_gradient == dawn,
          "A border must take a gradient written out and one from a token");
    const auto reached = [&] { return std::get<ConicGradient>(*style("ring").border_gradient).stops[1].offset; };
    check(reached() == .25f, "A border's gradient must read the view's values");
    take(app.update([&](Change& change) { change.set(share, .75f); }));
    check(reached() == .75f, "A border's gradient must follow the state it reads");
    for (const auto& [id, y] : {std::pair{"written", 10.f}, std::pair{"token", 30.f}}) {
        (void)take(app.dispatch({std::chrono::microseconds(1), PointerMove{{1}, {20, y}}}, CommandSource::pointer));
        check(!style(id).border_gradient && style(id).border_color == green,
              "A state's border color must hide the base rule's gradient");
    }
    const std::string wrong = "view V { Column { border_color: linear(0 0, 0 0, #000000, #FFFFFF) } }";
    check(reports(load(wrong), "view_value", wrong, "0 0"), "A border's gradient must be checked as a background's is");
}

// `mask` takes a gradient written out, read from the view or from a token, or `none`.
void masks() {
    PlaceholderTextShaper text;
    const std::string source = R"view(token fade: gradient = linear(0 0, 0 1, #000000, #00000000)

style Written {
    mask: linear(0 0, 0 1, #000000, #00000000)
    hover { mask: none }
}
style Token { mask: token(fade) }

view V {
    input share: float
    Column {
        id: root
        Column { id: written  height: 20  background: #FF0000  style: Written }
        Column { id: token  height: 20  background: #FF0000  style: Token }
        Column { id: own  height: 20  mask: linear(0 0, 0 1, #000000 0, #000000 share, #00000000 1) }
    }
}
)view";
    Runtime app({.viewport = {160, 120}, .text = &text});
    auto share = app.state("share", .25f);
    take(app.mount(take(Runtime::load_view(source, "masks.kumihimo"))));
    const auto style = [&](std::string_view id) {
        const auto& inspection = app.inspection();
        return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index].style;
    };
    const std::optional<Gradient> fade = LinearGradient{{0, 0}, {0, 1}, {0, 0, 0, 1}, {0, 0, 0, 0}, {}};
    check(style("written").mask == fade && style("token").mask == fade && !style("root").mask,
          "A mask must take a gradient written out and one from a token");
    take(app.update([&](Change& change) { change.set(share, .75f); }));
    check(std::get<LinearGradient>(*style("own").mask).stops[1].offset == .75f,
          "A mask must follow the state its gradient reads");
    (void)take(app.dispatch({std::chrono::microseconds(1), PointerMove{{1}, {20, 10}}}, CommandSource::pointer));
    check(!style("written").mask, "A state's `none` must clear the base rule's mask");
    for (const std::string value : {"#000000", "0.5", "some"}) {
        const auto wrong = "view V { Column { mask: " + value + " } }";
        check(reports(load(wrong), "view_value", wrong, value), "A mask must take a gradient or `none` only");
    }
}

// `text_overflow` on an element, in a style and for a part cuts a text as the same C++ declaration does.
void text_overflows() {
    PlaceholderTextShaper text;
    const std::string source = R"view(style Cut {
    text_overflow: ellipsis
    hover { text_overflow: wrap }
}

view V {
    Column {
        id: root
        Text { id: styled  text: "Hello wide world"  style: Cut }
        Text { id: written  text: "Hello wide world"  text_overflow: ellipsis }
        Text { id: wrapped  text: "Hello wide world" }
    }
}
)view";
    namespace ui = kumihimo::authoring;
    Runtime app({.viewport = {100, 200}, .text = &text}), cpp({.viewport = {100, 200}, .text = &text});
    take(app.mount(take(Runtime::load_view(source, "cut.kumihimo"))));
    const auto cut = [](std::string id) {
        return ui::Text("Hello wide world", {.id = std::move(id), .style = {.text_overflow = TextOverflow::ellipsis}});
    };
    take(cpp.mount([&] {
        return ui::Column({cut("styled"), cut("written"), ui::Text("Hello wide world", {.id = "wrapped"})},
                          {.id = "root"});
    }));
    const auto element = [](Runtime& from, std::string_view id) {
        const auto& inspection = from.inspection();
        return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index];
    };
    for (const auto* id : {"styled", "written", "wrapped"})
        check(element(app, id).style.text_overflow == element(cpp, id).style.text_overflow &&
                  element(app, id).geometry->border_box == element(cpp, id).geometry->border_box,
              std::string("The view and C++ cut alike: ") + id);
    check(element(app, "styled").geometry->border_box.size == Size{100, 20} &&
              element(app, "wrapped").geometry->border_box.size.height == 40,
          "An ellipsis keeps one line where the text would wrap");
    (void)take(app.dispatch({std::chrono::microseconds(1), PointerMove{{1}, {20, 10}}}, CommandSource::pointer));
    check(element(app, "styled").style.text_overflow == TextOverflow::wrap, "A state can wrap the text again");
    const std::string wrong = "view V { Text { text: \"a\"  text_overflow: fade } }";
    check(reports(load(wrong), "view_value", wrong, "fade"), "Another word must be rejected");
}

// `letter_spacing` on an element and in a style, by value or token, spaces a text as the same C++ declaration does.
void letter_spacings() {
    PlaceholderTextShaper text;
    const std::string source = R"view(token tracking: number = 3

style Spaced {
    letter_spacing: token(tracking)
}

view V {
    Column {
        id: root
        align: start
        Text { id: styled  text: "ABCD"  style: Spaced }
        Text { id: written  text: "ABCD"  letter_spacing: -2 }
        Column { id: group  letter_spacing: 1  Text { id: inherited  text: "ABCD" } }
    }
}
)view";
    namespace ui = kumihimo::authoring;
    Runtime app({.viewport = {200, 200}, .text = &text}), cpp({.viewport = {200, 200}, .text = &text});
    take(app.mount(take(Runtime::load_view(source, "spaced.kumihimo"))));
    const auto spaced = [](std::string id, std::optional<float> spacing) {
        return ui::Text("ABCD", {.id = std::move(id), .style = {.text = {.letter_spacing = spacing}}});
    };
    take(cpp.mount([&] {
        return ui::Column(
            {spaced("styled", 3.f), spaced("written", -2.f),
             ui::Column({spaced("inherited", {})}, {.id = "group", .style = {.text = {.letter_spacing = 1.f}}})},
            {.id = "root", .style = {.align = Align::start}});
    }));
    const auto element = [](Runtime& from, std::string_view id) {
        const auto& inspection = from.inspection();
        return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index];
    };
    for (const auto& [id, width] : {std::pair{"styled", 44.f}, {"written", 24.f}, {"inherited", 36.f}})
        check(element(app, id).style.text == element(cpp, id).style.text &&
                  element(app, id).geometry->border_box == element(cpp, id).geometry->border_box &&
                  element(app, id).geometry->border_box.size.width == width,
              std::string("The view and C++ space alike: ") + id);
    const std::string wrong = "view V { Text { text: \"a\"  letter_spacing: \"wide\" } }";
    check(reports(load(wrong), "view_value", wrong, "\"wide\""), "A string must be rejected");
}

// `color_matrix` takes saturation and brightness in order, twelve numbers or `none`, and a transition eases it.
void color_matrices() {
    PlaceholderTextShaper text;
    const std::string source = R"view(style Off {
    color_matrix: saturation(0) brightness(0.5)
    transition { color_matrix: 1s linear  blur: 1s }
    hover { color_matrix: none }
}

view V {
    Column {
        id: root
        Column { id: off  height: 20  background: #FF0000  style: Off }
        Column { id: inverted  height: 20  color_matrix: -1 0 0 1 0 -1 0 1 0 0 -1 1 }
        Column { id: one  height: 20  color_matrix: brightness(2)  background: #FF0000 }
    }
}
)view";
    Runtime app({.viewport = {160, 120}, .text = &text});
    take(app.mount(take(Runtime::load_view(source, "matrices.kumihimo"))));
    const auto style = [&](std::string_view id) {
        const auto& inspection = app.inspection();
        return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index].style;
    };
    const auto off = style("off");
    check(off.color_matrix == ColorMatrix::saturation(0).then(ColorMatrix::brightness(.5f)) && off.transition &&
              off.transition->properties == TransitionProperties{.color_matrix = true, .blur = true} &&
              style("inverted").color_matrix == ColorMatrix{{-1, 0, 0, 1, 0, -1, 0, 1, 0, 0, -1, 1}} &&
              style("one").color_matrix == ColorMatrix::brightness(2) && style("one").background.r == 1 &&
              !style("root").color_matrix,
          "A color matrix must take its functions in order and twelve numbers");
    (void)take(app.dispatch({std::chrono::microseconds(1), PointerMove{{1}, {20, 10}}}, CommandSource::pointer));
    check(!style("off").color_matrix, "A state's `none` must clear the base rule's color matrix");
    for (const std::string value :
         {"#000000", "0.5", "some", "1 0 0 0 0 1 0 0 0 0 1 17", "brightness(8) brightness(8)"}) {
        const auto wrong = "view V { Column { color_matrix: " + value + " } }";
        check(reports(load(wrong), "view_value", wrong, value), "A color matrix must take its own values only");
    }
    const std::string far = "view V { Column { color_matrix: saturation(-1) } }";
    check(reports(load(far), "view_value", far, "-1"), "An amount out of range must be located");
    const std::string unclosed = "view V { Column { color_matrix: saturation(1 2) } }";
    check(reports(load(unclosed), "view_syntax", unclosed, "2"), "An amount must be one number");
}

// An element's own gradient reads its numbers and colors: a round cooldown and a gradient in every form present what
// the C++ gradients of the same values present, as the values change, and a wrong value rejects the change.
void gradient_values() {
    PlaceholderTextShaper text;
    const std::string source = R"view(
component Cooldown {
    prop left: number
    Column {
        width: 40
        height: 40
        background: conic(0.5 0.5, (0), #203040 0, #203040 left, #80C0FF left, #80C0FF 1)
    }
}
view Hud {
    input skills: list<record>
    input angle: float
    input share: float
    binding tint: color
    Column {
        id: root
        for skill in skills { Cooldown { key: skill.id  id: skill.id  left: skill.left } }
        Column { id: turned  height: 20  background: conic(share 0.5, angle, tint, #000000) }
        Column { id: across  height: 20  background: linear(0 0, share 1, tint 0, #000000 share) }
        Column { id: around  height: 20  background: radial(0.5 share, share 0.5, #000000, tint, rgb(1, 1, 1)) }
    }
}
)view";
    struct App {
        Runtime runtime;
        Signal<std::vector<ViewRecord>> skills;
        Signal<float> angle, share;
        Signal<HsvColor> tint;
        explicit App(TextShaper& text)
            : runtime({.viewport = {160, 160}, .text = &text}),
              skills(runtime.state("skills", std::vector<ViewRecord>{{{"id", std::string("dash")}, {"left", 0.}}})),
              angle(runtime.state("angle", 0.f)), share(runtime.state("share", .5f)),
              tint(runtime.state("tint", HsvColor{120, 1, 1})) {}
        auto change(double left, float turn, float part, HsvColor color) {
            return runtime.update([&](Change& c) {
                c.set(skills, std::vector<ViewRecord>{{{"id", std::string("dash")}, {"left", left}}});
                c.set(angle, turn);
                c.set(share, part);
                c.set(tint, color);
            });
        }
    };
    App cpp(text), view(text);
    const auto hex = [](int r, int g, int b) { return Color{r / 255.f, g / 255.f, b / 255.f, 1}; };
    const auto shade = hex(0x20, 0x30, 0x40), clear = hex(0x80, 0xc0, 0xff);
    const Color black{0, 0, 0, 1}, white{1, 1, 1, 1};
    take(cpp.runtime.mount([&] {
        std::vector<Element> children;
        for (const auto& skill : cpp.skills.read()) {
            const auto left = static_cast<float>(std::get<double>(skill.find("left")->second));
            children.push_back(Column({}).id("dash").width(40.f).height(40.f).fill(
                ConicGradient{{.5f, .5f}, 0, {}, {}, {{0, shade}, {left, shade}, {left, clear}, {1, clear}}}));
        }
        const float share = cpp.share.read();
        const auto tint = to_color(cpp.tint.read());
        children.push_back(
            Column({}).id("turned").height(20.f).fill(ConicGradient{{share, .5f}, cpp.angle.read(), tint, black, {}}));
        children.push_back(Column({}).id("across").height(20.f).fill(
            LinearGradient{{0, 0}, {share, 1}, {}, {}, {{0, tint}, {share, black}}}));
        children.push_back(Column({}).id("around").height(20.f).fill(
            RadialGradient{{.5f, share}, {share, .5f}, {}, {}, {{0, black}, {.5f, tint}, {1, white}}}));
        return Column(std::move(children)).id("root");
    }));
    take(view.runtime.mount(take(Runtime::load_view(source, "test.kumihimo"))));
    same(cpp.runtime, view.runtime, "A view's gradients must read the values they name");
    for (const float at : {0.f, .25f, .8f, .999f}) {
        const HsvColor tint{at * 300, 1, .5};
        for (auto* app : {&cpp, &view}) take(app->change(at, at * 720 - 90, .1f + at / 2, tint));
        same(cpp.runtime, view.runtime, "A view's gradients must follow the values they name");
    }
    for (auto* app : {&cpp, &view}) take(app->change(1, 0, .5f, {0, 0, 1}));
    same(cpp.runtime, view.runtime, "A cooldown must also present its full turn");

    // A value out of range rejects the change where it is read, and the accepted presentation stays.
    const auto before = view.runtime.frame();
    const auto rejected = [&](const Result<RuntimeUpdate>& result, std::string_view covered, const char* message) {
        check(reports(result, "view_value", source, covered) && view.runtime.frame() == before, message);
    };
    rejected(view.change(1.5, 0, .5f, {0, 0, 1}), "left", "An offset above 1 must reject the change");
    rejected(view.change(-.1, 0, .5f, {0, 0, 1}), "left", "An offset below 0 must reject the change");
    rejected(view.change(1, 0, 0, {0, 0, 1}), "share 0.5", "A radius of 0 must reject the change");

    const auto checked = [](const std::string& body) {
        const auto source = "token sky: gradient = linear(0 0, 0 1, #000000, #FFFFFF)\nview V { input share: float "
                            "input name: string binding tint: color Column { background: " +
                            body + " } }";
        return std::pair{source,
                         Result<int>{std::nullopt, check_view(take(LoadedView::parse(source, "test.kumihimo")))}};
    };
    check(checked("conic(share share, share, tint 0, tint share, #000000 (share))").second.diagnostics.empty(),
          "check_view must accept the names an interface declares");
    for (const auto& [body, code, covered] : std::vector<std::tuple<std::string, std::string, std::string>>{
             {"conic(0.5 0.5, turn, tint, #000000)", "view_name", "turn"},
             {"conic(0.5 0.5, 0, tint 0.5, #000000 0.25)", "view_value", "0.25"},
             {"conic(0.5 0.5, 0, tint 0.5, tint share, #000000 0.25)", "view_value", "0.25"},
         }) {
        const auto [source, result] = checked(body);
        check(reports(result, code, source, covered), "check_view must report " + covered + " in " + body);
    }
    // What many elements share is written out.
    for (const std::string written : {"style S { background: conic(0.5 0.5, share, #000000, #FFFFFF) }",
                                      "token sky: gradient = conic(0.5 0.5, share, #000000, #FFFFFF)"}) {
        const auto source = written + " view V { Column { } }";
        check(reports(take(LoadedView::parse(source, "test.kumihimo")).sheet(), "view_value", source, "share"),
              "A shared gradient must not read a value: " + written);
    }
    check(take(format_view("view V { Column { background: conic(0.5   0.5,angle , tint 0,#000000 ( share )) } }",
                           "a.kumihimo")) ==
              "view V {\n    Column { background: conic(0.5 0.5, angle, tint 0, #000000 (share)) }\n}\n",
          "format_view must keep the names a gradient reads");
}

// A texture parameter written in a view names an image the file imports, which the host resolves to the handle
// its renderer binds, or ImageHandle host data, and requests what the same C++ Shader requests with that handle.
void shader_textures() {
    PlaceholderTextShaper text;
    const ShaderParameters mosaic{ShaderProfile::fill_texture_v1,
                                  {{"tiles", ProceduralValueKind::texture}, {"overlay", ProceduralValueKind::texture}}};
    const ViewShaders shaders = [&](std::string_view file) -> std::optional<ViewShader> {
        if (file == "shaders/mosaic.slang") return ViewShader{"test.mosaic", mosaic};
        return std::nullopt;
    };
    std::map<std::string, ImageHandle, std::less<>> bound{{"images/tiles.png", ImageHandle{7}}};
    const ViewImages images = [&](std::string_view file) -> std::optional<ImageHandle> {
        if (const auto found = bound.find(file); found != bound.end()) return found->second;
        return std::nullopt;
    };
    ShaderCatalog catalog;
    catalog.fills.emplace("test.mosaic", mosaic);
    const std::string header = "import shader \"../shaders/mosaic.slang\" as Mosaic\n"
                               "import image \"../images/tiles.png\" as Tiles\n";
    const std::string emblem = header + R"view(
view Emblem {
    Column {
        id: root
        Column {
            id: emblem
            width: 40
            height: 40
            background: Mosaic { tiles: Tiles  overlay: camera  fallback: #203040 }
        }
    }
}
)view";
    Runtime cpp({.viewport = {160, 80}, .text = &text, .shaders = &catalog}),
        view({.viewport = {160, 80}, .text = &text, .shaders = &catalog});
    take(cpp.mount(Column({Column({}).id("emblem").width(40.f).height(40.f).fill(
                              Shader("test.mosaic")
                                  .param("tiles", ImageHandle{7})
                                  .param("overlay", ImageHandle{9})
                                  .fallback(Color{0x20 / 255.0f, 0x30 / 255.0f, 0x40 / 255.0f, 1}))})
                       .id("root")));
    view.view_shaders(shaders);
    view.view_images(images);
    auto loaded = take(Runtime::load_view(emblem, "ui/emblem.kumihimo"));
    check(loaded.image_files() == std::vector<std::string>{"images/tiles.png"},
          "A view must name the image files it imports, by identity");
    loaded.data("camera", Value<ImageHandle>(ImageHandle{9}));
    take(view.mount(loaded));
    same(cpp, view, "A view's texture parameters must request what the same C++ Shader requests");
    // A handle the host rebinds an image under takes effect at the next composition.
    bound["images/tiles.png"] = ImageHandle{8};
    auto reloaded = take(Runtime::load_view(emblem, "ui/emblem.kumihimo"));
    reloaded.data("camera", Value<ImageHandle>(ImageHandle{9}));
    take(view.reload(reloaded));
    const auto requested = [](const Runtime& app) {
        for (const auto& command : app.frame().commands)
            if (const auto* rect = std::get_if<DrawRect>(&command); rect && rect->procedural)
                return *rect->procedural->named_parameters;
        throw std::runtime_error("The shader fill is missing from paint");
    };
    check(requested(view).at("tiles") == ProceduralValue{ImageHandle{8}},
          "A texture must take the handle the host resolves the image to now");

    const auto scope = ViewScope()
                           .shaders(shaders)
                           .images(images)
                           .data("camera", Value<ImageHandle>(ImageHandle{9}))
                           .data("tint", Value<Color>(Color{}));
    const std::string local = "import shader \"shaders/mosaic.slang\" as Mosaic\nimport image \"images/tiles.png\" "
                              "as Tiles\nimport image \"images/missing.png\" as Missing\n";
    const auto expect = [&](std::string_view fill, std::string_view code, std::string_view covered, const char* message,
                            const ViewScope* given = nullptr) {
        const auto source = local + "view V { Column { background: " + std::string(fill) + " } }";
        check(reports(load(source, given ? *given : scope), code, source, covered), message);
    };
    expect("Mosaic { tiles: Tiles  overlay: nothing }", "view_name", "nothing",
           "A texture must name an imported image or host data");
    expect("Mosaic { tiles: Tiles  overlay: tint }", "view_name", "tint",
           "A texture must not read host data of another type");
    expect("Mosaic { tiles: Tiles  overlay: \"camera\" }", "view_value", "\"camera\"",
           "A texture must be a name, not a string");
    expect("Mosaic { tiles: Tiles  overlay: Missing }", "view_import", "import image \"images/missing.png\" as Missing",
           "An image the host does not have must be rejected at "
           "its import");
    const auto unresolved = ViewScope().shaders(shaders).data("camera", Value<ImageHandle>(ImageHandle{9}));
    expect("Mosaic { tiles: Tiles  overlay: camera }", "view_import", "import image \"images/tiles.png\" as Tiles",
           "A view without the host's images must be rejected at the import", &unresolved);
    for (const auto& [source, covered] :
         {std::pair<std::string, std::string>{"import image \"tiles\" as T\nview V { Column { } }",
                                              "import image \"tiles\" as T"},
          {"import image \"../tiles.png\" as T\nview V { Column { } }", "import image \"../tiles.png\" as T"},
          {"import image \"a.slang\" as T\nview V { Column { } }", "import image \"a.slang\" as T"},
          {"import shader \"a.slang\" as T\nimport image \"t.png\" as T\nview V { Column { } }", "T"}})
        check(reports(load(source, scope), "view_import", source, covered),
              "An image import must name an image file within the root, under an alias of its own");
    // A check knows a declared data input's name but not its C++ type, so it leaves that texture unchecked.
    {
        const auto source = local + "view V {\n    input camera: data\n    Column { background: Mosaic { tiles: "
                                    "Tiles  overlay: camera  fallback: #000000 } }\n}\n";
        check(check_view(take(LoadedView::parse(source, "test.kumihimo")), shaders).empty(),
              "A check must accept a texture that reads declared host data");
    }
    // A style names an imported image as a written-out value, but reads no host data.
    {
        const auto styled = local + "style S { background: Mosaic { tiles: Tiles  overlay: Tiles } }\n"
                                    "view V { Column { } }";
        check(take(LoadedView::parse(styled, "test.kumihimo")).sheet(scope).diagnostics.empty(),
              "A style's texture must name an imported image");
        const auto read = local + "style S { background: Mosaic { tiles: Tiles  overlay: camera } }\n"
                                  "view V { Column { } }";
        check(reports(take(LoadedView::parse(read, "test.kumihimo")).sheet(scope), "view_value", read, "camera"),
              "A style's texture must not read host data");
    }
}

// Animated shader parameters written in a view request what the same C++ tracks request, and paint samples them
// at the host time alike; a parameter given only by its animation takes its first keyframe as its value.
void shader_animation() {
    PlaceholderTextShaper text;
    const ShaderParameters aurora{ShaderProfile::fill_v1,
                                  {{"intensity", ProceduralValueKind::number},
                                   {"tint", ProceduralValueKind::color},
                                   {"center", ProceduralValueKind::point}}};
    const ShaderParameters blob{ShaderProfile::sdf_v1, {{"wobble", ProceduralValueKind::number}}};
    const ShaderParameters mosaic{ShaderProfile::fill_texture_v1, {{"tiles", ProceduralValueKind::texture}}};
    const ViewShaders shaders = [&](std::string_view file) -> std::optional<ViewShader> {
        if (file == "shaders/aurora.slang") return ViewShader{"test.aurora", aurora};
        if (file == "shaders/blob.slang") return ViewShader{"test.blob", blob};
        if (file == "shaders/mosaic.slang") return ViewShader{"test.mosaic", mosaic};
        return std::nullopt;
    };
    ShaderCatalog catalog;
    catalog.fills.emplace("test.aurora", aurora);
    catalog.shapes.emplace("test.blob", blob);
    const std::string header = "import shader \"shaders/aurora.slang\" as Aurora\nimport shader "
                               "\"shaders/blob.slang\" as Blob\nimport shader \"shaders/mosaic.slang\" as Mosaic\n";
    const std::string badge = header + R"view(
view Badge {
    Column {
        id: root
        Column {
            id: badge
            width: 40
            height: 40
            background: Aurora {
                center: 0.5 0.5
                animate intensity {
                    0s: 0.14
                    3s: peak
                    6s: 0.14
                    repeat: true
                    easing: ease_in_out
                }
                animate tint { 0s: #000000  1500ms: #FFFFFF }
                fallback: #203040
            }
            shape: Blob {
                wobble: 0.2
                animate wobble { 0s: 0.2  2s: 0.6 }
            }
        }
    }
}
)view";
    Runtime cpp({.viewport = {160, 80}, .text = &text, .shaders = &catalog}),
        view({.viewport = {160, 80}, .text = &text, .shaders = &catalog});
    const auto peak = view.state("peak", .34f);
    using Key = ShaderParameterKeyframe;
    take(cpp.mount(
        Column({Column({})
                    .id("badge")
                    .width(40.f)
                    .height(40.f)
                    .fill(Shader("test.aurora")
                              .param("intensity", .14f)
                              .param("tint", Color{0, 0, 0, 1})
                              .param("center", Point{.5f, .5f})
                              .animate("intensity",
                                       {{Key{0, .14f}, Key{3, .34f}, Key{6, .14f}}, Easing::ease_in_out, true})
                              .animate("tint", {{Key{0, Color{0, 0, 0, 1}}, Key{1.5f, Color{1, 1, 1, 1}}}})
                              .fallback(Color{0x20 / 255.0f, 0x30 / 255.0f, 0x40 / 255.0f, 1}))
                    .shape(Sdf("test.blob").param("wobble", .2f).animate("wobble", {{Key{0, .2f}, Key{2, .6f}}}))})
            .id("root")));
    view.view_shaders(shaders);
    take(view.mount(take(Runtime::load_view(badge, "badge.kumihimo"))));
    same(cpp, view, "A view's animated parameters must request what the same C++ tracks request");
    for (const double time : {1.0, 4.5, 7.25}) {
        take(cpp.advance(time));
        take(view.advance(time));
        same(cpp, view, "A view's animated parameters must paint what the same C++ tracks paint at a host time");
    }
    check(time_dependent(view.frame()), "A repeating animation must ask for further frames");

    const auto scope = ViewScope().shaders(shaders).state("peak", peak);
    const auto expect = [&](std::string_view fill, std::string_view code, std::string_view covered,
                            const char* message) {
        const auto source = header + "view V { Column { background: " + std::string(fill) + " } }";
        check(reports(load(source, scope), code, source, covered), message);
    };
    const std::string rest = "tint: #FFFFFF  center: 0 0";
    expect("Aurora { " + rest + "  animate glow { 0s: 1  1s: 2 } }", "view_property", "glow",
           "An animation must name a declared parameter");
    expect("Mosaic { animate tiles { 0s: 1  1s: 2 } }", "view_value", "tiles", "A texture parameter must not animate");
    expect("Aurora { " + rest + "  animate intensity { 0s: 1 } }", "view_value", "intensity",
           "An animation must have at least two keyframes");
    expect("Aurora { " + rest + "  animate intensity { 1s: 1  2s: 2 } }", "view_value", "1s",
           "An animation must start at 0s");
    expect("Aurora { " + rest + "  animate intensity { 0s: 1  2s: 2  2000ms: 3 } }", "view_value", "2000ms",
           "Keyframe times must increase");
    expect("Aurora { " + rest + "  animate intensity { 0s: 1  1s: #FFFFFF } }", "view_value", "#FFFFFF",
           "A keyframe must take the parameter's kind");
    expect("Aurora { intensity: 1  center: 0 0  animate tint { 0s: #000000  1s: peak } }", "view_name", "peak",
           "A color keyframe must not read a number state");
    expect("Aurora { " + rest + "  animate intensity { 0s: 1  1s: 2  loop: true } }", "view_property", "loop: true",
           "An animation must take only its own settings");
    expect("Aurora { " + rest + "  animate intensity { 0s: 1  1s: 2  repeat: yes } }", "view_value", "yes",
           "An animation's repeat must be true or false");
    expect("Aurora { " + rest + "  animate intensity { 0s: 1  1s: 2  easing: wobbly } }", "view_value", "wobbly",
           "An animation's easing must be one the runtime has");
    expect("Aurora { " + rest + "  animate intensity { 0s: 1  1s: 2 }  animate intensity { 0s: 1  1s: 2 } }",
           "view_property", "animate intensity { 0s: 1  1s: 2 }", "A parameter must animate once");
    expect("Aurora { " + rest + "  animate intensity { 0s: 1  1s: token(level) } }", "view_value", "token(level)",
           "A keyframe must not read a token");
    for (const auto& [source, covered] : {std::pair{header + "view V { Column { background: Aurora { animate "
                                                             "intensity { 0: 1  1s: 2 } } } }",
                                                    std::string_view("0")},
                                          std::pair{header + "view V { Column { gap: 2s } }", std::string_view("2s")}})
        check(reports(load(source, scope), "view_syntax", source, covered),
              "A keyframe's time must be written in s or ms, and only a keyframe takes one");
    {
        const auto source = header + "style S { background: Aurora { " + rest +
                            "  animate intensity { 0s: 1  1s: peak } } }\nview V { Column { } }";
        check(reports(take(LoadedView::parse(source, "test.kumihimo")).sheet(scope), "view_value", source, "peak"),
              "A style's keyframe must not read a name");
    }
    // The formatter writes an animation as a block and keeps its times as written.
    const std::string messy = header + "view V { Column { background: Aurora { " + rest +
                              "\nanimate  intensity {0s : 1\n 1500ms:2 repeat:true } } } }";
    const auto formatted = take(format_view(messy, "a.kumihimo"));
    check(take(format_view(formatted, "a.kumihimo")) == formatted && formatted.find("1500ms: 2") != std::string::npos &&
              formatted.find("animate intensity {") != std::string::npos,
          "format_view must write an animation as a block, idempotently, keeping its times");
}

// A Slang shape written in a view requests what the same C++ Sdf requests, with its stroke and glow, and a fill
// paints inside it; where no backend has the shape, the element's own corner radius gives the fallback geometry.
// A `shape` and a shader `background` given together, on an element or in one style block, are checked against the
// shaped fill the host registered for the pair, not against the standalone shaders: a pair keeps its own manifests,
// which a partial shader reload can leave apart from the standalone ones. Without a registered pair, each instance
// is checked against its own shader.
void shaped_fill_pairs() {
    PlaceholderTextShaper text;
    // The standalone shaders were reloaded with other parameters; the pair's artifact kept its own.
    const ShaderParameters blob{ShaderProfile::sdf_v1, {{"radius", ProceduralValueKind::number}}};
    const ShaderParameters aurora{ShaderProfile::fill_v1, {{"hue", ProceduralValueKind::number}}};
    ShapedFillDeclaration pair{{ShaderProfile::sdf_v1, {{"wobble", ProceduralValueKind::number}}},
                               {ShaderProfile::fill_v1, {{"intensity", ProceduralValueKind::number}}}};
    const ViewShaders shaders = [&](std::string_view file) -> std::optional<ViewShader> {
        if (file == "shaders/blob.slang") return ViewShader{"test.blob", blob};
        if (file == "shaders/aurora.slang") return ViewShader{"test.aurora", aurora};
        return std::nullopt;
    };
    const ViewShapedFills pairs = [&](std::string_view shape,
                                      std::string_view fill) -> std::optional<ShapedFillDeclaration> {
        if (shape == "test.blob" && fill == "test.aurora") return pair;
        return std::nullopt;
    };
    const std::string header = "import shader \"shaders/blob.slang\" as Blob\nimport shader "
                               "\"shaders/aurora.slang\" as Aurora\n";
    const std::string together = "background: Aurora { intensity: 0.5  fallback: #203040 }  shape: Blob { wobble: 1 }";
    const auto element = [&](std::string_view properties) {
        return header + "view V { Column { id: root  Column { id: badge  width: 40  height: 40  " +
               std::string(properties) + " } } }";
    };
    const auto styled = [&](std::string_view properties) {
        return header + "style Badge { " + std::string(properties) +
               " }\nview V { Column { id: root  Column { id: badge  width: 40  height: 40  style: Badge } } }";
    };
    const auto scope = ViewScope().shaders(shaders).shaped_fills(pairs);
    check(load(element(together), scope).diagnostics.empty(),
          "An element's pair must be checked against the pair's declaration, not the reloaded standalone shaders");
    check(take(Runtime::load_view(styled(together), "test.kumihimo")).sheet(scope).diagnostics.empty(),
          "A style block's pair must be checked against the pair's declaration");
    check(reports(load(element(together), ViewScope().shaders(shaders)), "view_property", element(together),
                  "intensity: 0.5"),
          "Without the pair, each instance must be checked against its own shader");
    const auto alone = element("background: Aurora { intensity: 0.5  fallback: #203040 }");
    check(reports(load(alone, scope), "view_property", alone, "intensity: 0.5"),
          "A fill without a shape must be checked against its standalone shader");

    // A pair manifest that drops a parameter the standalone fill still declares is reported where the view gives it.
    pair.fill.parameters.clear();
    const auto dropped = load(element(together), scope);
    check(reports(dropped, "view_property", element(together), "intensity: 0.5") &&
              std::any_of(dropped.diagnostics.begin(), dropped.diagnostics.end(),
                          [](const Diagnostic& d) {
                              return d.message.find("in its shaped fill with 'Blob'") != std::string::npos;
                          }),
          "A parameter the pair does not declare must be reported, naming the pair");
    const auto checked =
        check_view(take(LoadedView::parse(header + "view V {\n    input x: string\n    Column { " + together + " } }",
                                          "test.kumihimo")),
                   shaders, pairs);
    check(std::any_of(checked.begin(), checked.end(), [](const Diagnostic& d) { return d.code == "view_property"; }),
          "check_view must check a pair against the shaped fills it is given");
    pair.fill.parameters = {{"intensity", ProceduralValueKind::number}};

    // A runtime checks a pair against its catalog's shaped fills, and a change's catalog replaces them.
    ShaderCatalog catalog;
    catalog.shapes.emplace("test.blob", blob);
    catalog.fills.emplace("test.aurora", aurora);
    catalog.shaped_fills.emplace(std::pair<std::string, std::string>("test.blob", "test.aurora"), pair);
    Runtime app({.viewport = {160, 80}, .text = &text, .shaders = &catalog});
    app.view_shaders(shaders);
    take(app.mount(take(Runtime::load_view(styled(together), "test.kumihimo"))));
    auto dropped_catalog = catalog;
    dropped_catalog.shaped_fills.begin()->second.fill.parameters.clear();
    const auto replaced = app.update([&](Change& change) { change.shaders(dropped_catalog); });
    check(!replaced && std::any_of(replaced.diagnostics.begin(), replaced.diagnostics.end(),
                                   [](const Diagnostic& d) { return d.code == "view_property"; }),
          "A change whose catalog's pair drops a parameter the view gives must be rejected at the view");
}

void shader_shapes() {
    PlaceholderTextShaper text;
    const ShaderParameters blob{
        ShaderProfile::sdf_v1,
        {{"wobble", ProceduralValueKind::number},
         {"center", ProceduralValueKind::point, ShaderParameterEditorMetadata{.default_value = Point{.5f, .5f}}}}};
    const ShaderParameters aurora{ShaderProfile::fill_v1, {{"intensity", ProceduralValueKind::number}}};
    ViewShader current{"test.blob", blob};
    const ViewShaders shaders = [&](std::string_view file) -> std::optional<ViewShader> {
        if (file == "shaders/blob.slang") return current;
        if (file == "shaders/aurora.slang") return ViewShader{"test.aurora", aurora};
        return std::nullopt;
    };
    ShaderCatalog catalog;
    catalog.shapes.emplace("test.blob", blob);
    catalog.fills.emplace("test.aurora", aurora);
    const std::string badge = R"view(import shader "shaders/blob.slang" as Blob
import shader "shaders/aurora.slang" as Aurora

view Badge {
    Column {
        id: root
        Column {
            id: badge
            width: 40
            height: 40
            corner_radius: 6
            background: Aurora { intensity: 0.5  fallback: #203040 }
            shape: Blob {
                wobble: wobble
                time: 0.25
                time_rate: 0.5
                stroke: 1.5
                stroke_color: #FFFFFF
                glow: 4
                glow_color: glow
            }
        }
    }
}
)view";
    const HsvColor teal{180, .5, .8};
    Runtime cpp({.viewport = {160, 80}, .text = &text, .shaders = &catalog}),
        view({.viewport = {160, 80}, .text = &text, .shaders = &catalog});
    const auto wobble = view.state("wobble", .3f);
    const auto glow = view.state("glow", teal);
    take(cpp.mount(Column({Column({})
                               .id("badge")
                               .width(40.f)
                               .height(40.f)
                               .fill(Shader("test.aurora")
                                         .param("intensity", .5f)
                                         .fallback(Color{0x20 / 255.0f, 0x30 / 255.0f, 0x40 / 255.0f, 1}))
                               .shape(Sdf("test.blob")
                                          .param("wobble", .3f)
                                          .param("center", Point{.5f, .5f})
                                          .time(.25f)
                                          .time_rate(.5f)
                                          .stroke(1.5f, Color{1, 1, 1, 1})
                                          .glow(4, to_color(teal))
                                          .fallback(RoundedRect(6)))})
                       .id("root")));
    view.view_shaders(shaders);
    take(view.mount(take(Runtime::load_view(badge, "badge.kumihimo"))));
    same(cpp, view,
         "A view's shape, with its time, rate, stroke, glow and fallback radius, and the fill inside it, must request "
         "what the same C++ Sdf and Shader request");
    const auto requested = [](const Runtime& app) {
        for (const auto& command : app.frame().commands)
            if (const auto* rect = std::get_if<DrawRect>(&command); rect && rect->custom_shape)
                return *rect->custom_shape->named_parameters;
        throw std::runtime_error("The custom shape is missing from paint");
    };
    take(view.update([&](Change& change) { change.set(wobble, .8f); }));
    check(requested(view).at("wobble") == ProceduralValue{.8f},
          "A shape parameter must follow the host value it reads");

    const auto scope = ViewScope().shaders(shaders).state("wobble", wobble).state("glow", glow);
    const std::string header = "import shader \"shaders/blob.slang\" as Blob\nimport shader "
                               "\"shaders/aurora.slang\" as Aurora\n";
    const auto expect = [&](std::string_view shape, std::string_view code, std::string_view covered,
                            const char* message) {
        const auto source = header + "view V { Column { shape: " + std::string(shape) + " } }";
        check(reports(load(source, scope), code, source, covered), message);
    };
    expect("Blob { wobble: 1  opacity: 1 }", "view_property", "opacity: 1",
           "A shape must not take a fill's own setting");
    expect("Blob { wobble: 1  stroke: 2 }", "view_value", "stroke: 2", "A stroke must be given with its color");
    expect("Blob { wobble: 1  glow_color: #FFFFFF }", "view_value", "glow_color: #FFFFFF",
           "A glow color must be given with its radius");
    expect("Blob { wobble: 1  stroke: -1  stroke_color: #FFFFFF }", "view_value", "-1",
           "A stroke's width must be at least 0");
    expect("Blob { wobble: 1  glow: 2  glow_color: wobble }", "view_name", "wobble",
           "A glow color must not read a number state");
    expect("Aurora { intensity: 1 }", "view_value", "Aurora", "A fill shader must not give a shape");
    expect("#FFFFFF", "view_value", "#FFFFFF", "A shape must be a shader instance");
    expect("Blob { }", "view_value", "Blob", "A shape parameter without a default must be given");
    {
        const auto source = header + "view V { Column { background: Blob { wobble: 1 } } }";
        check(reports(load(source, scope), "view_value", source, "Blob"), "A shape shader must not fill a background");
    }
    current = {"test.blob", {ShaderProfile::sdf_v1, {{"glow", ProceduralValueKind::number}}}};
    expect("Blob { glow: 1 }", "view_value", "Blob", "A shape shader must not declare a name its own settings take");
    current = {"test.blob", blob};
    // A style gives the shape with written-out values and a token, as an element's own shape would.
    {
        const std::string styled_source = header + R"view(token wobble: number = 0.2
style Badge {
    shape: Blob { wobble: token(wobble)  stroke: 1  stroke_color: #FFFFFF }
    hover { shape: Blob { wobble: 0.9  stroke: 1  stroke_color: #FFFFFF } }
}
view V { Column { id: root  Column { id: badge  width: 40  height: 40  style: Badge } } }
)view";
        Runtime styled({.viewport = {160, 80}, .text = &text, .shaders = &catalog});
        styled.view_shaders(shaders);
        take(styled.mount(take(Runtime::load_view(styled_source, "test.kumihimo"))));
        check(requested(styled).at("wobble") == ProceduralValue{.2f},
              "A style's shape must take its token's default where the theme has no variable");
        (void)take(styled.dispatch({std::chrono::microseconds(1), PointerMove{{1}, {20, 20}}}, CommandSource::pointer));
        check(requested(styled).at("wobble") == ProceduralValue{.9f}, "A style's hover block must give its own shape");
        const auto source = header + "style S { shape: Blob { wobble: wobble } }\nview V { Column { } }";
        check(reports(take(LoadedView::parse(source, "test.kumihimo")).sheet(scope), "view_value", source, "wobble"),
              "A style's shape value must not read a name");
    }
}

// `effect` takes an effect shader's instance, in an element or a style, and `none` clears it.
void shader_effects() {
    PlaceholderTextShaper text;
    const ShaderParameters shake{
        ShaderProfile::effect_v1,
        {{"amount", ProceduralValueKind::number},
         {"tint", ProceduralValueKind::color, ShaderParameterEditorMetadata{.default_value = Color{1, 1, 1, 1}}}}};
    const ViewShaders shaders = [&](std::string_view file) -> std::optional<ViewShader> {
        if (file == "shake.slang") return ViewShader{"test.shake", shake};
        if (file == "wash.slang") return ViewShader{"test.wash", {ShaderProfile::fill_v1, {}}};
        return std::nullopt;
    };
    ShaderCatalog catalog;
    catalog.effects.emplace("test.shake", shake);
    const std::string header = "import shader \"shake.slang\" as Shake\nimport shader \"wash.slang\" as Wash\n";
    const auto source = header + R"view(token depth: number = 4
style Failing {
    effect: Shake { amount: token(depth)  reach: 6 }
    hover { effect: none }
}
view V {
    Column {
        id: root
        Column { id: own  height: 20  effect: Shake { amount: amount  time: 0.25  time_rate: 0.5  reach: 8 } }
        Column { id: styled  height: 20  style: Failing }
    }
}
)view";
    Runtime view({.viewport = {160, 80}, .text = &text, .shaders = &catalog});
    const auto amount = view.state("amount", 2.f);
    view.view_shaders(shaders);
    take(view.mount(take(Runtime::load_view(source, "effects.kumihimo"))));
    const auto effect = [&](std::string_view id) {
        const auto& inspection = view.inspection();
        return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index]
            .style.effect;
    };
    const auto expected = [](float value, float reach) {
        LayerEffect made{.shader = "test.shake", .reach = reach};
        made.named_parameters = NamedShaderParameters{{"amount", value}, {"tint", Color{1, 1, 1, 1}}};
        return made;
    };
    auto own = expected(2, 8);
    own.time = .25f;
    own.time_rate = .5f;
    check(effect("own") == own && effect("styled") == expected(4, 6) && !effect("root"),
          "An effect's instance must request its shader with the values, defaults and settings it gives");
    take(view.update([&](Change& change) { change.set(amount, 3.f); }));
    own.named_parameters->at("amount") = 3.f;
    check(effect("own") == own, "An effect's parameter must follow the host value it reads");
    (void)take(view.dispatch({std::chrono::microseconds(1), PointerMove{{1}, {20, 30}}}, CommandSource::pointer));
    check(!effect("styled"), "A state's `none` must clear the base rule's effect");

    const auto scope = ViewScope().shaders(shaders).state("amount", amount);
    const auto expect = [&](std::string_view property, std::string_view code, std::string_view covered,
                            const char* message) {
        const auto wrong = header + "view V { Column { " + std::string(property) + " } }";
        check(reports(load(wrong, scope), code, wrong, covered), message);
    };
    expect("effect: Wash { }", "view_value", "Wash", "A fill shader must not give an effect");
    expect("background: Shake { amount: 1  fallback: #000000 }", "view_value", "Shake",
           "An effect shader must not fill a background");
    expect("shape: Shake { amount: 1 }", "view_value", "Shake", "An effect shader must not give a shape");
    expect("effect: 4", "view_value", "4", "An effect must be a shader instance");
    expect("effect: Shake { amount: 1  reach: 257 }", "view_value", "257", "An effect reaches at most 256 points");
    expect("effect: Shake { amount: 1  opacity: 1 }", "view_property", "opacity: 1",
           "An effect must not take a fill's own setting");
    expect("effect: Shake { }", "view_value", "Shake", "An effect's parameter without a default must be given");
}

// A Switch written in a view presents what the same C++ Switch presents, on and off, and a style's part blocks
// restyle its track, thumb and label, a `selected` block giving the checked track its look, while a press still
// toggles it.
void switch_parts() {
    PlaceholderTextShaper text;
    const auto source = [](std::string_view header, std::string_view styled) {
        return std::string(header) + "view Toggles {\n    Column {\n        id: root\n        Switch { id: snap  " +
               std::string(styled) + "  label: \"Snap\"  on: bind(snap) }\n    }\n}\n";
    };
    Runtime cpp({.viewport = {320, 120}, .text = &text}), view({.viewport = {320, 120}, .text = &text});
    const auto cpp_snap = cpp.state("snap", false);
    const auto view_snap = view.state("snap", false);
    take(cpp.mount(Column({Switch("Snap", bind(cpp_snap), {.node = {.id = "snap"}})}).id("root")));
    take(view.mount(take(Runtime::load_view(source("", ""), "toggles.kumihimo"))));
    same(cpp, view, "A Switch written in a view must present what the same C++ Switch presents");
    take(cpp.update([&](Change& change) { change.set(cpp_snap, true); }));
    take(view.update([&](Change& change) { change.set(view_snap, true); }));
    same(cpp, view, "A checked Switch written in a view must present what the same C++ Switch presents");

    Runtime hud({.viewport = {320, 120}, .text = &text});
    const auto snap = hud.state("snap", false);
    take(hud.mount(take(Runtime::load_view(source(R"view(style Hud {
    part track {
        width: 44
        background: #303030
        selected { background: #44CCFF }
    }
    part thumb { width: 16  height: 16 }
    part label { color: #44CCFF }
}
)view",
                                                  "style: Hud"),
                                           "toggles.kumihimo"))));
    const auto element = [&](std::string_view id) {
        const auto& inspection = hud.inspection();
        return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index];
    };
    const Color cyan{0x44 / 255.0f, 0xcc / 255.0f, 1, 1};
    check(element("snap-track").geometry->border_box.size.width == 44 &&
              element("snap-thumb").geometry->border_box.size.width == 16 &&
              element("snap-track").style.background == Color{0x30 / 255.0f, 0x30 / 255.0f, 0x30 / 255.0f, 1} &&
              element("snap-label").style.color == cyan,
          "A style's part blocks must restyle a Switch's track, thumb and label");
    const auto track = element("snap-track").geometry->border_box;
    (void)take(hud.dispatch({std::chrono::microseconds(1), PointerDown{{1}, {track.origin.x + 4, track.origin.y + 4}}},
                            CommandSource::pointer));
    (void)take(hud.dispatch({std::chrono::microseconds(2), PointerUp{{1}, {track.origin.x + 4, track.origin.y + 4}}},
                            CommandSource::pointer));
    const auto thumb = element("snap-thumb").geometry->border_box;
    const auto content = element("snap-track").geometry->content_box;
    check(snap.read() && element("snap-track").style.background == cyan &&
              std::abs(thumb.origin.x + thumb.size.width - (content.origin.x + content.size.width)) < .01f,
          "A press must check a restyled Switch, whose selected block colors its track with the thumb at the end");
}

// A ComboBox's field and its list, which composes apart from the field, name parts of the ComboBox's classes: a style
// restyles the value, the marker, the list, each option, the chosen option's look through `selected`, and each
// option's check and label, and leaves the generated layout and choices alone.
void combobox_parts() {
    PlaceholderTextShaper text;
    const auto source = [](std::string_view header, std::string_view styled) {
        return std::string(header) +
               "view Quality {\n    Column {\n        id: root\n        ComboBox { id: quality  " +
               std::string(styled) +
               "  label: \"Quality\"  selected: bind(quality)  open: bind(open)\n"
               "            Option { key: low  label: \"Low\" }\n            Option { key: high  label: \"High\" }\n"
               "        }\n    }\n}\n";
    };
    struct Run {
        Runtime app;
        Signal<std::string> quality;
        Signal<bool> open;
        Run(PlaceholderTextShaper& text, const std::string& written)
            : app({.viewport = {320, 200}, .text = &text}), quality(app.state("quality", std::string("high"))),
              open(app.state("open", true)) {
            take(app.mount(take(Runtime::load_view(written, "quality.kumihimo"))));
        }
        const InspectionElement& element(std::string_view id) const {
            const auto& inspection = app.inspection();
            return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index];
        }
    };
    const Color cyan{0x44 / 255.0f, 0xcc / 255.0f, 1, 1}, navy{0x10 / 255.0f, 0x20 / 255.0f, 0x30 / 255.0f, 1},
        dark{0x30 / 255.0f, 0x30 / 255.0f, 0x30 / 255.0f, 1};
    Run plain(text, source("", "")), styled(text, source(R"view(style Hud {
    part value { color: #44CCFF }
    part marker { color: #44CCFF }
    part list { background: #102030 }
    part option {
        padding: 6 10
        selected { background: #303030 }
    }
    part check { color: #44CCFF }
    part label { color: #44CCFF }
}
)view",
                                                         "style: Hud"));
    check(styled.element("quality-value").style.color == cyan && styled.element("quality-arrow").style.color == cyan &&
              styled.element("quality-list").style.background == navy &&
              styled.element("quality-label-low").style.color == cyan,
          "A style's part blocks must restyle a ComboBox's value, marker, list and option labels");
    check(styled.element("quality-option-high").style.background == dark &&
              styled.element("quality-option-low").style.background != dark &&
              styled.element("quality-option-low").style.padding == Edges{6, 10, 6, 10} &&
              plain.element("quality-option-low").style.padding == Edges{2, 4, 2, 4},
          "A ComboBox's option part must replace the option's default padding and mark the chosen option selected");
    check(plain.element("quality-value").style.color != cyan && plain.element("quality-list").style.background != navy,
          "A ComboBox without the style must keep its look");
    check(find_view_widget("ComboBox")->parts.size() == 6, "The schema must list a ComboBox's parts");
}

// A style's `token(<name>)` binds a theme variable of the token's type, falling back to the token's default: a host
// theme that gives the variable restyles the view through the ordinary change path, a theme of the wrong type is
// rejected with the paint kept, and a shader parameter and a fill's fallback take a token too. Tokens are checked
// where they are read.
void theme_tokens() {
    PlaceholderTextShaper text;
    const ShaderParameters glow_shader{ShaderProfile::fill_v1, {{"glow", ProceduralValueKind::color}}};
    ShaderCatalog catalog;
    catalog.fills.emplace("test.glow", glow_shader);
    const ViewShaders shaders = [&](std::string_view) -> std::optional<ViewShader> {
        return ViewShader{"test.glow", glow_shader};
    };
    const std::string source = R"view(import shader "glow.slang" as Glow

token accent: color = #4466FF
token inset: edges = 4 8
token radius: number = 6

style Card {
    background: token(accent)
    padding: token(inset)
    corner_radius: token(radius)
}
style Lit {
    background: Glow { glow: token(accent)  fallback: token(accent) }
}

view V {
    Column {
        id: root
        Column { id: card  width: 40  height: 40  style: Card }
        Column { id: lit  width: 40  height: 40  style: Lit }
    }
}
)view";
    Runtime app({.viewport = {160, 120}, .text = &text, .shaders = &catalog});
    app.view_shaders(shaders);
    take(app.mount(take(Runtime::load_view(source, "tokens.kumihimo"))));
    const auto style = [&](std::string_view id) {
        const auto& inspection = app.inspection();
        return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index].style;
    };
    const auto glow = [&] {
        for (const auto& command : app.frame().commands)
            if (const auto* rect = std::get_if<DrawRect>(&command); rect && rect->procedural)
                return rect->procedural->named_parameters->at("glow");
        throw std::runtime_error("The shader fill is missing from paint");
    };
    const Color blue{0x44 / 255.0f, 0x66 / 255.0f, 1, 1}, red{1, 0, 0, 1};
    check(style("card").background == blue && style("card").padding == Edges{4, 8, 4, 8} &&
              style("card").corner_radius == 6 && glow() == ProceduralValue{blue} && style("lit").background == blue,
          "A token must give its default where the host's theme has no variable of its name");
    Theme theme;
    theme.variables = {{"accent", ThemeValue{red}}, {"radius", ThemeValue{2.0f}}};
    check(take(app.update([&](Change& change) { change.theme(theme); })).replaced && style("card").background == red &&
              style("card").corner_radius == 2 && glow() == ProceduralValue{red} && style("lit").background == red,
          "A theme that gives a token's variable must restyle the view, its shader parameter and its fill's fallback");
    const auto frame = app.frame();
    Theme wrong;
    wrong.variables = {{"accent", ThemeValue{4.0f}}};
    check(!app.update([&](Change& change) { change.theme(wrong); }) && app.frame() == frame,
          "A theme whose variable has the wrong type must be rejected with the paint kept");

    const auto in_sheet = [](std::string source) {
        auto parsed = LoadedView::parse(source, "test.kumihimo");
        if (!parsed) return std::pair{Result<StyleSheet>{std::nullopt, parsed.diagnostics}, source};
        return std::pair{parsed.value->sheet(), source};
    };
    const std::string tokens = "token accent: color = #4466FF\ntoken radius: number = 6\n";
    const auto expect = [&](std::string body, std::string_view code, std::string_view covered, const char* message) {
        const auto [result, written] = in_sheet(tokens + body + "\nview V { Column { } }");
        check(reports(result, code, written, covered), message);
    };
    expect("style S { background: token(nope) }", "view_name", "token(nope)", "An undeclared token must be rejected");
    expect("style S { gap: token(accent) }", "view_value", "token(accent)", "A token of another type must be rejected");
    expect("style S { align: token(radius) }", "view_value", "token(radius)",
           "A property that takes no token must reject one");
    expect("style S { width: token(radius) }", "view_value", "token(radius)",
           "A size property must reject a number token");
    expect("token bad: number = \"x\"", "view_value", "\"x\"", "A token's default must have its type");
    expect("token bad: color = 4 4", "view_value", "4 4", "A color token's default must be a color");
    expect("token bad: length = 1", "view_syntax", "length",
           "A token type must be color, number, edges, size, font or gradient");
    expect("token accent: color = #000000", "view_syntax", "accent", "A file must declare a token once");
    {
        const auto source = tokens + "view V { Column { background: token(accent) } }";
        check(reports(load(source), "view_value", source, "token(accent)"), "An element must not read a token");
    }
    {
        const ViewSources files = [](std::string_view file) -> std::optional<std::string> {
            if (file == "theme.kumihimo") return "token accent: color = #4466FF\n";
            return std::nullopt;
        };
        const std::string importing = "import \"theme.kumihimo\"\nstyle S { background: token(accent) }\n"
                                      "view V { Column { style: S } }";
        auto imported = take(LoadedView::parse(importing, "main.kumihimo", files));
        const auto sheet = take(imported.sheet());
        check(sheet.rules.size() == 1 && sheet.rules[0].variables.size() == 1 &&
                  sheet.rules[0].variables[0].property == "background" &&
                  sheet.rules[0].variables[0].variable.name == "accent",
              "A file must read the tokens of a file it imports");
        const auto twice = LoadedView::parse("import \"theme.kumihimo\"\ntoken accent: color = #000000\nview V { "
                                             "Column { } }",
                                             "main.kumihimo", files);
        check(!twice && has(twice.diagnostics, "view_import", ""), "Two files must not declare one token");
    }
    {
        const auto scope = ViewScope().shaders(shaders);
        const std::string header = "import shader \"glow.slang\" as Glow\ntoken sky: gradient = linear(0 0, 1 0, "
                                   "#000000, #FFFFFF)\n" +
                                   tokens;
        const auto fill = [&](std::string members, std::string_view code, std::string_view covered,
                              const char* message) {
            const auto source =
                header + "style S { background: Glow { glow: #FFFFFF  " + members + " } }\nview V { Column { } }";
            check(reports(take(LoadedView::parse(source, "test.kumihimo")).sheet(scope), code, source, covered),
                  message);
        };
        fill("fallback: token(sky)", "view_value", "token(sky)", "A fill's fallback must reject a gradient token");
        fill("fallback: token(radius)", "view_value", "token(radius)", "A fill's fallback must reject a number token");
        fill("time: token(radius)", "view_value", "token(radius)", "A fill's time must take no token");
        const auto source =
            header + "view V { Column { background: Glow { glow: #FFFFFF  fallback: token(accent) } } }";
        check(reports(load(source, scope), "view_value", source, "token(accent)"),
              "An element's own fill must not read a token for its fallback");
    }
    check(has(check_view(take(LoadedView::parse("style S { background: token(nope) }\nview V {\n    input t: string\n"
                                                "    Column { Text { text: t } }\n}\n",
                                                "check.kumihimo"))),
              "view_name", ""),
          "A host-free check must report an undeclared token");
}

// Size, font and gradient tokens bind `width` and `height`, `font` and `background` as theme variables with their
// defaults as fallbacks: a style reading them presents what the same values written out present, a theme giving
// their variables restyles the view, and a background reading a color token hides a gradient one, as a written color
// hides a written gradient.
// `outline_color`, `outline_width` and `outline_offset` each set one field of the element's outline, written out or
// as a token: a token binds outline/<field> over the outline the same rule declares, so a focus ring keeps its width
// and takes the theme's color.
void outline_fields() {
    PlaceholderTextShaper text;
    const std::string source = R"view(
token ring: color = #00FF00
token dawn: gradient = linear(0 0, 1 1, #FF0000, #0000FF)

style Ring {
    outline_width: 2
    outline_offset: 1
    outline_color: token(ring)
    hover { outline_width: 3  outline_color: token(dawn) }
}

view V {
    Column {
        id: root
        Text { id: styled  text: "A"  style: Ring }
        Text { id: written  text: "A"  outline_color: #0000FF }
        Text { id: gradient  text: "A"  outline_color: linear(0 0, 1 1, #FF0000, #0000FF) }
    }
}
)view";
    Runtime app({.viewport = {320, 240}, .text = &text});
    take(app.mount(take(Runtime::load_view(source, "outline.kumihimo"))));
    const auto style = [&](std::string_view id) {
        const auto& inspection = app.inspection();
        return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index].style;
    };
    check(style("styled").outline == Outline{.width = 2, .offset = 1, .color = Color{0, 1, 0, 1}} &&
              style("written").outline == Outline{.color = Color{0, 0, 1, 1}},
          "Outline properties must set one field each over a default 1-unit outline");
    const std::optional<Gradient> dawn = LinearGradient{{0, 0}, {1, 1}, {1, 0, 0, 1}, {0, 0, 1, 1}, {}};
    check(style("gradient").outline == Outline{.gradient = dawn}, "An outline must take a written gradient");
    const auto point = [&](Point at) {
        (void)take(app.dispatch({std::chrono::microseconds(1), PointerMove{{1}, at}}, CommandSource::pointer));
    };
    point({4, 4});
    check(style("styled").outline == Outline{.width = 3, .gradient = dawn},
          "A state's outline must take a gradient token instead of the color");
    point({300, 230});
    Theme theme;
    theme.variables = {{"ring", ThemeValue{Color{1, 0, 0, 1}}}};
    check(take(app.update([&](Change& change) { change.theme(theme); })).replaced &&
              style("styled").outline == Outline{.width = 2, .offset = 1, .color = Color{1, 0, 0, 1}},
          "A theme's color must reach the outline the style declares, keeping its width and offset");
    const std::string negative = "view V { Column { outline_width: -1 } }";
    check(reports(load(negative), "view_value", negative, "-1"), "A negative outline width must be reported");
}

void token_types() {
    PlaceholderTextShaper text;
    const std::string source = R"view(
token wide: size = 50%
token tall: size = 30
token body: font = mono
token sky: gradient = linear(0 0, 0 1, #203040, #000000)
token accent: color = #FF0000

style Panel {
    width: token(wide)
    height: token(tall)
    font: token(body)
    background: token(sky)
    hover { background: token(accent) }
}

view V {
    Column {
        id: root
        width: 200
        height: 200
        Text { id: panel  text: "A"  style: Panel }
        Text { id: literal  text: "A"  width: 50%  height: 30  font: mono  background: linear(0 0, 0 1, #203040, #000000) }
    }
}
)view";
    Runtime app({.viewport = {320, 240}, .text = &text});
    app.font("mono", FontId{4});
    take(app.mount(take(Runtime::load_view(source, "tokens.kumihimo"))));
    const auto style = [&](std::string_view id) {
        const auto& inspection = app.inspection();
        return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index].style;
    };
    const auto panel = style("panel"), literal = style("literal");
    check(panel.width == Dimension::percent(50) && panel.height == Dimension::points(30) &&
              panel.text.font == FontId{4} && panel.background_gradient && panel.width == literal.width &&
              panel.height == literal.height && panel.text.font == literal.text.font &&
              panel.background_gradient == literal.background_gradient && panel.background == literal.background,
          "Size, font and gradient tokens must give their defaults as the same values written out do");

    const auto sheet =
        take(take(Runtime::load_view(source, "tokens.kumihimo")).sheet(ViewScope().font("mono", FontId{4})));
    std::vector<std::string> bound;
    for (const auto& binding : sheet.rules.front().variables)
        bound.push_back(binding.property + "=" + binding.variable.name);
    check(
        (bound == std::vector<std::string>{"width=wide", "height=tall", "text/font=body", "background_gradient=sky"}) &&
            sheet.rules.front().declarations.background == Color{} &&
            sheet.rules.front().declarations.background_procedural ==
                std::optional<std::optional<ProceduralFill>>{std::optional<ProceduralFill>{}},
        "Each token must bind its field, and a gradient token must declare the background's whole fill");
    const auto& hovered = sheet.rules.back();
    check(hovered.selector.states.hover && hovered.variables.size() == 1 &&
              hovered.variables.front().property == "background" &&
              hovered.declarations.background_gradient ==
                  std::optional<std::optional<Gradient>>{std::optional<Gradient>{}},
          "A color token must clear the gradient as a written color does");

    // A theme giving the variables restyles the view.
    const Gradient dusk = LinearGradient{{0, 0}, {1, 0}, Color{1, 0, 0, 1}, Color{0, 0, 1, 1}, {}};
    Theme theme;
    theme.variables = {{"wide", ThemeValue{Dimension::points(80)}},
                       {"body", ThemeValue{FontId{6}}},
                       {"sky", ThemeValue{std::optional<Gradient>{dusk}}}};
    check(take(app.update([&](Change& change) { change.theme(theme); })).replaced &&
              style("panel").width == Dimension::points(80) && style("panel").text.font == FontId{6} &&
              style("panel").background_gradient == std::optional<Gradient>{dusk} &&
              style("literal").width == Dimension::percent(50),
          "A theme giving size, font and gradient variables must restyle the elements that read them");
    const auto geometry = app.inspection()
                              .elements[take(resolve_target(app.inspection(), AuthorIdTarget{"panel"})).index]
                              .geometry->border_box;
    (void)take(
        app.dispatch({std::chrono::microseconds(1), PointerMove{{1}, {geometry.origin.x + 4, geometry.origin.y + 4}}},
                     CommandSource::pointer));
    check(style("panel").background == Color{1, 0, 0, 1} && !style("panel").background_gradient,
          "A hover block's color token must hide the base rule's gradient token");

    // Diagnostics.
    const auto in_sheet = [](const std::string& written) {
        auto parsed = LoadedView::parse(written, "test.kumihimo");
        if (!parsed) return Result<StyleSheet>{std::nullopt, parsed.diagnostics};
        return parsed.value->sheet();
    };
    const auto expect = [&](std::string body, std::string_view code, std::string_view covered, const char* message) {
        const auto written = "token radius: number = 6\ntoken sky: gradient = linear(0 0, 0 1, #000000, #FFFFFF)\n" +
                             body + "\nview V { Column { } }";
        check(reports(in_sheet(written), code, written, covered), message);
    };
    expect("token bad: size = \"x\"", "view_value", "\"x\"", "A size token's default must be a size");
    expect("token bad: gradient = #FFFFFF", "view_value", "#FFFFFF", "A gradient token's default must be a gradient");
    expect("token bad: font = nope\nstyle S { font: token(bad) }", "view_name", "nope",
           "A font token's default must be a font the host registered");
    expect("style S { background: token(radius) }", "view_value", "token(radius)",
           "A background must reject a token that is neither a color nor a gradient");
    expect("style S { color: token(sky) }", "view_value", "token(sky)", "A text color must reject a gradient token");
    check(check_view(take(LoadedView::parse("token body: font = nope\nstyle S { font: token(body) }\nview V {\n"
                                            "    input t: string\n    Text { text: t  style: S }\n}\n",
                                            "check.kumihimo")))
              .empty(),
          "A host-free check must leave a font token's default unchecked");
    check(take(format_view("token  wide:size=50%\ntoken sky :gradient= linear(0 0,0 1,#000000,#FFFFFF)\n",
                           "test.kumihimo")) ==
              "token wide: size = 50%\ntoken sky: gradient = linear(0 0, 0 1, #000000, #FFFFFF)\n",
          "The formatter must write size and gradient tokens canonically");
}

// A style's `transition { <field>: <time> [<easing>] ... }` lowers to a Transition naming those fields with their own
// timings: a changed style eases each field over its own time as the same C++ declaration does, `all` names every
// field with the transition's timing, and an empty block declares none.
void transitions() {
    PlaceholderTextShaper text;
    const std::string styles = R"view(
style Dim {
    height: 40
    corner_radius: 0
    background: #1A1A4D
    transition { background: 1s linear  corner_radius: 500ms linear }
}
style Lit {
    height: 40
    corner_radius: 8
    background: #00CCE6
    transition { background: 1s linear  corner_radius: 500ms linear }
}
)view";
    const std::string source = styles + R"view(
view V {
    Column {
        id: root
        if lit { Column { id: card  style: Lit } } else { Column { id: card  style: Dim } }
    }
}
)view";
    Transition timed{{.background = true, .corner_radius = true}};
    timed.timings.background = TransitionTiming{1, Easing::linear};
    timed.timings.corner_radius = TransitionTiming{.5f, Easing::linear};
    const auto sheet = take(take(Runtime::load_view(source, "motion.kumihimo")).sheet());
    check(sheet.rules.size() == 2 && sheet.rules[0].declarations.transition == std::optional<Transition>{timed},
          "A transition block must lower to a Transition naming its fields with their own timings");

    // The view eases what the same C++ transition eases.
    const Color dim{0x1a / 255.0f, 0x1a / 255.0f, 0x4d / 255.0f, 1}, lit{0, 0xcc / 255.0f, 0xe6 / 255.0f, 1};
    const auto run = [&](bool view) {
        auto app =
            std::make_unique<Runtime>(RuntimeOptions{.viewport = {320, 120}, .text = &text, .transitions = true});
        const auto on = app->state("lit", false);
        if (view)
            take(app->mount(take(Runtime::load_view(source, "motion.kumihimo"))));
        else
            take(app->mount([on, dim, lit, timed] {
                return Column({Column({})
                                   .id("card")
                                   .height(40.f)
                                   .style({.corner_radius = on.read() ? 8.f : 0.f})
                                   .fill(Solid(on.read() ? lit : dim))
                                   .transition(timed)})
                    .id("root");
            }));
        return std::pair{std::move(app), on};
    };
    const auto card = [](const Runtime& app) {
        for (const auto& command : app.frame().commands)
            if (const auto* rect = std::get_if<DrawRect>(&command); rect && rect->rect.size.height == 40) return *rect;
        throw std::runtime_error("The card is missing from paint");
    };
    auto [view, view_lit] = run(true);
    auto [cpp, cpp_lit] = run(false);
    for (auto* app : {&view, &cpp}) {
        auto& state = app == &view ? view_lit : cpp_lit;
        (void)take((*app)->update([&](Change& change) { change.set(state, true); }));
    }
    for (const double time : {.25, .5, 1.0}) {
        (void)take(view->advance(time));
        (void)take(cpp->advance(time));
        check(card(*view).color == card(*cpp).color && card(*view).corner_radius == card(*cpp).corner_radius,
              "A view's transition must paint what the same C++ transition paints");
    }
    (void)take(view->update([&](Change& change) { change.set(view_lit, false); }));
    (void)take(view->advance(1.25));
    const auto quarter = card(*view);
    check(std::abs(quarter.corner_radius - 4) < .01f && quarter.color != dim && quarter.color != lit,
          "Each field must ease over its own time: a radius half way after a quarter second while the fill runs on");
    (void)take(view->advance(1.5));
    check(card(*view).corner_radius == 0 && card(*view).color != dim && view->transitions_settle() == 2.0,
          "A field whose own time has passed must present its target while a longer one runs on");

    // `all` names every field; the fields it also names keep their own timing; an empty block declares none.
    const auto lowered = [](const std::string& style) {
        const auto made = take(take(LoadedView::parse(style + "\nview V { Column { } }", "test.kumihimo")).sheet());
        return made.rules;
    };
    auto every = lowered("style S { transition { all: 200ms ease_in  opacity: 1s } hover { transition { } } }");
    Transition all{TransitionProperties::all(), .2f, Easing::ease_in};
    all.timings.opacity = TransitionTiming{1, Easing::ease};
    check(every.size() == 2 && every[0].declarations.transition == std::optional<Transition>{all} &&
              every[1].declarations.transition == std::optional<std::optional<Transition>>{std::optional<Transition>{}},
          "`all` must name every field with the transition's timing, and an empty block must declare none");

    const auto glide = lowered("style S { transition { scroll: 300ms ease_out } }");
    Transition scroll{.properties = {.scroll = true}};
    scroll.timings.scroll = TransitionTiming{.3f, Easing::ease_out};
    check(glide[0].declarations.transition && *glide[0].declarations.transition &&
              (*glide[0].declarations.transition)->properties == scroll.properties &&
              (*glide[0].declarations.transition)->timings == scroll.timings,
          "`scroll` must name the scroll offset");

    // A field's delay and custom curve follow its time.
    const auto late = lowered("style S { transition { all: 1s delay 50ms  color: 200ms cubic_bezier(0.2, 0, 0, 1.5) "
                              "delay 100ms  opacity: 1s linear } }");
    Transition delayed{TransitionProperties::all(), 1, Easing::ease};
    delayed.delay = .05f;
    delayed.timings.color = TransitionTiming{.2f, Easing::ease, .1f, CubicBezier{.2f, 0, 0, 1.5f}};
    delayed.timings.opacity = TransitionTiming{1, Easing::linear};
    check(late[0].declarations.transition == std::optional<Transition>{delayed},
          "Delays and curves must lower to the timing they are written for");

    // Diagnostics.
    const auto expect = [&](const std::string& written, std::string_view code, std::string_view covered,
                            const char* message) {
        const auto source = written + " view V { Column { } }";
        auto parsed = LoadedView::parse(source, "test.kumihimo");
        const auto result = parsed ? parsed.value->sheet() : Result<StyleSheet>{std::nullopt, parsed.diagnostics};
        check(reports(result, code, source, covered), message);
    };
    expect("style S { transition { display: 1s } }", "view_property", "display",
           "A field a transition cannot ease must be reported");
    expect("style S { transition { color: 1s  color: 2s } }", "view_property", "color: 2s",
           "A field timed twice must be reported");
    expect("style S { transition { color: 1s bounce } }", "view_value", "bounce", "An unknown easing must be reported");
    expect("style S { transition { color: 1s cubic_bezier(2, 0, 0, 1) } }", "view_value", "cubic_bezier(2, 0, 0, 1)",
           "A curve whose x leaves 0 to 1 must be reported");
    expect("style S { transition { color: 1s cubic_bezier(0, 0, 1) } }", "view_syntax", ")",
           "A curve without four numbers must be reported");
    expect("style S { transition { color: 1s delay 2 } }", "view_syntax", "2",
           "A delay without its unit must be reported");
    expect("style S { transition { color: 1s delay -1s } }", "view_value", "color: 1s delay -1s",
           "A negative delay must be reported");
    expect("style S { transition { color: 1 } }", "view_syntax", "1", "A time without its unit must be reported");
    expect("style S { transition { color: -1s } }", "view_value", "-1s", "A negative time must be reported");
    check(lowered("style S { part value { hover { transition { color: 100ms } } } }")
              .back()
              .declarations.transition.has_value(),
          "A part's state block must take a transition");
    check(take(format_view("style S{transition{background:150ms ease_out opacity:300ms}}", "test.kumihimo")) ==
              "style S {\n    transition { background: 150ms ease_out  opacity: 300ms }\n}\n",
          "The formatter must write a transition block canonically");
}

// `clip_shape` and `child_presence`, and a `transition` outside a style, present what the same C++ declarations
// present at every sampled time, with and without reduced motion, and play back to the same frames.
void presence_and_clip() {
    PlaceholderTextShaper text;
    const std::string source = R"view(
style Card {
    background: #203040
    corner_radius: 8
    overflow: clip
    clip_shape: background
    child_presence { enter: 400ms linear  exit: 200ms cubic_bezier(0.2, 0, 0, 1) delay 100ms }
}
view V {
    Column {
        id: card
        style: Card
        width: 100
        height: 60
        Column {
            id: fill
            height: 20
            background: #80C0FF
            opacity: level
            transition { opacity: 1s linear }
        }
        if shown { Column { id: notice  height: 20  background: #FF8040 } }
    }
}
)view";
    const ChildPresence presence{{.4f, Easing::linear}, {.2f, Easing::ease, .1f, CubicBezier{.2f, 0, 0, 1}}};
    Transition eased{{.opacity = true}};
    eased.timings.opacity = TransitionTiming{1, Easing::linear};
    for (const auto motion : {Motion::full, Motion::reduced, Motion::none}) {
        const auto run = [&](bool view) {
            auto app =
                std::make_unique<Runtime>(RuntimeOptions{.viewport = {320, 120}, .text = &text, .transitions = true});
            const auto shown = app->state("shown", false);
            const auto level = app->state("level", .25f);
            if (view)
                take(app->mount(take(Runtime::load_view(source, "presence.kumihimo"))));
            else
                take(app->mount([shown, level, presence, eased] {
                    const auto hex = [](int r, int g, int b) { return Color{r / 255.f, g / 255.f, b / 255.f, 1}; };
                    std::vector<Element> children;
                    children.push_back(Column({})
                                           .id("fill")
                                           .height(20)
                                           .fill(Solid(hex(0x80, 0xc0, 0xff)))
                                           .style({.opacity = level.read()})
                                           .transition(eased));
                    if (shown.read())
                        children.push_back(Column({}).id("notice").height(20).fill(Solid(hex(0xff, 0x80, 0x40))));
                    return Column(std::move(children))
                        .id("card")
                        .width(100)
                        .height(60)
                        .fill(Solid(hex(0x20, 0x30, 0x40)))
                        .style({.overflow = Overflow::clip,
                                .corner_radius = 8.f,
                                .clip_shape = ClipShape::background,
                                .child_presence = presence});
                }));
            take(app->update([&](Change& change) { change.motion(motion); }));
            check(app->record({.animation = ReplayAnimation::clock}).empty(), "The recording must start");
            std::vector<UiDrawList> frames{app->frame()};
            const auto step = [&](double time) {
                take(app->advance(time));
                frames.push_back(app->frame());
            };
            take(app->update([&](Change& change) {
                change.set(shown, true);
                change.set(level, 1.f);
            }));
            frames.push_back(app->frame());
            for (const double time : {.05, .2, .4, 1.0}) step(time);
            take(app->update([&](Change& change) { change.set(shown, false); }));
            frames.push_back(app->frame());
            for (const double time : {1.05, 1.2, 1.4}) step(time);
            const auto played = take(play_replay(take(app->stop_recording()), text));
            check(played.generations.back().paint == frames.back(), "Playback must end at the same frame");
            for (const auto& frame : frames)
                check(std::any_of(played.generations.begin(), played.generations.end(),
                                  [&](const auto& generation) { return generation.paint == frame; }),
                      "Playback must pass through every sampled frame");
            return frames;
        };
        const auto view = run(true), cpp = run(false);
        check(view == cpp, "A view's fades, clip and transition must paint what the C++ declarations paint");
        check((view[2] != view[4]) == (motion != Motion::none), "The motion preference must limit a view's fades");
        check(std::any_of(view[0].commands.begin(), view[0].commands.end(),
                          [](const auto& command) {
                              const auto* layer = std::get_if<PushLayer>(&command);
                              return layer && layer->clip && layer->clip->corner_radius == 8;
                          }),
              "The clip must follow the card's rounded background");
    }

    const auto lowered = [](const std::string& style) {
        return take(take(LoadedView::parse(style + "\nview V { Column { } }", "test.kumihimo")).sheet()).rules;
    };
    const auto rules =
        lowered("style S { child_presence { enter: 1s } hover { child_presence { }  clip_shape: box } }");
    check(rules[0].declarations.child_presence ==
                  std::optional<std::optional<ChildPresence>>{ChildPresence{{1, Easing::ease}, {}}} &&
              rules[1].declarations.child_presence ==
                  std::optional<std::optional<ChildPresence>>{std::optional<ChildPresence>{}} &&
              rules[1].declarations.clip_shape == ClipShape::box,
          "A side left out must snap and an empty block must declare no fade");

    const auto expect = [&](const std::string& body, std::string_view code, std::string_view covered) {
        const auto element = "view V { Column { " + body + " } }",
                   style = "style S { " + body + " } view V { Column { } }";
        check(reports(load(element), code, element, covered), "An element must report: " + body);
        // Only a view that declares an interface is checked without its host.
        const auto declared = "view V { input name: string Column { " + body + " } }";
        const auto checked = LoadedView::parse(declared, "test.kumihimo");
        check(reports(Result<int>{std::nullopt, checked ? check_view(*checked.value) : checked.diagnostics}, code,
                      declared, covered),
              "The check must report: " + body);
        const auto parsed = LoadedView::parse(style, "test.kumihimo");
        check(reports(parsed ? parsed.value->sheet() : Result<StyleSheet>{std::nullopt, parsed.diagnostics}, code,
                      style, covered),
              "A style must report: " + body);
    };
    expect("clip_shape: round", "view_value", "round");
    expect("child_presence { move: 1s }", "view_property", "move");
    expect("child_presence { exit: 1s  exit: 2s }", "view_property", "exit: 2s");
    expect("child_presence { enter: -1s }", "view_value", "-1s");
    expect("child_presence { enter: 1s bounce }", "view_value", "bounce");
    expect("child_presence { enter: 1 }", "view_syntax", "1");
    expect("child_presence: none", "view_value", "none");
    expect("transition { display: 1s }", "view_property", "display");
    check(
        take(format_view("view V{Column{child_presence{enter:200ms ease_out exit:0s}clip_shape:background}}",
                         "test.kumihimo")) ==
            "view V {\n    Column { child_presence { enter: 200ms ease_out  exit: 0s }  clip_shape: background }\n}\n",
        "The formatter must keep an element's timings");
}

// A view's Tooltip shows for its anchor as the C++ one does, with a text or with children, and reports an anchorless,
// empty or interactive one.
void tooltips() {
    PlaceholderTextShaper text;
    const std::string source = R"view(
component Tool {
    prop hint: string
    prop press: command
    Row {
        Button { id: button  label: "Tool"  on activate: press }
        Tooltip { id: hint  anchor: button  text: hint }
    }
}
view Tools {
    command app.press
    Column {
        id: root
        Button { id: save  label: "Save"  on activate: app.press }
        Tooltip {
            id: about
            anchor: save
            side: right
            distance: 8
            delay: 0.25
            gap: 2
            Text { text: "Save" }
            Text { text: "Writes the file" }
        }
        Tooltip { id: forced  anchor: save  text: "Always"  open: true  side: top }
        Tool { id: tool  hint: "A component's"  on press: app.press }
    }
}
)view";
    const auto run = [](Change&) {};
    Runtime cpp({.viewport = {320, 240}, .text = &text}), view({.viewport = {320, 240}, .text = &text});
    for (auto* app : {&cpp, &view}) take(app->command(Command("app.press", "Press").run(run)));
    const auto loaded = take(Runtime::load_view(source, "test.kumihimo"));
    take(view.mount(loaded));
    std::vector<std::string> ids;
    for (const auto& element : view.inspection().elements)
        if (element.id && element.id->starts_with("tool")) ids.push_back(*element.id);
    check(ids.size() == 3, "The component must write its Row, Button and Tooltip");
    const auto row = ids.front();
    ids.erase(ids.begin());
    take(cpp.mount([&] {
        return Column({Button("Save", "app.press").id("save"),
                       Tooltip("save", {Text("Save"), Text("Writes the file")},
                               {.node = {.id = "about", .style = {.gap = 2.f}},
                                .side = PopupSide::right,
                                .gap = 8,
                                .delay = .25f}),
                       Tooltip("save", "Always", {.node = {.id = "forced"}, .open = true, .side = PopupSide::top}),
                       Row({Button("Tool", "app.press").id(ids[0]),
                            Tooltip(ids[0], "A component's", {.node = {.id = ids[1]}})})
                           .id(row)})
            .id("root");
    }));
    same(cpp, view, "Hidden Tooltips must present alike");
    const auto shown = [&](std::string_view id) {
        return std::ranges::any_of(view.inspection().elements, [&](const auto& element) {
            return element.id == id && element.geometry.has_value();
        });
    };
    for (auto* app : {&cpp, &view}) {
        take(app->dispatch({1us, FocusNext{}}, CommandSource::keyboard));
        take(app->advance(.25));
    }
    same(cpp, view, "Both forms must show the Tooltip after its delay");
    check(shown("about") && !shown(ids[1]), "The focused control's Tooltip must show");
    for (auto* app : {&cpp, &view}) take(app->dispatch({2us, FocusNext{}}, CommandSource::keyboard));
    same(cpp, view, "Both forms must show the next Tooltip");
    check(shown(ids[1]) && !shown("about"), "An anchor in a component must be the component's own control");

    const auto expect = [&](const std::string& body, std::string_view code, std::string_view covered) {
        const auto source = "view V { Column { id: root " + body + " } }";
        check(reports(load(source), code, source, covered), "A view must report: " + body);
    };
    expect("Tooltip { text: \"T\" }", "view_property", "Tooltip { text: \"T\" }");
    expect("Tooltip { anchor: root }", "view_property", "Tooltip { anchor: root }");
    expect("Tooltip { anchor: root text: \"T\" Text { text: \"U\" } }", "view_property",
           "Tooltip { anchor: root text: \"T\" Text { text: \"U\" } }");
    expect("Tooltip { anchor: root text: \"T\" side: over }", "view_value", "over");
}

// `accessible_name` names a control apart from its label as the C++ prop does, and a control nothing names is reported at
// the empty text.
void accessible_names() {
    PlaceholderTextShaper text;
    const auto loaded = take(Runtime::load_view(R"view(
style Bare { part caption { display: none } }
view Slots {
    input place: string
    binding on: bool
    binding frame: int
    binding time: float
    command app.press
    Column {
        id: root
        Button { id: slot  label: "Empty"  accessible_name: "Empty " + place  on activate: app.press }
        Button { id: blank  label: ""  accessible_name: place  on activate: app.press }
        Checkbox { id: mute  label: "Mute"  checked: bind(on)  accessible_name: "Mute the lamp" }
        Switch { id: dim  label: ""  on: bind(on)  accessible_name: "Dim the lamp" }
        Slider { id: frame  label: "Frame"  value: bind(frame)  accessible_name: "Frame of " + place  style: Bare }
        Slider { id: time  label: ""  value: bind(time)  accessible_name: "Time" }
    }
}
)view",
                                                "test.kumihimo"));
    const StyleSheet sheet{{{StyleSelector::of_class("Bare::caption"), {.display = Display::none}, {}}}};
    Runtime cpp({.viewport = {320, 240}, .text = &text, .sheet = &sheet});
    Runtime view({.viewport = {320, 240}, .text = &text});
    std::vector<Signal<std::string>> places;
    std::vector<Signal<bool>> toggles;
    std::vector<Signal<int>> frames;
    std::vector<Signal<float>> times;
    for (auto* app : {&cpp, &view}) {
        take(app->command(Command("app.press", "Press").run([](Change&) {})));
        places.push_back(app->state("place", std::string("slot 1")));
        toggles.push_back(app->state("on", false));
        frames.push_back(app->state("frame", 5));
        times.push_back(app->state("time", 2.f));
    }
    take(view.mount(loaded));
    take(cpp.mount([&] {
        const auto place = places[0].read();
        return Column({Button("Empty", "app.press", {.node = {.id = "slot"}, .accessible_name = "Empty " + place}),
                       Button("", "app.press", {.node = {.id = "blank"}, .accessible_name = place}),
                       Checkbox("Mute", bind(toggles[0]), {.node = {.id = "mute"}, .accessible_name = "Mute the lamp"}),
                       Switch("", bind(toggles[0]), {.node = {.id = "dim"}, .accessible_name = "Dim the lamp"}),
                       Slider("Frame", bind(frames[0]), {},
                              {.node = {.id = "frame", .classes = {"Bare"}}, .accessible_name = "Frame of " + place}),
                       Slider("", bind(times[0]), {}, {.node = {.id = "time"}, .accessible_name = "Time"})})
            .id("root");
    }));
    same(cpp, view, "A view's names must be the C++ ones");
    take(cpp.update([&](Change& c) { c.set(places[0], std::string("slot 2")); }));
    take(view.update([&](Change& c) { c.set(places[1], std::string("slot 2")); }));
    same(cpp, view, "Both must follow the value they read");
    check(take(view.semantic("slot")).name == "Empty slot 2" && take(view.semantic("blank")).name == "slot 2",
          "A view's control must take the name it states");
    const auto frame = take(view.semantic("frame"));
    check(frame.name == "Frame of slot 2" && frame.value == "5", "A view's Slider must report its name and value");

    const auto expect = [&](const std::string& body, std::string_view covered) {
        const auto source = "view V { command app.press binding n: int Column { id: root " + body + " } }";
        const Result<bool> checked{std::nullopt, check_view(take(LoadedView::parse(source, "test.kumihimo")))};
        check(reports(checked, "accessible_name", source, covered), "The view check must report: " + body);
    };
    expect("Slider { id: a label: \"\" value: bind(n) }", "\"\"");
    expect("Button { id: a label: \"\" on activate: app.press }", "\"\"");
    expect("Button { id: a label: \"A\" accessible_name: \"\" on activate: app.press }", "\"\"");
}

// `icon` puts SVG markup before a Button's label as the C++ prop does, from a string, a component's prop or a value that
// changes, and markup the subset does not cover is reported at its byte.
void button_icons() {
    PlaceholderTextShaper text;
    const std::string stop = "<svg viewBox='0 0 8 8'><rect width='8' height='8'/></svg>";
    const std::string play = "<svg viewBox=\"0 0 8 8\"><path d=\"M1 0 8 4 1 8Z\"/></svg>";
    const auto loaded = take(Runtime::load_view(R"view(
component Tool {
    prop name: string
    prop svg: string
    prop press: command
    Button { id: tool  label: ""  icon: svg  accessible_name: name  on activate: press }
}
view Transport {
    input toggle_icon: string
    command app.press
    Row {
        id: root
        Button { id: toggle  label: "Run"  icon: toggle_icon  on activate: app.press }
        Button {
            id: play
            label: "Play"
            icon: "<svg viewBox=\"0 0 8 8\"><path d=\"M1 0 8 4 1 8Z\"/></svg>"
            on activate: app.press
            disabled: true
        }
        Tool { id: stop  name: "Stop"  svg: "<svg viewBox='0 0 8 8'><rect width='8' height='8'/></svg>"  on press: app.press }
    }
}
)view",
                                                "test.kumihimo"));
    Runtime cpp({.viewport = {320, 240}, .text = &text}), view({.viewport = {320, 240}, .text = &text});
    std::vector<Signal<std::string>> icons;
    for (auto* app : {&cpp, &view}) {
        take(app->command(Command("app.press", "Press").run([](Change&) {})));
        icons.push_back(app->state("toggle_icon", play));
    }
    take(view.mount(loaded));
    const std::string tool = [&] {
        for (const auto& element : view.inspection().elements)
            if (element.id && element.id->ends_with("tool")) return *element.id;
        return std::string();
    }();
    take(cpp.mount([&] {
        return Row({Button("Run", "app.press", {.node = {.id = "toggle"}, .icon = icons[0].read()}),
                    Button("Play", "app.press", {.node = {.id = "play"}, .disabled = true, .icon = play}),
                    Button("", "app.press", {.node = {.id = tool}, .icon = stop, .accessible_name = "Stop"})})
            .id("root");
    }));
    same(cpp, view, "A view's icons must be the C++ ones");
    for (const auto& next : {stop, std::string()}) {
        take(cpp.update([&](Change& c) { c.set(icons[0], next); }));
        take(view.update([&](Change& c) { c.set(icons[1], next); }));
        same(cpp, view, "Both must follow the icon they read, and an empty one must show none");
    }
    const auto rejected = view.update([&](Change& c) { c.set(icons[1], std::string("<svg")); });
    check(!rejected && rejected.diagnostics.front().code == "invalid_svg" && rejected.diagnostics.front().source,
          "A host's malformed icon must be reported at the property that reads it");
    same(cpp, view, "A rejected icon must keep the presentation");

    const auto expect = [&](const std::string& icon, std::string_view code, std::string_view covered) {
        const auto source =
            "view V { input svg: string command app.press Column { id: root Button { id: a label: \"A\" icon: " + icon +
            " on activate: app.press } } }";
        const Result<bool> checked{std::nullopt, check_view(take(LoadedView::parse(source, "test.kumihimo")))};
        if (code.empty())
            check(checked.diagnostics.empty(), "The view check must accept: " + icon);
        else
            check(reports(checked, code, source, covered.substr(0, 1)) &&
                      checked.diagnostics.front().byte_offset == source.find(covered),
                  "The view check must report: " + icon);
    };
    expect("\"\"", "", "");
    expect("svg", "", "");
    expect("\"<svg viewBox='0 0 8 8'>\" + svg", "", "");
    expect(R"("<svg viewBox=\"0 0 8 8\"><text/></svg>")", "unsupported_svg", "<text/>");
}

// An Icon is SVG markup in a Box of its own: 16 units unless a style says otherwise, in the color of the text around
// it, and an image in semantics only under a name.
void icon_elements() {
    PlaceholderTextShaper text;
    const std::string mark = "<svg viewBox='0 0 8 8'><rect width='8' height='8' fill='currentColor'/></svg>";
    const auto sources = [&](std::string_view file) { return file == "mark.svg" ? std::optional(mark) : std::nullopt; };
    const auto loaded = take(Runtime::load_view(R"view(
import icon "mark.svg" as Mark
style Large { width: 32  height: 24  color: #ff0000 }
view V {
    input state: string
    input meaning: string
    Row {
        id: root
        color: #00ff00
        Icon { source: Mark }
        Icon { id: large  style: Large  source: Mark }
        Icon { id: wide  source: Mark  width: 40 }
        Icon { id: state  source: state  accessible_name: meaning }
    }
}
)view",
                                                "test.kumihimo", sources));
    check(check_view(loaded).empty(), "The view check must accept Icons");
    StyleSheet sheet;
    sheet.rules.push_back({.selector = StyleSelector::of_class("Large"),
                           .declarations = {.width = Dimension::points(32),
                                            .height = Dimension::points(24),
                                            .color = Color{1, 0, 0, 1}}});
    Runtime cpp({.viewport = {320, 240}, .text = &text, .sheet = &sheet}),
        view({.viewport = {320, 240}, .text = &text});
    std::vector<Signal<std::string>> states, meanings;
    for (auto* app : {&cpp, &view}) {
        states.push_back(app->state("state", mark));
        meanings.push_back(app->state("meaning", std::string("Saved")));
    }
    take(view.mount(loaded));
    take(cpp.mount([&] {
        return Row({Icon(mark), Icon(mark, {.node = {.id = "large"}}).classes({"Large"}),
                    Icon(mark, {.node = {.id = "wide", .style = {.width = Dimension::points(40)}}}),
                    Icon(states[0].read(), {.node = {.id = "state"}, .accessible_name = meanings[0]})},
                   {.id = "root", .style = {.color = Color{0, 1, 0, 1}}});
    }));
    same(cpp, view, "A view's Icons must be the C++ ones");
    const auto size = [&](std::string_view id) {
        for (const auto& element : view.inspection().elements)
            if (element.id == id) return element.geometry->border_box.size;
        return Size{};
    };
    check(size("large") == Size{32, 24} && size("wide") == Size{40, 16} && size("state") == Size{16, 16},
          "A style must replace each side of an Icon's size on its own");
    std::vector<Color> fills;
    for (const auto& command : view.frame().commands)
        if (const auto* path = std::get_if<DrawPath>(&command)) fills.push_back(path->fill->color);
    check(fills == std::vector<Color>{{0, 1, 0, 1}, {1, 0, 0, 1}, {0, 1, 0, 1}, {0, 1, 0, 1}},
          "currentColor must be the text color an Icon inherits or a style gives it");
    const auto entries = semantics(view).nodes;
    check(entries.size() == 2 && entries[1].id == "state" && entries[1].role == SemanticRole::image &&
              entries[1].name == "Saved" && !entries[1].focusable && entries[1].actions.empty(),
          "Only a named Icon must have an entry, as an image that takes no action");
    const auto both = [&](const std::vector<Signal<std::string>>& read, const std::string& next, const char* message) {
        for (std::size_t i = 0; i < 2; ++i) take((i ? view : cpp).update([&](Change& c) { c.set(read[i], next); }));
        same(cpp, view, message);
    };
    both(meanings, "Not saved", "Both must follow the name they read");
    check(take(view.semantic("state")).name == "Not saved", "A changed name must reach semantics");
    both(states, "", "Both must follow the markup they read");
    check(semantics(view).nodes.size() == 1 && size("state") == Size{16, 16},
          "Empty markup must keep the Icon's place, and say nothing where it shows nothing");

    Runtime unnamed({.text = &text});
    const auto refused = unnamed.mount([&] { return Column({Icon(mark, {.accessible_name = "Mark"})}); });
    check(!refused && refused.diagnostics.front().code == "accessible_name", "A named Icon must need an ID");
    const auto expect = [&](const std::string& body, std::string_view code, std::string_view covered) {
        const auto source = "view V { command app.press Column { id: root " + body + " } }";
        const Result<bool> checked{std::nullopt, check_view(take(LoadedView::parse(source, "test.kumihimo")))};
        check(reports(checked, code, source, covered.substr(0, 1)) &&
                  checked.diagnostics.front().byte_offset == source.find(covered),
              "The view check must report: " + body);
    };
    expect(R"(Icon { source: "<svg viewBox='0 0 8 8'><text/></svg>" })", "unsupported_svg", "<text/>");
    const auto empty_name = std::string("Icon { id: a source: \"\" accessible_name: \"\" }");
    const auto source = "view V { command app.press Column { id: root " + empty_name + " } }";
    check(reports(Result<bool>{std::nullopt, check_view(take(LoadedView::parse(source, "test.kumihimo")))},
                  "accessible_name", source, "\"\""),
          "An empty name must be reported");
}

// `import icon` gives a file's name to an .svg file's markup, read through the view's sources and parsed with the view.
void imported_icons() {
    PlaceholderTextShaper text;
    const std::string play =
        "<?xml version=\"1.0\"?>\n<svg viewBox=\"0 0 8 8\">\n  <path d=\"M1 0 8 4 1 8Z\"/>\n</svg>\n";
    std::map<std::string, std::string, std::less<>> files{
        {"icons/play.svg", play},
        {"icons/stop.svg", "<svg viewBox='0 0 8 8'><rect width='8' height='8'/></svg>"},
        {"parts/tool.kumihimo",
         "import icon \"../icons/play.svg\" as Mark\ncomponent Tool {\n    prop svg: string\n"
         "    Row { Button { id: \"tool-a\"  label: \"A\"  icon: svg  on activate: app.press }\n"
         "    Button { id: \"tool-b\"  label: \"B\"  icon: Mark  on activate: app.press } }\n}\n"}};
    std::vector<std::string> asked;
    const ViewSources sources = [&](std::string_view file) -> std::optional<std::string> {
        asked.emplace_back(file);
        const auto found = files.find(file);
        return found == files.end() ? std::nullopt : std::optional(found->second);
    };
    const std::string source = R"view(import "../parts/tool.kumihimo"
import icon "../icons/play.svg" as Play
import icon "../icons/stop.svg" as Mark

view Transport {
    command app.press
    Column {
        id: root
        Button { id: play  label: "Play"  icon: Play  on activate: app.press }
        Tool { svg: Mark }
    }
}
)view";
    const auto loaded = take(LoadedView::parse(source, "ui/transport.kumihimo", sources));
    check(loaded.icon_files() == std::vector<std::string>{"icons/play.svg", "icons/stop.svg"} &&
              std::ranges::count(asked, "icons/play.svg") == 1,
          "A view must list each icon it imports once and read it once");
    check(check_view(loaded).empty(), "The view check must accept imported icons");
    check(take(format_view(source, "ui/transport.kumihimo")) == source, "An icon import must format canonically");

    Runtime cpp({.viewport = {320, 240}, .text = &text}), view({.viewport = {320, 240}, .text = &text});
    for (auto* app : {&cpp, &view}) take(app->command(Command("app.press", "Press").run([](Change&) {})));
    // An alias names the file's own icon, ahead of what the host has under it.
    (void)view.state("Play", std::string("host"));
    take(view.mount(loaded));
    std::vector<std::string> ids;
    for (const auto& element : view.inspection().elements)
        if (element.id && (element.id->ends_with("tool-a") || element.id->ends_with("tool-b")))
            ids.push_back(*element.id);
    check(ids.size() == 2, "The component's Buttons must be composed");
    take(cpp.mount([&] {
        return Column({Button("Play", "app.press", {.node = {.id = "play"}, .icon = play}),
                       Row({Button("A", "app.press", {.node = {.id = ids[0]}, .icon = files["icons/stop.svg"]}),
                            Button("B", "app.press", {.node = {.id = ids[1]}, .icon = play})})})
            .id("root");
    }));
    same(cpp, view, "Imported icons must be the C++ ones, each alias in its own file and through a prop");

    const auto expect = [&](const std::string& import, std::string_view covered, const ViewSources& from) {
        const auto body = import + "\nview V { Column { } }";
        check(reports(LoadedView::parse(body, "test.kumihimo", from), "view_import", body, covered),
              "An icon import must be reported: " + import);
    };
    const std::string known = "import icon \"icons/play.svg\" as P";
    expect(known, known, {});
    for (const std::string import : {"import icon \"icons/none.svg\" as P", "import icon \"icons/play.png\" as P",
                                     "import icon \"../play.svg\" as P"})
        expect(import, import, sources);
    expect(known + "\nimport font \"d.ttf\" as P", "P", sources);

    // A problem in the markup stands in the .svg file.
    files["icons/play.svg"] = "<svg viewBox='0 0 8 8'>\n  <text/></svg>";
    const auto rejected = LoadedView::parse(source, "ui/transport.kumihimo", sources);
    check(!rejected && rejected.diagnostics.front().code == "unsupported_svg" &&
              rejected.diagnostics.front().source->location.file == "icons/play.svg" &&
              rejected.diagnostics.front().byte_offset == files["icons/play.svg"].find("<text"),
          "An icon the parser cannot use must be reported in its own file");
}

// A VirtualGrid composes its `for` only for the items the runtime realizes, as the C++ one does.
void virtual_grids() {
    PlaceholderTextShaper text;
    const std::string source =
        "view Log {\n    input entries: list<record>\n    Column {\n        id: root\n        VirtualGrid {\n"
        "            id: log\n            label: \"Log\"\n            item_label: title\n            height: 120\n"
        "            min_item_width: 100\n            estimate: 20\n            column_gap: 4\n            row_gap: 2\n"
        "            for entry in entries {\n                Text { key: entry.id  text: entry.title  height: entry.size }\n"
        "            }\n        }\n    }\n}\n";
    const auto entries = [](int first, int last) {
        std::vector<ViewRecord> made;
        for (int i = first; i < last; ++i)
            made.push_back({{"id", "e" + std::to_string(i)},
                            {"title", "Entry " + std::to_string(i)},
                            {"size", 20.0 + i % 3 * 10}});
        return made;
    };
    Runtime cpp({.viewport = {320, 240}, .text = &text}), view({.viewport = {320, 240}, .text = &text});
    const auto list = view.state("entries", entries(0, 400)), records = cpp.state("entries", entries(0, 400));
    take(view.mount(take(Runtime::load_view(source, "test.kumihimo"))));
    take(cpp.mount([&] {
        const auto now = records.read();
        const auto field = [&](std::size_t i, const char* name) { return std::get<std::string>(now[i].at(name)); };
        std::vector<VirtualItem> items;
        for (std::size_t i = 0; i < now.size(); ++i) items.push_back({field(i, "id"), field(i, "title")});
        return Column({VirtualGrid("Log", std::move(items),
                                   [&](std::size_t i) {
                                       const auto size = static_cast<float>(std::get<double>(now[i].at("size")));
                                       return Text(field(i, "title")).height(Dimension::points(size));
                                   },
                                   {.node = {.id = "log", .style = {.height = Dimension::points(120)}},
                                    .layout = cpp.virtual_layout("log"),
                                    .min_item_width = 100,
                                    .estimate = 20,
                                    .column_gap = 4,
                                    .row_gap = 2})})
            .id("root");
    }));
    same(cpp, view, "A view's VirtualGrid must open as the C++ one does");
    check(view.semantic("log-item-e0") && !view.semantic("log-item-e200"), "Only items in view must be composed");
    for (const float y : {500.f, 1500.f}) {
        for (auto* app : {&cpp, &view}) take(app->update([&](Change& c) { c.scroll("log", {0, y}); }));
        same(cpp, view, "A view's VirtualGrid must scroll as the C++ one does");
    }
    take(view.update([&](Change& c) { c.set(list, entries(-50, 420)); }));
    take(cpp.update([&](Change& c) { c.set(records, entries(-50, 420)); }));
    same(cpp, view, "A view's VirtualGrid must keep its place as the C++ one does");

    const auto refused = [&](std::string_view children, std::string_view code, std::string_view at) {
        const auto wrong = "view V { input entries: list<record> Column { id: root VirtualGrid { id: g label: \"G\" " +
                           std::string(children) + " } } }";
        Runtime app({.viewport = {320, 240}, .text = &text});
        (void)app.state("entries", entries(0, 6));
        check(reports(app.mount(take(Runtime::load_view(wrong, "test.kumihimo"))), code, wrong, at),
              "Expected " + std::string(code) + " for " + std::string(children));
    };
    refused("for e in entries { Text { text: e.title } }", "view_property", "Text { text: e.title }");
    refused("for e in entries { Text { key: e.size text: e.title } }", "view_value", "e.size");
    refused("item_label: owner for e in entries { Text { key: e.id text: e.title } }", "view_value", "owner");
}

// A Table with virtual rows in a view realizes the rows the C++ one does.
void virtual_tables() {
    PlaceholderTextShaper text;
    const std::string source =
        "view Log {\n    input entries: list<record>\n    Column {\n        id: root\n        Table {\n"
        "            id: log\n            label: \"Log\"\n            rows: entries\n"
        "            row_key: id\n            virtual_rows: true\n            estimate: 30\n"
        "            overscan: 1\n            follow_end: true\n            height: 120\n"
        "            TableColumn { key: id  label: \"ID\" }\n        }\n    }\n}\n";
    const auto entries = [](int count) {
        std::vector<ViewRecord> made;
        for (int i = 0; i < count; ++i) made.push_back({{"id", "e" + std::to_string(i)}});
        return made;
    };
    Runtime cpp({.viewport = {320, 240}, .text = &text}), view({.viewport = {320, 240}, .text = &text});
    const auto list = view.state("entries", entries(3000)), records = cpp.state("entries", entries(3000));
    take(view.mount(take(Runtime::load_view(source, "test.kumihimo"))));
    take(cpp.mount([&] {
        std::vector<TableRow> rows;
        for (const auto& record : records.read()) {
            const auto id = std::get<std::string>(record.at("id"));
            rows.push_back({id, {id}});
        }
        return Column({Table("Log", {{"id", "ID"}}, std::move(rows),
                             {.node = {.id = "log", .style = {.height = Dimension::points(120)}},
                              .virtual_rows = VirtualRows{cpp.virtual_layout("log"), 30, 1, true}})})
            .id("root");
    }));
    same(cpp, view, "A view's virtual Table must open as the C++ one does");
    check(view.semantic("log-row-e2999") && !view.semantic("log-row-e0"), "It must follow its end");
    for (auto* app : {&cpp, &view}) take(app->update([](Change& c) { c.scroll("log", {0, 5000}); }));
    same(cpp, view, "A view's virtual Table must scroll as the C++ one does");
    take(view.update([&](Change& c) { c.set(list, entries(3100)); }));
    take(cpp.update([&](Change& c) { c.set(records, entries(3100)); }));
    same(cpp, view, "A view's virtual Table must keep its place as the C++ one does");
}

// A view's virtual collections request the commands that load rows while there are more.
void virtual_loading() {
    PlaceholderTextShaper text;
    const auto view = [](const std::string& collection) {
        return "view Feed {\n    input entries: list<record>\n    input more: bool\n    command feed.load(older: bool)\n    Column {\n        id: root\n        " +
               collection + "\n    }\n}\n";
    };
    const std::string events =
        " height: 100 on load_before: feed.load(older: true) more_before: false on load_after: feed.load(older: false) "
        "more_after: more ";
    for (const auto& collection :
         {"Table { id: feed label: \"Feed\" rows: entries row_key: id virtual_rows: true" + events +
              "TableColumn { key: id label: \"ID\" } }",
          "VirtualGrid { id: feed label: \"Feed\"" + events + "for e in entries { Text { key: e.id text: e.id } } }"}) {
        Runtime app({.viewport = {320, 240}, .text = &text});
        std::string requests;
        (void)take(app.command(
            Command("feed.load", "Load")
                .parameter({.name = "older", .type = CommandParameterType::boolean})
                .run([&](Change& c) { requests += std::get<bool>(c.arguments().at("older")) ? 'B' : 'A'; })));
        std::vector<ViewRecord> entries;
        for (int i = 0; i < 100; ++i) entries.push_back({{"id", "e" + std::to_string(i)}});
        (void)app.state("entries", entries);
        const auto more = app.state("more", false);
        take(app.mount(take(Runtime::load_view(view(collection), "test.kumihimo"))));
        take(app.update([](Change& c) { c.scroll("feed", {0, 1e6f}); }));
        check(requests.empty(), "A view must not load rows when there are no more");
        take(app.update([&](Change& c) { c.set(more, true); }));
        check(requests == "A", "A view must load rows once there are more");
    }
}

// A Table with virtual columns in a view realizes the columns the C++ one does.
void virtual_columns() {
    PlaceholderTextShaper text;
    std::string source =
        "view Log {\n    input entries: list<record>\n    Column {\n        id: root\n        Table {\n"
        "            id: log\n            label: \"Log\"\n            rows: entries\n"
        "            row_key: c0\n            virtual_rows: true\n            virtual_columns: true\n"
        "            height: 120\n";
    std::vector<TableColumn> columns;
    std::vector<ViewRecord> records(50);
    std::vector<TableRow> rows(records.size());
    for (int c = 0; c < 40; ++c) {
        const auto key = "c" + std::to_string(c);
        source += "            TableColumn { key: " + key + "  label: \"" + key + "\"  width: 70 }\n";
        columns.push_back({key, key, GridTrack::points(70)});
        for (std::size_t r = 0; r < records.size(); ++r) {
            const auto value = std::to_string(r) + "." + std::to_string(c);
            records[r][key] = value;
            if (!c) rows[r].key = value;
            rows[r].cells.push_back(value);
        }
    }
    source += "        }\n    }\n}\n";
    Runtime cpp({.viewport = {320, 240}, .text = &text}), view({.viewport = {320, 240}, .text = &text});
    (void)view.state("entries", records);
    take(view.mount(take(Runtime::load_view(source, "test.kumihimo"))));
    take(cpp.mount([&] {
        return Column({Table("Log", columns, rows,
                             {.node = {.id = "log", .style = {.height = Dimension::points(120)}},
                              .virtual_rows = VirtualRows{cpp.virtual_layout("log")},
                              .virtual_columns = true})})
            .id("root");
    }));
    same(cpp, view, "A view's Table with virtual columns must open as the C++ one does");
    check(view.semantic("log-column-c1") && !view.semantic("log-column-c20"), "Only columns in view must be composed");
    for (auto* app : {&cpp, &view}) take(app->update([](Change& c) { c.reveal_column("log", "c20"); }));
    same(cpp, view, "A view's Table with virtual columns must reveal a column as the C++ one does");
    check(view.semantic("log-column-c20") && !view.semantic("log-column-c1"), "The revealed column must be composed");
}

// A Table and a VirtualGrid of a mounted view share the rows they made while what those were made from holds, and make
// them again once any of it changes: the list, a name a key reads, or a prop of the component around them.
void kept_rows() {
    PlaceholderTextShaper text;
    const std::string source = R"view(
record Entry { id: string  title: string  note: optional<string> }
component Pack {
    prop name: string
    prop field: string
    VirtualGrid {
        id: name
        label: name
        item_label: field
        height: 60
        estimate: 20
        for entry in entries {
            Text { key: name + entry.id  text: entry.title }
        }
    }
}
view Log {
    input entries: list<Entry>
    input names: list<string>
    input prefix: string
    Column {
        id: root
        Table {
            id: table
            label: "Table"
            rows: entries
            row_key: id
            virtual_rows: true
            height: 60
            TableColumn { key: title  label: "Title" }
        }
        VirtualGrid {
            id: grid
            label: "Grid"
            height: 60
            estimate: 20
            for entry in entries {
                Text { key: prefix + entry.id  text: entry.title }
            }
        }
        VirtualGrid {
            id: plain
            label: "Plain"
            height: 60
            estimate: 20
            for name in names {
                Text { text: name }
            }
        }
        Pack { name: "a"  field: "title" }
        Pack { name: "b"  field: "id" }
    }
}
)view";
    const auto entries = [](int first, int count) {
        std::vector<ViewRecord> made;
        for (int i = first; i < first + count; ++i)
            made.push_back({{"id", "e" + std::to_string(i)}, {"title", "Entry " + std::to_string(i)}});
        return made;
    };
    const auto names = [](int count) {
        std::vector<std::string> made;
        for (int i = 0; i < count; ++i) made.push_back("n" + std::to_string(i));
        return made;
    };
    const std::vector<std::string> boxes{"table", "grid", "plain", "a", "b"};
    // One runtime mounts the view and keeps its rows. The other composes the same view from nothing each time.
    struct App {
        Runtime runtime;
        Signal<std::vector<ViewRecord>> entries;
        Signal<std::vector<std::string>> names;
        Signal<std::string> prefix;
        App(TextShaper& text, std::vector<ViewRecord> records, std::vector<std::string> strings)
            : runtime({.viewport = {320, 400}, .text = &text}), entries(runtime.state("entries", std::move(records))),
              names(runtime.state("names", std::move(strings))), prefix(runtime.state("prefix", std::string("x-"))) {}
    };
    App keeps(text, entries(0, 200), names(150)), anew(text, entries(0, 200), names(150));
    const auto view = take(Runtime::load_view(source, "test.kumihimo"));
    ViewScope scope;
    scope.list("entries", anew.entries).list("names", anew.names).state("prefix", anew.prefix);
    scope.virtual_layouts([&](std::string_view id) { return anew.runtime.virtual_layout(id); });
    take(keeps.runtime.mount(view));
    take(anew.runtime.mount([&] { return take(view.compose(scope)); }));
    const auto both = [&](const auto& change, const std::string& when) {
        for (auto* each : {&keeps, &anew}) take(each->runtime.update([&](Change& c) { change(*each, c); }));
        for (const float y : {-1.f, 700.f, 720.f, 0.f}) {
            if (y >= 0)
                for (auto* each : {&keeps, &anew})
                    take(each->runtime.update([&](Change& c) {
                        for (const auto& box : boxes) c.scroll(box, {0, y});
                    }));
            same(anew.runtime, keeps.runtime, ("Kept rows must present what new ones do " + when).c_str());
        }
    };
    const auto shows = [&](std::string_view id) { return static_cast<bool>(keeps.runtime.semantic(id)); };
    both([](App&, Change&) {}, "at first");
    both([&](App& to, Change& c) { c.set(to.entries, entries(3, 180)); }, "after their records change");
    check(shows("grid-item-x-e3") && !shows("grid-item-x-e0"), "The changed records must show");
    both([&](App& to, Change& c) { c.set(to.prefix, std::string("y-")); }, "after a name their key reads changes");
    check(shows("grid-item-y-e3") && !shows("grid-item-x-e3"), "The changed key must be in the IDs");
    check(shows("a-item-ae3") && shows("b-item-be3") && !shows("b-item-ae3"),
          "Instances whose keys read a prop must each have their own");
    both([&](App& to, Change& c) { c.set(to.names, names(90)); }, "after their strings change");
    // What is wrong out of view is refused, and leaves the rows as they were.
    auto wrong = entries(3, 180);
    wrong[150].erase("title");
    const auto refused = keeps.runtime.update([&](Change& c) { c.set(keeps.entries, wrong); });
    check(!refused &&
              std::ranges::any_of(refused.diagnostics, [](const Diagnostic& d) { return d.code == "view_value"; }),
          "A record out of view without a required field must be refused");
    auto twice = names(90);
    twice.back() = twice.front();
    check(!keeps.runtime.update([&](Change& c) { c.set(keeps.names, twice); }),
          "A string that repeats out of view must be refused");
    both([](App&, Change&) {}, "after refused lists");
    both([&](App& to, Change& c) { c.set(to.entries, entries(5, 170)); }, "after a list that follows a refused one");
}

// A DragPreview follows the drag a state holds, whichever kind of drag the runtime stages there, as the C++ one does at
// its position, and composes nothing without one.
void drag_previews() {
    PlaceholderTextShaper text;
    const auto source = [](std::string_view drag) {
        return "view Dragging {\n    input " + std::string(drag) + ": data\n    input name: string\n    Column {\n" +
               "        id: root\n        Text { text: \"Below\" }\n        DragPreview { id: preview  drag: " +
               std::string(drag) + "  offset: 6  Text { text: name } }\n    }\n}\n";
    };
    const auto follows = [&]<class Drag>(std::string_view name, std::optional<Drag> first, Point at) {
        Runtime cpp({.viewport = {320, 240}, .text = &text}), view({.viewport = {320, 240}, .text = &text});
        const auto drag = view.state(std::string(name), std::optional<Drag>{});
        const auto pointer = cpp.state("at", std::optional<Point>{});
        (void)view.state("name", std::string("Bread"));
        take(view.mount(take(Runtime::load_view(source(name), "test.kumihimo"))));
        take(cpp.mount([&] {
            std::vector<Element> children{Text("Below")};
            if (const auto dragged = pointer.read())
                children.push_back(DragPreview(*dragged, {Text("Bread")}, {.node = {.id = "preview"}, .offset = 6}));
            return Column(std::move(children)).id("root");
        }));
        same(cpp, view, "A view must show no preview without a drag");
        for (const auto dragging : {true, false}) {
            take(view.update([&](Change& c) { c.set(drag, dragging ? first : std::optional<Drag>{}); }));
            take(cpp.update([&](Change& c) { c.set(pointer, dragging ? std::optional(at) : std::optional<Point>{}); }));
            same(cpp, view, "A view's preview must follow its drag as the C++ one does");
        }
    };
    const Point at{40, 50};
    follows("typed", std::optional(TypedDrag{.source = {"a", "text/plain", {.move = true}}, .position = at}), at);
    follows("row", std::optional(CollectionDrag{.source = "a", .position = at}), at);
    follows("tab", std::optional(DockDrag{.panel = "a", .position = at}), at);
    follows("point", std::optional(at), at);

    const auto wrong = source("name_only");
    Runtime app({.viewport = {320, 240}, .text = &text});
    (void)app.state("name_only", std::vector<int>{1});
    (void)app.state("name", std::string("Bread"));
    check(reports(app.mount(take(Runtime::load_view(wrong, "test.kumihimo"))), "view_name", wrong, "name_only"),
          "A state of another type must be reported at its name");
    const std::string missing = "view V { Column { id: root DragPreview { id: p } } }";
    check(reports(load(missing), "view_property", missing, "DragPreview { id: p }"),
          "A DragPreview must need its drag");
}

// ProgressBar and Notice present what their C++ forms present as the values they read change, with their roles, parts
// and the arguments their buttons request commands with, and report values they cannot show where they are read.
void progress_and_notices() {
    PlaceholderTextShaper text;
    const std::string source = R"view(
style Gauge { part track { height: 10 } part fill { background: #D9534F } }
style News { part mark { width: 8 } part action { color: #FF8040 } }
view Hud {
    input health: float
    input busy: bool
    input news: list<record>
    command news.undo(id: string)
    command news.dismiss(id: string)
    Column {
        id: root
        ProgressBar { id: health  style: Gauge  label: "Health"  value: health  unknown: busy }
        ProgressBar { id: quiet  label: "Quiet"  value: health  show_value: false }
        for entry in news {
            Notice {
                key: entry.id
                id: "news-" + entry.id
                style: News
                message: entry.message
                severity: entry.severity
                action_label: "Undo"
                on action: news.undo(id: entry.id)
                on dismiss: news.dismiss(id: entry.id)
            }
        }
        Notice { id: plain  message: "Saved"  severity: success }
    }
}
)view";
    struct App {
        Runtime runtime;
        Signal<float> health;
        Signal<bool> busy;
        Signal<std::vector<ViewRecord>> news;
        std::string ran;
        CommandHandle undo, dismiss;
        static ViewRecord entry(std::string id, std::string severity) {
            return {{"id", id}, {"message", "About " + id}, {"severity", std::move(severity)}};
        }
        App(TextShaper& text, const StyleSheet* sheet)
            : runtime({.viewport = {320, 480}, .text = &text, .sheet = sheet}), health(runtime.state("health", .9f)),
              busy(runtime.state("busy", false)),
              news(runtime.state("news", std::vector<ViewRecord>{entry("a", "info")})), undo(add("news.undo")),
              dismiss(add("news.dismiss")) {}
        CommandHandle add(std::string id) {
            return take(runtime.command(
                Command(id, id)
                    .parameter({.name = "id", .type = CommandParameterType::string})
                    .run([this, id](Change& c) { ran = id + " " + std::get<std::string>(c.arguments().at("id")); })));
        }
    };
    const auto styles = take(take(Runtime::load_view(source, "test.kumihimo")).sheet());
    const auto loaded = take(Runtime::load_view(source, "test.kumihimo"));
    App cpp(text, &styles), view(text, nullptr);
    const auto gauge = take(loaded.style_class("Gauge")), news = take(loaded.style_class("News"));
    take(cpp.runtime.mount([&] {
        // A float state's decimal, as a view reads it.
        const double health = std::lround(cpp.health.read() * 1000) / 1000.;
        std::vector<Element> children;
        children.push_back(ProgressBar("Health", cpp.busy.read() ? std::nullopt : std::optional(health),
                                       {.node = {.id = "health", .classes = {gauge}}}));
        children.push_back(ProgressBar("Quiet", health, {.node = {.id = "quiet"}, .show_value = false}));
        for (const auto& entry : cpp.news.read()) {
            const auto field = [&](const char* name) { return std::get<std::string>(entry.find(name)->second); };
            const std::map<std::string, ToastSeverity> severities{{"info", ToastSeverity::info},
                                                                  {"success", ToastSeverity::success},
                                                                  {"warning", ToastSeverity::warning},
                                                                  {"error", ToastSeverity::error}};
            const CommandArguments id{{"id", field("id")}};
            children.push_back(Notice(field("message"), {.node = {.id = "news-" + field("id"), .classes = {news}},
                                                         .severity = severities.at(field("severity")),
                                                         .action_label = "Undo",
                                                         .action = "news.undo",
                                                         .dismiss_action = "news.dismiss",
                                                         .action_arguments = id,
                                                         .dismiss_arguments = id}));
        }
        children.push_back(Notice("Saved", {.node = {.id = "plain"}, .severity = ToastSeverity::success}));
        return Column(std::move(children)).id("root");
    }));
    take(view.runtime.mount(loaded));
    same(cpp.runtime, view.runtime, "A view's ProgressBar and Notice must present what the C++ ones present");
    const auto health = take(view.runtime.semantic("health"));
    check(health.role == SemanticRole::progress_bar && health.value == "90%" &&
              take(view.runtime.semantic("news-a")).role == SemanticRole::status,
          "A gauge must state its value, a float state's nine tenths as 90%, and a notice its role");
    for (const auto& [share, busy] : {std::pair{0.f, false}, std::pair{.29f, true}, std::pair{1.f, false}}) {
        for (auto* app : {&cpp, &view})
            take(app->runtime.update([&, share = share, busy = busy](Change& c) {
                c.set(app->health, share);
                c.set(app->busy, busy);
                c.set(app->news, std::vector<ViewRecord>{App::entry("b", "error"), App::entry("a", "warning")});
            }));
        same(cpp.runtime, view.runtime, "Both forms must follow the values they read");
        check(take(view.runtime.semantic("health")).value.has_value() != busy, "An unknown amount must have no value");
    }
    check(take(view.runtime.semantic("news-b")).role == SemanticRole::alert, "An error must be an alert");
    for (auto* app : {&cpp, &view}) {
        take(app->runtime.activate("news-b-action"));
        check(app->ran == "news.undo b", "A notice's action must request its command with its arguments");
        take(app->runtime.activate("news-a-dismiss"));
        check(app->ran == "news.dismiss a", "Dismiss must request its command with its arguments");
    }

    // Values a bar or a notice cannot show reject the change where they are read.
    const auto before = view.runtime.frame();
    const auto above = view.runtime.update([&](Change& c) { c.set(view.health, 1.5f); });
    check(reports(above, "view_value", source, "health") && view.runtime.frame() == before,
          "A share above 1 must reject the change");
    const auto wrong =
        view.runtime.update([&](Change& c) { c.set(view.news, std::vector<ViewRecord>{App::entry("a", "urgent")}); });
    check(reports(wrong, "view_value", source, "entry.severity") && view.runtime.frame() == before,
          "An unknown severity must reject the change");
    const auto expect = [&](const std::string& body, std::string_view code, std::string_view covered) {
        const auto source = "view V { Column { " + body + " } }";
        check(reports(load(source), code, source, covered), "A view must report: " + body);
    };
    expect("ProgressBar { label: \"P\" value: 0.5 }", "view_property", "ProgressBar { label: \"P\" value: 0.5 }");
    expect("ProgressBar { id: p label: \"\" value: 0.5 }", "progress_bar_label", "\"\"");
    expect("ProgressBar { id: p label: \"P\" value: 2 }", "view_value", "2");
    expect("Notice { message: \"N\" }", "view_property", "Notice { message: \"N\" }");
    expect("Notice { id: n message: \"\" }", "toast_message", "\"\"");
    expect("Notice { id: n message: \"N\" severity: urgent }", "view_value", "urgent");
    expect("Notice { id: n message: \"N\" action_label: \"Undo\" }", "view_property", "action_label: \"Undo\"");
}

// Resource types: `input <name>: image` is an ImageHandle the host gives as data and `input <name>: font` a font it
// registered under the name, both checked at the interface; a command parameter declared `image` or `font` takes an
// imported image or font, or a registered font's name, and the command receives the resource's identity.
void resource_types() {
    PlaceholderTextShaper text;
    const ShaderParameters mosaic{ShaderProfile::fill_texture_v1,
                                  {{"tiles", ProceduralValueKind::texture}, {"overlay", ProceduralValueKind::texture}}};
    ShaderCatalog catalog;
    catalog.fills.emplace("test.mosaic", mosaic);
    const ViewShaders shaders = [&](std::string_view file) -> std::optional<ViewShader> {
        if (file == "shaders/mosaic.slang") return ViewShader{"test.mosaic", mosaic};
        return std::nullopt;
    };
    const ViewImages images = [](std::string_view file) -> std::optional<ImageHandle> {
        if (file == "images/tiles.png") return ImageHandle{7};
        return std::nullopt;
    };
    const ViewFonts fonts = [](std::string_view file) -> std::optional<FontId> {
        if (file == "fonts/display.ttf") return FontId{6};
        return std::nullopt;
    };
    const auto source = [](std::string_view call) {
        return std::string(R"view(import shader "../shaders/mosaic.slang" as Mosaic
import image "../images/tiles.png" as Tiles
import font "../fonts/display.ttf" as Display

view Assets {
    input camera: image
    input body: font
    command app.use(picture: image, face: font, spare: optional<font>)
    Column {
        id: root
        Column { id: emblem  width: 40  height: 40  background: Mosaic { tiles: Tiles  overlay: camera  fallback: #203040 } }
        Text { id: caption  text: "A"  font: body }
        Button { id: use  label: "Use"  on activate: )view") +
               std::string(call) + R"view( }
    }
}
)view";
    };
    const auto good = source("app.use(picture: Tiles, face: Display, spare: body)");
    std::vector<CommandArguments> requested;
    // The diagnostic's code and the text its span covers, in the view's own file.
    const auto at = [](const auto& result, std::string_view code, std::string_view written, std::string_view covered) {
        return std::any_of(result.diagnostics.begin(), result.diagnostics.end(), [&](const Diagnostic& error) {
            if (error.code != code || !error.source) return false;
            const auto& span = error.source->location.span;
            return written.substr(span.begin, span.end - span.begin) == covered;
        });
    };
    struct Host {
        Runtime app;
        Host(PlaceholderTextShaper& text, const ShaderCatalog& catalog, std::vector<CommandArguments>& requested,
             CommandParameterType picture = CommandParameterType::object_id, bool font = true)
            : app({.viewport = {240, 120}, .text = &text, .shaders = &catalog}) {
            (void)take(
                app.command(Command("app.use", "Use")
                                .parameter({.name = "picture", .type = picture})
                                .parameter({.name = "face", .type = CommandParameterType::string})
                                .parameter({.name = "spare", .type = CommandParameterType::string, .required = false})
                                .run([&requested](Change& change) { requested.push_back(change.arguments()); })));
            (void)app.objects(CommandObjectIds{"images/tiles.png"});
            if (font) app.font("body", FontId{5});
        }
    };
    const auto loaded = [&](const std::string& written, bool camera = true) {
        auto made = take(Runtime::load_view(written, "ui/assets.kumihimo"));
        if (camera) made.data("camera", Value<ImageHandle>(ImageHandle{9}));
        return made;
    };
    {
        Host host(text, catalog, requested);
        host.app.view_shaders(shaders);
        host.app.view_images(images);
        host.app.view_fonts(fonts);
        take(host.app.mount(loaded(good)));
        const auto& inspection = host.app.inspection();
        const auto caption = take(resolve_target(inspection, AuthorIdTarget{"caption"})).index;
        check(inspection.elements[caption].style.text.font == FontId{5}, "A font input must select the host's font");
        bool overlay = false;
        for (const auto& command : host.app.frame().commands)
            if (const auto* rect = std::get_if<DrawRect>(&command); rect && rect->procedural)
                overlay = rect->procedural->named_parameters->at("overlay") == ProceduralValue{ImageHandle{9}};
        check(overlay, "An image input must give a texture the host's handle");
        (void)take(host.app.activate("use"));
        check(requested.size() == 1 &&
                  requested[0] == CommandArguments{{"picture", CommandObjectId{"images/tiles.png"}},
                                                   {"face", std::string("fonts/display.ttf")},
                                                   {"spare", std::string("body")}},
              "Resource arguments must reach the command as the identities of the files imported, or a font's name");
    }

    // The interface: an image input given no ImageHandle, a font input the host did not register and a resource
    // parameter the host takes as a number are reported at their declarations.
    const auto rejected = [&](const LoadedView& view, Host& host, std::string_view declaration, const char* message) {
        host.app.view_shaders(shaders);
        host.app.view_images(images);
        host.app.view_fonts(fonts);
        const auto mounted = host.app.mount(view);
        check(!mounted && at(mounted, "view_interface", good, declaration), message);
    };
    {
        Host host(text, catalog, requested);
        rejected(loaded(good, false), host, "input camera: image",
                 "An image input the host does not give must be reported");
    }
    {
        Host host(text, catalog, requested);
        auto view = loaded(good, false);
        view.data("camera", Value<std::string>(std::string("feed")));
        rejected(view, host, "input camera: image", "An image input given data of another type must be reported");
    }
    {
        Host host(text, catalog, requested, CommandParameterType::object_id, false);
        rejected(loaded(good), host, "input body: font", "A font input the host did not register must be reported");
    }
    {
        Host host(text, catalog, requested, CommandParameterType::number);
        rejected(loaded(good), host, "picture: image",
                 "A resource parameter the host takes as a number must be reported");
    }

    // Arguments and syntax, from load_view and check_view.
    const auto checked = [](const std::string& written) {
        return Result<bool>{std::nullopt, check_view(take(LoadedView::parse(written, "ui/assets.kumihimo")))};
    };
    const auto camera = source("app.use(picture: camera, face: Display)");
    check(at(checked(camera), "view_value", camera, "camera"),
          "An image argument must be an imported image, not host data");
    const auto missing = source("app.use(picture: Missing, face: Display)");
    check(at(checked(missing), "view_value", missing, "Missing"), "An image argument must name an import");
    check(checked(good).diagnostics.empty(), "check_view must accept resource inputs and arguments");
    for (const auto& [written, covered, message] :
         {std::tuple{std::string("view V {\n    command app.x(a: list<image>)\n    Column { }\n}"),
                     std::string("image"), "A list of resources must be reported"},
          std::tuple{std::string("view V {\n    binding b: font\n    Column { }\n}"), std::string("font"),
                     "A resource binding must be reported"}}) {
        auto parsed = LoadedView::parse(written, "test.kumihimo");
        check(!parsed && reports(parsed, "view_syntax", written, covered), message);
    }
    check(take(format_view("view V {\n  input  feed :image\n command app.x( a:font )\n Column { }\n}\n",
                           "test.kumihimo")) ==
              "view V {\n    input feed: image\n    command app.x(a: font)\n    Column { }\n}\n",
          "The formatter must write resource types canonically");
}

// A horizontal RadioGroup written in a view presents what the same C++ RadioGroup presents, and a press, an arrow
// key and Activate check the same keys in both.
void radio_group_parity() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {480, 160}, .text = &text}), view({.viewport = {480, 160}, .text = &text});
    const std::vector<RadioOption> sizes{{.key = "s512", .label = "512"},
                                         {.key = "s1024", .label = "1024"},
                                         {.key = "s2048", .label = "2048"},
                                         {.key = "s4096", .label = "4096"}};
    const auto chosen = cpp.state("resolution", std::string("s1024"));
    Props row{.id = "resolution"};
    row.style.direction = FlexDirection::row;
    row.style.gap = 8.f;
    take(cpp.mount(Column({RadioGroup("Shadow map", bind(chosen), sizes, {.node = std::move(row)})}).id("root")));
    const auto resolution = view.state("resolution", std::string("s1024"));
    take(view.mount(take(Runtime::load_view(R"view(
view Shadows {
    Column {
        id: root
        RadioGroup {
            id: resolution
            label: "Shadow map"
            selected: bind(resolution)
            orientation: horizontal
            gap: 8
            Option { key: s512 label: "512" }
            Option { key: s1024 label: "1024" }
            Option { key: s2048 label: "2048" }
            Option { key: s4096 label: "4096" }
        }
    }
}
)view",
                                            "shadows.kumihimo"))));
    same(cpp, view, "A view's RadioGroup must present what the C++ RadioGroup presents");
    const auto options = view.inspection().elements;
    const auto rect = [&](std::string_view id) {
        return options[take(resolve_target(view.inspection(), AuthorIdTarget{std::string(id)})).index]
            .geometry->border_box;
    };
    check(rect("resolution-option-s512").origin.y == rect("resolution-option-s4096").origin.y &&
              rect("resolution-option-s512").origin.x < rect("resolution-option-s4096").origin.x,
          "A horizontal RadioGroup must place its options in one row");
    std::int64_t time = 0;
    const auto both = [&](auto step, const char* message) {
        step(cpp);
        step(view);
        same(cpp, view, message);
    };
    both([](Runtime& app) { (void)take(app.activate("resolution-option-s2048")); }, "A press must check alike");
    check(resolution.read() == "s2048" && chosen.read() == "s2048", "A press must check its option's key");
    both(
        [&](Runtime& app) {
            const auto send = [&](decltype(InputEvent::data) data) {
                (void)take(app.dispatch({std::chrono::microseconds(++time), std::move(data)}, CommandSource::keyboard));
            };
            for (int i = 0; i < 8 && app.focused() != "resolution-option-s2048"; ++i) send(FocusNext{});
            send(Navigate{Direction::right, false});
        },
        "An arrow key must check alike");
    check(resolution.read() == "s4096" && view.focused() == "resolution-option-s4096",
          "An arrow key must move focus to the next option and check it");
    check(take(view.semantic("resolution-option-s4096")).name == take(cpp.semantic("resolution-option-s4096")).name,
          "A view's radio option must be named alike");

    // The orientation is one of its words, and options are the RadioGroup's only children.
    Runtime wrong({.viewport = {480, 160}, .text = &text});
    (void)wrong.state("resolution", std::string("s512"));
    check(reports(load(R"(view V { RadioGroup { id: r label: "R" selected: bind(resolution) orientation: diagonal
                              Option { key: s512 label: "512" } } })"),
                  "view_value",
                  R"(view V { RadioGroup { id: r label: "R" selected: bind(resolution) orientation: diagonal
                              Option { key: s512 label: "512" } } })",
                  "diagonal"),
          "An unknown orientation must be located at its value");
    check(
        reports(
            load(R"(view V { RadioGroup { id: r label: "R" selected: bind(resolution) Tab { key: a label: "A" } } })"),
            "view_kind",
            R"(view V { RadioGroup { id: r label: "R" selected: bind(resolution) Tab { key: a label: "A" } } })",
            R"(Tab { key: a label: "A" })"),
        "A RadioGroup must hold only Options");
}

// `disabled` on a view's controls and entries presents what the same C++ props present: a Button disabled by a bool
// state follows it, since the runtime composes the view again, and a control, an Option, a Tab and a Section disabled
// by a written bool or an expression take no activation, alike in both.
void disabled_parity() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {480, 360}, .text = &text}), view({.viewport = {480, 360}, .text = &text});
    struct States {
        Signal<bool> busy, notify, quality_open, advanced;
        Signal<int> volume;
        Signal<std::string> quality, tab;
        CommandHandle save;
    };
    const auto made = [](Runtime& app) {
        return States{app.state("busy", true),
                      app.state("notify", false),
                      app.state("quality_open", true),
                      app.state("advanced_open", false),
                      app.state("volume", 40),
                      app.state("quality", std::string("draft")),
                      app.state("tab", std::string("one")),
                      take(app.command(Command("app.save", "Save")))};
    };
    const auto c = made(cpp), v = made(view);
    const auto& [busy, notify, quality_open, advanced, volume, quality, tab, save] = c;
    take(cpp.mount(
        Column({Button("Save", save, {.node = {.id = "save"}, .disabled = Value<bool>(busy)}),
                Checkbox("Notify", bind(notify), {.node = {.id = "notify"}, .disabled = true}),
                Slider("Volume", bind(volume), SliderRange{}, {.node = {.id = "volume"}, .disabled = true}),
                Dropdown("Quality", bind(quality),
                         {{.key = "draft", .label = "Draft"}, {.key = "final", .label = "Final", .disabled = true}},
                         bind(quality_open), {.node = {.id = "quality"}}),
                Tabs("Pages", bind(tab),
                     std::vector<TabPanel>{{"one", "One", {Text("First")}}, {"two", "Two", {Text("Second")}, true}},
                     {.node = {.id = "pages"}}),
                Accordion({{"advanced", "Advanced", bind(advanced), {Text("Hidden")}, true}},
                          {.node = {.id = "sections"}})})
            .id("root")));
    take(view.mount(take(Runtime::load_view(R"view(
view Form {
    Column {
        id: root
        Button { id: save  label: "Save"  on activate: app.save  disabled: busy }
        Checkbox { id: notify  label: "Notify"  checked: bind(notify)  disabled: true }
        Slider { id: volume  label: "Volume"  value: bind(volume)  disabled: !(1 == 2) }
        Dropdown {
            id: quality
            label: "Quality"
            selected: bind(quality)
            open: bind(quality_open)
            Option { key: draft  label: "Draft" }
            Option { key: final  label: "Final"  disabled: true }
        }
        Tabs {
            id: pages
            label: "Pages"
            selected: bind(tab)
            Tab { key: one  label: "One"  Text { text: "First" } }
            Tab { key: two  label: "Two"  disabled: true  Text { text: "Second" } }
        }
        Accordion {
            id: sections
            Section { key: advanced  label: "Advanced"  expanded: bind(advanced_open)  disabled: true  Text { text: "Hidden" } }
        }
    }
}
)view",
                                            "form.kumihimo"))));
    same(cpp, view, "A view's disabled controls and entries must present what the C++ props present");
    const auto enabled = [&](std::string_view id) { return take(view.semantic(std::string(id))).enabled; };
    check(!enabled("save") && !enabled("notify") && !enabled("quality-option-final") &&
              enabled("quality-option-draft") && !enabled("pages-tab-two") && enabled("pages-tab-one") &&
              !enabled("sections-header-advanced"),
          "`disabled` must disable the control or the entry it is written on, and only it");
    (void)view.activate("pages-tab-two");
    (void)view.activate("sections-header-advanced");
    check(v.tab.read() == "one" && !v.advanced.read(), "A disabled Tab or Section header must not activate");
    take(cpp.update([&](Change& change) { change.set(c.busy, false); }));
    take(view.update([&](Change& change) { change.set(v.busy, false); }));
    same(cpp, view, "A Button whose disabled state changes must present alike");
    check(enabled("save"), "A view's `disabled` must follow the bool state it reads");
    check(reports(load(R"(view V { Button { id: b label: "B" on activate: app.save disabled: "yes" } })"), "view_value",
                  R"(view V { Button { id: b label: "B" on activate: app.save disabled: "yes" } })", R"("yes")"),
          "A `disabled` that is not a bool must be located at its value");
}

// A view's style stacks a VectorInput's label above its fields and restyles the parts of its components, as the same
// rules in a host's sheet do, so a narrow panel shows whole values.
void narrow_vector_input() {
    PlaceholderTextShaper text;
    const auto with_style = [](std::string_view style, std::string_view use) {
        return std::string(style) + R"view(
view V {
    Column {
        id: root
        VectorInput {
            id: "key"
            label: "Key direction"
            min: -1
            max: 1
            step: 0.05
            )view" +
               std::string(use) +
               R"view(
            Component { key: "x"  label: "X"  draft: bind(x_draft)  value: bind(x) }
            Component { key: "y"  label: "Y"  draft: bind(y_draft)  value: bind(y) }
            Component { key: "z"  label: "Z"  draft: bind(z_draft)  value: bind(z) }
        }
    }
}
)view";
    };
    const std::string styled = with_style(R"view(
style Setting {
    direction: column
    align: start
    part fields { gap: 2 }
    part component {
        gap: 2
        part field {
            padding: 4 6
            hover { color: #0000FF }
        }
    }
}
)view",
                                          "style: Setting");
    const auto classed = with_style("", "classes: \"Setting\"");
    const StyleSheet host{{
        {StyleSelector::of_class("Setting"), {.direction = FlexDirection::column, .align = Align::start}, {}},
        {StyleSelector::of_class("Setting::fields"), {.gap = 2.f}, {}},
        {StyleSelector::of_class("Setting::component"), {.gap = 2.f}, {}},
        {StyleSelector::of_class("Setting::component::field"), {.padding = Edges{4, 6, 4, 6}}, {}},
        {StyleSelector::of_class("Setting::component::field", {.hover = true}), {.color = Color{0, 0, 1, 1}}, {}},
    }};
    struct Run {
        Runtime app;
        Run(PlaceholderTextShaper& text, const StyleSheet* sheet, const std::string& source)
            : app({.viewport = {300, 240}, .text = &text, .sheet = sheet}) {
            std::uint64_t owner = 0;
            for (const std::string name : {"x", "y", "z"}) {
                (void)app.state(name, .25f);
                (void)app.state(name + "_draft", take(make_text_edit_state(++owner, "0.25")));
            }
            take(app.mount(take(Runtime::load_view(source, "vector.kumihimo"))));
        }
        Rect box(std::string_view id) const {
            const auto at = take(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)})).index;
            return app.inspection().elements[at].geometry->border_box;
        }
    };
    Run view(text, nullptr, styled), cpp(text, &host, classed), plain(text, nullptr, classed);
    check(take(take(Runtime::load_view(styled, "vector.kumihimo")).sheet(ViewScope())) ==
              owned_by("vector.kumihimo", host),
          "A nested part block must lower to a rule for the class `<style>::<part>::<part>`");
    same(cpp.app, view.app, "A view's nested parts must present what the same rules in the host's sheet present");
    const auto label = view.box("key-label"), fields = view.box("key-fields");
    check(fields.origin.y >= label.origin.y + label.size.height && label.origin.x == fields.origin.x &&
              fields.size.width == view.box("key").size.width,
          "A column VectorInput must stack its label above fields that fill its width");
    check(view.box("key-x-field").size.width > plain.box("key-x-field").size.width,
          "Stacking the label must widen the component fields");
    const auto row_label = plain.box("key-label"), row_fields = plain.box("key-fields");
    check(row_fields.origin.x == row_label.origin.x + row_label.size.width + 6,
          "A VectorInput without rules must stay a row with its default gap");
}

// A view's continuous Slider presents a float state between its stops as the C++ prop does.
void continuous_sliders() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {320, 240}, .text = &text}), view({.viewport = {320, 240}, .text = &text});
    const auto time = cpp.state("time", 1.437f);
    (void)view.state("time", 1.437f);
    take(cpp.mount(Slider("Time", bind(time), {0.5, 10, 1}, {.node = {.id = "time"}, .continuous = true})));
    take(view.mount(take(Runtime::load_view(
        R"(view V { Slider { id: time label: "Time" value: bind(time) min: 0.5 max: 10 step: 1 continuous: true } })",
        "slider.kumihimo"))));
    same(cpp, view, "A view's continuous Slider must present what the C++ prop presents");
    check(take(view.semantic("time")).name == "Time: 1.437", "A view's continuous Slider must show its exact value");
    Runtime misuse({.viewport = {320, 240}, .text = &text});
    (void)misuse.state("count", 5);
    const auto integer = misuse.mount(take(Runtime::load_view(
        R"(view V { Slider { id: count label: "Count" value: bind(count) continuous: true } })", "slider.kumihimo")));
    check(!integer && integer.diagnostics.front().code == "slider_continuous",
          "An integer Slider must reject continuous in a view" +
              (integer ? std::string() : ": " + integer.diagnostics.front().code));
}

// A NumberInput written in a view presents what the same bound C++ NumberInput presents, and keys step, edit and
// apply its draft alike, with the decimal places the view wrote for its step.
void number_input_parity() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {320, 120}, .text = &text}), view({.viewport = {320, 120}, .text = &text});
    const auto cpp_draft = cpp.state("bias_draft", take(make_text_edit_state(1, "0.5")));
    const auto cpp_bias = cpp.state("bias", 0.5f);
    take(cpp.mount(Column({NumberInput("Shadow bias", bind(cpp_draft), bind(cpp_bias), NumberRange{0, 1, 0.01},
                                       {.node = {.id = "bias"}})})
                       .id("root")));
    const auto draft = view.state("bias_draft", take(make_text_edit_state(1, "0.5")));
    const auto bias = view.state("bias", 0.5f);
    take(view.mount(take(Runtime::load_view(R"view(
view Shadows {
    Column {
        id: root
        NumberInput { id: bias label: "Shadow bias" draft: bind(bias_draft) value: bind(bias) min: 0 max: 1 step: 0.01 }
    }
}
)view",
                                            "shadows.kumihimo"))));
    same(cpp, view, "A view's NumberInput must present what the C++ NumberInput presents");
    std::int64_t time = 0;
    const auto both = [&](std::vector<decltype(InputEvent::data)> events, const char* message) {
        for (auto* app : {&cpp, &view}) {
            (void)take(app->update([](Change& change) { change.focus("bias"); }));
            for (const auto& data : events)
                (void)take(app->dispatch({std::chrono::microseconds(++time), data}, CommandSource::keyboard));
        }
        same(cpp, view, message);
    };
    both({KeyDown{Key::up}, KeyDown{Key::up}}, "Stepping must present alike");
    check(draft.read().text == "0.52" && bias.read() == 0.52f, "A view's step must keep the decimal places written");
    both({kumihimo::TextInput{"5"}, KeyDown{Key::enter}}, "Applying a typed draft must present alike");
    check(draft.read().text == "0.525" && bias.read() == 0.525f && cpp_bias.read() == 0.525f,
          "A view's NumberInput must apply its draft to its value");
}

// A `double` state keeps the digits a float rounds, through each control, a component's binding prop and state, and the
// limits a view writes.
// A ComboBox repeated over host records shows each record's key and requests one command, which is told the ComboBox and
// the option; the runtime keeps at most one of the lists open.
void repeated_comboboxes() {
    PlaceholderTextShaper text;
    const auto loaded = take(Runtime::load_view(R"view(
record Choice {
    name: string
    selected: string
}
view Variants {
    input sets: list<Choice>
    input variants: list<string>
    command variants.choose(set: string)
    Column {
        id: root
        for set in sets {
            ComboBox {
                key: set.name
                id: "variant-" + set.name
                label: set.name
                selection: set.selected
                on select: variants.choose(set: set.name)
                for variant in variants {
                    Option { key: variant  label: variant }
                }
            }
        }
        Button { id: other  label: "Other"  on activate: variants.choose(set: "none") }
    }
}
)view",
                                                "variants.kumihimo"));
    const auto found = check_view(loaded);
    check(found.empty(), "check_view must accept the repeated ComboBox" +
                             (found.empty() ? "" : ": " + found[0].code + " " + found[0].message));
    Runtime app({.viewport = {420, 400}, .text = &text});
    const auto record = [](const char* name, const char* selected) {
        return ViewRecord{{"name", std::string(name)}, {"selected", std::string(selected)}};
    };
    const auto sets =
        app.state("sets", std::vector<ViewRecord>{record("shape", "a"), record("look", "b"), record("size", "a")});
    (void)app.state("variants", std::vector<std::string>{"a", "b", "c"});
    bool refuse = false, ignore = false;
    std::vector<std::string> asked;
    take(app.command(Command("variants.choose", "Choose")
                         .parameter({.name = "set", .type = CommandParameterType::string})
                         .run([&](Change& change) {
                             const auto& set = std::get<std::string>(change.arguments().at("set"));
                             asked.push_back(set + "=" + (change.chosen() ? *change.chosen() : "-") + "@" +
                                             change.control());
                             if (refuse) return change.fail("variant_locked", "The variant set is locked.");
                             if (ignore || !change.chosen()) return;
                             auto next = sets.read();
                             for (auto& item : next)
                                 if (item.at("name") == ViewField(set)) item.at("selected") = *change.chosen();
                             change.set(sets, std::move(next));
                         })));
    take(app.mount(loaded));
    check(app.record().empty(), "The fixture must record");
    std::int64_t tick = 0;
    const auto send = [&](auto data, CommandSource source = CommandSource::keyboard) {
        return take(app.dispatch({std::chrono::microseconds(++tick), data}, source));
    };
    const auto click = [&](const std::string& id) {
        const auto& inspection = app.inspection();
        const auto box =
            inspection.elements[take(resolve_target(inspection, AuthorIdTarget{id})).index].geometry->border_box;
        const Point at{box.origin.x + box.size.width / 2, box.origin.y + box.size.height / 2};
        (void)send(PointerDown{{1}, at}, CommandSource::pointer);
        return send(PointerUp{{1}, at}, CommandSource::pointer);
    };
    const auto open = [&] {
        std::vector<std::string> shown;
        for (const auto* id : {"variant-shape", "variant-look", "variant-size"})
            if (take(app.semantic(id)).expanded.value_or(false)) shown.push_back(id);
        return shown;
    };
    const auto value = [&](const char* id) { return take(app.semantic(id)).value.value_or(""); };
    using Ids = std::vector<std::string>;
    check(value("variant-shape") == "a" && value("variant-look") == "b" && open().empty(),
          "Each ComboBox must show its record's key, closed");

    (void)click("variant-look");
    check(open() == Ids{"variant-look"} && app.focused() == "variant-look-option-b",
          "A press must open one list on its selected option");
    (void)click("variant-look-option-c");
    check(asked == Ids{"look=c@variant-look-option-c"} && value("variant-look") == "c" &&
              value("variant-shape") == "a" && open().empty() && app.focused() == "variant-look",
          "A choice must tell the ComboBox and the option, close the list and focus the trigger");

    // The keyboard opens, moves and chooses alike.
    (void)send(KeyDown{Key::down, {.alt = true}});
    check(open() == Ids{"variant-look"}, "Alt+Down must open the focused ComboBox");
    (void)send(Navigate{Direction::up});
    (void)send(Activate{});
    check(value("variant-look") == "b" && open().empty(), "Activation must choose the focused option");

    // At most one list is open: a semantic activation of another trigger moves it.
    (void)take(app.activate("variant-look"));
    (void)take(app.activate("variant-size"));
    check(open() == Ids{"variant-size"}, "Opening a list must close the open one");
    (void)send(KeyDown{Key::escape});
    check(open().empty() && app.focused() == "variant-size", "Escape must close the list");
    (void)take(app.activate("variant-size"));
    const auto before = asked.size();
    (void)click("variant-shape");
    check(open().empty() && asked.size() == before, "A press outside must close the list and go no further");

    // What the host refuses or ignores leaves the presented key; only a refusal keeps the list open.
    refuse = true;
    (void)take(app.activate("variant-shape"));
    const auto refused = take(app.activate("variant-shape-option-b"));
    check(refused.executions.back().outcome.status == CommandOutcomeStatus::error && value("variant-shape") == "a" &&
              open() == Ids{"variant-shape"},
          "A refused choice must change nothing");
    refuse = false;
    ignore = true;
    (void)take(app.activate("variant-shape-option-b"));
    check(value("variant-shape") == "a" && open().empty(), "The host's data alone must decide the presented key");
    ignore = false;
    (void)click("other");
    check(asked.back() == "none=-@other", "A control other than an option must name no chosen key");

    // A list whose record leaves closes, and stays closed when the record returns.
    (void)take(app.activate("variant-size"));
    const auto all = sets.read();
    (void)take(app.update([&](Change& change) { change.set(sets, std::vector<ViewRecord>{all[0]}); }));
    (void)take(app.update([&](Change& change) { change.set(sets, all); }));
    check(open().empty(), "A list whose ComboBox left must not open again");
    check(bool(app.recording()), "Recording must follow the lists the runtime keeps");

    const auto rejected = [&](const std::string& properties, const char* message) {
        const auto source = "view V { input name: string binding on: bool binding key: string command a.b "
                            "ComboBox { id: w label: \"C\" " +
                            properties + " Option { key: a label: \"A\" } } }";
        check(mentions(check_view(take(LoadedView::parse(source, "test.kumihimo"))), "view_property", message),
              properties + " must be rejected");
    };
    rejected("", "or `selection` with `on select`");
    rejected("selected: bind(key)", "needs `open` with `selected`");
    rejected("selection: name", "needs `on select` with `selection`");
    rejected("on select: a.b", "needs `selection` with `on select`");
    rejected("selection: name on select: a.b open: bind(on)", "`open` goes with `selected`");
    rejected("selected: bind(key) open: bind(on) on select: a.b", "`selected` with `open`, which bind");
}

// A Checkbox and a Switch in a `for` show each record's value and request one command, without a state for each.
void repeated_toggles() {
    PlaceholderTextShaper text;
    const auto loaded = take(Runtime::load_view(R"view(
record Setting {
    key: string
    label: string
    on: bool
}
view Settings {
    input settings: list<Setting>
    input locked: bool
    binding bound: bool
    command settings.set(key: string)
    Column {
        id: root
        for setting in settings {
            Checkbox {
                key: setting.key
                id: "setting-" + setting.key
                label: setting.label
                checked: setting.on
                disabled: locked
                on activate: settings.set(key: setting.key)
            }
        }
        for setting in settings {
            Switch {
                key: setting.key
                id: "switch-" + setting.key
                label: setting.label
                on: !setting.on
                on activate: settings.set(key: setting.key)
            }
        }
        Checkbox { id: own  label: "Own"  checked: bind(bound) }
    }
}
)view",
                                                "settings.kumihimo"));
    const auto found = check_view(loaded);
    check(found.empty(), "check_view must accept toggles that request a command" +
                             (found.empty() ? "" : ": " + found[0].code + " " + found[0].message));
    Runtime app({.viewport = {420, 400}, .text = &text});
    const auto record = [](const char* key, bool on) {
        return ViewRecord{{"key", std::string(key)}, {"label", std::string(key)}, {"on", on}};
    };
    const auto settings = app.state("settings", std::vector<ViewRecord>{record("near", false), record("far", true)});
    const auto locked = app.state("locked", false);
    const auto bound = app.state("bound", false);
    bool refuse = false;
    std::vector<std::string> asked;
    take(app.command(Command("settings.set", "Set")
                         .parameter({.name = "key", .type = CommandParameterType::string})
                         .run([&](Change& change) {
                             const auto& key = std::get<std::string>(change.arguments().at("key"));
                             asked.push_back(key + "@" + change.control());
                             if (refuse) return change.fail("setting_locked", "The setting is locked.");
                             auto next = settings.read();
                             for (auto& item : next)
                                 if (item.at("key") == ViewField(key)) item.at("on") = !std::get<bool>(item.at("on"));
                             change.set(settings, std::move(next));
                         })));
    take(app.mount(loaded));
    const auto on = [&](const char* id) { return take(app.semantic(id)).selected.value(); };
    check(!on("setting-near") && on("setting-far") && on("switch-near") && !on("switch-far"),
          "Each toggle must show its record's value");
    std::int64_t tick = 0;
    const auto& inspection = app.inspection();
    const auto box = inspection.elements[take(resolve_target(inspection, AuthorIdTarget{"setting-near"})).index]
                         .geometry->border_box;
    const Point at{box.origin.x + 4, box.origin.y + box.size.height / 2};
    (void)take(app.dispatch({std::chrono::microseconds(++tick), PointerDown{{1}, at}}, CommandSource::pointer));
    (void)take(app.dispatch({std::chrono::microseconds(++tick), PointerUp{{1}, at}}, CommandSource::pointer));
    check(on("setting-near") && on("setting-far") && !on("switch-near") &&
              asked == std::vector<std::string>{"near@setting-near"},
          "A press must request the command with its record's argument");
    (void)take(app.activate("switch-far"));
    check(!on("setting-far") && on("switch-far") && asked.back() == "far@switch-far",
          "A Switch must request its command alike");
    refuse = true;
    const auto refused = take(app.activate("setting-far"));
    check(refused.executions.back().outcome.status == CommandOutcomeStatus::error && !on("setting-far"),
          "A refused command must leave the value the host gives");
    (void)take(app.activate("own"));
    check(on("own") && bound.read(), "The bound form must still change its state");
    take(app.update([&](Change& change) { change.set(locked, true); }));
    check(!take(app.semantic("setting-far")).enabled && take(app.semantic("switch-far")).enabled,
          "`disabled` must apply to a toggle that requests a command");

    const auto rejected = [&](const std::string& element, const char* code, const char* message) {
        const auto source = "view V { input shown: bool binding on: bool command a.b " + element + " }";
        check(mentions(check_view(take(LoadedView::parse(source, "test.kumihimo"))), code, message),
              element + " must be rejected");
    };
    rejected("Checkbox { id: w label: \"C\" checked: shown }", "view_value", "or give `on activate`");
    rejected("Switch { id: w label: \"S\" on: true }", "view_value", "Bind `on` to a state");
    rejected("Checkbox { id: w label: \"C\" checked: bind(on) on activate: a.b }", "view_property", "not both");
    rejected("Switch { id: w label: \"S\" on: 1 on activate: a.b }", "view_value", "a bool");
    rejected("Switch { id: w label: \"S\" on activate: a.b }", "view_property", "needs `on`");
}

void double_states() {
    PlaceholderTextShaper text;
    const auto loaded = take(Runtime::load_view(R"view(
component Field {
    prop v: number
    prop value: binding<number>
    prop draft: binding<text_edit>
    state shown: bool = true
    NumberInput { id: input  label: "Frame"  draft: bind(draft)  value: bind(value)  min: 0  max: v  apply_on_blur: shown }
}
component Own {
    state level: double = 0.1
    Slider { id: slider  label: "Level"  value: bind(level)  min: 0  max: 1  step: 0.1 }
}
view Timeline {
    input shown: double
    binding time: double
    binding draft: text_edit
    binding x: double
    binding x_draft: text_edit
    binding y: double
    binding y_draft: text_edit
    Column {
        id: root
        Slider { id: frames  label: "Frames"  value: bind(time)  min: 0  max: 16777219  step: 100  continuous: true }
        Field { id: field  v: shown  value: bind(time)  draft: bind(draft) }
        VectorInput { id: at  label: "At"  max: 16777219  apply_on_blur: true  Component { key: x  label: "X"  draft: bind(x_draft)  value: bind(x) }  Component { key: y  label: "Y"  draft: bind(y_draft)  value: bind(y) } }
        Own { id: own }
    }
}
)view",
                                                "timeline.kumihimo"));
    const auto found = check_view(loaded);
    check(found.empty(), "check_view must accept doubles" + (found.empty() ? "" : ": " + found[0].message));
    Runtime app({.viewport = {420, 240}, .text = &text});
    const auto time = app.state("time", 5.0), x = app.state("x", 0.0);
    (void)app.state("shown", 16777219.0);
    const auto draft = app.state("draft", take(app.text_edit_state("5")));
    (void)app.state("x_draft", take(app.text_edit_state("0")));
    (void)app.state("y", 0.0);
    (void)app.state("y_draft", take(app.text_edit_state("0")));
    take(app.mount(loaded));
    std::int64_t tick = 0;
    const auto send = [&](auto data) {
        return take(app.dispatch({std::chrono::microseconds(++tick), data}, CommandSource::keyboard));
    };
    const auto type = [&](const char* id, const char* written) {
        (void)take(app.update([&](Change& change) { change.focus(id); }));
        (void)send(KeyDown{Key::a, {.control = true}});
        (void)send(kumihimo::TextInput{written});
        return send(KeyDown{Key::enter}).executions.front().outcome.status == CommandOutcomeStatus::success;
    };
    check(type("field/input", "16777219") && time.read() == 16777219. && draft.read().text == "16777219" &&
              take(app.semantic("frames")).name == "Frames: 16777219",
          "A view's double must take what is typed up to an exact limit");
    check(!type("field/input", "16777220") && time.read() == 16777219., "A limit read from a double must be exact");
    check(type("at-x", "16777217") && x.read() == 16777217., "A view's component must keep a double");
    const auto leave = [&](const char* id, const char* written) {
        (void)take(app.update([&](Change& change) { change.focus(id); }));
        (void)send(KeyDown{Key::a, {.control = true}});
        (void)send(kumihimo::TextInput{written});
        (void)send(FocusNext{});
    };
    leave("field/input", "16777217");
    check(time.read() == 16777217., "A view's NumberInput must apply its draft when focus leaves it");
    leave("at-x", "3");
    check(x.read() == 3., "A view's component must apply its draft when focus leaves it");
    (void)take(app.activate("own/slider"));
    (void)take(app.activate("own/slider"));
    check(take(app.semantic("own/slider")).name == "Level: 0.3", "A component's own double must step exactly");

    const std::string split =
        "view V { binding d: double HorizontalSplitPane { id: s size: bind(d) Column { } Column { } } }";
    const Result<bool> checked{std::nullopt, check_view(take(LoadedView::parse(split, "test.kumihimo")))};
    check(reports(checked, "view_name", split, "bind(d)"), "A SplitPane must still need a float");
    Runtime wrong({.viewport = {420, 240}, .text = &text});
    (void)wrong.state("n", 1.f);
    const std::string held = "view V { binding n: double Slider { id: s label: \"S\" value: bind(n) } }";
    check(mentions(wrong.mount(take(Runtime::load_view(held, "test.kumihimo"))).diagnostics, "view_interface",
                   "a double"),
          "A float must not stand for a declared double");
}

// A VectorInput written in a view presents what the same bound C++ VectorInput presents, and each component steps
// and applies its own value alike; Component entries are checked against their descriptors.
void vector_input_parity() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {420, 120}, .text = &text}), view({.viewport = {420, 120}, .text = &text});
    const auto axes = {"x", "y", "z"};
    std::vector<BoundVectorComponent> components;
    std::map<std::string, Signal<float>> values;
    for (const auto* axis : axes) {
        const std::string name(axis);
        const auto draft = cpp.state("key_" + name + "_draft", take(make_text_edit_state(1, "0.5")));
        const auto value = cpp.state("key_" + name, 0.5f);
        components.push_back({name, std::string(1, static_cast<char>(name[0] - 32)), bind(draft), bind(value)});
        (void)view.state("key_" + name + "_draft", take(make_text_edit_state(1, "0.5")));
        values.emplace(name, view.state("key_" + name, 0.5f));
    }
    take(cpp.mount(Column({VectorInput("Key direction", components, NumberRange{-1, 1, 0.05}, {.node = {.id = "key"}})})
                       .id("root")));
    take(view.mount(take(Runtime::load_view(R"view(
view Light {
    Column {
        id: root
        VectorInput {
            id: key
            label: "Key direction"
            min: -1
            max: 1
            step: 0.05
            Component { key: x label: "X" draft: bind(key_x_draft) value: bind(key_x) }
            Component { key: y label: "Y" draft: bind(key_y_draft) value: bind(key_y) }
            Component { key: z label: "Z" draft: bind(key_z_draft) value: bind(key_z) }
        }
    }
}
)view",
                                            "light.kumihimo"))));
    same(cpp, view, "A view's VectorInput must present what the C++ VectorInput presents");
    std::int64_t time = 0;
    for (auto* app : {&cpp, &view}) {
        (void)take(app->update([](Change& change) { change.focus("key-y"); }));
        for (const decltype(InputEvent::data)& data :
             {decltype(InputEvent::data){KeyDown{Key::up}}, decltype(InputEvent::data){KeyDown{Key::up}}})
            (void)take(app->dispatch({std::chrono::microseconds(++time), data}, CommandSource::keyboard));
    }
    same(cpp, view, "Stepping a component must present alike");
    check(values.at("y").read() == 0.6f && values.at("x").read() == 0.5f && values.at("z").read() == 0.5f,
          "A view's component must step only its own value, with the step's decimal places");

    const auto vector = [](std::string components) {
        return "view V { VectorInput { id: v label: \"V\" " + components + " } }";
    };
    const std::string missing = vector(R"(Component { key: x label: "X" draft: bind(a) } Text { text: "T" })");
    const auto loaded = load(missing);
    check(reports(loaded, "view_property", missing, R"(Component { key: x label: "X" draft: bind(a) })") &&
              reports(loaded, "view_kind", missing, R"(Text { text: "T" })"),
          "A Component must need its value, and a VectorInput must hold only Components");
    const std::string stray = R"(view V { Column { Component { key: x label: "X" } } })";
    check(reports(load(stray), "view_kind", stray, R"(Component { key: x label: "X" })"),
          "A Component outside a VectorInput must be located");
}

// An Accordion written in a view presents what the same bound C++ Accordion presents inside a scroll box, and a press
// and the keyboard expand and collapse its sections alike, several open together.
void accordion_parity() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {320, 120}, .text = &text}), view({.viewport = {320, 120}, .text = &text});
    const auto shadows = cpp.state("shadows_open", false);
    const auto timing = cpp.state("timing_open", true);
    take(cpp.mount(
        ScrollView({Accordion({{"shadows", "Shadows", bind(shadows), {Text("Cascades: 4"), Text("Bias: 0.5")}},
                               {"timing", "Timing", bind(timing), {Text("Frame: 16.7 ms")}}},
                              {.node = {.id = "sections"}})})
            .id("scroll")
            .height(120)));
    const auto shadows_open = view.state("shadows_open", false);
    const auto timing_open = view.state("timing_open", true);
    take(view.mount(take(Runtime::load_view(R"view(
view Workspace {
    ScrollView {
        id: scroll
        height: 120
        Accordion {
            id: sections
            Section {
                key: shadows
                label: "Shadows"
                expanded: bind(shadows_open)
                Text { text: "Cascades: 4" }
                Text { text: "Bias: 0.5" }
            }
            Section { key: timing label: "Timing" expanded: bind(timing_open) Text { text: "Frame: 16.7 ms" } }
        }
    }
}
)view",
                                            "workspace.kumihimo"))));
    same(cpp, view, "A view's Accordion must present what the C++ Accordion presents");
    const auto both = [&](auto step, const char* message) {
        step(cpp);
        step(view);
        same(cpp, view, message);
    };
    both([](Runtime& app) { (void)take(app.activate("sections-header-shadows")); }, "A press must expand alike");
    const auto shows = [&](std::string_view id) {
        return resolve_target(view.inspection(), AuthorIdTarget{std::string(id)}).value.has_value();
    };
    check(shadows_open.read() && timing_open.read() && shows("sections-panel-shadows") &&
              shows("sections-panel-timing"),
          "Several sections must be open together");
    std::int64_t time = 0;
    both(
        [&](Runtime& app) {
            (void)take(app.update([](Change& change) { change.focus("sections-header-timing"); }));
            (void)take(app.dispatch({std::chrono::microseconds(++time), Activate{}}, CommandSource::keyboard));
        },
        "Activate must collapse alike");
    check(!timing_open.read() && view.focused() == "sections-header-timing" && !shows("sections-panel-timing"),
          "Activate must collapse the focused section and keep focus on its header");

    const std::string stray = R"(view V { Column { Section { key: a label: "A" expanded: bind(on) } } })";
    check(reports(load(stray), "view_kind", stray, R"(Section { key: a label: "A" expanded: bind(on) })"),
          "A Section outside an Accordion must be located");
    const std::string unbound = R"(view V { Accordion { id: s Section { key: a label: "A" } } })";
    check(reports(load(unbound), "view_property", unbound, R"(Section { key: a label: "A" })"),
          "A Section must need its expanded state");
}

// `if` and `for` choose and repeat the entries of a widget as they do elements, and what they make is what the same
// entries written out make.
void entry_flow() {
    PlaceholderTextShaper text;
    const auto row = [](std::string id, std::string label, bool off) {
        return ViewRecord{{"id", std::move(id)}, {"label", std::move(label)}, {"off", off}};
    };
    struct Run {
        Runtime app;
        Signal<bool> live, live_open, animation_open, open;
        Signal<std::string> tab, choice, mode;
        Signal<std::vector<std::string>> names;
        Signal<std::vector<ViewRecord>> modes;
        Signal<TextEditState> x, y;
        Signal<float> x_value, y_value;
        Run(TextShaper& text, std::vector<ViewRecord> records)
            : app({.viewport = {400, 600}, .text = &text}), live(app.state("live", false)),
              live_open(app.state("live_open", true)), animation_open(app.state("animation_open", true)),
              open(app.state("open", true)), tab(app.state("tab", std::string("one"))),
              choice(app.state("choice", std::string("two"))), mode(app.state("mode", std::string("fast"))),
              names(app.state("names", std::vector<std::string>{"one", "two"})),
              modes(app.state("modes", std::move(records))), x(app.state("x", take(make_text_edit_state(1, "1")))),
              y(app.state("y", take(make_text_edit_state(2, "2")))), x_value(app.state("x_value", 1.f)),
              y_value(app.state("y_value", 2.f)) {}
    };
    const std::vector<ViewRecord> records{row("slow", "Slow", false), row("fast", "Fast", false),
                                          row("off", "Off", true)};
    const std::string vector = "            Component { key: x label: \"X\" draft: bind(x) value: bind(x_value) }\n"
                               "            Component { key: y label: \"Y\" draft: bind(y) value: bind(y_value) }\n";
    const auto source = [&](const std::string& sections, const std::string& tabs, const std::string& options,
                            const std::string& modes, const std::string& components) {
        return "view Inspector {\n    Column {\n        Accordion {\n            id: sections\n" + sections +
               "        }\n        Tabs {\n            id: tabs\n            label: \"Tabs\"\n"
               "            selected: bind(tab)\n" +
               tabs +
               "        }\n        Dropdown {\n            id: choices\n            label: \"Choice\"\n"
               "            selected: bind(choice)\n            open: bind(open)\n" +
               options +
               "        }\n        RadioGroup {\n            id: modes\n            label: \"Mode\"\n"
               "            selected: bind(mode)\n" +
               modes + "        }\n        VectorInput {\n            id: vector\n            label: \"Position\"\n" +
               components + "        }\n    }\n}\n";
    };
    const std::string first = "            Section { key: first label: \"First\" expanded: bind(animation_open) }\n";
    const std::string shown = "            Section { key: live label: \"Live\" expanded: bind(live_open)\n"
                              "                Text { id: \"live-text\" text: \"Connected\" }\n            }\n";
    const std::string idle = "            Section { key: idle label: \"Idle\" expanded: bind(live_open) }\n";
    const std::string last =
        "            Section { key: animation label: \"Animation\" expanded: bind(animation_open)\n"
        "                Text { text: \"Frame 1\" }\n            }\n";
    const auto written = source(
        first + "            if live {\n" + shown + "            } else {\n" + idle + "            }\n" + last,
        "            for name in names {\n                Tab { key: name label: \"Tab \" + name\n"
        "                    Text { id: \"tab-\" + name text: name }\n                }\n            }\n",
        "            Option { key: none label: \"None\" }\n            for name in names {\n"
        "                if name != \"hidden\" { Option { key: name label: name } }\n            }\n",
        "            for mode_of in modes { Option { key: mode_of.id label: mode_of.label disabled: mode_of.off } }\n",
        "            if live {\n" + vector + "            } else {\n" + vector + "            }\n");
    const auto expected = [&](const std::string& middle, const std::vector<std::string>& names) {
        std::string tabs, options = "            Option { key: none label: \"None\" }\n";
        for (const auto& name : names) {
            tabs += "            Tab { key: " + name + " label: \"Tab " + name + "\" Text { id: \"tab-" + name +
                    "\" text: \"" + name + "\" } }\n";
            if (name != "hidden") options += "            Option { key: " + name + " label: \"" + name + "\" }\n";
        }
        return source(
            first + middle + last, tabs, options,
            "            Option { key: slow label: \"Slow\" }\n            Option { key: fast label: \"Fast\" }\n"
            "            Option { key: off label: \"Off\" disabled: true }\n",
            vector);
    };
    Run flow(text, records);
    take(flow.app.mount(take(Runtime::load_view(written, "flow.kumihimo"))));
    const auto matches = [&](const std::string& middle, const std::vector<std::string>& names, const char* message) {
        Run plain(text, records);
        take(plain.app.mount(take(Runtime::load_view(expected(middle, names), "plain.kumihimo"))));
        check(plain.app.frame() == flow.app.frame(), message);
        const auto ids = [](const Runtime& app) {
            std::vector<std::string> result;
            for (const auto& element : app.inspection().elements)
                if (element.id) result.push_back(*element.id);
            return result;
        };
        check(ids(plain.app) == ids(flow.app), message);
    };
    matches(idle, {"one", "two"}, "The `else` arm's Section must stand between the others");
    take(flow.app.update([&](Change& c) {
        c.set(flow.live, true);
        c.set(flow.names, std::vector<std::string>{"two", "hidden", "one"});
    }));
    matches(shown, {"two", "hidden", "one"}, "Entries must follow the condition and the list they read");
    take(flow.app.activate("sections-header-live"));
    check(!flow.live_open.read() && !flow.app.semantic("live-text"), "A chosen Section must collapse as any other");
    take(flow.app.activate("choices-option-one"));
    check(flow.choice.read() == "one", "A repeated Option must select its item");

    // Rejections stand where they are written, and nothing is accepted.
    const auto rejects = [&](const std::string& body, std::string_view code, std::string_view at, const char* message) {
        const auto view = "view V { " + body + " }";
        Run run(text, records);
        auto loaded = take(Runtime::load_view(view, "test.kumihimo"));
        const auto mounted = run.app.mount(std::move(loaded));
        check(!mounted && reports(mounted, code, view, at), message);
    };
    rejects("Accordion { id: s if live_open { Text { text: \"a\" } } }", "view_kind", "Text { text: \"a\" }",
            "An `if` among entries must hold only entries");
    rejects("Accordion { id: s if tab { Section { key: a label: \"A\" expanded: bind(live) } } }", "view_value", "tab",
            "An `if` among entries must take a bool");
    rejects("RadioGroup { id: r label: \"R\" selected: bind(mode) for m in modes { Option { label: m.label } } }",
            "view_property", "Option { label: m.label }", "A repeated entry must take its key");
    rejects(
        "RadioGroup { id: r label: \"R\" selected: bind(mode) for m in modes { Option { key: m.off label: \"A\" } } }",
        "view_value", "m.off", "A bool must not be a key");
    {
        Run run(text, records);
        const auto repeated = run.app.mount(take(Runtime::load_view(
            "view V { RadioGroup { id: r label: \"R\" selected: bind(mode) for m in modes { Option { key: a label: "
            "m.label } } } }",
            "flow.kumihimo")));
        check(!repeated, "Entries that repeat a key must be rejected");
    }

    // A check without a host composes every arm and body, where alternatives may share a key.
    const auto checked = [](const std::string& source) {
        return Result<bool>{std::nullopt, check_view(take(LoadedView::parse(source, "test.kumihimo")))};
    };
    const std::string interface =
        "view V {\n    input on: bool\n    binding tab: string\n    input names: list<string>\n";
    const std::string tabs = interface +
                             "    Tabs { id: t label: \"T\" selected: bind(tab)\n"
                             "        if on { Tab { key: a label: \"A\" } } else { Tab { key: a label: \"B\" } }\n"
                             "        for name in names { Tab { key: name label: name } }\n    }\n}";
    check(checked(tabs).diagnostics.empty(), "Alternative entries with one key must pass a check");
    const std::string wrong = interface +
                              "    Tabs { id: t label: \"T\" selected: bind(tab)\n"
                              "        if on { Tab { key: a label: \"A\" } } else { Text { text: \"B\" } }\n"
                              "        for name in names { Tab { key: name label: \"\" } }\n    }\n}";
    const auto problems = checked(wrong);
    check(problems.diagnostics.size() == 2 && reports(problems, "view_kind", wrong, "Text { text: \"B\" }") &&
              reports(problems, "tabs_tab_label", wrong, "\"\""),
          "A check must report every arm and body of an entry once");
}

// A Dialog composes with its close command and panel and title parts: the runtime opens it, moves focus into it, asks
// the command to close it and returns focus as it does for the C++ Dialog.
void dialog_parity() {
    PlaceholderTextShaper text;
    const Color red{1, 0, 0, 1};
    const StyleSheet host{
        {{StyleSelector::of_class("Menu::panel"), {.width = Dimension::points(380), .max_width = 380.f}, {}},
         {StyleSelector::of_class("Menu::title"), {.color = red}, {}}}};
    struct Run {
        Runtime app;
        Signal<bool> paused = app.state("paused", false);
        Signal<std::string> title = app.state("title", std::string("Paused"));
        CommandHandle pause =
            take(app.command(Command("game.pause", "Pause").run([this](Change& c) { c.set(paused, true); })));
        CommandHandle resume =
            take(app.command(Command("game.resume", "Resume").run([this](Change& c) { c.set(paused, false); })));
        Run(PlaceholderTextShaper& text, const StyleSheet* sheet)
            : app({.viewport = {480, 320}, .text = &text, .sheet = sheet}) {}
    };
    Run cpp(text, &host), view(text, nullptr);
    take(cpp.app.mount([&] {
        return Stack({Button("Pause", cpp.pause).id("pause"),
                      Dialog(cpp.title, {Text("The game waits."), Button("Resume", cpp.resume).id("resume")},
                             {.node = {.id = "menu", .classes = {"Menu"}},
                              .open = cpp.paused.read(),
                              .close = cpp.resume.id()})})
            .id("root");
    }));
    take(view.app.mount(take(Runtime::load_view(R"view(
style Menu {
    part panel { width: 380  max_width: 380 }
    part title { color: #FF0000 }
}
view Game {
    input title: string
    input paused: bool
    command game.pause
    command game.resume
    Stack {
        id: root
        Button { id: pause  label: "Pause"  on activate: game.pause }
        Dialog {
            id: menu
            style: Menu
            title: title
            open: paused
            on close: game.resume
            Text { text: "The game waits." }
            Button { id: resume  label: "Resume"  on activate: game.resume }
        }
    }
}
)view",
                                                "game.kumihimo"))));
    same(cpp.app, view.app, "A closed Dialog of a view must present what the C++ Dialog presents");
    std::int64_t time = 0;
    const auto both = [&](auto event, std::string_view focus, const char* message) {
        ++time;
        for (auto* run : {&cpp, &view})
            (void)take(run->app.dispatch({std::chrono::microseconds(time), event}, CommandSource::gamepad));
        same(cpp.app, view.app, message);
        check(cpp.app.focused() == focus && view.app.focused() == focus, message);
    };
    for (auto* run : {&cpp, &view}) take(run->app.update([](Change& c) { c.focus("pause"); }));
    both(Activate{}, "resume", "An opened Dialog must take focus alike");
    const auto shown = [&](std::string_view id) {
        return view.app.inspection()
            .elements[take(resolve_target(view.app.inspection(), AuthorIdTarget{std::string(id)})).index];
    };
    check(shown("menu-panel").geometry->border_box.size.width == 380 && shown("menu-title").style.color == red &&
              shown("resume").style.color != red,
          "The parts must style the panel past its default width and the title alone");
    for (auto* run : {&cpp, &view})
        take(run->app.update([&](Change& c) { c.set(run->title, std::string("On hold")); }));
    same(cpp.app, view.app, "The title must follow its state alike");
    check(take(view.app.semantic("menu")).name == "On hold", "The title must name the Dialog");
    both(Cancel{}, "pause", "Cancel must request the close command and return focus alike");
    check(!view.paused.read(), "The close command must clear the open state");

    const auto expect = [&](const std::string& source, std::string_view code, std::string_view covered,
                            const char* message) { check(reports(load(source), code, source, covered), message); };
    const std::string unnamed = R"(Dialog { title: "D" open: true on close: app.add })";
    expect("view V { Column { " + unnamed + " } }", "view_property", unnamed, "A Dialog must need its ID");
    const std::string named = R"(Dialog { id: d title: "D" open: true on close: app.add })";
    expect("view V { " + named + " }", "view_property", named, "A Dialog must not be a view's root");
    SchemaRun run;
    take(run.app.command(
        Command("app.remove", "Remove").parameter({.name = "id", .type = CommandParameterType::string})));
    check(mentions(
              run.mount(in_view(R"(Dialog { id: d title: "D" open: on on close: app.remove(id: "a") })")).diagnostics,
              "view_value", "without arguments"),
          "A Dialog must reject a close command given arguments");
}

// A FloatingPanel composes with its parts: the runtime moves it, also when nothing else changes what the view composes,
// and closes it as it does the C++ FloatingPanel.
void floating_panel_parity() {
    PlaceholderTextShaper text;
    const Color red{1, 0, 0, 1};
    const StyleSheet host{{{StyleSelector::of_class("Log::title"), {.color = red}, {}},
                           {StyleSelector::of_class("Log::body"), {.gap = 3.f}, {}}}};
    struct Run {
        Runtime app;
        Signal<bool> open = app.state("open", true);
        CommandHandle close =
            take(app.command(Command("log.close", "Close").run([this](Change& c) { c.set(open, false); })));
        Run(PlaceholderTextShaper& text, const StyleSheet* sheet)
            : app({.viewport = {480, 320}, .text = &text, .sheet = sheet}) {}
    };
    Run cpp(text, &host), view(text, nullptr);
    take(cpp.app.mount([&] {
        return Stack({Button("Scene", cpp.close).id("scene"),
                      FloatingPanel("Pass log", {Text("Ready"), Button("Clear", cpp.close).id("clear")},
                                    {.node = {.id = "log",
                                              .classes = {"Log"},
                                              .style = {.width = Dimension::points(200),
                                                        .top = std::optional<float>{40.f},
                                                        .right = std::optional<float>{12.f}}},
                                     .open = cpp.open.read(),
                                     .close = cpp.close.id()})})
            .id("root");
    }));
    take(view.app.mount(take(Runtime::load_view(R"view(
style Log {
    part title { color: #FF0000 }
    part body { gap: 3 }
}
view Tools {
    input open: bool
    command log.close
    Stack {
        id: root
        Button { id: scene  label: "Scene"  on activate: log.close }
        FloatingPanel {
            id: log
            style: Log
            title: "Pass log"
            width: 200
            top: 40
            right: 12
            open: open
            on close: log.close
            Text { text: "Ready" }
            Button { id: clear  label: "Clear"  on activate: log.close }
        }
    }
}
)view",
                                                "tools.kumihimo"))));
    same(cpp.app, view.app, "A FloatingPanel of a view must present what the C++ FloatingPanel presents");
    const auto corner = [&] {
        const auto& snapshot = view.app.inspection();
        return snapshot.elements[take(resolve_target(snapshot, AuthorIdTarget{"log"})).index]
            .geometry->border_box.origin;
    };
    check(corner() == Point{268, 40}, "A panel must open where its offsets say");
    std::int64_t time = 0;
    const auto both = [&](auto event, const char* message) {
        ++time;
        for (auto* run : {&cpp, &view})
            (void)take(run->app.dispatch({std::chrono::microseconds(time), event}, CommandSource::pointer));
        same(cpp.app, view.app, message);
    };
    both(PointerDown{{1}, {300, 52}}, "A press must take the header alike");
    both(PointerMove{{1}, {200, 100}}, "A drag must move the panel alike");
    both(PointerUp{{1}, {200, 100}}, "A release must leave the panel alike");
    check(corner() == Point{168, 88}, "A view's panel must follow the pointer");
    for (auto* run : {&cpp, &view}) take(run->app.update([](Change& c) { c.focus("clear"); }));
    both(Cancel{}, "Cancel inside a panel must request its close command alike");
    check(!view.open.read(), "The close command must clear the open state");

    const auto expect = [&](const std::string& source, std::string_view covered, const char* message) {
        check(reports(load(source), "view_property", source, covered), message);
    };
    const std::string unnamed = R"(FloatingPanel { title: "F" open: true })";
    expect("view V { Column { " + unnamed + " } }", unnamed, "A FloatingPanel must need its ID");
    const std::string named = R"(FloatingPanel { id: f title: "F" open: true })";
    expect("view V { " + named + " }", named, "A FloatingPanel must not be a view's root");
}

// A Toolbar, MenuBar, Menu and ContextMenu written in a view present and route input as their C++ forms do: the view
// places the bar's menus itself, and the host binds the open menu and submenu path.
void menu_parity() {
    PlaceholderTextShaper text;
    const Color red{1, 0, 0, 1};
    const StyleSheet host{{{StyleSelector::of_class("Bar::trigger"), {.padding = Edges{2, 6, 2, 6}}, {}},
                           {StyleSelector::of_class("Bar::trigger_label"), {.color = red}, {}},
                           {StyleSelector::of_class("Bar::menu"), {.min_width = 150.f}, {}},
                           {StyleSelector::of_class("Bar::item"), {.min_height = 26.f}, {}},
                           {StyleSelector::of_class("Bar::marker"), {.color = red}, {}},
                           {StyleSelector::of_class("Bar::check"), {.color = red}, {}},
                           {StyleSelector::of_class("Bar::shortcut"), {.color = red}, {}},
                           {StyleSelector::of_class("Bar::separator"), {.margin = Edges{6, 0, 6, 0}}, {}}}};
    struct Run {
        Runtime app;
        Signal<std::string> menu = app.state("menu", std::string());
        Signal<std::vector<std::string>> submenus = app.state("submenus", std::vector<std::string>{});
        Signal<bool> more = app.state("more", false);
        Signal<bool> context = app.state("context", false);
        Signal<Point> at = app.state("at", Point{});
        Signal<std::string> unit = app.state("unit", std::string("m"));
        Signal<bool> unit_open = app.state("unit_open", false);
        std::vector<std::string> ran;
        CommandHandle command(const std::string& id, std::function<void(Change&)> run) {
            return take(app.command(Command(id, id).run(std::move(run))));
        }
        Run(PlaceholderTextShaper& text, const StyleSheet* sheet)
            : app({.viewport = {480, 360}, .text = &text, .sheet = sheet}) {
            for (const std::string key : {"file", "view"})
                (void)command("menu." + key, [this, key](Change& c) {
                    c.set(menu, menu.read() == key ? std::string() : key);
                    c.set(submenus, std::vector<std::string>{});
                });
            (void)command("menu.recent", [this](Change& c) {
                c.set(submenus,
                      submenus.read().empty() ? std::vector<std::string>{"recent"} : std::vector<std::string>{});
            });
            (void)take(app.command(Command("file.open", "Open")
                                       .parameter({.name = "path", .type = CommandParameterType::string})
                                       .run([this](Change& c) {
                                           ran.push_back("open " + std::get<std::string>(c.arguments().at("path")));
                                           close(c);
                                       })));
            for (const std::string id : {"file.quit", "view.reset", "prim.hide"})
                (void)command(id, [this, id](Change& c) {
                    ran.push_back(id);
                    close(c);
                });
            (void)command("more.toggle", [this](Change& c) { c.set(more, !more.read()); });
            (void)command("more.close", [this](Change& c) { c.set(more, false); });
            (void)command("context.open", [this](Change& c) {
                if (!c.position()) return;
                c.set(at, *c.position());
                c.set(context, true);
            });
            (void)command("context.close", [this](Change& c) { c.set(context, false); });
        }
        void close(Change& c) {
            c.set(menu, std::string());
            c.set(submenus, std::vector<std::string>{});
            c.set(more, false);
            c.set(context, false);
        }
    };
    Run cpp(text, &host), view(text, nullptr);
    const auto open = [&](std::string path) { return CommandArguments{{"path", CommandValue(std::move(path))}}; };
    take(cpp.app.mount([&] {
        const auto shown = cpp.menu.read();
        const auto unit_key = cpp.unit.read();
        auto bar = MenuBar(
            "Application menu",
            {{"file",
              "File",
              "menu.file",
              {{.key = "recent",
                .label = "Open Recent",
                .action = "menu.recent",
                .items = {{.key = "a", .label = "a.usd", .action = "file.open", .arguments = open("a.usd")},
                          {.key = "b", .label = "b.usd", .action = "file.open", .arguments = open("b.usd")}}},
               {.key = "none", .label = "Templates", .action = "menu.recent", .disabled = true},
               {.separator = true},
               {.key = "quit",
                .label = "Quit",
                .action = "file.quit",
                .icon = std::string(tree_icon),
                .shortcut = "Ctrl+Q"}}},
             {"view",
              "View",
              "menu.view",
              {{.key = "reset", .label = "Reset", .action = "view.reset"},
               {.key = "grid", .label = "Grid", .action = "view.reset", .checked = true},
               {.key = "m", .label = "Meters", .action = "view.reset", .checked = unit_key == "m", .radio = true},
               {.key = "cm",
                .label = "Centimeters",
                .action = "view.reset",
                .checked = unit_key == "cm",
                .radio = true}}},
             {"help", "Help", "menu.view", {{.key = "about", .label = "About", .action = "view.reset"}}, true}},
            {.node = {.id = "menus", .classes = {"Bar"}},
             .open = shown.empty() ? std::nullopt : std::optional(shown),
             .submenus = cpp.submenus.read()});
        std::vector<Element> root{std::move(bar.bar)};
        for (auto& menu : bar.menus) root.push_back(std::move(menu));
        auto unit = ComboBox("Unit", bind(cpp.unit), {{.key = "m", .label = "m"}, {.key = "cm", .label = "cm"}},
                             bind(cpp.unit_open), {.node = {.id = "unit"}});
        root.push_back(Toolbar("Tools",
                               {Button("Reset", "view.reset").id("reset"), std::move(unit.field),
                                Button("More", "more.toggle").id("more")},
                               {.id = "tools"}));
        root.push_back(std::move(unit.list));
        const std::vector<MenuItem> items{
            {.key = "hide", .label = "Hide", .action = "prim.hide", .shortcut = "H", .checked = false},
            {.separator = true},
            {.key = "gone", .label = "Gone", .action = "prim.hide", .disabled = true}};
        root.push_back(Menu("More", "more", items,
                            {.node = {.id = "more-menu"}, .open = cpp.more.read(), .side = PopupSide::right, .gap = 6},
                            {.close = "more.close"}));
        root.push_back(
            Column({Text("Prim")},
                   {.id = "prim", .style = {.width = Dimension::points(120), .height = Dimension::points(60)}}));
        root.push_back(ContextMenu("Prim", "prim", cpp.at.read(), items,
                                   {.node = {.id = "prim-menu"}, .open = cpp.context.read()},
                                   {.close = "context.close", .open = "context.open"}));
        return Column(std::move(root)).id("root");
    }));
    const std::string source = R"view(
style Bar {
    part trigger { padding: 2 6 }
    part trigger_label { color: #FF0000 }
    part menu { min_width: 150 }
    part item { min_height: 26 }
    part marker { color: #FF0000 }
    part check { color: #FF0000 }
    part shortcut { color: #FF0000 }
    part separator { margin: 6 0 }
}
view Window {
    input menu: string
    input submenus: list<string>
    input more: bool
    input context: bool
    input at: data
    input files: list<string>
    input templates: list<string>
    input quit_icon: string
    binding unit: string
    binding unit_open: bool
    command menu.file
    command menu.view
    command menu.recent
    command file.open(path: string)
    command file.quit
    command view.reset
    command prim.hide
    command more.toggle
    command more.close
    command context.open
    command context.close
    Column {
        id: root
        MenuBar {
            id: menus
            label: "Application menu"
            style: Bar
            open: menu
            submenus: submenus
            MenuBarMenu {
                key: file
                label: "File"
                on activate: menu.file
                MenuItem {
                    key: recent
                    label: "Open Recent"
                    on activate: menu.recent
                    for file in files { MenuItem { key: file  label: file + ".usd"  on activate: file.open(path: file + ".usd") } }
                }
                MenuItem {
                    key: none
                    label: "Templates"
                    on activate: menu.recent
                    for file in templates { MenuItem { key: file  label: file  on activate: file.quit } }
                }
                if true { MenuSeparator { } }
                MenuItem { key: quit  label: "Quit"  icon: quit_icon  shortcut: "Ctrl+Q"  on activate: file.quit }
            }
            MenuBarMenu {
                key: view
                label: "View"
                on activate: menu.view
                MenuItem { key: reset  label: "Reset"  on activate: view.reset }
                MenuItem { key: grid  label: "Grid"  checked: true  on activate: view.reset }
                MenuItem { key: m  label: "Meters"  checked: unit == "m"  radio: true  on activate: view.reset }
                MenuItem { key: cm  label: "Centimeters"  checked: unit == "cm"  radio: true  on activate: view.reset }
            }
            MenuBarMenu {
                key: help
                label: "Help"
                disabled: true
                on activate: menu.view
                MenuItem { key: about  label: "About"  on activate: view.reset }
            }
        }
        Toolbar {
            id: tools
            label: "Tools"
            Button { id: reset  label: "Reset"  on activate: view.reset }
            ComboBox {
                id: unit
                label: "Unit"
                selected: bind(unit)
                open: bind(unit_open)
                Option { key: m  label: "m" }
                Option { key: cm  label: "cm" }
            }
            Button { id: more  label: "More"  on activate: more.toggle }
        }
        Menu {
            id: "more-menu"
            label: "More"
            anchor: more
            side: right
            distance: 6
            open: more
            on close: more.close
            MenuItem { key: hide  label: "Hide"  shortcut: "H"  checked: false  on activate: prim.hide }
            MenuSeparator { }
            MenuItem { key: gone  label: "Gone"  disabled: true  on activate: prim.hide }
        }
        Column { id: prim  width: 120  height: 60  Text { text: "Prim" } }
        ContextMenu {
            id: "prim-menu"
            label: "Prim"
            target: prim
            at: at
            open: context
            on close: context.close
            on open: context.open
            MenuItem { key: hide  label: "Hide"  shortcut: "H"  checked: false  on activate: prim.hide }
            MenuSeparator { }
            MenuItem { key: gone  label: "Gone"  disabled: true  on activate: prim.hide }
        }
    }
}
)view";
    (void)view.app.state("files", std::vector<std::string>{"a", "b"});
    (void)view.app.state("templates", std::vector<std::string>{});
    (void)view.app.state("quit_icon", std::string(tree_icon));
    const auto loaded = take(Runtime::load_view(source, "test.kumihimo"));
    const auto found = check_view(loaded);
    check(found.empty(), "check_view must accept the menus" + (found.empty() ? "" : ": " + found[0].message));
    take(view.app.mount(loaded));
    same(cpp.app, view.app, "Closed menus and a Toolbar must present alike");
    std::int64_t time = 0;
    const auto both = [&](auto event, CommandSource source, const char* message) {
        ++time;
        for (auto* run : {&cpp, &view}) (void)take(run->app.dispatch({std::chrono::microseconds(time), event}, source));
        same(cpp.app, view.app, message);
        check(cpp.app.focused() == view.app.focused() && cpp.ran == view.ran, message);
    };
    const auto keys = [&](auto event, const char* message) { both(event, CommandSource::keyboard, message); };
    const auto center = [&](std::string_view id) {
        const auto& elements = view.app.inspection().elements;
        const auto& box = elements[take(resolve_target(view.app.inspection(), AuthorIdTarget{std::string(id)})).index]
                              .geometry->border_box;
        return Point{box.origin.x + box.size.width / 2, box.origin.y + box.size.height / 2};
    };
    const auto click = [&](std::string_view id, const char* message) {
        const auto at = center(id);
        both(PointerMove{{1}, at}, CommandSource::pointer, message);
        both(PointerDown{{1}, at}, CommandSource::pointer, message);
        both(PointerUp{{1}, at}, CommandSource::pointer, message);
    };
    keys(KeyDown{Key::f10}, "F10 must enter the bar alike");
    check(view.app.focused() == "menus-file", "F10 must focus the first trigger");
    keys(Navigate{Direction::down}, "Down must open the menu alike");
    check(view.menu.read() == "file" && view.app.focused() == "menus-file-menu-item-recent",
          "Opening must set the host's open menu and focus its first item");
    keys(Navigate{Direction::right}, "Right must open the submenu alike");
    check(view.submenus.read() == std::vector<std::string>{"recent"}, "A submenu item must set the host's path");
    keys(Navigate{Direction::down}, "Down must move in the submenu alike");
    keys(Activate{}, "An item must run its command alike");
    check(view.ran == std::vector<std::string>{"open b.usd"} && view.menu.read().empty(),
          "A repeated item must request its command with its own arguments");
    click("menus-view", "A click must open a menu alike");
    check(view.menu.read() == "view", "A click must open the menu");
    click("menus-view-menu-item-reset", "A click on an item must run it alike");
    check(view.ran.back() == "view.reset" && view.menu.read().empty(), "A click must run the item's command");
    click("more", "A control in the Toolbar must open its Menu alike");
    check(view.more.read() && view.app.focused() == "more-menu-item-hide", "The Menu must open and take focus");
    keys(Cancel{}, "Cancel must close the Menu alike");
    check(!view.more.read() && view.app.focused() == "more", "The close command must close the Menu");
    keys(Navigate{Direction::left}, "The arrows must move within the Toolbar alike");
    check(view.app.focused() == "unit", "The Toolbar must be one Tab stop its controls share");
    keys(Activate{}, "A ComboBox in the Toolbar must open alike");
    check(view.unit_open.read(), "The ComboBox must open");
    keys(Cancel{}, "Its list must close alike");
    const auto at = center("prim");
    both(PointerDown{{1}, at, PointerButton::secondary}, CommandSource::pointer, "A secondary press must open alike");
    both(PointerUp{{1}, at, PointerButton::secondary}, CommandSource::pointer, "Its release must do nothing alike");
    check(view.context.read() && view.at.read() == at, "The open command must take the press's position");
    keys(Activate{}, "The ContextMenu's item must run alike");
    check(view.ran.back() == "prim.hide" && !view.context.read(), "The item must run its command");

    SchemaRun run;
    const auto scope = ViewScope().command("app.add", take(run.app.command(Command("app.add", "Add"))));
    const auto expect = [&](const std::string& body, std::string_view code, std::string_view covered) {
        const auto source = "view V { Column { id: root " + body + " } }";
        check(reports(load(source, scope), code, source, covered), "A view must report: " + body);
    };
    const std::string item = "MenuItem { key: a label: \"A\" on activate: app.add }";
    const std::string bar = "MenuBar { id: m label: \"M\" ";
    expect(item, "view_kind", item);
    expect("MenuBarMenu { }", "view_kind", "MenuBarMenu { }");
    expect("MenuSeparator { }", "view_kind", "MenuSeparator { }");
    expect(bar + item + " }", "view_kind", item);
    expect(bar + "MenuBarMenu { key: a label: \"A\" " + item + " } }", "view_property",
           "MenuBarMenu { key: a label: \"A\" " + item + " }");
    expect("Toolbar { label: \"T\" }", "view_property", "Toolbar { label: \"T\" }");
    expect("Toolbar { id: t label: \"\" }", "toolbar_label", "\"\"");
    const std::string menu = "Menu { id: m label: \"M\" anchor: root open: true on close: app.add ";
    expect(menu + "MenuItem { key: a label: \"A\" on activate: app.add " + item + " } }", "view_property", item);
    expect(menu + "MenuItem { key: a label: \"A\" radio: true on activate: app.add } }", "view_property",
           "MenuItem { key: a label: \"A\" radio: true on activate: app.add }");
    expect(menu + "MenuItem { key: a label: \"A\" checked: \"yes\" on activate: app.add } }", "view_value", "\"yes\"");
    expect(menu + "on open: app.add " + item + " }", "view_property", "on open: app.add");
    expect(menu + item + " MenuSeparator { key: b } }", "view_property", "key: b");
    expect(menu + item + " MenuSeparator { " + item + " } }", "view_property", item);
    const auto rooted = menu + item + " }";
    const auto alone = "view V { " + rooted + " }";
    check(reports(load(alone, scope), "view_property", alone, rooted), "A Menu must not be a view's root");
    const auto barred = bar + "MenuBarMenu { key: a label: \"A\" on activate: app.add " + item + " } }";
    const auto lone = "view V { " + barred + " }";
    check(reports(load(lone, scope), "view_property", lone, barred),
          "A MenuBar's menus must need a container beside it");
    take(run.app.command(
        Command("app.remove", "Remove").parameter({.name = "id", .type = CommandParameterType::string})));
    for (const std::string body :
         {std::string(
              "Menu { id: m label: \"M\" anchor: root open: on on close: app.remove(id: \"a\") MenuItem { key: a "
              "label: \"A\" on activate: app.press } }"),
          std::string("MenuBar { id: m label: \"M\" MenuBarMenu { key: a label: \"A\" on activate: app.remove(id: "
                      "\"a\") MenuItem { key: a label: \"A\" on activate: app.press } } }")})
        check(mentions(run.mount(in_view(body)).diagnostics, "view_value", "without arguments"),
              "A menu must reject a command given arguments: " + body);
}

// A replacement composes only what an Accordion and Tabs show: a problem host data brings to hidden content rejects the
// change that shows it, not the ones before, while mount and reload check the whole view. A component's Slot inside
// hidden content is placed all the same.
// A mounted view reuses what did not change between updates, and presents what a fresh mount of the same states
// presents, whatever changes, in any order, and after an update it rejects.
void reused_content() {
    PlaceholderTextShaper text;
    const std::string source = R"view(
import shader "sky.slang" as Sky
component Field {
    prop caption: string
    prop amount: binding<int>
    Row {
        id: field
        Text { text: caption + "!" }
        Slider { id: level  label: caption  value: bind(amount)  min: 0  max: 10 }
        Slot { }
    }
}
view V {
    Column {
        id: root
        Text { id: tick  text: "Tick " + tick }
        Text { id: name  text: name }
        Box { id: sky  width: 40  height: 10  background: Sky { fallback: #203040 } }
        Accordion {
            id: sections
            Section { key: list  label: "List"  expanded: bind(open)
                for row in rows { Text { key: row.name  text: row.name + tick } }
            }
            Section { key: fields  label: "Fields"  expanded: bind(more)
                Field { id: "one"  caption: name  amount: bind(count)  Text { text: "In " + tick } }
                Field { id: "two"  caption: "Two"  amount: bind(other)  Checkbox { id: flag  label: "Flag"  checked: bind(more) } }
            }
        }
        if more { Text { id: extra  text: "Extra" } } else { TextInput { id: draft  label: "Draft"  value: bind(draft) } }
        ComboBox { id: page  label: "Page"  selected: bind(page)  open: bind(listed)
            Option { key: one  label: "One" }
            Option { key: two  label: "Two" }
        }
        ColorPicker { id: tint  label: "Tint"  value: bind(tint)  open: bind(picking) }
        Row { id: colored  Slider { id: last  label: "Last"  value: bind(other)  min: 0  max: 10 } }
    }
}
)view";
    struct Values {
        std::string tick = "0", name = "Mesh", page = "one";
        bool open = true, more = true, listed = false, picking = false;
        int count = 3, other = 5;
        HsvColor tint{.2, .5, .5};
        TextEditState draft = take(make_text_edit_state(1, "Text"));
        std::vector<ViewRecord> rows{{{"name", std::string("A")}}, {{"name", std::string("B")}}};
    };
    struct Run {
        Runtime app;
        bool shaders = true;
        Signal<std::string> tick, name, page;
        Signal<bool> open, more, listed, picking;
        Signal<int> count, other;
        Signal<HsvColor> tint;
        Signal<TextEditState> draft;
        Signal<std::vector<ViewRecord>> rows;
        Run(PlaceholderTextShaper& text, const Values& from)
            : app({.viewport = {400, 900}, .text = &text}), tick(app.state("tick", from.tick)),
              name(app.state("name", from.name)), page(app.state("page", from.page)),
              open(app.state("open", from.open)), more(app.state("more", from.more)),
              listed(app.state("listed", from.listed)), picking(app.state("picking", from.picking)),
              count(app.state("count", from.count)), other(app.state("other", from.other)),
              tint(app.state("tint", from.tint)), draft(app.state("draft", from.draft)),
              rows(app.state("rows", from.rows)) {
            app.view_shaders([this](std::string_view file) -> std::optional<ViewShader> {
                if (!shaders) return std::nullopt;
                return ViewShader{std::string(file), {}};
            });
        }
        Values values() const {
            return {tick.read(),    name.read(),  page.read(),  open.read(), more.read(),  listed.read(),
                    picking.read(), count.read(), other.read(), tint.read(), draft.read(), rows.read()};
        }
    };
    const auto view = take(Runtime::load_view(source, "reused.kumihimo"));
    Run run(text, Values{});
    take(run.app.mount(view));
    const auto matches = [&](const std::string& what) {
        Run fresh(text, run.values());
        take(fresh.app.mount(view));
        check(run.app.presentation().tree.document() == fresh.app.presentation().tree.document() &&
                  run.app.inspection().elements == fresh.app.inspection().elements,
              "An update must present what a fresh mount presents after " + what);
    };
    const auto set = [&](const std::string& what, auto& state, auto value) {
        take(run.app.update([&](Change& change) { change.set(state, value); }));
        matches(what);
    };
    const std::vector<ViewRecord> longer{{{"name", std::string("C")}}, {{"name", std::string("A")}}};
    const std::vector<ViewRecord> bad{{{"title", std::string("C")}}};
    matches("mounting");
    for (int round = 0; round < 2; ++round) {
        const auto at = std::to_string(round);
        set("a text changes", run.tick, "1" + at);
        set("a bound text and a prop change", run.name, "Cube" + at);
        set("a Slider's state changes", run.count, 4 + round);
        set("a state two controls bind changes", run.other, 6 + round);
        check(!run.app.update([&](Change& change) {
            change.set(run.rows, bad);
            change.set(run.other, 1);
        }) && run.other.read() == 6 + round,
              "A wrong record must reject the update");
        matches("an update is rejected");
        set("the list changes", run.rows, longer);
        set("a section closes", run.open, false);
        set("a list changes in a closed section", run.rows, std::vector<ViewRecord>{{{"name", std::string("D")}}});
        set("a section opens", run.open, true);
        set("a branch changes and elements move", run.more, round == 1);
        set("a color changes", run.tint, HsvColor{.1f * static_cast<float>(round + 1), .5f, .5f});
        set("a draft changes", run.draft, take(make_text_edit_state(1, "Draft" + at)));
        set("a choice changes", run.page, std::string(round ? "one" : "two"));
        set("a later text changes", run.tick, "2" + at);
    }
    run.shaders = false;
    check(!run.app.update([&](Change& change) { change.set(run.tick, std::string("3")); }),
          "What the host's shaders answer must be asked in every update");
    run.shaders = true;
    set("the host's shaders return", run.tick, std::string("4"));
}

void hidden_content() {
    PlaceholderTextShaper text;
    const std::vector<ViewRecord> good{{{"name", std::string("Mesh")}}}, bad{{{"title", std::string("Mesh")}}};
    const std::string source = R"view(
component Folded {
    prop open: binding<bool>
    Accordion {
        id: fold
        Section { key: body  label: "Body"  expanded: bind(open)  Slot { }  Slot { name: extra } }
    }
}
view V {
    Column {
        id: root
        Text { text: "Tick " + tick }
        Accordion {
            id: sections
            Section { key: list  label: "List"  expanded: bind(open)  for row in rows { Text { key: row.name  text: row.name } } }
        }
        Tabs {
            id: pages
            label: "Pages"
            selected: bind(page)
            Tab { key: one  label: "One"  Text { id: first  text: "First" } }
            Tab { key: two  label: "Two"  for row in pages_rows { Text { key: row.name  id: second  text: row.name } } }
        }
        Folded { id: "folded"  open: bind(folded)  Text { id: slotted  text: "In" }  slot extra { Text { id: more  text: "More" } } }
    }
}
)view";
    struct Run {
        Runtime app;
        Signal<bool> open = app.state("open", false), folded = app.state("folded", false);
        Signal<std::string> page = app.state("page", std::string("one")), tick = app.state("tick", std::string("0"));
        Signal<std::vector<ViewRecord>> rows, pages_rows;
        Run(PlaceholderTextShaper& text, const std::vector<ViewRecord>& records)
            : app({.viewport = {320, 480}, .text = &text}), rows(app.state("rows", records)),
              pages_rows(app.state("pages_rows", records)) {}
        bool shows(std::string_view id) const {
            return resolve_target(app.inspection(), AuthorIdTarget{std::string(id)}).value.has_value();
        }
    };
    const auto view = take(Runtime::load_view(source, "hidden.kumihimo"));
    Run unmounted(text, bad);
    check(has(unmounted.app.mount(view).diagnostics, "view_name", ""), "Mount must check hidden content");

    Run run(text, good);
    take(run.app.mount(view));
    check(!run.shows("slotted") && run.shows("first") && !run.shows("second"),
          "Collapsed and unselected content must not show");
    take(run.app.update([&](Change& change) {
        change.set(run.rows, bad);
        change.set(run.pages_rows, bad);
        change.set(run.tick, std::string("1"));
    }));
    check(run.tick.read() == "1", "A problem in hidden content must not reject a change that leaves it hidden");
    check(!run.app.reload(view), "Reload must check hidden content");
    check(!run.app.update([&](Change& change) { change.set(run.open, true); }) && !run.open.read(),
          "Expanding a Section must check its content and restore the state it rejects");
    check(!run.app.update([&](Change& change) { change.set(run.page, std::string("two")); }) &&
              run.page.read() == "one",
          "Selecting a Tab must check its content and restore the state it rejects");
    take(run.app.update([&](Change& change) {
        change.set(run.rows, good);
        change.set(run.pages_rows, good);
        change.set(run.open, true);
        change.set(run.page, std::string("two"));
        change.set(run.folded, true);
    }));
    check(run.shows("second") && !run.shows("first") && run.shows("sections-panel-list"),
          "Content must compose from the present data when it shows");
    const auto shown = [&](std::string_view part) {
        const auto& elements = run.app.inspection().elements;
        return std::any_of(elements.begin(), elements.end(),
                           [&](const auto& element) { return element.id && element.id->ends_with(part); });
    };
    check(shown("slotted") && shown("more"), "An expanded Section must place its component's Slots");
}

// A Grid written in a view presents what the same C++ Grid presents: records repeated into a content-sized label
// column beside a fractional value column, sized to the widest label, with explicit cells and spans.
void grid_parity() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {360, 200}, .text = &text}), view({.viewport = {360, 200}, .text = &text});
    const std::vector<std::pair<std::string, std::string>> stats{
        {"Frame", "16.7 ms"}, {"Draw calls", "412"}, {"Shadow views", "4"}};
    std::vector<Element> cells;
    for (const auto& [label, value] : stats) {
        cells.push_back(Text(label).id("label-" + label));
        cells.push_back(Text(value).id("value-" + label));
    }
    Props footer{.id = "footer"};
    footer.style.grid_column_span = 2;
    footer.style.grid_horizontal = Align::center;
    cells.push_back(Text("Session 3", footer));
    Props grid{.id = "stats"};
    grid.style.grid_columns = std::vector<GridTrack>{GridTrack{}, GridTrack::fraction(1)};
    grid.style.grid_auto_rows = GridTrack{};
    grid.style.column_gap = 12.f;
    grid.style.row_gap = 4.f;
    take(cpp.mount(Column({Grid(std::move(cells), std::move(grid))}).id("root")));
    std::vector<ViewRecord> records;
    for (const auto& [label, value] : stats) records.push_back({{"label", label}, {"value", value}});
    (void)view.state("stats", records);
    take(view.mount(take(Runtime::load_view(R"view(
view Telemetry {
    Column {
        id: root
        Grid {
            id: stats
            grid_columns: auto 1fr
            grid_auto_rows: auto
            column_gap: 12
            row_gap: 4
            for stat in stats {
                Text { key: stat.label id: "label-" + stat.label text: stat.label }
                Text { key: stat.label + "-value" id: "value-" + stat.label text: stat.value }
            }
            Text { id: footer text: "Session 3" grid_column_span: 2 grid_horizontal: center }
        }
    }
}
)view",
                                            "telemetry.kumihimo"))));
    same(cpp, view, "A view's Grid must present what the C++ Grid presents");
    const auto& elements = view.inspection().elements;
    const auto rect = [&](std::string_view id) {
        return elements[take(resolve_target(view.inspection(), AuthorIdTarget{std::string(id)})).index]
            .geometry->border_box;
    };
    const auto widest = std::max(
        {rect("label-Frame").size.width, rect("label-Draw calls").size.width, rect("label-Shadow views").size.width});
    check(rect("label-Frame").size.width == widest &&
              rect("value-Frame").origin.x == rect("label-Frame").origin.x + widest + 12,
          "The label column must fit its widest label");

    // Explicit cells and track lists of plain numbers, a bare auto and fr shares compose; bad tracks are located.
    Runtime cells_view({.viewport = {360, 200}, .text = &text});
    take(cells_view.mount(take(Runtime::load_view(R"view(
view Cells {
    Grid {
        id: g
        grid_columns: 40 2fr 1fr
        grid_rows: auto
        grid_auto_flow: dense
        Text { id: last text: "L" grid_column: 2 grid_row: 0 }
        Text { id: first text: "F" }
    }
}
)view",
                                                  "cells.kumihimo"))));
    const auto cell = [&](std::string_view id) {
        return cells_view.inspection()
            .elements[take(resolve_target(cells_view.inspection(), AuthorIdTarget{std::string(id)})).index]
            .geometry->border_box;
    };
    check(cell("first").origin.x == 0 && cell("first").size.width == 40 &&
              cell("last").origin.x > cell("first").origin.x,
          "Explicit cells and points tracks must place children");
    const std::string zero = R"(view V { Grid { grid_columns: auto 0fr } })";
    check(reports(load(zero), "view_value", zero, "0fr"), "A zero fr share must be located");
    const std::string stray = R"(view V { Column { gap: 1fr } })";
    check(!load(stray), "An fr outside Grid tracks must be rejected");
    const std::string span = R"(view V { Grid { columns: auto Text { text: "T" grid_column_span: 0 } } })";
    check(reports(load(span), "view_value", span, "0"), "A zero span must be located");
}

// A Stack written in a view presents what the same C++ Stack presents: a toolbar over a scene, the toolbar taking the
// pointer where it lies and the scene everywhere else.
void stack_parity() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {360, 200}, .text = &text}), view({.viewport = {360, 200}, .text = &text});
    std::vector<std::string> pressed;
    const auto scene = [&] { return Command("app.scene", "Scene").run([&](Change&) { pressed.push_back("scene"); }); };
    const auto tool = [&] { return Command("app.tool", "Tool").run([&](Change&) { pressed.push_back("tool"); }); };
    const auto scene_handle = take(cpp.command(scene()));
    const auto tool_handle = take(cpp.command(tool()));
    (void)take(view.command(scene()));
    (void)take(view.command(tool()));
    Props toolbar{.id = "toolbar"};
    toolbar.style.stack_horizontal = Align::start;
    toolbar.style.stack_vertical = Align::start;
    toolbar.style.direction = FlexDirection::row;
    toolbar.style.padding = Edges{4, 4, 4, 4};
    take(cpp.mount(
        Stack({Button("Scene", scene_handle).id("scene"), Row({Button("Orbit", tool_handle).id("orbit")}, toolbar)})
            .id("viewport")));
    take(view.mount(take(Runtime::load_view(R"view(
view Viewport {
    Stack {
        id: viewport
        Button { id: scene label: "Scene" on activate: app.scene }
        Row {
            id: toolbar
            stack_horizontal: start
            stack_vertical: start
            padding: 4
            Button { id: orbit label: "Orbit" on activate: app.tool }
        }
    }
}
)view",
                                            "viewport.kumihimo"))));
    same(cpp, view, "A view's Stack must present what the C++ Stack presents");
    std::int64_t time = 0;
    const auto click = [&](Runtime& app, Point at) {
        (void)take(app.dispatch({std::chrono::microseconds(++time), PointerDown{{1}, at}}, CommandSource::pointer));
        (void)take(app.dispatch({std::chrono::microseconds(++time), PointerUp{{1}, at}}, CommandSource::pointer));
    };
    const auto center = [&](std::string_view id) {
        const auto box = view.inspection()
                             .elements[take(resolve_target(view.inspection(), AuthorIdTarget{std::string(id)})).index]
                             .geometry->border_box;
        return Point{box.origin.x + box.size.width / 2, box.origin.y + box.size.height / 2};
    };
    click(view, center("orbit"));
    click(view, {300, 160});
    click(cpp, center("orbit"));
    click(cpp, {300, 160});
    check((pressed == std::vector<std::string>{"tool", "scene", "tool", "scene"}),
          "The toolbar must take the pointer over the scene, and the scene everywhere else");
}

// A striped Table written in a view over records presents what the same striped C++ Table presents, with header
// columns sized by their declarations, and follows its records when they change each frame.
// A Table whose `selected` is bound selects the row a press or a key activates, whatever text its key is, in C++ and
// in a view alike, and shows none while the state holds no row's key.
void selectable_table() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {420, 240}, .text = &text}), view({.viewport = {420, 240}, .text = &text});
    const auto joint = [](std::string path, double depth) {
        return ViewRecord{{"path", std::move(path)}, {"depth", depth}};
    };
    const std::vector<ViewRecord> rig{joint("Hips", 0), joint("Hips/Spine 1", 1), joint("Hips/左足", 1)};
    const auto rows_of = [](const std::vector<ViewRecord>& records) {
        std::vector<TableRow> rows;
        for (const auto& record : records)
            rows.push_back(
                {std::get<std::string>(record.at("path")),
                 {std::get<std::string>(record.at("path")), format_number(std::get<double>(record.at("depth")))}});
        return rows;
    };
    const auto shown = cpp.state("shown", rig);
    const auto cpp_chosen = cpp.state("joint", std::string{});
    take(cpp.mount([&] {
        return Column({Table("Joints", bind(cpp_chosen), {{"path", "Joint"}, {"depth", "Depth", GridTrack::points(60)}},
                             rows_of(shown.read()), {.node = {.id = "joints"}})})
            .id("root");
    }));
    const auto joints = view.state("joints", rig);
    const auto chosen = view.state("joint", std::string{});
    take(view.mount(take(Runtime::load_view(R"view(
view Rig {
    Column {
        id: root
        Table {
            id: joints
            label: "Joints"
            rows: joints
            row_key: path
            selected: bind(joint)
            TableColumn { key: path label: "Joint" }
            TableColumn { key: depth label: "Depth" width: 60 }
        }
    }
}
)view",
                                            "rig.kumihimo"))));
    same(cpp, view, "A view's selectable Table must present what the C++ one presents");
    const auto selected = [&](std::string_view key) {
        return take(view.semantic("joints-item-" + std::string(key))).selected == true;
    };
    check(!selected("Hips") && !selected("Hips/Spine 1"), "An empty state must select no row");
    const auto box = [&](std::string_view id) {
        return view.inspection()
            .elements[take(resolve_target(view.inspection(), AuthorIdTarget{std::string(id)})).index]
            .geometry->border_box;
    };
    // The cells line up under their headers, without the space a TreeTable's disclosure takes.
    check(box("joints-label-Hips").origin.x == box("joints-column-path").origin.x + 8,
          "A selectable Table's first cell must start where a plain Table's does");

    std::int64_t time = 0;
    const auto send = [&](Runtime& app, auto data, CommandSource source) {
        (void)take(app.dispatch({std::chrono::microseconds(++time), data}, source));
    };
    const auto spine = box(table_cell_id("joints", "Hips/Spine 1", "depth"));
    const Point middle{spine.origin.x + spine.size.width / 2, spine.origin.y + spine.size.height / 2};
    for (auto* app : {&cpp, &view}) {
        send(*app, PointerDown{{1}, middle}, CommandSource::pointer);
        send(*app, PointerUp{{1}, middle}, CommandSource::pointer);
    }
    check(chosen.read() == "Hips/Spine 1" && cpp_chosen.read() == "Hips/Spine 1" && selected("Hips/Spine 1") &&
              !selected("Hips"),
          "A press on any cell must select its row by a key that is no command segment");
    same(cpp, view, "Both Tables must show the pressed row alike");
    for (auto* app : {&cpp, &view}) {
        send(*app, Navigate{Direction::down, false}, CommandSource::keyboard);
        send(*app, Activate{}, CommandSource::keyboard);
    }
    check(chosen.read() == "Hips/左足" && cpp_chosen.read() == "Hips/左足" && selected("Hips/左足"),
          "The arrow keys and Activate must select the next row");
    (void)take(view.invoke("state.joint", {{"key", CommandValue(std::string("Hips"))}}));
    check(chosen.read() == "Hips" && selected("Hips") && !view.invoke("state.joint"),
          "The generated command must take the key by name and need one");

    // The selected row leaves with its key still in the state, and shows again when it is back.
    (void)take(view.update([&](Change& change) { change.set(joints, std::vector<ViewRecord>{rig[1]}); }));
    check(chosen.read() == "Hips" && !selected("Hips/Spine 1"), "Rows without the selected key must select none");
    (void)take(view.update([&](Change& change) { change.set(joints, rig); }));
    check(selected("Hips"), "A selected row that comes back must show as selected");

    const std::string source = R"(view V { input rows: list<record>  binding on: bool
        Table { id: t label: "T" rows: rows row_key: a selected: bind(on) TableColumn { key: a label: "A" } } })";
    check(!check_view(take(LoadedView::parse(source, "test.kumihimo"))).empty(),
          "A Table's `selected` must take a string state only");
}

void table_parity() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {420, 200}, .text = &text}), view({.viewport = {420, 200}, .text = &text});
    const auto upload = [](std::string kind, double frame, std::string session) {
        return ViewRecord{{"kind", std::move(kind)}, {"frame", frame}, {"session", std::move(session)}};
    };
    const std::vector<ViewRecord> first{upload("mesh", 120, "a"), upload("texture", 118.5, "a")};
    const std::vector<ViewRecord> second{upload("texture", 121, "b"), upload("mesh", 121, "b"),
                                         upload("skin", 121, "b")};
    const auto rows_of = [](const std::vector<ViewRecord>& records) {
        std::vector<TableRow> rows;
        for (const auto& record : records)
            rows.push_back(
                {std::get<std::string>(record.at("kind")),
                 {std::get<std::string>(record.at("kind")), format_number(std::get<double>(record.at("frame"))),
                  std::get<std::string>(record.at("session"))}});
        return rows;
    };
    const auto shown = cpp.state("shown", first);
    take(cpp.mount([&] {
        return Column({Table("Uploads",
                             {{"kind", "Kind", GridTrack::fraction(2)},
                              {"frame", "Last frame", GridTrack::points(90)},
                              {"session", "Session", GridTrack::fraction(1)}},
                             rows_of(shown.read()), {.node = {.id = "uploads"}, .striped = true})})
            .id("root");
    }));
    const auto uploads = view.state("upload_rows", first);
    take(view.mount(take(Runtime::load_view(R"view(
view Uploads {
    Column {
        id: root
        Table {
            id: uploads
            label: "Uploads"
            rows: upload_rows
            row_key: kind
            striped: true
            TableColumn { key: kind label: "Kind" width: 2fr }
            TableColumn { key: frame label: "Last frame" width: 90 }
            TableColumn { key: session label: "Session" }
        }
    }
}
)view",
                                            "uploads.kumihimo"))));
    same(cpp, view, "A view's striped Table must present what the striped C++ Table presents");
    (void)take(cpp.update([&](Change& change) { change.set(shown, second); }));
    (void)take(view.update([&](Change& change) { change.set(uploads, second); }));
    same(cpp, view, "A view's Table must follow its records alike");
    check(take(view.semantic(table_cell_id("uploads", "skin", "frame"))).value == "121",
          "A number field must show in its shortest decimal form");

    const auto scope =
        ViewScope()
            .list("upload_rows",
                  Value<std::vector<ViewRecord>>(std::vector<ViewRecord>{{{"kind", std::string("mesh")}}}))
            .list("names", Value<std::vector<std::string>>(std::vector<std::string>{"a"}));
    const std::string missing =
        R"(view V { Table { id: t label: "T" rows: upload_rows row_key: kind TableColumn { key: frame label: "F" } } })";
    check(reports(load(missing, scope), "view_value", missing, "upload_rows"),
          "A record without a column's field must be located at `rows`");
    const std::string strings =
        R"(view V { Table { id: t label: "T" rows: names row_key: kind TableColumn { key: kind label: "K" } } })";
    check(reports(load(strings, scope), "view_name", strings, "names"), "A list of strings must not be a Table's rows");
    const std::string automatic =
        R"(view V { Table { id: t label: "T" rows: upload_rows row_key: kind TableColumn { key: kind label: "K" width: auto } } })";
    check(reports(load(automatic, scope), "view_value", automatic, "auto"),
          "A content-sized TableColumn must be located, as every row shares its tracks");
    const std::string stray = R"(view V { Column { TableColumn { key: k label: "K" } } })";
    check(reports(load(stray, scope), "view_kind", stray, R"(TableColumn { key: k label: "K" })"),
          "A TableColumn outside a Table must be located");

    // A named style restyles the generated header and cells through part blocks, replacing the header's default.
    Runtime dark({.viewport = {320, 240}, .text = &text});
    (void)dark.state("upload_rows", first);
    take(dark.mount(take(Runtime::load_view(R"view(
style Dark {
    part header { background: #202020  color: #E0E0E0 }
    part cell { color: #E0E0E0 }
}
view Uploads {
    Table { id: uploads label: "Uploads" style: Dark rows: upload_rows row_key: kind
        TableColumn { key: kind label: "Kind" }
        TableColumn { key: session label: "Session" width: 40 }
    }
}
)view",
                                            "dark.kumihimo"))));
    const auto presented = dark.presentation();
    const auto style_of = [&](std::string_view id) { return presented.styles[presented.tree.find(id)->index]; };
    const auto near = [](Color a, Color b) {
        return std::abs(a.r - b.r) < 1e-3f && std::abs(a.g - b.g) < 1e-3f && std::abs(a.b - b.b) < 1e-3f &&
               std::abs(a.a - b.a) < 1e-3f;
    };
    const Color panel{0x20 / 255.f, 0x20 / 255.f, 0x20 / 255.f, 1}, ink{0xE0 / 255.f, 0xE0 / 255.f, 0xE0 / 255.f, 1};
    check(near(style_of("uploads-column-session").background, panel) &&
              near(style_of("uploads-column-session").color, ink) &&
              near(style_of(table_cell_id("uploads", "mesh", "session")).color, ink),
          "A style's part blocks must restyle a view Table's headers and cells");
}

// A view's Table over the host's SharedRows presents what the C++ Table given the same rows presents, as its rows
// change, scroll and select, and takes no `row_key`, which only records need.
void table_host_rows() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {300, 200}, .text = &text}), view({.viewport = {300, 200}, .text = &text});
    std::vector<TableRow> rows;
    for (int i = 0; i < 400; ++i)
        rows.push_back({"/prim." + std::to_string(i), {"property " + std::to_string(i), std::to_string(i)}});
    const auto shared = share_rows(rows);
    const auto cpp_rows = cpp.state("properties", shared), view_rows = view.state("properties", shared);
    const auto cpp_chosen = cpp.state("chosen", std::string("/prim.1")),
               view_chosen = view.state("chosen", std::string("/prim.1"));
    take(cpp.mount([&] {
        return Column({Table("Properties", bind(cpp_chosen),
                             {{"name", "Name", GridTrack::fraction(2)}, {"value", "Value", GridTrack::points(90)}},
                             cpp_rows.read(),
                             {.node = {.id = "properties", .style = {.height = Dimension::points(160)}},
                              .virtual_rows = VirtualRows{cpp.virtual_layout("properties"), 24, 2}})})
            .id("root");
    }));
    const auto source = take(Runtime::load_view(R"view(
view Properties {
    input properties: data
    binding chosen: string
    Column {
        id: root
        Table {
            id: properties
            label: "Properties"
            rows: properties
            selected: bind(chosen)
            virtual_rows: true
            height: 160
            TableColumn { key: name label: "Name" width: 2fr }
            TableColumn { key: value label: "Value" width: 90 }
        }
    }
}
)view",
                                                "properties.kumihimo"));
    check(check_view(source).empty(), "A Table over host rows must pass the check without a host");
    take(view.mount(source));
    same(cpp, view, "A view's Table must present the host's rows as the C++ Table does");
    rows[2].cells[1] = "changed";
    const auto changed = share_rows(rows);
    (void)take(cpp.update([&](Change& change) { change.set(cpp_rows, changed); }));
    (void)take(view.update([&](Change& change) { change.set(view_rows, changed); }));
    same(cpp, view, "A view's Table must follow the host's rows alike");
    check(take(view.semantic(table_cell_id("properties", "/prim.2", "value"))).value == "changed",
          "A new value among the host's rows must show");
    for (auto* app : {&cpp, &view}) {
        (void)take(app->update([](Change& change) {
            change.reveal_item("properties", "/prim.300");
            change.focus("properties-item-/prim.300");
        }));
        (void)take(app->dispatch({std::chrono::microseconds{1}, Activate{}}, CommandSource::keyboard));
    }
    check(view_chosen.read() == "/prim.300", "A host row must select through the binding");
    same(cpp, view, "A view's Table must scroll to and select a host row alike");

    const auto scope =
        ViewScope()
            .data("properties", Value<SharedRows<TableRow>>(share_rows(std::vector<TableRow>{{"a", {"A"}}})))
            .data("other", Value<int>(1))
            .list("records", Value<std::vector<ViewRecord>>(std::vector<ViewRecord>{{{"name", std::string("a")}}}));
    const auto table = [](const std::string& body) {
        return "view V { Table { id: t label: \"T\" " + body + " TableColumn { key: name label: \"N\" } } }";
    };
    check(load(table("rows: properties"), scope).diagnostics.empty(), "Host rows must need no other property");
    const std::tuple<std::string, const char*, const char*> rejected[] = {
        {"rows: other", "view_name", "other"},
        {"rows: absent", "view_name", "absent"},
        {"rows: properties row_key: name", "view_property", "row_key: name"},
    };
    for (const auto& [body, code, at] : rejected)
        check(reports(load(table(body), scope), code, table(body), at), ("Not reported: " + body).c_str());
    const auto keyless = load(table("rows: records"), scope);
    check(!keyless.diagnostics.empty() && keyless.diagnostics.front().code == "view_property",
          "Records without `row_key` must be reported");
}

// A ColorPicker written in a view presents what the same bound C++ ColorPicker presents. In a short scrolling
// inspector its panel, composed under the root, opens past the scroll view's edge; a key on the area and a press on
// the hue strip there set the same color in both, and Escape closes the panel through the open state.
void color_picker_parity() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {320, 320}, .text = &text}), view({.viewport = {320, 320}, .text = &text});
    const auto color = cpp.state("background", HsvColor{210, 0.4, 0.6});
    const auto open = cpp.state("background_open", false);
    take(cpp.mount([&] {
        auto parts = ColorPicker("Background", bind(color), bind(open), {.node = {.id = "background"}});
        return Column({ScrollView({Text("Scene").id("heading"), std::move(parts.field), std::move(parts.panel)})
                           .id("inspector")
                           .height(60)})
            .id("root");
    }));
    const auto background = view.state("background", HsvColor{210, 0.4, 0.6});
    const auto shown = view.state("background_open", false);
    take(view.mount(take(Runtime::load_view(R"view(
view Inspector {
    binding background: color
    binding background_open: bool
    Column {
        id: root
        ScrollView {
            id: inspector
            height: 60
            Text { id: heading text: "Scene" }
            ColorPicker { id: background label: "Background" value: bind(background) open: bind(background_open) }
        }
    }
}
)view",
                                            "inspector.kumihimo"))));
    same(cpp, view, "A view's ColorPicker must present what the bound C++ ColorPicker presents");
    std::int64_t time = 0;
    const auto send = [&](Runtime& app, auto data, CommandSource source) {
        return take(app.dispatch({std::chrono::microseconds(++time), data}, source));
    };
    const auto box = [](const Runtime& app, std::string_view id) {
        return app.inspection()
            .elements[take(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)})).index]
            .geometry->border_box;
    };
    const auto click = [&](Runtime& app, std::string_view id) {
        const auto at = box(app, id);
        const Point middle{at.origin.x + at.size.width / 2, at.origin.y + at.size.height / 2};
        (void)send(app, PointerDown{{1}, middle}, CommandSource::pointer);
        (void)send(app, PointerUp{{1}, middle}, CommandSource::pointer);
    };
    for (auto* app : {&cpp, &view}) click(*app, "background");
    check(open.read() && shown.read() && view.focused() == "background-area",
          "The trigger must open the panel through the open state and focus the area");
    same(cpp, view, "A view's open ColorPicker must present what the C++ one presents");
    const auto inspector = box(view, "inspector");
    const auto hue = box(view, "background-hue");
    check(hue.origin.y > inspector.origin.y + inspector.size.height,
          "The panel must open past the scroll view's edge, unclipped");
    const auto& elements = view.inspection().elements;
    const auto panel = take(resolve_target(view.inspection(), AuthorIdTarget{"background-panel"})).index;
    check(elements[panel].parent == take(resolve_target(view.inspection(), AuthorIdTarget{"inspector"})).index,
          "The view composes the panel beside its trigger, inside the scroll view");
    for (auto* app : {&cpp, &view}) (void)send(*app, KeyDown{Key::right}, CommandSource::keyboard);
    check(background.read() == HsvColor{210, 0.45, 0.6} && color.read() == background.read(),
          "A key on the area must set the bound color alike");
    for (auto* app : {&cpp, &view}) click(*app, "background-hue");
    check(std::abs(background.read().hue - 180) < 2 && color.read() == background.read(),
          "A press on the hue strip must set the bound color under the pointer alike");
    same(cpp, view, "A view's ColorPicker must present the picked color alike");
    for (auto* app : {&cpp, &view}) (void)send(*app, KeyDown{Key::escape}, CommandSource::keyboard);
    check(!open.read() && !shown.read() && view.focused() == "background",
          "Escape must close the panel through the open state and focus the trigger");
    same(cpp, view, "A view's closed ColorPicker must present what the C++ one presents");

    const auto scope = ViewScope()
                           .state("tint", cpp.state("tint", HsvColor{}))
                           .state("name", cpp.state("name", std::string("a")))
                           .state("on", cpp.state("on", false));
    const std::string named =
        R"(view V { Column { ColorPicker { id: c label: "C" value: bind(name) open: bind(on) } } })";
    check(reports(load(named, scope), "view_name", named, "bind(name)"),
          "A string state must not be a ColorPicker's value");
    const std::string read = R"(view V { Column { Text { text: tint } } })";
    check(reports(load(read, scope), "view_name", read, "tint"), "A color state must not be read as a text");
    const std::string bare = R"(view V { ColorPicker { id: c label: "C" value: bind(tint) open: bind(on) } })";
    check(reports(load(bare, scope), "view_property", bare,
                  R"(ColorPicker { id: c label: "C" value: bind(tint) open: bind(on) })"),
          "A ColorPicker's panel must need a root that holds children");
}

// An element the host composes in C++ stands in a view as it does in a C++ composition: a tree with virtual rows in a
// pane, which reads its layout, scrolls, focuses and requests its commands alike.
void host_elements() {
    PlaceholderTextShaper text;
    struct Panel {
        Runtime app;
        Signal<float> width = app.state("width", 160.0f);
        std::string chosen = "k3";
        int composed = 0;
        std::int64_t time = 0;
        explicit Panel(TextShaper& text) : app({.viewport = {400, 240}, .text = &text}) {
            (void)take(app.command(Command("prims.select", "Select").run([this](Change&) { chosen = "k4"; })));
        }
        Element prims() {
            ++composed;
            std::vector<TreeItem> rows;
            for (int i = 0; i < 200; ++i)
                rows.push_back({.key = "k" + std::to_string(i), .label = "Prim", .action = "prims.select"});
            return TreeView("Prims", chosen, std::move(rows),
                            {.node = {.id = "prims", .classes = {"Outline"}, .style = {.grow = 1.f}},
                             .virtual_rows = VirtualRows{app.virtual_layout("prims"), 20}});
        }
        void click(std::string_view id) {
            const auto box =
                app.inspection()
                    .elements[take(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)})).index]
                    .geometry->border_box;
            const Point at{box.origin.x + 30, box.origin.y + box.size.height / 2};
            (void)take(app.dispatch({std::chrono::microseconds(++time), PointerDown{{1}, at}}, CommandSource::pointer));
            (void)take(app.dispatch({std::chrono::microseconds(++time), PointerUp{{1}, at}}, CommandSource::pointer));
        }
    };
    Panel cpp(text), view(text);
    take(cpp.app.mount([&] {
        return Column({Text("Stage"), HorizontalSplitPane(cpp.prims(), Column({Text("Viewport")}), bind(cpp.width),
                                                          {.node = {.id = "panes"}})
                                          .height(200)})
            .id("root");
    }));
    const std::string source = R"view(
view Window {
    input prims: element
    binding width: float
    Column {
        id: root
        Text { text: "Stage" }
        HorizontalSplitPane {
            id: panes
            height: 200
            size: bind(width)
            HostElement { element: prims }
            Column { Text { text: "Viewport" } }
        }
    }
}
)view";
    auto loaded = take(Runtime::load_view(source, "test.kumihimo"));
    check(check_view(loaded).empty(), "A declared host element must pass the check without a host");
    check(reports(view.app.mount(loaded), "view_interface", source, "input prims: element"),
          "A host element the host does not supply must be reported at its declaration");
    loaded.element("prims", [&] { return view.prims(); });
    take(view.app.mount(loaded));
    same(cpp.app, view.app, "A host element must present in a view what it presents in a C++ composition");
    for (auto* run : {&cpp, &view}) {
        run->click("prims-item-k4");
        check(run->app.focused() == "prims-item-k4" && run->chosen == "k4",
              "A press in the element must focus it and request its command");
    }
    same(cpp.app, view.app, "A host element must follow its commands alike");
    for (auto* run : {&cpp, &view})
        (void)take(
            run->app.dispatch({std::chrono::microseconds(++run->time), KeyDown{Key::end}}, CommandSource::keyboard));
    check(view.app.focused() == "prims-item-k199", "The element must realize and focus rows beyond the viewport");
    same(cpp.app, view.app, "A host element must read the runtime's layout alike");

    // Host data the element reads can change without the runtime knowing, so an update that sets nothing new still
    // composes it, as it does for a composition function.
    view.chosen = "k199";
    const auto before = view.composed;
    const auto keep = [](Runtime& app, const Signal<float>& width) {
        return take(app.update([&](Change& change) { change.set(width, 160.0f); }));
    };
    check(keep(view.app, view.width).replaced && view.composed > before &&
              take(view.app.semantic("prims-item-k199")).selected == true,
          "An update must compose a host element again");
    Runtime quiet({.viewport = {200, 100}, .text = &text, .composes_from_state = true});
    const auto width = quiet.state("width", 160.0f);
    auto small = take(Runtime::load_view("view V { Column { HostElement { element: panel } } }", "test.kumihimo"));
    small.element("panel", [] { return Text("Host").id("host"); });
    take(quiet.mount(small));
    check(!keep(quiet, width).replaced,
          "A host that declares its element reads only the runtime must skip that update");

    // A component's Slot and a keyed `for` place it too.
    const auto scope = ViewScope()
                           .element("panel", [] { return Text("Host").id("host"); })
                           .element("none", {})
                           .value("title", Value<std::string>(std::string("T")));
    check(load("component Frame { Column { Slot { } } } view V { Frame { HostElement { element: panel } } }", scope)
              .diagnostics.empty(),
          "An invocation must pass a host element to a Slot");
    const std::pair<const char*, std::pair<const char*, const char*>> rejected[] = {
        {"view V { Column { HostElement { element: other } } }", {"view_name", "other"}},
        {"view V { Column { HostElement { element: title } } }", {"view_name", "title"}},
        {"view V { Column { HostElement { element: none } } }", {"view_name", "none"}},
        {"view V { Column { HostElement { element: \"panel\" } } }", {"view_value", "\"panel\""}},
        {"view V { Column { HostElement { element: panel id: x } } }", {"view_property", "id: x"}},
        {"view V { Column { Text { text: panel } } }", {"view_name", "panel"}},
        {"component C { HostElement { element: panel } } view V { Column { C { id: c } } }",
         {"view_property", "HostElement { element: panel }"}},
        {"view V { input panel: data Column { HostElement { element: panel } } }",
         {"view_interface", "input panel: data"}},
        {"view V { input title: string Column { HostElement { element: title } } }", {"view_name", "title"}},
        {"view V { binding panel: element Column { } }", {"view_syntax", "element"}},
    };
    for (const auto& [written, expected] : rejected)
        check(reports(load(written, scope), expected.first, written, expected.second),
              (std::string("Must be rejected where it stands: ") + written).c_str());
}

// A component takes the host's lists, host data and elements as props, so two uses of it in a view show different ones,
// as the same elements written in place do.
void passing_props() {
    PlaceholderTextShaper text;
    const std::string part = R"view(
record Row { name: string  note: optional<string> }
component Names {
    prop title: string
    prop rows: list<Row>
    prop chosen: binding<string>
    Table {
        label: title
        rows: rows
        row_key: name
        selected: bind(chosen)
        TableColumn { key: name  label: "Name" }
    }
}
component Part {
    prop title: string
    prop rows: list<Row>
    prop tags: list<string>
    prop facts: data
    prop panel: element
    prop chosen: binding<string>
    prop on keep: command
    Column {
        Names { id: names  title: title  rows: rows  chosen: bind(chosen) }
        for row in rows { Text { key: row.name  text: row.name } }
        VirtualGrid {
            id: grid
            label: title
            height: 60
            for tag in tags { Text { text: title + tag } }
        }
        Table { id: "facts"  label: title  rows: facts  TableColumn { key: fact  label: "Fact" } }
        Button { id: "keep"  label: "Keep"  on activate: keep }
        HostElement { element: panel }
    }
}
)view";
    auto written = part;
    // A command prop is declared without `on`.
    written.replace(written.find("prop on keep"), 12, "prop keep");
    const std::string interface = R"view(
    input a: list<Row>
    input b: list<Row>
    input warm: list<string>
    input cold: list<string>
    input first: data
    input second: data
    input one: element
    input two: element
    binding chosen: string
    command app.keep(names: list<string>)
)view";
    const std::string parts = written + "view V {" + interface + R"view(
    Column {
        id: root
        Part { id: x  title: "A"  rows: a  tags: warm  facts: first  panel: one  chosen: bind(chosen)  on keep: app.keep(names: warm) }
        Part { id: y  title: "B"  rows: b  tags: cold  facts: second  panel: two  chosen: bind(chosen)  on keep: app.keep(names: cold) }
    }
}
)view";
    const auto in_place = [](std::string id, std::string title, std::string rows, std::string tags, std::string facts,
                             std::string panel) {
        return "Column { id: " + id + "\nTable { id: \"" + id + "/names\"  label: \"" + title + "\"  rows: " + rows +
               "  row_key: name  selected: bind(chosen)  TableColumn { key: name  label: \"Name\" } }\nfor row in " +
               rows + " { Text { key: row.name  text: row.name } }\nVirtualGrid { id: \"" + id + "/grid\"  label: \"" +
               title + "\"  height: 60  for tag in " + tags + " { Text { text: \"" + title +
               "\" + tag } } }\nTable { id: \"" + id + "/facts\"  label: \"" + title + "\"  rows: " + facts +
               "  TableColumn { key: fact  label: \"Fact\" } }\nButton { id: \"" + id +
               "/keep\"  label: \"Keep\"  on activate: app.keep(names: " + tags +
               ") }\nHostElement { element: " + panel + " } }\n";
    };
    const std::string plain = "record Row { name: string  note: optional<string> }\nview V {" + interface +
                              "Column { id: root\n" + in_place("x", "A", "a", "warm", "first", "one") +
                              in_place("y", "B", "b", "cold", "second", "two") + "} }";
    struct Host {
        Runtime app;
        Signal<std::vector<ViewRecord>> a, b;
        Signal<std::vector<std::string>> warm, cold;
        std::vector<std::string> kept;
        Host(TextShaper& text, const std::string& source)
            : app({.viewport = {400, 900}, .text = &text}),
              a(app.state("a", std::vector<ViewRecord>{{{"name", "sun"}}, {{"name", "sky"}}})),
              b(app.state("b", std::vector<ViewRecord>{{{"name", "sea"}}})),
              warm(app.state("warm", std::vector<std::string>{"red"})),
              cold(app.state("cold", std::vector<std::string>{"blue", "teal"})) {
            (void)app.state("chosen", std::string("sky"));
            const CommandParameter item{.name = "item", .type = CommandParameterType::string};
            (void)take(app.command(
                Command("app.keep", "Keep")
                    .parameter({.name = "names", .type = CommandParameterType::list, .fields = {item}})
                    .run([this](Change& change) {
                        kept.clear();
                        for (const auto& value : std::get<CommandList>(change.arguments().at("names")).items)
                            kept.push_back(std::get<std::string>(value));
                    })));
            auto view = take(Runtime::load_view(source, "test.kumihimo"));
            const auto found = check_view(view);
            check(found.empty(), found.empty() ? "" : found.front().message.c_str());
            view.data("first", Value<SharedRows<TableRow>>(share_rows(std::vector<TableRow>{{"p", {"prim"}}})))
                .data("second", Value<SharedRows<TableRow>>(share_rows(std::vector<TableRow>{{"q", {"mesh"}}})))
                .element("one", [] { return Text("One").id("one"); })
                .element("two", [] { return Text("Two").id("two"); });
            take(app.mount(view));
        }
    };
    Host passed(text, parts), plainly(text, plain);
    same(plainly.app, passed.app, "Lists, host data and elements must pass through props as they stand in place");
    check(bool(passed.app.semantic("x/names-item-sky")) && bool(passed.app.semantic("y/names-item-sea")) &&
              !passed.app.semantic("y/names-item-sky"),
          "Two uses of a component must show different rows");
    for (auto* host : {&passed, &plainly}) {
        take(host->app.activate("y/keep"));
        check(host->kept == std::vector<std::string>{"blue", "teal"}, "A command must take the list its use passes");
        take(host->app.update([&](Change& change) {
            change.set(host->b, std::vector<ViewRecord>{{{"name", "sea"}}, {{"name", "surf"}}});
            change.set(host->warm, std::vector<std::string>{"red", "amber"});
        }));
    }
    same(plainly.app, passed.app, "A list that changes must change the use that shows it alone");
    check(bool(passed.app.semantic("y/names-item-surf")) && !passed.app.semantic("x/names-item-surf"),
          "A changed list must stay with its use");

    // A slot passes them to its content too.
    const auto scope = ViewScope()
                           .list("names", Value<std::vector<std::string>>({"a"}))
                           .list("rows", Value<std::vector<ViewRecord>>(std::vector<ViewRecord>{{{"name", "a"}}}))
                           .data("facts", Value<int>(1))
                           .element("panel", [] { return Text("Host"); })
                           .value("title", Value<std::string>(std::string("T")));
    check(load("component C { prop all: list<string>  slot body(items: list<string>)\nColumn { Slot { name: body  "
               "items: all } } }\nview V { C { all: names  slot body(items) { for item in items { Text { text: item } "
               "} } } }",
               scope)
              .diagnostics.empty(),
          "A slot must pass a list on");

    const auto use = [&](const std::string& prop, const std::string& given) {
        return "record Row { name: string }\nrecord Other { size: number }\ncomponent C { prop p: " + prop +
               "  Column { } }\nview V { Column { C { " + given + " } } }";
    };
    const std::tuple<const char*, const char*, const char*, const char*> rejected[] = {
        {"data", "", "view_property", "C {  }"},
        {"data", "p: rows", "view_name", "rows"},
        {"data", "p: missing", "view_name", "missing"},
        {"data", "p: \"facts\"", "view_value", "\"facts\""},
        {"data", "on p: facts", "view_property", "on p: facts"},
        {"list<string>", "p: rows", "view_name", "rows"},
        {"list<string>", "p: facts", "view_name", "facts"},
        {"list<Row>", "p: names", "view_name", "names"},
        {"list<record>", "p: title", "view_name", "title"},
        {"element", "p: facts", "view_name", "facts"},
        {"string", "p: names", "view_name", "names"},
    };
    for (const auto& [type, given, code, covered] : rejected) {
        const auto source = use(type, given);
        const auto found = load(source, scope);
        const bool located = std::ranges::any_of(found.diagnostics, [&](const Diagnostic& d) {
            const auto span = d.source ? d.source->location.span : SourceSpan{};
            return d.code == code && source.substr(span.begin, span.end - span.begin).starts_with(covered);
        });
        check(located, ("Must be reported at the use: " + source +
                        (found.diagnostics.empty() ? "" : " / " + found.diagnostics.front().message))
                           .c_str());
    }
    const std::pair<const char*, std::pair<const char*, const char*>> wrong[] = {
        // Passed on as another type, read as a value, or used as another kind.
        {"component D { prop p: data  Column { } } component C { prop p: list<string>  D { p: p } } view V { C { p: "
         "names } }",
         {"view_value", "p"}},
        {"component C { prop p: list<string>  Text { text: p } } view V { C { p: names } }", {"view_value", "p"}},
        {"component C { prop p: data  Column { for x in p { Text { text: x } } } } view V { C { p: facts } }",
         {"view_name", "p"}},
        {"component C { prop p: element  Table { id: t  label: \"T\"  rows: p  row_key: name } } view V { C { p: panel "
         "} }",
         {"view_value", "p"}},
        {"component C { prop p: data = facts  Column { } } view V { Column { } }", {"view_syntax", "="}},
        {"component C { prop p: list<Nothing>  Column { } } view V { Column { } }", {"view_name", "Nothing"}},
        {"component C { slot s(p: list<Nothing>)  Column { Slot { name: s  p: x } } } view V { Column { } }",
         {"view_name", "Nothing"}},
        {"component C { prop p: list<number>  Column { } } view V { Column { } }", {"view_syntax", "number"}},
        {"component C { prop p: colour  Column { } } view V { Column { } }", {"view_syntax", "colour"}},
        // The view's interface types what it passes.
        {"record Row { name: string }\nrecord Other { size: number }\ncomponent C { prop p: list<Row>  Column { } }\n"
         "view V { input rows: list<Other>  C { p: rows } }",
         {"view_name", "rows"}},
        {"component C { prop p: data  Column { } }\nview V { input facts: data  C { p: panel } }",
         {"view_name", "panel"}},
    };
    for (const auto& [written, expected] : wrong) {
        const auto found = load(written, scope);
        check(reports(found, expected.first, written, expected.second),
              (std::string("Must be rejected where it stands: ") + written +
               (found.diagnostics.empty() ? "" : " / " + found.diagnostics.front().message))
                  .c_str());
    }
    const std::string messy = "record Row { name: string }\ncomponent C { prop a:list < Row >\nprop b : data\n"
                              "prop c: element\nColumn { } }";
    check(take(format_view(messy, "c.kumihimo")) ==
              "record Row {\n    name: string\n}\n\ncomponent C {\n    prop a: list<Row>\n    prop b: data\n"
              "    prop c: element\n    Column { }\n}\n",
          "format_view must write these props canonically");
}

// A component stands for the entries its body writes, such as a Tab with its content or a group of columns, wherever
// those entries may stand, and presents as they do in place.
void entry_components() {
    PlaceholderTextShaper text;
    struct Host {
        Runtime app;
        Host(TextShaper& text, const std::string& source, const ViewSources& sources = {})
            : app({.viewport = {500, 700}, .text = &text}) {
            (void)app.state("tab", std::string("stats"));
            (void)app.state("choice", std::string("two"));
            (void)app.state("mode", std::string("fast"));
            (void)app.state("open", true);
            (void)app.state("more", true);
            (void)app.state("prims", std::vector<ViewRecord>{{{"name", "sun"}, {"kind", "light"}, {"size", 2.0}}});
            (void)app.state("names", std::vector<std::string>{"one", "two"});
            (void)app.state("x", take(make_text_edit_state(1, "1")));
            (void)app.state("x_value", 1.f);
            (void)app.state("y", take(make_text_edit_state(2, "2")));
            (void)app.state("y_value", 2.f);
            (void)take(app.command(Command("app.run", "Run").run([](Change&) {})));
            auto view = take(Runtime::load_view(source, "test.kumihimo", sources));
            const auto found = check_view(view);
            check(found.empty(), found.empty() ? "" : found.front().message.c_str());
            take(app.mount(view));
        }
    };
    const std::string interface =
        "view V {\n    binding tab: string\n    binding choice: string\n    binding mode: string\n    binding open: "
        "bool\n    binding more: bool\n    binding x: text_edit\n    binding x_value: float\n    binding y: text_edit\n    binding y_value: float\n    input prims: "
        "list<record>\n    input names: list<string>\n    command app.run\n";
    const auto body = [&](const std::string& tabs, const std::string& columns, const std::string& section,
                          const std::string& options, const std::string& modes, const std::string& axis,
                          const std::string& menu, const std::string& items) {
        return interface + "Column { id: root\nMenuBar { id: bar  label: \"Menu\"  " + menu +
               " }\nTabs { id: tabs  label: \"T\"  selected: bind(tab)\n" + tabs +
               "}\nTable { id: first  label: \"F\"  rows: prims  row_key: name\n" + columns +
               "}\nTable { id: second  label: \"S\"  rows: prims  row_key: name\nTableColumn { key: size  label: "
               "\"Size\" }\n" +
               columns + "}\nAccordion { id: sections  " + section +
               " }\nDropdown { id: choices  label: \"C\"  selected: bind(choice)  open: bind(open)  " + options +
               " }\nRadioGroup { id: modes  label: \"M\"  selected: bind(mode)  " + modes +
               " }\nVectorInput { id: at  label: \"At\"  " + axis + " }\n" + items + "} }\n";
    };
    const std::string files = R"view(
export component Stats {
    prop title: string
    Tab {
        key: stats
        label: title
        Text { id: "stats-title"  text: title }
        Slot { }
        Text { text: "Below" }
    }
}
// Stands for what another component stands for.
export component Quiet { prop title: string  Stats { title: title } }
export component Named { prop name: string  Tab { key: name  label: name  Button { id: go  label: name  on activate: app.run } } }
export component Common {
    TableColumn { key: name  label: "Name"  width: 2fr }
    TableColumn { key: kind  label: "Kind"  wrap: false }
}
export component Fold {
    prop shown: binding<bool>
    Section { key: fold  label: "Fold"  expanded: bind(shown)  Text { text: "Inside" } }
}
export component Choices { Option { key: one  label: "One" } Option { key: two  label: "Two" } }
export component Mode { prop at: string  Option { key: at  label: at } }
export component Axis {
    prop at: string
    prop draft: binding<text_edit>
    prop value: binding<float>
    Component { key: at  label: at  draft: bind(draft)  value: bind(value) }
}
export component FileMenu {
    prop run: command
    MenuBarMenu { key: file  label: "File"  on activate: run  Actions { run: run } }
}
component Actions {
    prop run: command
    MenuItem { key: "run"  label: "Run"  on activate: run }
    MenuSeparator { }
    MenuItem { key: stop  label: "Stop"  on activate: run }
}
)view";
    auto imported = files;
    imported.replace(imported.find("Actions { run: run }"), 20, "Actions { on run: run }");
    const ViewSources sources = [&](std::string_view file) -> std::optional<std::string> {
        return file == "parts.kumihimo" ? std::optional(imported) : std::nullopt;
    };
    const auto composed =
        "import \"parts.kumihimo\"\n" +
        body(
            "if open { Quiet { title: \"Stats\" } }\nfor name in names { Named { key: name  name: name } }\n",
            "Common { }\n", "Fold { shown: bind(more) }", "Choices { }",
            "Option { key: slow  label: \"Slow\" }  Mode { at: \"fast\" }",
            "Axis { at: \"x\"  draft: bind(x)  value: bind(x_value) } Axis { at: \"y\"  draft: bind(y)  value: bind(y_value) }",
            "FileMenu { on run: app.run }", "");
    const std::string columns = "TableColumn { key: name  label: \"Name\"  width: 2fr }\nTableColumn { key: kind  "
                                "label: \"Kind\"  wrap: false }\n";
    const auto tab = [](const std::string& name) {
        return "Tab { key: " + name + "  label: \"" + name + "\"  Button { id: \"" + name + "/go\"  label: \"" + name +
               "\"  on activate: app.run } }\n";
    };
    const auto plain = body(
        "Tab { key: stats  label: \"Stats\"  Text { id: \"stats-title\"  text: \"Stats\" }  Text { text: \"Below\" "
        "} }\n" +
            tab("one") + tab("two"),
        columns, "Section { key: fold  label: \"Fold\"  expanded: bind(more)  Text { text: \"Inside\" } }",
        "Option { key: one  label: \"One\" } Option { key: two  label: \"Two\" }",
        "Option { key: slow  label: \"Slow\" } Option { key: fast  label: \"fast\" }",
        "Component { key: x  label: \"x\"  draft: bind(x)  value: bind(x_value) } Component { key: y  label: \"y\"  draft: bind(y)  value: bind(y_value) }",
        "MenuBarMenu { key: file  label: \"File\"  on activate: app.run  MenuItem { key: run  label: \"Run\"  on "
        "activate: app.run } MenuSeparator { } MenuItem { key: stop  label: \"Stop\"  on activate: app.run } }",
        "");
    Host parts(text, composed, sources), whole(text, plain);
    same(whole.app, parts.app, "Entries of components must present as entries written in place");
    for (auto* host : {&whole, &parts}) take(host->app.activate("tabs-tab-two"));
    same(whole.app, parts.app, "Tabs of components must be selected alike");
    check(bool(parts.app.semantic("two/go")), "An invocation's key must qualify the IDs its entry writes");
    for (int i = 0; i < 24; ++i) {
        for (auto* host : {&whole, &parts})
            take(host->app.dispatch({std::chrono::microseconds(i + 1), FocusNext{}}, CommandSource::keyboard));
        check(whole.app.focused() == parts.app.focused(), "Entries of components must keep the focus order");
    }

    // A Tab component keeps states of its own while it is not selected, and takes content for its Slot either way.
    const std::string stateful =
        "component Kept { Tab { key: kept  label: \"Kept\"  Flag { id: flag }  Slot { } } }\n"
        "component Flag { state on: bool = false  Checkbox { id: \"box\"  label: \"On\"  checked: bind(on) } }\n" +
        interface +
        "Column { Tabs { id: tabs  label: \"T\"  selected: bind(tab)  Kept { id: part  Text { id: given  text: "
        "\"Given\" } }  Tab { key: stats  label: \"Stats\" } } } }";
    Host keeps(text, stateful);
    check(!keeps.app.semantic("given"), "Content of a Tab that is not selected must not show");
    take(keeps.app.activate("tabs-tab-kept"));
    check(bool(keeps.app.semantic("given")), "A selected Tab must show what its component was given");
    take(keeps.app.activate("part/flag/box"));
    take(keeps.app.activate("tabs-tab-stats"));
    take(keeps.app.activate("tabs-tab-kept"));
    check(take(keeps.app.semantic("part/flag/box")).selected == true, "A hidden Tab must keep its component's states");

    // Each is reported at the use, or where the component writes it.
    const auto scope = ViewScope().state("tab", keeps.app.state("other", std::string("a")));
    const std::string part = "component Part { Tab { key: a  label: \"A\" } }\n";
    const std::string column = "component Col { TableColumn { key: a  label: \"A\" } }\n";
    const auto tabs = [](const std::string& held) {
        return "view V { Column { Tabs { id: t  label: \"T\"  selected: bind(tab)  " + held + " } } }";
    };
    const std::tuple<std::string, const char*, const char*> rejected[] = {
        {part + "view V { Column { Part { } } }", "view_kind", "Part { }"},
        {part + "view V { Part { } }", "view_kind", "Part { }"},
        {part + "component Box2 { Part { } }\nview V { Column { Box2 { } } }", "view_kind", "Box2 { }"},
        {column + tabs("Col { }"), "view_kind", "Col { }"},
        {"component Plain { Text { text: \"a\" } }\n" + tabs("Plain { }"), "view_kind", "Plain { }"},
        {"component Mixed { Tab { key: a  label: \"A\" } Text { text: \"b\" } }\n" + tabs("Mixed { }"), "view_kind",
         "Text { text: \"b\" }"},
        {part + tabs("Part { size: 1 }"), "view_property", "size: 1"},
        {part + tabs("Part { key: b }"), "view_property", "key: b"},
        {part + tabs("Part { Text { text: \"a\" } }"), "view_property", "Text { text: \"a\" }"},
        {"component Bad { Tab { key: a } }\n" + tabs("Bad { }"), "view_property", "Tab { key: a }"},
        {"component Loop { Loop { } }\n" + tabs("Loop { }"), "view_kind", "Loop { }"},
        {"component Two { Text { text: \"a\" } Text { text: \"b\" } }\nview V { Two { } }", "view_syntax", "Text"},
        // A component of the file's own that has an entry's name is an element, as it was.
        {"component Section { Text { text: \"a\" } }\ncomponent Two { Section { } Section { } }\nview V { Column { "
         "Two { } } }",
         "view_syntax", "Section { }"},
    };
    for (const auto& [written, code, at] : rejected) {
        const auto found = load(written, scope);
        check(reports(found, code, written, at),
              ("Must be rejected where it stands: " + written +
               (found.diagnostics.empty() ? "" : " / " + found.diagnostics.front().message))
                  .c_str());
    }
    check(load("component Section { Text { text: \"a\" } }\ncomponent One { Section { } }\nview V { Column { One { } "
               "Section { } } }")
              .diagnostics.empty(),
          "A component may keep an entry's name");
    const std::string group = "component Common {\n    TableColumn { key: a  label: \"A\" }\n"
                              "    TableColumn { key: b  label: \"B\" }\n}\n";
    check(take(format_view("component Common{TableColumn{key:a label:\"A\"}\nTableColumn{key:b label:\"B\"}}",
                           "c.kumihimo")) == group &&
              take(format_view(group, "c.kumihimo")) == group,
          "format_view must keep every entry of a component");
}

// The styles a view declares apply wherever its element is placed, for as long as it is and as it was loaded last.
void placed_view_styles() {
    PlaceholderTextShaper text;
    const auto view = [](const std::string& source, const char* file) {
        return take(Runtime::load_view(source, file));
    };
    const auto panel = [&](int height, const char* id, const char* file) {
        return view("style Tall { height: " + std::to_string(height) +
                        "  hover { background: #FF0000 } }\nview Panel { Row { id: " + id + "  style: Tall } }",
                    file);
    };
    const auto outer_source =
        "view Outer { input inner: element  Column { id: root  HostElement { element: inner } } }";
    const auto element = [](const Runtime& app, std::string_view id) {
        return app.inspection().elements[take(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)})).index];
    };
    const auto height = [&](const Runtime& app, std::string_view id) {
        return element(app, id).geometry->border_box.size.height;
    };
    const auto fill = [&](const Runtime& app, std::string_view id) {
        return app.presentation()
            .styles[take(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)})).index]
            .background;
    };
    const Color red{1, 0, 0, 1};

    auto inner = panel(77, "box", "inner.kumihimo");
    auto outer = view(outer_source, "outer.kumihimo");
    outer.element("inner", [&] { return take(inner.compose()); });
    Runtime app({.viewport = {300, 200}, .text = &text});
    take(app.mount(outer));
    check(height(app, "box") == 77, "A placed view must take its own styles");
    take(app.dispatch({std::chrono::microseconds(1), PointerMove{{1}, {10, 10}}}, CommandSource::pointer));
    check(fill(app, "box") == red, "A placed view must take the states of its styles");
    // What the host loads again, or gives a sheet of its own, keeps applying.
    inner = panel(55, "box", "inner.kumihimo");
    take(app.update([](Change&) {}));
    check(height(app, "box") == 55 && fill(app, "box") == red, "A placed view loaded again must take its new styles");
    const StyleSheet padded{{StyleRule{StyleSelector::of_id("root"), {.padding = Edges{5, 5, 5, 5}}, {}}}};
    take(app.update([&](Change& c) { c.sheet(padded); }));
    check(height(app, "box") == 55 && element(app, "box").geometry->border_box.origin.y == 5,
          "A placed view must keep its styles under a replaced host sheet");
    take(app.reload(outer));
    check(height(app, "box") == 55, "A placed view must keep its styles when the view around it is loaded again");
    take(app.update([&](Change& c) { c.sheet(take(inner.sheet())); }));
    check(height(app, "box") == 55, "A host that adds the rules itself must see the same");

    // Two files may name one style, a view may be the root of the one around it, and an element may be modified.
    const auto low = panel(20, "low", "low.kumihimo"), high = panel(60, "high", "high.kumihimo");
    auto wrapper =
        view("style Tall { height: 90 }\nview Wrapper { input inner: element  HostElement { element: inner } }",
             "wrapper.kumihimo");
    wrapper.element("inner", [&] { return take(high.compose()); });
    const auto bound =
        view("style Wide { width: 120 }\nview Bound { binding on: bool  Checkbox { id: check  label: \"C\""
             "  checked: bind(on)  style: Wide } }",
             "bound.kumihimo");
    Runtime cpp({.viewport = {300, 300}, .text = &text});
    const auto on = cpp.state("on", false);
    const auto shown = cpp.state("shown", true);
    take(cpp.mount([&] {
        std::vector<Element> children{take(wrapper.compose()), take(bound.compose(ViewScope().state("on", on)))};
        if (shown.read()) children.push_back(take(low.compose()).id("renamed"));
        return Column(std::move(children), {.style = {.align = Align::start}});
    }));
    const auto stands = [&](const char* when) {
        check(height(cpp, "high") == 60 && element(cpp, "check").geometry->border_box.size.width == 120,
              (std::string("Views placed in a C++ composition must take their styles ") + when).c_str());
    };
    stands("at first");
    check(height(cpp, "renamed") == 20, "A modified view must keep its styles");
    take(cpp.update([&](Change& c) { c.set(on, true); }));
    stands("after an update that lowers little");
    check(height(cpp, "renamed") == 20, "An element that stands must keep its styles");
    take(cpp.update([&](Change& c) { c.set(shown, false); }));
    stands("when another leaves");
    take(cpp.update([&](Change& c) { c.set(shown, true); }));
    check(height(cpp, "renamed") == 20, "A view that returns must take its styles again");

    // A host that resolves styles itself gets the rules, each once.
    Session session;
    const auto lowered = take(session.lower(Column({take(low.compose()), take(low.compose()).id("again")})));
    check(lowered.sheets.size() == 1 && *lowered.sheets.front() == take(low.sheet()),
          "Lowering must give the rules of the views it holds");
}

// A search box above a tree, written in a view, presents what the same C++ composition presents: typed, cleared,
// scrolled, expanded and selected, with one selected row bound to a state and several given by the host's command.
void tree_view_parity() {
    PlaceholderTextShaper text;
    struct Prims {
        Runtime app;
        Signal<TextEditState> search = app.state("search", take(app.text_edit_state("")));
        Signal<std::string> chosen = app.state("chosen", std::string("p2"));
        Signal<std::vector<std::string>> chosen_keys = app.state("chosen_keys", std::vector<std::string>{"p2", "p3"});
        Signal<bool> open = app.state("open", false);
        Computed<SharedRows<TreeItem>> prims = app.computed("prims", [open = open] {
            std::vector<TreeItem> rows;
            for (int i = 0; i < 300; ++i) {
                const auto key = "p" + std::to_string(i);
                TreeItem item{.key = key, .label = "Prim " + std::to_string(i), .disabled = i % 7 == 4};
                if (i == 1) {
                    item.expanded = open.read();
                    item.unloaded_children = !item.expanded;
                    if (item.expanded) item.children = {{.key = "child", .label = "Child", .icon = tree_icon}};
                }
                rows.push_back(std::move(item));
            }
            return share_rows(std::move(rows));
        });
        CommandHandle select, toggle;
        std::string toggled; // The control that last requested `toggle`.
        std::int64_t time = 0;
        explicit Prims(TextShaper& text)
            : app({.viewport = {240, 260}, .text = &text}),
              select(take(app.command(Command("prims.select", "Select").run([this](Change& change) {
                  change.set(chosen_keys, std::vector{change.control().substr(std::string("prims-item-").size())});
              })))),
              toggle(take(app.command(Command("prims.toggle", "Toggle").run([this](Change& change) {
                  toggled = change.control();
                  change.set(open, !open.read());
              })))) {}
        void click(std::string_view id) {
            const auto target = take(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)}));
            const auto box = app.inspection().elements[target.index].geometry->border_box;
            const Point at{box.origin.x + box.size.width / 2, box.origin.y + box.size.height / 2};
            (void)take(app.dispatch({std::chrono::microseconds(++time), PointerDown{{1}, at}}, CommandSource::pointer));
            (void)take(app.dispatch({std::chrono::microseconds(++time), PointerUp{{1}, at}}, CommandSource::pointer));
        }
        void send(decltype(InputEvent::data) data) {
            (void)take(app.dispatch({std::chrono::microseconds(++time), data}, CommandSource::keyboard));
        }
    };
    for (const bool several : {false, true}) {
        Prims cpp(text), view(text);
        take(cpp.app.mount([&] {
            VirtualRows near{cpp.app.virtual_layout("prims"), 20, 3};
            CollectionProps props{.node = {.id = "prims", .style = {.height = Dimension::points(180)}},
                                  .virtual_rows = std::move(near),
                                  .toggle = cpp.toggle,
                                  .striped = true};
            if (several) props.select = cpp.select;
            return Column({SearchBox("Search", bind(cpp.search), {.node = {.id = "search"}, .placeholder = "Filter"}),
                           several ? TreeView("Prims", MultipleSelection{cpp.chosen_keys.read()}, cpp.prims.read(),
                                              std::move(props))
                                   : TreeView("Prims", bind(cpp.chosen), cpp.prims.read(), std::move(props))})
                .id("root");
        }));
        const std::string source = std::string(R"view(
view Prims {
    input prims: data
    input chosen_keys: list<string>
    binding chosen: string
    binding search: text_edit
    command prims.select
    command prims.toggle
    Column {
        id: root
        SearchBox { id: search  label: "Search"  value: bind(search)  placeholder: "Filter" }
        TreeView {
            id: prims
            label: "Prims"
            rows: prims
            )view") + (several ? "selection: chosen_keys  on select: prims.select" : "selected: bind(chosen)") +
                                   R"view(
            on toggle: prims.toggle
            striped: true
            virtual_rows: true
            estimate: 20
            overscan: 3
            height: 180
        }
    }
}
)view";
        const auto loaded = take(Runtime::load_view(source, "test.kumihimo"));
        check(check_view(loaded).empty(), "A view's TreeView and SearchBox must pass the check without a host");
        take(view.app.mount(loaded));
        same(cpp.app, view.app, "A view's TreeView and SearchBox must present what the C++ ones present");
        for (auto* run : {&cpp, &view}) run->click("prims-toggle-p1");
        check(view.open.read() && resolve_target(view.app.inspection(), AuthorIdTarget{"prims-item-child"}),
              "The disclosure must request `on toggle`, which supplies the children");
        same(cpp.app, view.app, "A view's TreeView must expand alike");
        check(view.toggled == "prims-toggle-p1", "A press on the disclosure must name it as the control");
        check(view.app.focused() == "prims-item-p1", "A press on the disclosure must focus its row");
        for (const Direction to : {Direction::left, Direction::right}) {
            view.toggled.clear();
            for (auto* run : {&cpp, &view}) run->send(Navigate{to});
            check(view.open.read() == (to == Direction::right) && view.toggled == "prims-item-p1",
                  "Left and Right on the row must toggle it as the control");
        }
        for (auto* run : {&cpp, &view}) run->click("prims-item-child");
        check(several ? view.chosen_keys.read() == std::vector<std::string>{"child"} : view.chosen.read() == "child",
              "A row must select through its binding or `on select`");
        same(cpp.app, view.app, "A view's TreeView must select alike");
        for (auto* run : {&cpp, &view}) run->send(KeyDown{Key::end});
        check(view.app.focused() == "prims-item-p299", "The tree must reach rows beyond the viewport");
        same(cpp.app, view.app, "A view's TreeView must scroll alike");
        for (auto* run : {&cpp, &view}) {
            run->click("search-field");
            run->send(kumihimo::TextInput{"pr"});
        }
        check(view.search.read().text == "pr", "Typing in the box must edit its bound state");
        same(cpp.app, view.app, "A view's SearchBox must present its query alike");
        for (auto* run : {&cpp, &view}) run->click("search-clear");
        check(view.search.read().text.empty(), "The clear part must clear the bound query");
        same(cpp.app, view.app, "A view's SearchBox must clear alike");
        const auto escape = [&](Modifiers modifiers = {}) {
            return take(view.app.dispatch(
                {std::chrono::microseconds(++view.time), KeyDown{.key = Key::escape, .modifiers = modifiers}},
                CommandSource::keyboard));
        };
        view.send(kumihimo::TextInput{"pr"});
        check(!escape({.shift = true}).consumed && view.search.read().text == "pr",
              "Escape with a modifier must be left to the host");
        check(escape().consumed && view.search.read().text.empty() && view.app.focused() == "search",
              "Escape must clear a query and keep the focus");
        check(!escape().consumed, "Escape in an empty SearchBox must be left to the host");
    }

    Prims host(text);
    const auto scope = ViewScope()
                           .state("chosen", host.chosen)
                           .state("search", host.search)
                           .list("keys", Value<std::vector<std::string>>(std::vector<std::string>{"p2"}))
                           .data("prims", Value<SharedRows<TreeItem>>(host.prims))
                           .data("other", Value<int>(1))
                           .command(host.select)
                           .command(host.toggle);
    const auto tree = [](const std::string& body) {
        return "view V { Column { TreeView { id: t label: \"T\" on toggle: prims.toggle " + body + " } } }";
    };
    check(load(tree("rows: prims"), scope).diagnostics.empty(), "A TreeView must do without a selection");
    const std::pair<std::string, std::pair<const char*, const char*>> rejected[] = {
        {"rows: other", {"view_name", "other"}},
        {"rows: prims selection: chosen", {"view_name", "chosen"}},
        {"rows: prims selected: bind(chosen) selection: keys", {"view_property", "selection: keys"}},
        {"rows: prims selected: bind(chosen) on select: prims.select", {"view_property", "on select: prims.select"}},
        {"rows: prims selected: bind(search)", {"view_name", "bind(search)"}},
    };
    for (const auto& [body, expected] : rejected) {
        const auto written = tree(body);
        check(reports(load(written, scope), expected.first, written, expected.second),
              ("Must be rejected where it stands: " + body).c_str());
    }
}

// A TreeTable written in a view presents what the same C++ TreeTable presents, with a bound key and with several keys
// and a command: striped virtual rows whose branches and rows request the commands the table names.
void tree_tables() {
    PlaceholderTextShaper text;
    struct Stage {
        Runtime app;
        Signal<std::string> chosen = app.state("chosen", std::string("p2"));
        Signal<std::vector<std::string>> keys = app.state("keys", std::vector<std::string>{"p2", "p4"});
        Signal<bool> open = app.state("open", false);
        Signal<ColumnWidths> widths = app.state("widths", ColumnWidths{});
        Computed<SharedRows<TreeTableRow>> prims = app.computed("prims", [this] {
            std::vector<TreeTableRow> rows;
            for (int i = 0; i < 300; ++i) {
                TreeTableRow row{.key = "p" + std::to_string(i), .cells = {{"Prim " + std::to_string(i)}, {"Xform"}}};
                if (i == 1) {
                    row.expanded = open.read();
                    row.children = {{.key = "child", .cells = {{"Child"}, {"Mesh"}}}};
                }
                rows.push_back(std::move(row));
            }
            return share_rows(std::move(rows));
        });
        CommandHandle select, toggle;
        std::int64_t time = 0;
        explicit Stage(TextShaper& text)
            : app({.viewport = {320, 220}, .text = &text}),
              select(take(app.command(Command("prims.select", "Select").run([this](Change& change) {
                  change.set(keys, std::vector{change.control().substr(std::string("prims-item-").size())});
              })))),
              toggle(take(app.command(
                  Command("prims.toggle", "Toggle").run([this](Change& change) { change.set(open, !open.read()); })))) {
        }
        void click(std::string_view id) {
            const auto target = take(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)}));
            const auto box = app.inspection().elements[target.index].geometry->border_box;
            const Point at{box.origin.x + box.size.width / 2, box.origin.y + box.size.height / 2};
            (void)take(app.dispatch({std::chrono::microseconds(++time), PointerDown{{1}, at}}, CommandSource::pointer));
            (void)take(app.dispatch({std::chrono::microseconds(++time), PointerUp{{1}, at}}, CommandSource::pointer));
        }
        void key(Key key) {
            (void)take(app.dispatch({std::chrono::microseconds(++time), KeyDown{key}}, CommandSource::keyboard));
        }
    };
    for (const bool several : {false, true}) {
        Stage cpp(text), view(text);
        take(cpp.app.mount([&] {
            const std::vector<TableColumn> columns{{"name", "Prim Name", GridTrack::fraction(3)},
                                                   {"type", "Type", GridTrack::fraction(1), false, 30}};
            TreeTableProps props{.node = {.id = "prims", .style = {.height = Dimension::points(180)}},
                                 .indent = 12,
                                 .striped = true,
                                 .virtual_rows = VirtualRows{cpp.app.virtual_layout("prims"), 20, 3},
                                 .toggle = cpp.toggle,
                                 .widths = bind(cpp.widths)};
            if (several) props.select = cpp.select;
            return Column({several ? TreeTable("Prims", MultipleSelection{cpp.keys.read()}, columns, cpp.prims.read(),
                                               std::move(props))
                                   : TreeTable("Prims", bind(cpp.chosen), columns, cpp.prims.read(), std::move(props))})
                .id("root");
        }));
        const std::string source = std::string(R"view(
view Prims {
    input prims: data
    input keys: list<string>
    binding chosen: string
    binding widths: column_widths
    command prims.select
    command prims.toggle
    Column {
        id: root
        TreeTable {
            id: prims
            label: "Prims"
            rows: prims
            )view") + (several ? "selection: keys  on select: prims.select" : "selected: bind(chosen)") +
                                   R"view(
            on toggle: prims.toggle
            striped: true
            indent: 12
            virtual_rows: true
            widths: bind(widths)
            estimate: 20
            overscan: 3
            height: 180
            TableColumn { key: name  label: "Prim Name"  width: 3fr }
            TableColumn { key: type  label: "Type"  width: 1fr  wrap: false  min_width: 30 }
        }
    }
}
)view";
        const auto loaded = take(Runtime::load_view(source, "test.kumihimo"));
        check(check_view(loaded).empty(), "A view's TreeTable must pass the check without a host");
        take(view.app.mount(loaded));
        const auto both = [&](const auto& act, const char* message) {
            for (auto* run : {&cpp, &view}) act(*run);
            same(cpp.app, view.app, message);
        };
        both([](Stage&) {}, "A view's TreeTable must present what the C++ one presents");
        both([](Stage& run) { run.click("prims-toggle-p1"); }, "A view's TreeTable must expand alike");
        check(view.open.read() && take(view.app.semantic("prims-item-child")).labelled_by,
              "The disclosure must request `on toggle`, which shows the child");
        both([](Stage& run) { run.click(table_cell_id("prims", "child", "type")); },
             "A view's TreeTable must select alike");
        check(several ? view.keys.read() == std::vector<std::string>{"child"} : view.chosen.read() == "child",
              "A row must select through its binding or `on select`");
        check(take(view.app.semantic("prims-item-child")).selected == true, "The pressed row must show as selected");
        both(
            [](Stage& run) {
                take(run.app.update([](Change& c) { c.focus("prims-resize-name"); }));
                run.key(Key::home);
                take(run.app.update([](Change& c) { c.focus("prims-resize-type"); }));
                run.key(Key::home);
            },
            "A view's TreeTable must resize alike");
        check(view.widths.read() == ColumnWidths{{{"name", 24.f}, {"type", 30.f}}},
              "The state a view binds must hold the widths a person gives, down to `min_width`");
        both([](Stage& run) { take(run.app.update([](Change& c) { c.focus("prims-item-p2"); })); },
             "A view's TreeTable must take focus alike");
        both([](Stage& run) { run.key(Key::end); }, "A view's TreeTable must scroll alike");
        check(view.app.focused() == "prims-item-p299", "The table must reach rows beyond the viewport");
    }

    Stage host(text);
    const auto scope = ViewScope()
                           .state("chosen", host.chosen)
                           .list("keys", Value<std::vector<std::string>>(std::vector<std::string>{"p2"}))
                           .data("prims", Value<SharedRows<TreeTableRow>>(host.prims))
                           .data("items", Value<SharedRows<TreeItem>>(share_rows(std::vector<TreeItem>{})))
                           .command(host.select)
                           .command(host.toggle);
    const auto two = std::string("TableColumn { key: a label: \"A\" } TableColumn { key: b label: \"B\" }");
    const std::pair<std::string, std::pair<const char*, const char*>> rejected[] = {
        {"rows: items on select: prims.select " + two, {"view_name", "items"}},
        {"rows: prims selected: bind(chosen) selection: keys " + two, {"view_property", "selection: keys"}},
        {"rows: prims selected: bind(chosen) on select: prims.select " + two,
         {"view_property", "on select: prims.select"}},
        {"rows: prims on select: prims.select Text { text: \"A\" }", {"view_kind", "Text { text: \"A\" }"}},
    };
    for (const auto& [body, expected] : rejected) {
        const auto written =
            "view V { Column { TreeTable { id: t label: \"T\" on toggle: prims.toggle " + body + " } } }";
        check(reports(load(written, scope), expected.first, written, expected.second),
              ("Must be rejected where it stands: " + body).c_str());
    }
}

// ExternalTextureViews written in a view present what the same C++ ExternalTextureViews present: one per record with
// its slot named by an expression, and a scene whose overlay toolbar takes the pointer. Each requests its slot.
// A viewport inside a split pane leaves the input over its image to the host, while its overlay controls, the handle and
// the other pane keep theirs, in a view as in C++.
void viewport_input() {
    PlaceholderTextShaper text;
    const std::string source = R"view(
view Window {
    binding width: float
    input through: bool
    command tool.use
    HorizontalSplitPane {
        id: panes
        size: bind(width)
        pointer_through: through
        width: 100%
        height: 100%
        Surface { id: panel Text { text: "Panel" } }
        ExternalTextureView {
            id: scene
            label: "Scene"
            texture: "scene"
            pointer_through: through
            Text { id: caption text: "Caption" pointer_through: through stack_horizontal: end stack_vertical: end }
            Button { id: tool label: "Tool" on activate: tool.use stack_horizontal: start stack_vertical: start }
        }
    }
}
)view";
    for (const bool from_view : {true, false}) {
        Runtime app({.viewport = {400, 300}, .text = &text});
        const auto width = app.state("width", 120.0f);
        const auto through = app.state("through", true);
        int used = 0;
        const auto tool = take(app.command(Command("tool.use", "Use").run([&](Change&) { ++used; })));
        if (from_view) {
            const auto loaded = take(Runtime::load_view(source, "test.kumihimo"));
            check(check_view(loaded).empty(), "`pointer_through` must pass the check on what shows a viewport");
            take(app.mount(loaded));
        } else {
            take(app.mount([&] {
                const bool on = through.read();
                const auto placed = [](Align align) {
                    return StyleDeclarations{.stack_horizontal = align, .stack_vertical = align};
                };
                return HorizontalSplitPane(
                    Surface({Text("Panel")}, {.id = "panel"}),
                    ExternalTextureView(
                        "Scene", "scene",
                        {Text("Caption", {.id = "caption", .style = placed(Align::end), .pointer_through = on}),
                         Button("Tool", tool, {.node = {.id = "tool", .style = placed(Align::start)}})},
                        {.node = {.id = "scene", .pointer_through = on}}),
                    bind(width),
                    {.node = {.id = "panes",
                              .style = {.width = Dimension::percent(100), .height = Dimension::percent(100)},
                              .pointer_through = on}});
            }));
        }
        const std::string form = from_view ? " in a view" : " in C++";
        std::int64_t time = 0;
        const auto claims = [&](auto data) {
            return take(app.dispatch({std::chrono::microseconds(++time), data}, CommandSource::pointer)).claimed;
        };
        const auto middle = [&](std::string_view id) {
            const auto target = take(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)}));
            const auto box = app.inspection().elements[target.index].geometry->border_box;
            return Point{box.origin.x + box.size.width / 2, box.origin.y + box.size.height / 2};
        };
        const PointerId mouse{1};
        const auto image = middle("scene"), caption = middle("caption"), button = middle("tool"),
                   panel = middle("panel"), handle = middle("panes-handle");
        for (const auto at : {image, caption}) {
            check(!claims(PointerMove{mouse, at}) && !claims(Scroll{at, {0, 10}}),
                  "A move and a wheel over the image must be the scene's" + form);
            check(!claims(PointerDown{mouse, at}) && !claims(PointerMove{mouse, button}) &&
                      !claims(PointerMove{mouse, panel}) && !claims(PointerUp{mouse, panel}),
                  "A drag that starts on the image must stay the scene's" + form);
        }
        check(claims(Scroll{button, {0, 10}}) && claims(PointerDown{mouse, button}) &&
                  claims(PointerMove{mouse, image}) && claims(PointerMove{mouse, button}) &&
                  claims(PointerUp{mouse, button}) && used == 1,
              "An overlay control must keep its press" + form);
        check(claims(Scroll{panel, {0, 10}}) && claims(PointerDown{mouse, panel}) && claims(PointerUp{mouse, image}),
              "The other pane must keep its input" + form);
        check(claims(PointerDown{mouse, handle}) && claims(PointerMove{mouse, {handle.x + 40, handle.y}}) &&
                  claims(PointerUp{mouse, {handle.x + 40, handle.y}}) && width.read() == 160,
              "The handle must still resize the panes" + form);
        take(app.update([&](Change& change) { change.set(through, false); }));
        check(claims(PointerDown{mouse, image}) && claims(PointerUp{mouse, image}) && claims(Scroll{caption, {0, 10}}),
              "The image must keep its input without `pointer_through`" + form);
    }
}

// What only shows something leaves the pointer over all it generates to the host, in a view as in C++, while a notice's
// buttons and a card's children keep theirs, its meaning stays and an open Dialog still takes everything.
void passive_input() {
    PlaceholderTextShaper text;
    const std::string source = R"view(
view Hud {
    input through: bool
    input asking: bool
    input frames: data
    command news.undo
    command news.dismiss
    command ask.close
    Column {
        id: root
        pointer_through: true
        width: 100%
        height: 100%
        gap: 8
        Notice { id: feedback  width: 220  message: "Move undone"  pointer_through: through }
        Notice {
            id: news
            message: "Saved"
            pointer_through: through
            action_label: "Undo"
            on action: news.undo
            on dismiss: news.dismiss
        }
        ProgressBar { id: health  label: "Health"  value: 0.5  pointer_through: through }
        ProgressBar { id: busy  label: "Busy"  value: 0  unknown: true  pointer_through: through }
        Card { id: card  title: "Goal"  pointer_through: through  Box { id: held  width: 40  height: 20 } }
        LinePlot { id: plot  label: "Frames"  series: frames  area_height: 40  pointer_through: through }
        Dialog { id: ask  title: "Sure?"  open: asking  on close: ask.close  Text { text: "Leave?" } }
    }
}
)view";
    const std::vector<PlotSeries> frames{{"cpu", "CPU", {1., 3., 2.}}};
    for (const bool from_view : {true, false}) {
        const std::string form = from_view ? " in a view" : " in C++";
        Runtime app({.viewport = {400, 700}, .text = &text});
        const auto through = app.state("through", true), asking = app.state("asking", false);
        const auto series = app.state("frames", frames);
        int undone = 0, dismissed = 0;
        (void)take(app.command(Command("news.undo", "Undo").run([&](Change&) { ++undone; })));
        (void)take(app.command(Command("news.dismiss", "Dismiss").run([&](Change&) { ++dismissed; })));
        (void)take(app.command(Command("ask.close", "Close").run([&](Change& c) { c.set(asking, false); })));
        std::vector<std::string> passive{"feedback", "news", "health", "busy", "card", "plot"};
        if (from_view) {
            const auto loaded = take(Runtime::load_view(source, "test.kumihimo"));
            check(check_view(loaded).empty(), "`pointer_through` must pass the check on what only shows something");
            take(app.mount(loaded));
        } else {
            passive.insert(passive.end(), {"spinner", "bars"});
            take(app.mount([&] {
                const auto node = [&](const char* id) { return Props{.id = id, .pointer_through = through.read()}; };
                auto feedback = node("feedback");
                feedback.style.width = Dimension::points(220);
                return Column(
                    {Notice("Move undone", {.node = std::move(feedback)}),
                     Notice("Saved", {.node = node("news"),
                                      .action_label = "Undo",
                                      .action = "news.undo",
                                      .dismiss_action = "news.dismiss"}),
                     ProgressBar("Health", .5, {.node = node("health")}),
                     ProgressBar("Busy", std::nullopt, {.node = node("busy")}),
                     Spinner("Loading", 0, {.node = node("spinner")}),
                     Card({Box({}, {.id = "held",
                                    .style = {.width = Dimension::points(40), .height = Dimension::points(20)}})},
                          {.node = node("card"), .title = "Goal"}),
                     LinePlot("Frames", series.read(), {.node = node("plot"), .height = 40}),
                     StackedBarPlot("Stages", series.read(), {.node = node("bars"), .height = 40}),
                     Dialog("Sure?", {Text("Leave?")},
                            {.node = {.id = "ask"}, .open = asking.read(), .close = "ask.close"})},
                    {.id = "root",
                     .style = {.width = Dimension::percent(100), .height = Dimension::percent(100), .gap = 8.f},
                     .pointer_through = true});
            }));
        }
        std::int64_t time = 0;
        const PointerId mouse{1};
        const auto claims = [&](auto data) {
            return take(app.dispatch({std::chrono::microseconds(++time), data}, CommandSource::pointer)).claimed;
        };
        const auto rect = [&](std::string_view id) {
            const auto target = take(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)}));
            return app.inspection().elements[target.index].geometry->border_box;
        };
        const auto middle = [&](std::string_view id) {
            const auto box = rect(id);
            return Point{box.origin.x + box.size.width / 2, box.origin.y + box.size.height / 2};
        };
        const auto press = [&](Point at) {
            const bool down = claims(PointerDown{mouse, at}), up = claims(PointerUp{mouse, at});
            check(down == up, "A release must go where its press went" + form);
            return down;
        };
        // The middle of every box a widget makes, but its buttons, its child and what is not displayed.
        const auto over = [&](std::string_view widget) {
            std::vector<std::pair<std::string, Point>> points;
            for (const auto& element : app.inspection().elements) {
                if (!element.id || !element.geometry) continue;
                const auto& id = *element.id;
                if (id != widget && !id.starts_with(std::string(widget) + "-")) continue;
                if (id.starts_with("news-action") || id.starts_with("news-dismiss")) continue;
                const auto size = element.geometry->border_box.size;
                if (size.width <= 0 || size.height <= 0 || id == "card" || id == "news") continue;
                points.emplace_back(id, middle(id));
            }
            const auto box = rect(widget);
            points.emplace_back(std::string(widget) + " corner", Point{box.origin.x + 9, box.origin.y + 3});
            return points;
        };
        for (const auto& widget : passive) {
            const auto points = over(widget);
            check(points.size() >= 2, "Each widget must have parts to press: " + widget + form);
            for (const auto& [id, at] : points)
                check(!press(at) && !claims(PointerMove{mouse, at}) && !claims(Scroll{at, {0, 10}}),
                      "The pointer over " + id + " must be the host's" + form);
        }
        check(press(middle("held")), "A card's child must keep its press" + form);
        check(press(middle("news-dismiss")) && dismissed == 1 && press(middle("news-action")) && undone == 1,
              "A notice's buttons must claim a press and act once" + form);
        const auto status = take(app.semantic("feedback"));
        check(status.role == SemanticRole::status && status.name == "Move undone" && !status.focusable,
              "A notice that lets the pointer through must stay a named status without focus" + form);

        take(app.update([&](Change& c) { c.set(asking, true); }));
        check(press(middle("feedback-message")), "An open Dialog must keep a press over a notice" + form);
        take(app.update([&](Change& c) {
            c.set(asking, false);
            c.set(through, false);
        }));
        for (const auto& widget : passive)
            for (const auto& [id, at] : over(widget))
                check(press(at) && claims(Scroll{at, {0, 10}}),
                      "Without `pointer_through` the UI must keep the pointer over " + id + form);
    }
}

void external_texture_parity() {
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {480, 240}, .text = &text}), view({.viewport = {480, 240}, .text = &text});
    std::vector<std::string> pressed;
    const auto tool = [&] { return Command("app.orbit", "Orbit").run([&](Change&) { pressed.push_back("orbit"); }); };
    const auto orbit = take(cpp.command(tool()));
    (void)take(view.command(tool()));
    Props toolbar{.id = "toolbar"};
    toolbar.style.stack_horizontal = Align::start;
    toolbar.style.stack_vertical = Align::start;
    toolbar.style.direction = FlexDirection::row;
    std::vector<Element> layers;
    for (const std::string layer : {"0", "1"})
        layers.push_back(
            ExternalTextureView("Shadow layer " + layer, "shadow-" + layer, {},
                                {.node = Props{.id = "shadow-" + layer}, .fit = ExternalTextureFit::contain})
                .width(64)
                .height(64));
    take(cpp.mount(Column({ExternalTextureView("Scene", "scene", {Row({Button("Orbit", orbit).id("orbit")}, toolbar)},
                                               {.node = {.id = "scene"}, .fit = ExternalTextureFit::cover})
                               .height(120),
                           Row(std::move(layers)).id("layers").gap(8)})
                       .id("root")));
    (void)view.state("layers", std::vector<ViewRecord>{{{"id", std::string("0")}}, {{"id", std::string("1")}}});
    take(view.mount(take(Runtime::load_view(R"view(
view Viewport {
    Column {
        id: root
        ExternalTextureView {
            id: scene
            label: "Scene"
            texture: "scene"
            fit: cover
            height: 120
            Row {
                id: toolbar
                stack_horizontal: start
                stack_vertical: start
                Button { id: orbit label: "Orbit" on activate: app.orbit }
            }
        }
        Row {
            id: layers
            gap: 8
            for layer in layers {
                ExternalTextureView {
                    key: layer.id
                    id: "shadow-" + layer.id
                    label: "Shadow layer " + layer.id
                    texture: "shadow-" + layer.id
                    fit: contain
                    width: 64
                    height: 64
                }
            }
        }
    }
}
)view",
                                            "viewport.kumihimo"))));
    same(cpp, view, "A view's ExternalTextureViews must present what the C++ ones present");
    const auto presented = view.presentation();
    const auto requests = take(external_texture_requests({&presented.tree, presented.styles, &presented.layout}));
    check(requests.size() == 3 && requests[0].name == "scene" && requests[0].fit == ExternalTextureFit::cover &&
              requests[1].name == "shadow-0" && requests[2].name == "shadow-1" &&
              requests[2].fit == ExternalTextureFit::contain,
          "Each view must request its named slot with its fit");
    const auto box = view.inspection()
                         .elements[take(resolve_target(view.inspection(), AuthorIdTarget{"orbit"})).index]
                         .geometry->border_box;
    const Point at{box.origin.x + box.size.width / 2, box.origin.y + box.size.height / 2};
    std::int64_t time = 0;
    (void)take(view.dispatch({std::chrono::microseconds(++time), PointerDown{{1}, at}}, CommandSource::pointer));
    (void)take(view.dispatch({std::chrono::microseconds(++time), PointerUp{{1}, at}}, CommandSource::pointer));
    check(pressed == std::vector<std::string>{"orbit"}, "The overlay toolbar must take the pointer over the scene");
}

// The C++ LinePlot written in C++, with every option.
Element FramePlot(std::vector<PlotSeries> series) {
    return Column({LinePlot("Frame time", std::move(series),
                            {.node = {.id = "plot"},
                             .unit = "ms",
                             .width = 200,
                             .height = 60,
                             .range = PlotRange{0, 20},
                             .capacity = 6,
                             .keys = {10, 11, 12, 13},
                             .selected = 12,
                             .references = {{.label = "Budget", .value = 16.67}}})})
        .id("root");
}
const char* const frame_plot_view = R"view(
view Frames {
    Column {
        id: root
        LinePlot {
            id: plot
            label: "Frame time"
            series: frames
            unit: "ms"
            area_width: 200
            area_height: 60
            range: 0 20
            capacity: 6
            keys: frame_keys
            selected: chosen
            references: budget
        }
    }
}
)view";

// A LinePlot written in a view presents what the same C++ LinePlot presents, from the runtime's names or the
// view's own, and follows its series when they change.
void line_plot_parity() {
    const std::vector<PlotSeries> first{
        {.key = "cpu", .label = "CPU", .values = {4.0, std::nullopt, 6.5, 5.0}},
        {.key = "gpu", .label = "GPU", .values = {2.0, 3.0, 2.5, 3.0}, .color = Color{0.2f, 0.7f, 0.4f, 1}}};
    auto second = first;
    second[0].values[3] = 9.0;
    second[1].values[3] = 4.0;
    PlaceholderTextShaper text;
    Runtime cpp({.viewport = {480, 240}, .text = &text}), view({.viewport = {480, 240}, .text = &text});
    const auto series = cpp.state("series", first);
    take(cpp.mount([series] { return FramePlot(series.read()); }));
    const auto frames = view.state("frames", first);
    (void)view.state("frame_keys", std::vector<std::uint64_t>{10, 11, 12, 13});
    (void)view.state("budget", std::vector<PlotReference>{{.label = "Budget", .value = 16.67}});
    (void)view.state("chosen", 12);
    take(view.mount(take(Runtime::load_view(frame_plot_view, "frames.kumihimo"))));
    same(cpp, view, "A view's LinePlot must present what the C++ LinePlot presents");
    check(take(view.semantic("plot-summary")).name == take(cpp.semantic("plot-summary")).name,
          "A view's LinePlot must summarize the same samples");
    (void)take(cpp.update([&](Change& change) { change.set(series, second); }));
    (void)take(view.update([&](Change& change) { change.set(frames, second); }));
    same(cpp, view, "A view's LinePlot must follow its series when they change");

    // The view binds its own data, which hides the runtime's.
    Runtime bound({.viewport = {480, 240}, .text = &text});
    (void)bound.state("frames", std::vector<PlotSeries>{});
    auto loaded = take(Runtime::load_view(frame_plot_view, "frames.kumihimo"));
    loaded.data("frames", Value<std::vector<PlotSeries>>(second))
        .data("frame_keys", Value<std::vector<std::uint64_t>>(std::vector<std::uint64_t>{10, 11, 12, 13}))
        .data("budget",
              Value<std::vector<PlotReference>>(std::vector<PlotReference>{{.label = "Budget", .value = 16.67}}));
    (void)bound.state("chosen", 12);
    take(bound.mount(loaded));
    same(cpp, bound, "A LinePlot must read the data its view binds");
}

void line_plot_diagnostics() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 160}, .text = &text});
    const auto scope = ViewScope()
                           .data("frames", Value<std::vector<PlotSeries>>(std::vector<PlotSeries>{}))
                           .data("numbers", Value<std::vector<double>>(std::vector<double>{1, 2}))
                           .state("name", app.state("name", std::string("a")));
    const auto expect = [&](std::string_view source, std::string_view code, std::string_view covered,
                            const char* message) {
        check(reports(load(source, scope), code, source, covered), message);
    };
    expect("view V { LinePlot { id: p label: \"P\" } }", "view_property", "LinePlot { id: p label: \"P\" }",
           "A LinePlot without series must be rejected");
    expect("view V { LinePlot { id: p label: \"P\" series: missing } }", "view_name", "missing",
           "Series the view does not reach must be rejected");
    expect("view V { LinePlot { id: p label: \"P\" series: numbers } }", "view_name", "numbers",
           "Host data of another type must be rejected");
    expect("view V { LinePlot { id: p label: \"P\" series: name } }", "view_name", "name",
           "A state must not stand for host data");
    expect("view V { LinePlot { id: p label: \"P\" series: \"frames\" } }", "view_value", "\"frames\"",
           "Host data must be named, not quoted");
    expect("view V { LinePlot { id: p label: \"P\" series: frames range: 5 } }", "view_value", "5",
           "A range must take two numbers");
    expect("view V { LinePlot { id: p label: \"P\" series: frames capacity: -1 } }", "view_value", "-1",
           "A negative capacity must be rejected");
    expect("view V { LinePlot { id: p label: \"P\" series: frames width: 50% Text { text: \"x\" } } }", "view_property",
           "Text { text: \"x\" }", "A LinePlot must hold no children");
}

// A view that declares its interface presents what the same view without one presents; a host that supplies less
// than it declares is rejected at the declaration before anything is composed, a name the view uses without
// declaring it is rejected where it is used, and a command family admits the commands its prefix names.
void view_interface() {
    PlaceholderTextShaper text;
    const std::string body = R"(
    Column {
        id: root
        Text { id: caption  text: caption }
        Checkbox { id: flag  label: "Flag"  checked: bind(on) }
        for row in rows { Button { key: row  id: "row-" + row  label: row  on activate: "app.select." + row } }
        Button { id: go  label: "Go"  on activate: app.go }
    }
})";
    const std::string declared = R"(view Declared {
    input caption: string
    binding on: bool
    input rows: list<string>
    command app.go
    command app.select.*
)" + body;
    struct Host {
        PlaceholderTextShaper text;
        Runtime app{{.viewport = {320, 200}, .text = &text}};
        Signal<bool> on = app.state("on", false);
        Computed<std::string> caption =
            app.computed("caption", [on = on] { return std::string(on.read() ? "On" : "Off"); });
        Signal<std::vector<std::string>> rows = app.state("rows", std::vector<std::string>{"a", "b"});
        int selected = 0;
        Host() {
            (void)take(app.command(Command("app.go", "Go")));
            for (const auto* row : {"a", "b"})
                (void)take(
                    app.command(Command(std::string("app.select.") + row, "Select").run([&](Change&) { ++selected; })));
        }
    };
    Host plain, typed;
    take(plain.app.mount(take(Runtime::load_view("view Plain {" + body, "test.kumihimo"))));
    take(typed.app.mount(take(Runtime::load_view(declared, "test.kumihimo"))));
    same(plain.app, typed.app,
         "A view that declares its interface must present what the same view without one presents");
    (void)take(typed.app.activate("flag"));
    (void)take(typed.app.activate("row-b"));
    check(typed.on.read() && take(typed.app.semantic("caption")).name == "On" && typed.selected == 1,
          "A declared binding, input and command family member must work as the implicit names do");

    // Less than the interface declares, even names only an untaken arm would use, rejects the view before it
    // composes, each at its declaration, and leaves the runtime unmounted.
    const std::string missing = R"(view Missing {
    input caption: string
    binding on: bool
    input hidden: bool
    binding count: float
    input rows: list<record>
    input frames: data
    command app.missing
    command app.go
    Column { id: root  if false { Text { text: caption } } }
})";
    {
        Runtime app({.viewport = {320, 200}, .text = &text});
        (void)app.state("on", std::string("no"));
        (void)app.state("count", 3);
        (void)app.state("rows", std::vector<std::string>{"a"});
        (void)take(app.command(Command("app.go", "Go")));
        const auto rejected = app.mount(take(Runtime::load_view(missing, "test.kumihimo")));
        for (const auto* declaration :
             {"input caption: string", "binding on: bool", "input hidden: bool", "binding count: float",
              "input rows: list<record>", "input frames: data", "command app.missing"})
            check(reports(rejected, "view_interface", missing, declaration),
                  std::string("A host that does not supply `") + declaration + "` must be rejected at it");
        check(!reports(rejected, "view_interface", missing, "command app.go") &&
                  std::all_of(rejected.diagnostics.begin(), rejected.diagnostics.end(),
                              [](const Diagnostic& error) { return error.code == "view_interface"; }),
              "A supplied declaration must pass, and nothing must be composed after a rejected interface");
        take(app.mount(take(Runtime::load_view("view Later { Column { id: root } }", "test.kumihimo"))));
    }

    // Names the interface does not declare, or declares for another use, are rejected where they are used,
    // including in a component's body.
    const std::string undeclared = R"(component Show {
    Text { text: summary }
}
view Undeclared {
    input caption: string
    input frames: data
    command app.select.*
    Column {
        id: root
        Text { text: other }
        Text { text: "a" + joined }
        Checkbox { id: flag  label: "Flag"  checked: bind(caption) }
        Button { id: go  label: "Go"  on activate: app.go }
        Button { id: off  label: "Off"  on activate: "app.other." + caption }
        for row in rows { Text { key: row  text: row } }
        LinePlot { id: plot  label: "Plot"  series: series }
        LinePlot { id: read  label: "Read"  series: caption }
        Show { }
    }
})";
    Runtime commands({.viewport = {320, 200}, .text = &text});
    const auto scope = ViewScope()
                           .value("caption", Value<std::string>("x"))
                           .value("other", Value<std::string>("x"))
                           .value("joined", Value<std::string>("x"))
                           .value("summary", Value<std::string>("x"))
                           .list("rows", Value<std::vector<std::string>>(std::vector<std::string>{"a"}))
                           .data("frames", Value<std::vector<PlotSeries>>(std::vector<PlotSeries>{}))
                           .data("series", Value<std::vector<PlotSeries>>(std::vector<PlotSeries>{}))
                           .command(take(commands.command(Command("app.other.x", "Other"))))
                           .command(take(commands.command(Command("app.go", "Go"))));
    const auto composed = load(undeclared, scope);
    for (const auto* use :
         {"other", "joined", "bind(caption)", "app.go", "\"app.other.\" + caption", "rows", "series", "summary"})
        check(reports(composed, "view_name", undeclared, use),
              std::string("An undeclared use must be rejected at `") + use + "`");
    check(reports(composed, "view_value", undeclared, "caption") ||
              reports(composed, "view_name", undeclared, "caption"),
          "An input read as host data must be rejected");

    // A reload that declares what the host does not supply is rejected and keeps the accepted view.
    const auto frame = typed.app.frame();
    auto reloaded = declared;
    reloaded.replace(reloaded.find("command app.go"), 14, "command app.gone");
    const auto refused = typed.app.reload(take(Runtime::load_view(reloaded, "test.kumihimo")));
    check(reports(refused, "view_interface", reloaded, "command app.gone") && typed.app.frame() == frame,
          "A reload whose interface the host does not meet must be rejected with the accepted view kept");

    const auto syntax = [&](std::string_view source, std::string_view covered, const char* message) {
        check(reports(load(source), "view_syntax", source, covered), message);
    };
    syntax("view V { input a: string input a: bool Column { } }", "input a: bool", "A name must be declared once");
    syntax("view V { input a: text_edit Column { } }", "text_edit", "An input must not be a text edit");
    syntax("view V { binding a: list<string> Column { } }", "list", "A binding must not be a list");
    syntax("view V { input a: list<int> Column { } }", "int", "A list must hold strings or records");
    syntax("view V { input a: color Column { } }", "color", "An input must not be a color");
    syntax("view V { binding a: colour Column { } }", "colour", "An unknown type must be rejected");
    syntax("view V { input app.*: string Column { } }", "app.*", "Only a command may be a family");
    syntax("view V { Column { Button { id: b label: \"B\" on activate: app.* } } }", "app.*",
           "A command family must be named only in the interface");
    syntax("view V { input a: string }", "}", "A view must hold an element after its interface");
    check(take(format_view("view V {\n  input   rows :  list < record >\n command app.x.*\n\n  Column { }\n}\n",
                           "test.kumihimo")) ==
              "view V {\n    input rows: list<record>\n    command app.x.*\n\n    Column { }\n}\n",
          "The formatter must write an interface one declaration per line");
}

// check_view checks a view without a host: a view that declares its interface passes when it is right, and reports
// mistakes in every arm, loop body and component once, where they stand; a view without one reports nothing.
void checking() {
    const auto folder = std::string(KUMIHIMO_EXAMPLES_DIR) + "/settings-starter/";
    const ViewSources sources = [&](std::string_view file) -> std::optional<std::string> {
        return read(folder + std::string(file));
    };
    const auto settings = take(LoadedView::parse(read(folder + "settings.kumihimo"), "settings.kumihimo", sources));
    check(settings.declares_interface() && check_view(settings).empty(),
          "The Settings starter's view must declare its interface and pass the check");
    const auto first = take(LoadedView::parse(read(first_app_view), "first-app.kumihimo"));
    check(!first.declares_interface() && check_view(first).empty(), "A view without an interface must report nothing");

    // What made-up values cannot know is not reported: record fields, family members, host data and arms that
    // key an element alike, with a fractional Slider bound to a number.
    const std::string right = R"(view Right {
    input rows: list<record>
    input frames: data
    binding scale: number
    binding mode: string
    binding tint: color
    binding tint_open: bool
    command app.select.*
    Column {
        id: root
        for row in rows {
            if row.open {
                Button { key: row.id  id: "open-" + row.id  label: row.label  on activate: "app.select." + row.id }
            } else {
                Button { key: row.id  id: "row-" + row.id  label: row.label  on activate: "app.select." + row.id }
            }
        }
        Slider { id: scale  label: "Scale"  value: bind(scale)  min: 0.5  max: 2  step: 0.25 }
        Text { text: "Mode " + mode }
        LinePlot { id: plot  label: "Plot"  series: frames }
        ColorPicker { id: tint  label: "Tint"  value: bind(tint)  open: bind(tint_open) }
    }
})";
    const auto right_view = take(LoadedView::parse(right, "test.kumihimo"));
    const auto clean = check_view(right_view);
    check(clean.empty(), "Values the check makes up must not be reported" +
                             (clean.empty() ? std::string() : ": " + clean.front().message));

    const std::string wrong = R"(component Labelled {
    prop title: string
    Row { Text { txt: title }  Slot { } }
}
view Wrong {
    input advanced: bool
    input rows: list<string>
    binding on: bool
    command app.apply
    Column {
        id: root
        if advanced {
            Checkbox { id: flag  label: "Flag"  checked: bind(of) }
        } else {
            Labelled { title: "Basic"  Text { text: "x" } }
        }
        for row in rows {
            Labelled { title: row  Button { key: row  id: row  label: row  on activate: app.aply } }
        }
        if rows { Text { text: "x" } }
        Grille { }
    }
})";
    const auto mistakes = check_view(take(LoadedView::parse(wrong, "test.kumihimo")));
    const Result<Element> found{std::nullopt, mistakes};
    for (const auto& [code, covered] : {std::pair{"view_name", "bind(of)"}, std::pair{"view_name", "app.aply"},
                                        std::pair{"view_property", "txt: title"}, std::pair{"view_name", "rows"},
                                        std::pair{"view_kind", "Grille { }"}})
        check(reports(found, code, wrong, covered), std::string("The check must report `") + covered + "`");
    check(std::count_if(mistakes.begin(), mistakes.end(),
                        [](const Diagnostic& error) { return error.message == "Labelled has no `txt`."; }) <= 1 &&
              std::count_if(mistakes.begin(), mistakes.end(),
                            [](const Diagnostic& error) { return error.message.find("`txt`") != std::string::npos; }) ==
                  1,
          "A component composed twice must report a problem of its body once");

    const std::string invalid = "view V { command Not.Valid  Column { id: root } }";
    check(reports(Result<Element>{std::nullopt, check_view(take(LoadedView::parse(invalid, "test.kumihimo")))},
                  "view_interface", invalid, "command Not.Valid"),
          "A declared command that is not a command ID must be reported at its declaration");
}

// A bare `anchor` or `target` that is an element's ID nowhere, but the name of a string the interface declares, is a
// warning when the view is loaded and when it is checked.
void element_names() {
    const auto view = [](std::string_view named, std::string_view before = "") {
        return std::string(before) + R"(view V {
    input cell: string
    binding held: string
    input at: data
    input menu_open: bool
    command menu.close
    command item.rename
    command bar.press
    Column {
        id: root
        Button { id: first  label: "First"  on activate: item.rename }
        )" + std::string(named) +
               "\n    }\n}\n";
    };
    const std::string rest =
        "  open: menu_open  on close: menu.close  MenuItem { key: rename  label: \"Rename\"  on activate: "
        "item.rename } }";
    const auto menu = [&](std::string_view anchor) {
        return "Menu { id: \"cell-menu\"  label: \"Cell\"  anchor: " + std::string(anchor) + rest;
    };
    // Whether loading and checking the source each give the one warning, at the name `covered` ends with.
    const auto warned = [&](const std::string& source, std::string_view covered, std::string_view name) {
        const auto loaded = LoadedView::parse(source, "test.kumihimo");
        if (!loaded || loaded.diagnostics.size() != 1 || loaded.diagnostics != check_view(*loaded.value)) return false;
        const auto& warning = loaded.diagnostics.front();
        const auto begin = source.find(covered) + covered.size() - name.size();
        return warning.code == "element_name" && warning.severity == Severity::warning && warning.source &&
               warning.source->location.span == SourceSpan{begin, begin + name.size()} &&
               warning.message.find("`(" + std::string(name) + ")`") != std::string::npos;
    };
    check(warned(view(menu("cell")), "anchor: cell", "cell") && warned(view(menu("held")), "anchor: held", "held"),
          "A Menu's bare anchor that names a string input or binding must be a warning at the name");
    check(warned(view("ContextMenu { id: context  label: \"Cell\"  at: at  target: cell" + rest), "target: cell",
                 "cell") &&
              warned(view("Tooltip { id: tip  text: \"Tip\"  anchor: cell }"), "anchor: cell", "cell") &&
              warned(view("VerticalScrollbar { id: bar  label: \"Scroll\"  target: cell  on activate: bar.press }"),
                     "target: cell", "cell"),
          "Every element that names another must warn alike");
    check(warned(view("Cell { id: used  cell: \"x\" }  " + menu("cell"),
                      "component Cell { prop cell: string  Box { id: cell } }\n"),
                 "anchor: cell", "cell"),
          "An ID read from a prop must not count as an element of the prop's name");
    check(warned(view("Anchored { }",
                      "component Anchored { Column { Tooltip { id: tip  text: \"Tip\"  anchor: cell } } }\n"),
                 "anchor: cell", "cell"),
          "A component that names a string of the interface must warn");

    const auto quiet = [&](const std::string& source, const char* message) {
        const auto loaded = LoadedView::parse(source, "test.kumihimo");
        check(loaded && loaded.diagnostics.empty() && check_view(*loaded.value).empty(), message);
    };
    for (const auto* anchor : {"first", "(cell)", "\"\" + cell", "\"cell\"", "other"})
        quiet(view(menu(anchor)), "An ID, an expression, a string and an unknown name must not warn");
    quiet(view("Box { id: cell }  " + menu("cell")), "A name an element has as its ID must not warn");
    quiet(view("Box { id: \"cell\" }  " + menu("cell")), "An ID written as a string must count");
    quiet(view("Tip { id: tip  cell: \"first\" }",
               "component Tip { prop cell: string  Column { Tooltip { id: tip  text: \"Tip\"  anchor: cell } } }\n"),
          "A prop that a bare name reads must not warn");

    // The form the warning suggests reads the string, so the menu opens at the element it holds the ID of.
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 200}, .text = &text});
    (void)app.state("cell", std::string("first"));
    (void)app.state("held", std::string());
    (void)app.state("at", Point{});
    const auto open = app.state("menu_open", true);
    (void)take(app.command(Command("menu.close", "Close").run([open](Change& c) { c.set(open, false); })));
    for (const auto* id : {"item.rename", "bar.press"}) (void)take(app.command(Command(id, id)));
    take(app.mount(take(LoadedView::parse(view(menu("(cell)")), "test.kumihimo"))));
    check(open.read() && app.focused() && app.focused()->starts_with("cell-menu"),
          "`(cell)` must anchor the menu to the element the input names");
}

void imports() {
    check(import_path("./a.kumihimo", "views/main.kumihimo") == "views/a.kumihimo" &&
              import_path("../shared/b.kumihimo", "views/main.kumihimo") == "shared/b.kumihimo" &&
              import_path("c/../d.kumihimo", "main.kumihimo") == "d.kumihimo",
          "import_path must join a path to the importing file's folder and resolve `.` and `..`");
    for (const auto* rejected :
         {"../a.kumihimo", "/a.kumihimo", "a\\b.kumihimo", "c:/a.kumihimo", "a//b.kumihimo", "a.txt", ".kumihimo", ""})
        check(!import_path(rejected, "main.kumihimo"), "import_path must reject a path that leaves the root");

    std::map<std::string, std::string, std::less<>> files{
        {"shared/label.kumihimo", "component Label {\n    prop text: string\n    Text { text: text }\n}\n"},
        {"parts/field.kumihimo", "import \"../shared/label.kumihimo\"\n\n"
                                 "component Field {\n    prop label: string\n"
                                 "    Row { gap: 12  Label { text: label }  Column { Slot { } } }\n}\n"},
    };
    const ViewSources sources = [&](std::string_view file) -> std::optional<std::string> {
        const auto found = files.find(file);
        return found == files.end() ? std::nullopt : std::optional(found->second);
    };
    const std::string main_source = "import \"parts/field.kumihimo\"\nimport \"shared/label.kumihimo\"\n\n"
                                    "view Main {\n    Column {\n        id: root\n"
                                    "        Field { label: \"Name\"  Label { text: \"Ada\" } }\n    }\n}\n";
    const std::string inline_source = "component Label {\n    prop text: string\n    Text { text: text }\n}\n"
                                      "component Field {\n    prop label: string\n"
                                      "    Row { gap: 12  Label { text: label }  Column { Slot { } } }\n}\n"
                                      "view Main {\n    Column {\n        id: root\n"
                                      "        Field { label: \"Name\"  Label { text: \"Ada\" } }\n    }\n}\n";

    // The view composes what the same components written in one file compose, each file loaded once.
    const auto view = take(Runtime::load_view(main_source, "main.kumihimo", sources));
    check((view.files() == std::vector<std::string>{"main.kumihimo", "parts/field.kumihimo", "shared/label.kumihimo"}),
          "A view must load each imported file once, in order");
    PlaceholderTextShaper text_a, text_b;
    Runtime imported({.viewport = {320, 120}, .text = &text_a}), written({.viewport = {320, 120}, .text = &text_b});
    take(imported.mount(view));
    take(written.mount(take(Runtime::load_view(inline_source, "inline.kumihimo"))));
    same(imported, written, "Imported components must compose what the same components in one file compose");
    // A node an imported component composes is located in that component's file.
    const auto& elements = imported.inspection().elements;
    const bool located = std::any_of(elements.begin(), elements.end(), [&](const auto& element) {
        const auto& source = element.source;
        if (!source || !source->invocation || source->invocation->file != "shared/label.kumihimo") return false;
        const auto& label = files["shared/label.kumihimo"];
        return label.substr(source->invocation->span.begin, 4) == "Text";
    });
    check(located, "A node composed by an imported component must be located in its file");

    // Problems are reported in the file where they stand.
    const auto expect = [&](std::string source, std::string_view code, std::string_view file, std::string_view covered,
                            const char* message) {
        const auto result = load_view(source, "main.kumihimo", {}, sources);
        bool found = false;
        for (const auto& error : result.diagnostics) {
            if (error.code != code || !error.source || error.source->location.file != file) continue;
            const auto& span = error.source->location.span;
            const auto text = file == "main.kumihimo" ? source : files[std::string(file)];
            found = found || text.substr(span.begin, span.end - span.begin) == covered;
        }
        check(found, message);
    };
    // Only a file's own components and those of the files it imports are usable.
    expect("import \"parts/field.kumihimo\"\nview V { Column { Label { text: \"x\" } } }", "view_kind", "main.kumihimo",
           "Label { text: \"x\" }", "A view must not use a component its import imports");
    expect("view V { Column { } }\nimport \"parts/field.kumihimo\"", "view_syntax", "main.kumihimo", "import",
           "An import after a definition must be a syntax error");
    expect("import \"missing.kumihimo\"\nview V { Column { } }", "view_import", "main.kumihimo",
           "import \"missing.kumihimo\"", "A file the sources lack must be reported at its import");
    expect("import \"../outside.kumihimo\"\nview V { Column { } }", "view_import", "main.kumihimo",
           "import \"../outside.kumihimo\"", "An import leaving the root must be rejected");
    check(has(load_view("import \"parts/field.kumihimo\"\nview V { Column { } }", "main.kumihimo", {}).diagnostics,
              "view_import", ""),
          "An import without sources must be rejected");
    files["cycle/a.kumihimo"] = "import \"b.kumihimo\"\ncomponent A { Column { } }";
    files["cycle/b.kumihimo"] = "import \"a.kumihimo\"\ncomponent B { Column { } }";
    expect("import \"cycle/a.kumihimo\"\nview V { Column { } }", "view_import", "cycle/b.kumihimo",
           "import \"a.kumihimo\"", "An import cycle must be reported where it closes");
    files["with-view.kumihimo"] = "view W { Column { } }";
    expect("import \"with-view.kumihimo\"\nview V { Column { } }", "view_import", "with-view.kumihimo",
           "view W { Column { } }", "An imported file must not define a view");
    files["other-label.kumihimo"] = "component Label { Column { } }";
    expect("import \"shared/label.kumihimo\"\nimport \"other-label.kumihimo\"\nview V { Column { } }", "view_import",
           "main.kumihimo", "import \"other-label.kumihimo\"", "Two imported components of one name must collide");
    expect("import \"shared/label.kumihimo\"\ncomponent Label { Column { } }\nview V { Column { } }", "view_import",
           "main.kumihimo", "Label", "A component must not take an imported component's name");
    files["broken.kumihimo"] = "component Broken { Column { gap 1 } }";
    expect("import \"broken.kumihimo\"\nview V { Column { } }", "view_syntax", "broken.kumihimo", "1",
           "A syntax error in an imported file must be located there");
    files["wrong.kumihimo"] = "component Wrong { Text { text: missing } }";
    expect("import \"wrong.kumihimo\"\nview V { Column { Wrong { } } }", "view_name", "wrong.kumihimo", "missing",
           "A composition problem in an imported component must be located in its file");
    // A chain past max_view_files files is rejected.
    for (std::size_t i = 0; i < max_view_files; ++i)
        files["chain/" + std::to_string(i) + ".kumihimo"] =
            "import \"" + std::to_string(i + 1) + ".kumihimo\"\ncomponent C" + std::to_string(i) + " { Column { } }";
    check(has(load_view("import \"chain/0.kumihimo\"\nview V { Column { } }", "main.kumihimo", {}, sources).diagnostics,
              "view_size", ""),
          "A view must load at most max_view_files files");
}

// A style belongs to its file: files that use one style name style only their own elements, a host class of that name
// takes none of them, and a file shares, selects and renames styles as it does components.
void scoped_styles() {
    std::map<std::string, std::string, std::less<>> files{
        {"a.kumihimo", "style Card { gap: 1  variant wide { gap: 11 } }\n"
                       "component A { Column { id: a  style: Card  variant: wide  Slot { } } }\n"},
        {"b.kumihimo", "style Card { gap: 2 }\ncomponent B { Column { id: b  style: Card } }\n"},
        {"shared.kumihimo", "export style Panel { gap: 5 }\nstyle Inner { gap: 6 }\n"
                            "component P { Column { style: Inner } }\n"},
        {"both.kumihimo", "style Badge { gap: 7 }\ncomponent Badge { Column { id: badge  style: Badge } }\n"},
    };
    const ViewSources sources = [&](std::string_view file) -> std::optional<std::string> {
        const auto found = files.find(file);
        return found == files.end() ? std::nullopt : std::optional(found->second);
    };
    PlaceholderTextShaper text;
    // The gap each element resolves to, with a host rule for the plain class of the same name.
    const StyleSheet host{{{StyleSelector::of_class("Card"), {.gap = 99.f}, {}}}};
    const auto gap = [&](const std::string& source, std::string_view id) {
        Runtime app({.viewport = {200, 200}, .text = &text, .sheet = &host});
        take(app.mount(take(Runtime::load_view(source, "main.kumihimo", sources))));
        const auto& inspection = app.inspection();
        return inspection.elements[take(resolve_target(inspection, AuthorIdTarget{std::string(id)})).index].style.gap;
    };
    const std::string every =
        "import { A } from \"a.kumihimo\"\nimport { B } from \"b.kumihimo\"\n"
        "style Card { gap: 3 }\n"
        "view V { Column { A { Column { id: slotted  style: Card } }  B { }\n"
        "    Column { id: own  style: Card }  Column { id: plain  classes: \"Card\"  gap: 4 } } }";
    check(gap(every, "a") == 11 && gap(every, "b") == 2 && gap(every, "own") == 3 && gap(every, "plain") == 4,
          "Files that declare one style name must style only their own elements");
    check(gap(every, "slotted") == 3, "Slot content must take the styles of the file that writes it");

    // The order of the values: host rule, scoped base, scoped state, instance.
    const auto order = [&](std::string_view style, std::string_view element) {
        return "style S { " + std::string(style) + " } view V { Column { id: root  classes: \"Host\"  style: S  " +
               std::string(element) + " } }";
    };
    const StyleSheet disabled{{{StyleSelector::of_class("Host"), {.gap = 1.f}, {}},
                               {StyleSelector::of_class("Host", {.hover = true}), {.gap = 2.f}, {}}}};
    const auto hovered = [&](const std::string& source) {
        Runtime app({.viewport = {200, 200}, .text = &text, .sheet = &disabled});
        take(app.mount(take(Runtime::load_view(source, "main.kumihimo"))));
        (void)take(app.dispatch({std::chrono::microseconds(1), PointerMove{{1}, {1, 1}}}, CommandSource::pointer));
        return app.inspection().elements.front().style.gap;
    };
    const std::string sized = "width: 50 height: 50";
    check(hovered(order("", sized)) == 2 && hovered(order("gap: 3", sized)) == 3 &&
              hovered(order("gap: 3 hover { gap: 4 }", sized)) == 4 &&
              hovered(order("gap: 3 hover { gap: 4 }", sized + " gap: 5")) == 5,
          "A host's rules, a scoped style, its states and an instance's values must apply in that order");

    // Exports, lists and aliases.
    const auto problem = [&](std::string source, std::string_view code, std::string_view covered, std::string_view says,
                             const char* message) {
        const auto result = load_view(source, "main.kumihimo", {}, sources);
        bool found = false;
        for (const auto& error : result.diagnostics)
            found = found ||
                    (error.code == code && error.source && error.source->location.file == "main.kumihimo" &&
                     source.substr(error.source->location.span.begin,
                                   error.source->location.span.end - error.source->location.span.begin) == covered &&
                     error.message.find(says) != std::string::npos);
        check(found, message);
    };
    const auto uses = [](std::string_view style) {
        return "view V { Column { id: root  style: " + std::string(style) + " } }";
    };
    check(gap("import \"shared.kumihimo\"\n" + uses("Panel"), "root") == 5 &&
              gap("import { Panel as Frame } from \"shared.kumihimo\"\n" + uses("Frame"), "root") == 5,
          "A file must use the styles another exports, under their names or an alias");
    check(load_view("import { P } from \"shared.kumihimo\"\nview V { P { } }", "main.kumihimo", {}, sources)
              .diagnostics.empty(),
          "A file that marks only styles must still export every component");
    problem("import \"shared.kumihimo\"\n" + uses("Inner"), "view_name", "Inner", "does not export style 'Inner'",
            "An unexported style must be reported where it is used");
    problem("import { Inner } from \"shared.kumihimo\"\n" + uses("Panel"), "view_import", "Inner",
            "does not export style 'Inner'", "An import list must not name an unexported style");
    problem("import { Panel as Frame } from \"shared.kumihimo\"\n" + uses("Panel"), "view_name", "Panel",
            "is imported as 'Frame' here", "A style used by its name instead of its alias must be reported");
    const std::string two = "import \"a.kumihimo\"\nimport \"b.kumihimo\"\n";
    check(load_view(two + "view V { Column { A { }  B { } } }", "main.kumihimo", {}, sources).diagnostics.empty(),
          "Two imported styles of one name must not collide where neither is used");
    problem(two + uses("Card"), "view_name", "Card", "import one under another name",
            "A style name two imported files share must be reported where it is used");
    const std::string renamed = "import { Card } from \"a.kumihimo\"\nimport { Card as Other } from \"b.kumihimo\"\n";
    check(gap(renamed + uses("Card"), "root") == 1 && gap(renamed + uses("Other"), "root") == 2,
          "An import list must tell two styles of one name apart");
    problem("import { Card } from \"a.kumihimo\"\nimport { Card } from \"b.kumihimo\"\n" + uses("Card"), "view_import",
            "Card", "names styles of both", "Two import lists must not give one name to two styles");
    problem("import { Card } from \"a.kumihimo\"\nstyle Card { }\n" + uses("Card"), "view_import", "Card",
            "declared here and imported", "A style must not take a name an import list gives");
    check(
        gap("import { Badge } from \"both.kumihimo\"\nview V { Column { Badge { }  Column { id: root  style: Badge } } }",
            "root") == 7,
        "A listed name must import the component and the style that share it");
    problem("export style S { }\n" + uses("S"), "view_import", "export", "export components and styles",
            "A view's file must not export a style");

    const auto formatted = take(format_view("export  style S{gap:1}\nexport style T{}", "y.kumihimo"));
    check(formatted.starts_with("export style S {") && formatted.find("export style T {") != std::string::npos &&
              take(format_view(formatted, "y.kumihimo")) == formatted,
          "format_view must keep a style's export");
}

// Import lists, aliases and exports: two components of one name are used together, and an unexported, unselected or
// ambiguous name is reported where it stands.
void aliases_and_exports() {
    std::map<std::string, std::string, std::less<>> files{
        {"inline/field.kumihimo", "component Field {\n    prop label: string\n"
                                  "    Row { gap: 12  Text { text: label }  Column { Slot { } } }\n}\n"},
        {"stacked/field.kumihimo", "export component Field {\n    prop label: string\n"
                                   "    Column { gap: 4  Caption { text: label }  Slot { } }\n}\n"
                                   "component Caption {\n    prop text: string\n    Text { text: text }\n}\n"},
        {"kit.kumihimo", "component A { Column { } }\ncomponent B { Row { } }\n"},
    };
    const ViewSources sources = [&](std::string_view file) -> std::optional<std::string> {
        const auto found = files.find(file);
        return found == files.end() ? std::nullopt : std::optional(found->second);
    };
    const std::string main_source = "import { Field } from \"inline/field.kumihimo\"\n"
                                    "import { Field as StackedField } from \"stacked/field.kumihimo\"\n\n"
                                    "view Main {\n    Column {\n        id: root\n"
                                    "        Field { label: \"Name\"  Text { text: \"Ada\" } }\n"
                                    "        StackedField { label: \"Role\"  Text { text: \"Admin\" } }\n    }\n}\n";
    const std::string inline_source = "component Field {\n    prop label: string\n"
                                      "    Row { gap: 12  Text { text: label }  Column { Slot { } } }\n}\n"
                                      "component StackedField {\n    prop label: string\n"
                                      "    Column { gap: 4  Caption { text: label }  Slot { } }\n}\n"
                                      "component Caption {\n    prop text: string\n    Text { text: text }\n}\n"
                                      "view Main {\n    Column {\n        id: root\n"
                                      "        Field { label: \"Name\"  Text { text: \"Ada\" } }\n"
                                      "        StackedField { label: \"Role\"  Text { text: \"Admin\" } }\n    }\n}\n";
    PlaceholderTextShaper text_a, text_b;
    Runtime imported({.viewport = {320, 160}, .text = &text_a}), written({.viewport = {320, 160}, .text = &text_b});
    take(imported.mount(take(Runtime::load_view(main_source, "main.kumihimo", sources))));
    take(written.mount(take(Runtime::load_view(inline_source, "inline.kumihimo"))));
    same(imported, written, "Two components of one name imported under two names must compose as if written apart");

    // Each problem is reported with its code at the bytes it covers, and its message says why.
    const auto expect = [&](std::string source, std::string_view code, std::string_view covered, std::string_view says,
                            const char* message) {
        const auto result = load_view(source, "main.kumihimo", {}, sources);
        bool found = false;
        for (const auto& error : result.diagnostics) {
            if (error.code != code || !error.source || error.source->location.file != "main.kumihimo") continue;
            const auto& span = error.source->location.span;
            found = found || (source.substr(span.begin, span.end - span.begin) == covered &&
                              error.message.find(says) != std::string::npos);
        }
        check(found, message);
    };
    // A file that exports some components keeps the others to itself.
    expect("import \"stacked/field.kumihimo\"\nview V { Column { Caption { text: \"x\" } } }", "view_kind",
           "Caption { text: \"x\" }", "does not export component 'Caption'",
           "An unexported component must be reported where it is used");
    expect("import { Caption } from \"stacked/field.kumihimo\"\nview V { Column { } }", "view_import", "Caption",
           "does not export component 'Caption'", "An import list must not name an unexported component");
    expect("import { Missing } from \"kit.kumihimo\"\nview V { Column { } }", "view_import", "Missing",
           "defines no component or style 'Missing'", "An import list must not name a component the file lacks");
    // A file that exports nothing exports every component; an import list takes only those it names.
    check(load_view("import \"kit.kumihimo\"\nview V { Column { A { }  B { } } }", "main.kumihimo", {}, sources)
              .diagnostics.empty(),
          "A file that marks no export must export every component");
    expect("import { A } from \"kit.kumihimo\"\nview V { Column { B { } } }", "view_kind", "B { }",
           "is not imported; name it in the import list",
           "A component an import list leaves out must be reported where it is used");
    expect("import { A as First } from \"kit.kumihimo\"\nview V { Column { A { } } }", "view_kind", "A { }",
           "is imported as 'First' here", "A component used by its name instead of its alias must be reported");
    // Two components of one name collide until one takes another name.
    expect("import \"inline/field.kumihimo\"\nimport \"stacked/field.kumihimo\"\nview V { Column { } }", "view_import",
           "import \"stacked/field.kumihimo\"", "import one under another name",
           "Two imported components of one name must collide and say how to rename one");
    expect("import { A as Field } from \"kit.kumihimo\"\ncomponent Field { Row { } }\nview V { Column { } }",
           "view_import", "Field", "names components of both", "A component must not take a name an import list gives");
    expect("import { A as Button } from \"kit.kumihimo\"\nview V { Column { } }", "view_import", "A as Button",
           "is a widget kind", "An alias must not name a widget kind");
    expect("import { A as X, B as X } from \"kit.kumihimo\"\nview V { Column { } }", "view_import", "B as X",
           "Import one component as 'X'", "An import list must not give one name twice");
    expect("export component C { Column { } }\nview V { Column { C { } } }", "view_import", "export",
           "export components and styles from a file without a view", "A view's file must not export");
    expect("import { } from \"kit.kumihimo\"\nview V { Column { } }", "view_syntax", "}", "Name a component",
           "An empty import list must be a syntax error");
    expect("import { A } \"kit.kumihimo\"\nview V { Column { } }", "view_syntax", "\"kit.kumihimo\"", "from",
           "An import list must be followed by `from`");
    expect("import { A, } from \"kit.kumihimo\"\nview V { Column { } }", "view_syntax", "}", "Name a component",
           "An import list must not end with `,`");
    // One component may be imported under its name and an alias at once.
    check(load_view("import \"kit.kumihimo\"\nimport { A as First } from \"kit.kumihimo\"\n"
                    "view V { Column { A { }  First { } } }",
                    "main.kumihimo", {}, sources)
              .diagnostics.empty(),
          "A component must be usable under its name and an alias");

    // The formatter writes import lists and exports canonically.
    const auto formatted =
        take(format_view("import {A as B,C}  from \"x.kumihimo\"\nexport  component D{Column{}}", "y.kumihimo"));
    check(formatted == "import { A as B, C } from \"x.kumihimo\"\n\nexport component D {\n    Column { }\n}\n" &&
              take(format_view(formatted, "y.kumihimo")) == formatted,
          "format_view must write an import list and an export canonically");
}

// format_view writes the canonical form, keeps every comment and changes nothing the source means.
void formatting() {
    const std::string messy = "// header\r\n\r\n\r\n"
                              "component   Field{prop label:string\r\n"
                              " prop strong : bool=false // trailing\r\n"
                              " Row{gap:12;Text{text:label}Column{Slot{}}}}\r\n"
                              "view V // why\r\n"
                              "{\r\n"
                              " Column {  // root\r\n"
                              "   id:app;padding : 4   8\r\n"
                              "\r\n\r\n"
                              "   background:rgb( 0.5,0.5 ,1 )\r\n"
                              "   // leading\r\n"
                              "   Text {\r\n"
                              "      text: \"a\" + ( b ) }\r\n"
                              "   if !flag { Text { text: \"x\" } } // between\r\n"
                              "   else if b == \"y\" {Text{text:\"y\"}}\r\n"
                              "   else {\r\n"
                              "   }\r\n"
                              "   for item in items { Field { label: item  Text { text: item } } }\r\n"
                              "   Field { label: // inside\r\n"
                              " \"z\"\r\n"
                              " Text{text:\"z\"} }\r\n"
                              " }\r\n"
                              "}\r\n"
                              "// end";
    const std::string canonical = R"(// header

component Field {
    prop label: string
    prop strong: bool = false // trailing
    Row { gap: 12  Text { text: label }  Column { Slot { } } }
}

// why
view V {
    Column { // root
        id: app
        padding: 4 8

        background: rgb(0.5, 0.5, 1)
        // leading
        Text {
            text: "a" + (b)
        }
        if !flag { Text { text: "x" } } else if b == "y" {
            // between
            Text { text: "y" }
        } else { }
        for item in items { Field { label: item  Text { text: item } } }
        Field {
            // inside
            label: "z"
            Text { text: "z" }
        }
    }
}
// end
)";
    const auto formatted = take(format_view(messy, "messy.kumihimo"));
    if (formatted != canonical) std::cerr << formatted;
    check(formatted == canonical, "format_view must write the canonical form and keep every comment");
    check(take(format_view(canonical, "canonical.kumihimo")) == canonical, "Formatting must be idempotent");

    // Both forms compose the same view.
    struct Run {
        PlaceholderTextShaper text;
        Runtime app{{.viewport = {320, 400}, .text = &text}};
        Signal<bool> flag = app.state("flag", false);
        Signal<std::string> b = app.state("b", std::string("y"));
        Signal<std::vector<std::string>> items = app.state("items", std::vector<std::string>{"one", "two"});
        explicit Run(const std::string& source) { take(app.mount(take(Runtime::load_view(source, "v.kumihimo")))); }
    };
    Run before(messy), after(canonical);
    same(before.app, after.app, "A formatted source must compose what the source composes");
    for (auto* run : {&before, &after})
        (void)take(run->app.update([&](Change& change) { change.set(run->flag, true); }));
    same(before.app, after.app, "A formatted source must follow its states as the source does");

    // A comment after a number or a Grid track list, before what follows, is kept once.
    check(take(format_view("view V { Grid { gap: 12 // a\n grid_columns: auto 1fr // b\n Text { text: \"t\" } } }",
                           "tracks.kumihimo")) ==
              "view V {\n    Grid {\n        gap: 12 // a\n        grid_columns: auto 1fr // b\n"
              "        Text { text: \"t\" }\n    }\n}\n",
          "format_view must keep a comment after a number value once");

    // An imported file formats without a view; imports stay together, a blank line after them.
    check(take(format_view("import \"a.kumihimo\"\r\nimport  \"b.kumihimo\" component C{Column{}}", "c.kumihimo")) ==
              "import \"a.kumihimo\"\nimport \"b.kumihimo\"\n\ncomponent C {\n    Column { }\n}\n",
          "format_view must keep imports together before a definition");

    // A source that does not parse is reported, not formatted.
    // Command props, binding props and named slot fills keep their form.
    const std::string slotted =
        "component C {  prop go:command\n prop v : binding < number >\n  Column { Slot { name: h }  Slot { } } }\nview V {\nC "
        "{ on go: x\nv: bind( n )\nslot h {\n  Text { text: \"a\" } }\n slot  h { }\nText { text: \"b\" } } }\n";
    const std::string slotted_canonical = R"(component C {
    prop go: command
    prop v: binding<number>
    Column { Slot { name: h }  Slot { } }
}

view V {
    C {
        on go: x
        v: bind(n)
        slot h {
            Text { text: "a" }
        }
        slot h { }
        Text { text: "b" }
    }
}
)";
    check(take(format_view(slotted, "slots.kumihimo")) == slotted_canonical &&
              take(format_view(slotted_canonical, "slots.kumihimo")) == slotted_canonical,
          "format_view must write command props, binding props and slot fills canonically");
    check(
        take(format_view("view V {\ncommand  app.remove( id : string ,undo:bool )\nButton { id: b  label: \"B\"  "
                         "on activate: app.remove( id : \"a\" ,undo:false ) } }",
                         "calls.kumihimo")) ==
            "view V {\n    command app.remove(id: string, undo: bool)\n    Button { id: b  label: \"B\"  on activate: "
            "app.remove(id: \"a\", undo: false) }\n}\n",
        "format_view must write command parameters and named arguments canonically");
    check(take(format_view("style P{part value{color:#000000\nhover{color:#FFFFFF}}}\nview V { Text { text: \"a\" } }",
                           "parts.kumihimo")) ==
              "style P {\n    part value {\n        color: #000000\n        hover { color: #FFFFFF }\n    }\n}\n\n"
              "view V {\n    Text { text: \"a\" }\n}\n",
          "format_view must write part blocks canonically");
    // A shader instance's block is written as an element's body is: on one line if written on one.
    const std::string shaded =
        "import  shader \"a.slang\"  as A\nview V { Column {\nbackground:A{speed:0.4;tint:#000000}\n"
        "Column { background: A {\nspeed: 1 // fast\ncenter:0 0\n} } } }";
    const std::string shaded_canonical = R"(import shader "a.slang" as A

view V {
    Column {
        background: A { speed: 0.4  tint: #000000 }
        Column {
            background: A {
                speed: 1 // fast
                center: 0 0
            }
        }
    }
}
)";
    const auto shaded_formatted = take(format_view(shaded, "shaders.kumihimo"));
    if (shaded_formatted != shaded_canonical) std::cerr << shaded_formatted;
    check(shaded_formatted == shaded_canonical &&
              take(format_view(shaded_canonical, "shaders.kumihimo")) == shaded_canonical,
          "format_view must write shader imports and instances canonically");
    check(take(format_view(
              "token  accent:color=#4466FF;\ntoken inset : edges = 4 8\nstyle S { padding: token( inset ) }\n"
              "view V { Column { style: S } }",
              "tokens.kumihimo")) ==
              "token accent: color = #4466FF\ntoken inset: edges = 4 8\n\nstyle S {\n    padding: token(inset)\n}\n\n"
              "view V {\n    Column { style: S }\n}\n",
          "format_view must write tokens canonically");
    const std::string themed =
        "theme Light { }\n\n// Night.\ntheme Dusk from dark {\n    accent: token(brand) // alias\n"
        "    surface_padding: 4 8\n}\n";
    check(take(format_view("theme  Light{}\n// Night.\ntheme Dusk  from dark{accent:token( brand ) // alias\n"
                           "surface_padding:4 8;}",
                           "themes.kumihimo")) == themed &&
              take(format_view(themed, "themes.kumihimo")) == themed,
          "format_view must write themes canonically and keep their comments");
    // Styles keep their properties and state blocks, a block written on one line on one line.
    const std::string styled =
        "style  S{padding:8 16;hover{background:#FFFFFF}\n active {\ncolor:#000000 // pressed\n}}"
        "\nstyle E{}\nview V { Text { text: \"a\"  style: S } }";
    const std::string styled_canonical = R"(style S {
    padding: 8 16
    hover { background: #FFFFFF }
    active {
        color: #000000 // pressed
    }
}

style E { }

view V {
    Text { text: "a"  style: S }
}
)";
    const auto styled_formatted = take(format_view(styled, "styles.kumihimo"));
    if (styled_formatted != styled_canonical) std::cerr << styled_formatted;
    check(styled_formatted == styled_canonical &&
              take(format_view(styled_canonical, "styles.kumihimo")) == styled_canonical,
          "format_view must write styles canonically");
    check(has(format_view("view V { Column {", "v.kumihimo").diagnostics, "view_syntax", ""),
          "format_view must report a syntax error");
    check(has(format_view(std::string((1u << 20) + 1, ' '), "v.kumihimo").diagnostics, "view_size", ""),
          "format_view must reject an oversized source");
}
} // namespace

int main() {
    try {
        first_app_parity();
        settings_form_parity();
        alignment_parity();
        box_parity();
        layout_property_parity();
        width_layout_parity();
        composition_parity();
        percent_parity();
        intrinsic_parity();
        aspect_ratio_parity();
        fonts();
        font_roles();
        styles();
        box_style_parity();
        parts();
        button_parts();
        variants();
        hud_slider();
        switch_parts();
        combobox_parts();
        shaders();
        shader_shapes();
        shader_effects();
        shaped_fill_pairs();
        font_imports();
        gradients();
        border_gradients();
        masks();
        text_overflows();
        letter_spacings();
        color_matrices();
        gradient_values();
        shader_textures();
        shader_animation();
        theme_tokens();
        token_types();
        outline_fields();
        transitions();
        presence_and_clip();
        progress_and_notices();
        tooltips();
        accessible_names();
        button_icons();
        icon_elements();
        imported_icons();
        drag_previews();
        virtual_grids();
        virtual_tables();
        virtual_columns();
        virtual_loading();
        kept_rows();
        resource_types();
        diagnostics();
        runtime_names();
        reload();
        composition();
        composition_diagnostics();
        records();
        record_diagnostics();
        slot_parity();
        slot_diagnostics();
        binding_prop_parity();
        binding_prop_diagnostics();
        scoped_ids();
        scoped_id_diagnostics();
        command_argument_parity();
        command_argument_diagnostics();
        structured_types();
        schema();
        line_plot_parity();
        external_texture_parity();
        viewport_input();
        passive_input();
        menu_parity();
        host_elements();
        passing_props();
        entry_components();
        placed_view_styles();
        tree_view_parity();
        tree_tables();
        color_picker_parity();
        grid_parity();
        stack_parity();
        table_parity();
        table_host_rows();
        selectable_table();
        checked_grid_tracks();
        checked_labels();
        radio_group_parity();
        disabled_parity();
        continuous_sliders();
        narrow_vector_input();
        accordion_parity();
        entry_flow();
        dialog_parity();
        floating_panel_parity();
        reused_content();
        hidden_content();
        number_input_parity();
        double_states();
        repeated_comboboxes();
        repeated_toggles();
        vector_input_parity();
        line_plot_diagnostics();
        view_interface();
        checking();
        element_names();
        style_modules();
        authored_themes();
        imports();
        scoped_styles();
        aliases_and_exports();
        formatting();
        std::cout
            << ".kumihimo view parity, Settings widget, style, style variant, name binding, reload, composition, record, "
               "slot, binding prop, scoped ID, command argument, structured type, schema, LinePlot, shader, theme token, interface, host-free check, style module, diagnostic, location, import and formatting checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
