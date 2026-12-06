#include <kumihimo/ui/view_source.hpp>
#include <kumihimo/ui/runtime.hpp>
#include "../check.hpp"
#include <fstream>
#include <iostream>
#include <sstream>

using namespace kumihimo;
using namespace kumihimo::authoring;
using kumihimo::test::check;
using kumihimo::test::has;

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

Result<Element> load(std::string_view source, const ViewScope& scope = {}) {
    return load_view(source, "test.kumihimo", scope);
}
// The diagnostic's code and the source text its span covers.
bool reports(const Result<Element>& result, std::string_view code, std::string_view source, std::string_view covered) {
    for (const auto& error : result.diagnostics) {
        if (error.code != code || !error.source || error.source->location.file != "test.kumihimo") continue;
        const auto& span = error.source->location.span;
        if (error.byte_offset == span.begin && source.substr(span.begin, span.end - span.begin) == covered) return true;
    }
    return false;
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
    expect("view V { Grid { } }", "view_kind", "Grid { }", "An unknown kind must be rejected at its span");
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
} // namespace

int main() {
    try {
        first_app_parity();
        diagnostics();
        runtime_names();
        std::cout << ".kumihimo view parity, name binding, diagnostic and location checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
