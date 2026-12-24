#include <kumihimo/ui/runtime.hpp>
#include "../check.hpp"
#include <algorithm>
#include <iostream>

using namespace kumihimo;
using namespace kumihimo::authoring;
using kumihimo::test::check;

namespace {
bool has(const std::vector<Diagnostic>& diagnostics, std::string_view code) {
    return std::any_of(diagnostics.begin(), diagnostics.end(),
                       [&](const Diagnostic& error) { return error.code == code; });
}
template<class T> T take(Result<T> result) {
    if (!result) {
        std::string message;
        for (const auto& error : result.diagnostics)
            message += error.code + " at " + error.path + ": " + error.message + "\n";
        throw std::runtime_error(message);
    }
    return std::move(*result.value);
}

// A row per item: a Checkbox and a TextInput over the row's own state. An item is its key, and its kind after a ':'.
constexpr std::string_view rows_view = R"view(
component Task {
    prop label: string
    state done: bool = false
    state draft: text_edit = label
    Column {
        Checkbox { id: "done"  label: label  checked: bind(done) }
        TextInput { id: "draft"  label: "Draft"  value: bind(draft) }
        if done { Text { id: finished  text: "Finished" } }
    }
}
component Note {
    prop label: string
    state done: bool = false
    state draft: text_edit = label
    Column {
        Checkbox { id: "done"  label: label  checked: bind(done) }
        TextInput { id: "draft"  label: "Draft"  value: bind(draft) }
    }
}
view Rows {
    Column {
        id: root
        for item in items {
            if item.kind == "note" { Note { key: item.id  label: item.id } }
            else { Task { key: item.id  label: item.id } }
        }
    }
}
)view";

struct Item {
    std::string id, kind;
    bool operator==(const Item&) const = default;
};
using Items = std::vector<Item>;

// The same rows composed in C++ or from the view, over one list the host changes.
struct Rows {
    PlaceholderTextShaper text;
    Runtime app{{.viewport = {400, 600}, .text = &text}};
    Signal<std::vector<ViewRecord>> items;
    std::int64_t time = 0;

    static std::vector<ViewRecord> records(const Items& items) {
        std::vector<ViewRecord> made;
        for (const auto& item : items) made.push_back({{"id", item.id}, {"kind", item.kind}});
        return made;
    }
    Rows(bool view, const Items& first) : items(app.state("items", records(first))) {
        if (view) {
            take(app.mount(take(Runtime::load_view(rows_view, "rows.kumihimo"))));
            return;
        }
        take(app.mount([this](const Scope& root) {
            const auto field = [](const ViewRecord& item, const char* name) {
                return std::get<std::string>(item.at(name));
            };
            auto rows = ForEach(
                root, items.read(),
                [&](const ViewRecord& item) { return ScopeKey(field(item, "id"), field(item, "kind")); },
                [&](const Scope& row, const ViewRecord& item) {
                    const auto done = row.state("done", false);
                    const auto draft = row.text_state("draft", field(item, "id"));
                    std::vector<Element> made{
                        Checkbox(field(item, "id"), bind(done), {.node = {.id = row.id("done")}}),
                        authoring::TextInput("Draft", bind(draft), {.node = {.id = row.id("draft")}})};
                    if (field(item, "kind") != "note" && done.read())
                        made.push_back(Text("Finished").id(row.id("finished")));
                    return Column(std::move(made));
                });
            return Column(std::move(rows)).id("root");
        }));
    }
    Result<RuntimeUpdate> show(const Items& next) {
        return app.update([&](Change& change) { change.set(items, records(next)); });
    }
    void type(std::string_view id, std::string value) {
        take(app.update([&](Change& change) { change.focus(std::string(id)); }));
        const auto typed = take(app.dispatch({std::chrono::microseconds(++time), kumihimo::TextInput{std::move(value)}},
                                             CommandSource::keyboard));
        check(typed.executions.size() == 1 && typed.replaced, "Typing must edit the row's own draft");
    }
    bool done(std::string_view id) { return take(app.semantic(id)).selected.value_or(false); }
    std::string draft(std::string_view id) { return take(app.semantic(id)).value.value_or(""); }
};

void keyed_instances(bool view) {
    const Item a{"a", "task"}, b{"b", "task"}, c{"c", "task"};
    Rows rows(view, {a, b, c});
    take(rows.app.activate("b/done"));
    check(rows.done("b/done") && !rows.done("a/done") && !rows.done("c/done") && rows.app.semantic("b/finished") &&
              !rows.app.semantic("a/finished"),
          "Instances of one component must keep their state apart");
    rows.type("b/draft", "!");
    const auto edited = rows.draft("b/draft");
    check(edited != rows.draft("c/draft") && edited.find('!') != std::string::npos,
          "An edit must reach its own instance alone");

    take(rows.show({c, b, a}));
    check(rows.done("b/done") && !rows.done("a/done") && rows.draft("b/draft") == edited &&
              rows.app.focused() == "b/draft",
          "Reordering must keep an instance's state, uncommitted edit and focus");

    // A rejected change keeps every state, those of the rows it would have dropped too.
    check(!rows.show({a, a}) && rows.done("b/done") && rows.draft("b/draft") == edited,
          "Repeated keys must be rejected and keep what was accepted");

    // The generated command goes with its instance.
    check(static_cast<bool>(rows.app.invoke("local.ib.done")) && !rows.done("b/done"),
          "An instance's command must toggle its own state");
    take(rows.app.activate("b/done"));
    take(rows.show({a, c}));
    check(!rows.app.invoke("local.ib.done") && static_cast<bool>(rows.app.invoke("local.ia.done")),
          "A removed instance's command must leave with it, and the others must stay");
    take(rows.show({a, b, c}));
    check(!rows.done("b/done") && rows.draft("b/draft") != edited && rows.done("a/done"),
          "An instance removed and added again must start afresh");
    take(rows.app.activate("b/done"));
    check(rows.done("b/done"), "A returned instance's control must work");

    // Another kind under the same key is another instance.
    take(rows.show({a, {"b", "note"}, c}));
    check(!rows.done("b/done") && rows.done("a/done"), "An instance of another kind must start afresh");
    take(rows.app.activate("b/done"));
    check(rows.done("b/done"), "The replacing instance's control must change its own state");
    take(rows.show({a, {"d", "note"}, c}));
    check(!rows.done("d/done"), "A changed key must start afresh");
}

// The two authoring paths present and name the same thing.
void parity() {
    const Items items{{"a", "task"}, {"row one", "note"}};
    Rows cpp(false, items), view(true, items);
    for (auto* rows : {&cpp, &view}) {
        take(rows->app.activate("row one/done"));
        take(rows->app.activate("a/done"));
    }
    const auto& x = cpp.app.inspection().elements;
    const auto& y = view.app.inspection().elements;
    bool equal = x.size() == y.size() && cpp.app.frame() == view.app.frame();
    for (std::size_t i = 0; equal && i < x.size(); ++i)
        equal = x[i].id == y[i].id && x[i].style == y[i].style && x[i].geometry == y[i].geometry;
    check(equal, "A view's instances must present what the same C++ instances present");
    check(static_cast<bool>(cpp.app.invoke("local.irow_20one.done")) &&
              static_cast<bool>(view.app.invoke("local.irow_20one.done")),
          "Both paths must give an instance's state one command");
}

void nested_and_rejected() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {300, 300}, .text = &text});
    const auto shown = app.state("shown", true);
    const auto broken = app.state("broken", false);
    std::optional<Signal<int>> left;
    int accepted = 0;
    take(app.mount([&](const Scope& root) {
        std::vector<Element> made;
        for (const auto* side : {"left", "right"}) {
            const auto pane = root.child(side);
            if (std::string_view(side) == "left" && !shown.read()) continue;
            const auto level = pane.child("level");
            const auto value = level.state("value", 10);
            if (std::string_view(side) == "left") left = value;
            made.push_back(Slider("Level", bind(value), {0, 100, 10}).id(level.id("slider")));
        }
        if (broken.read()) {
            (void)root.child("late").state("value", 1);
            made.push_back(Text("A").id("left/level/slider"));
        }
        return Column(std::move(made)).id("root");
    }));
    take(app.activate("left/level/slider"));
    check(left->read() == 20 && take(app.semantic("right/level/slider")).name == "Level: 10",
          "Nested instances must qualify IDs and state by every key around them");
    const auto kept = *left;
    check(!app.update([&](Change& change) { change.set(broken, true); }) && kept.read() == 20 &&
              static_cast<bool>(app.activate("left/level/slider")) && kept.read() == 30,
          "A rejected candidate must leave the accepted states");
    // Work the change accepts may still read a state whose instance leaves with it.
    take(app.update([&](Change& change) {
        change.set(shown, false);
        change.on_accept([&] { accepted = kept.read(); });
    }));
    check(accepted == 30, "A leaving state must stay readable for the change's own work");
    bool expired = false;
    try {
        (void)kept.read();
    } catch (const ReactiveError&) {
        expired = true;
    }
    check(expired, "A state must expire once its instance left");
}

void misuse() {
    PlaceholderTextShaper text;
    const auto mount = [&](std::function<Element(const Scope&)> compose) {
        Runtime app({.viewport = {300, 300}, .text = &text});
        return app.mount(std::move(compose)).diagnostics;
    };
    check(has(mount([](const Scope& root) {
                  return Column(ForEach(
                      root, std::vector<int>{1, 2, 1}, [](int key) { return key; },
                      [](const Scope&, int) { return Text("A"); }));
              }),
              "scope_key"),
          "A repeated key must be diagnosed");
    check(has(mount([](const Scope& root) {
                  (void)root.child("");
                  return Text("A");
              }),
              "scope_key"),
          "An empty key must be diagnosed");
    check(has(mount([](const Scope& root) {
                  (void)root.state("a", 1);
                  (void)root.state("a", true);
                  return Text("A");
              }),
              "scope_state"),
          "One name for two types must be diagnosed");
    // A long path still names one command per instance.
    Runtime app({.viewport = {300, 300}, .text = &text});
    take(app.mount([](const Scope& root) {
        std::vector<Element> made;
        for (const auto* last : {"x", "y"}) {
            const auto row = root.child(std::string(120, 'k') + last);
            made.push_back(Checkbox("On", bind(row.state("on", false)), {.node = {.id = std::string(last)}}));
        }
        return Column(std::move(made));
    }));
    take(app.activate("y"));
    check(take(app.semantic("y")).selected == true && take(app.semantic("x")).selected != true,
          "Instances with long keys must not share a command");
}

// What only a view does: states in hidden content, reload, a Dropdown's own open state and diagnostics.
void view_states() {
    PlaceholderTextShaper text;
    const std::string source = R"view(
component Counter {
    prop first: number
    state count: int = first
    state open: bool = false
    Column {
        Slider { id: slider  label: "Count"  value: bind(count)  min: 0  max: 10  step: 1 }
        Checkbox { id: "open"  label: "Open"  checked: bind(open) }
    }
}
view V {
    Column {
        id: root
        Text { text: title }
        Column {
            Tabs {
                id: tabs
                label: "Tabs"
                selected: bind(tab)
                Tab { key: one  label: "One"  Counter { id: first  first: 3 } }
                Tab { key: two  label: "Two"  Text { text: "Two" } }
            }
        }
        if extra { Column { Counter { id: extra  first: 5 } } }
    }
}
)view";
    Runtime app({.viewport = {400, 400}, .text = &text});
    const auto tab = app.state("tab", std::string("one"));
    const auto extra = app.state("extra", true);
    const auto title = app.state("title", std::string("Title"));
    const auto set = [&](const auto& state, auto value) {
        take(app.update([&](Change& change) { change.set(state, value); }));
    };
    const auto shown = [&](std::string_view id) { return take(app.semantic(id)).name; };
    take(app.mount(take(Runtime::load_view(source, "v.kumihimo"))));
    check(shown("first/slider") == "Count: 3" && shown("extra/slider") == "Count: 5",
          "A state must start from its component's props");
    take(app.activate("first/slider"));
    take(app.activate("extra/slider"));
    check(shown("first/slider") == "Count: 4" && shown("extra/slider") == "Count: 6",
          "A kept element must be composed again when an instance's state inside it changes");
    set(title, std::string("Other"));
    check(shown("first/slider") == "Count: 4", "An unrelated update must keep an unchanged instance's state");
    set(tab, std::string("two"));
    set(title, std::string("Again"));
    set(tab, std::string("one"));
    check(shown("first/slider") == "Count: 4", "Content a Tab hides must keep its instances' states");
    set(extra, false);
    set(title, std::string("More"));
    set(extra, true);
    check(shown("extra/slider") == "Count: 5", "An instance a condition removes must start afresh when it returns");

    // A reload keeps the states that keep their component, name and type.
    auto edited = source;
    edited.replace(edited.find("\"Count\""), 7, "\"Now\"");
    take(app.reload(take(Runtime::load_view(edited, "v.kumihimo"))));
    check(shown("first/slider") == "Now: 4", "A reload must keep an instance's state");
    set(tab, std::string("two"));
    take(app.reload(take(Runtime::load_view(source, "v.kumihimo"))));
    set(tab, std::string("one"));
    check(shown("first/slider") == "Count: 4", "A reload must keep the states of hidden content");
    auto retyped = source;
    retyped.replace(retyped.find("count: int"), 10, "count: float");
    take(app.reload(take(Runtime::load_view(retyped, "v.kumihimo"))));
    check(shown("first/slider") == "Count: 3", "A state of another type must start afresh");
    auto broken = source;
    broken.replace(broken.find("id: extra"), 9, "id: first");
    check(has(app.reload(take(Runtime::load_view(broken, "v.kumihimo"))).diagnostics, "view_state") &&
              shown("first/slider") == "Count: 3",
          "Two instances of one ID must be rejected and keep what was accepted");

    // A binding prop passes a component's own state on, and a Dropdown opens and closes on one.
    Runtime own({.viewport = {400, 400}, .text = &text});
    const auto theme = own.state("theme", std::string("light"));
    const auto present = own.state("present", true);
    take(own.mount(take(Runtime::load_view(R"view(
component Choice {
    prop open: binding<bool>
    Dropdown {
        id: theme
        label: "Theme"
        selected: bind(theme)
        open: bind(open)
        Option { key: light  label: "Light" }
        Option { key: dark  label: "Dark" }
    }
}
component Picker {
    state open: bool = false
    Column { Choice { open: bind(open) } }
}
view V { Column { if present { Picker { id: picker } } } }
)view",
                                           "own.kumihimo"))));
    take(own.activate("picker/theme-trigger"));
    take(own.activate("picker/theme-option-dark"));
    check(theme.read() == "dark" && !own.semantic("picker/theme-option-dark"),
          "A component's own state must open and close its Dropdown");
    take(own.update([&](Change& change) { change.set(present, false); }));
    const auto late = own.invoke("state.theme.light");
    check(theme.read() == "dark" && (!late || !late.value->replaced),
          "A command that sets a state that left must fail without changing anything");

    // Composed inside a C++ instance, its IDs and states are that instance's.
    const auto part = take(Runtime::load_view(source, "v.kumihimo"));
    Runtime host({.viewport = {400, 800}, .text = &text});
    ViewScope names;
    names.state("tab", host.state("tab", std::string("one")));
    names.state("extra", host.state("extra", false));
    names.state("title", host.state("title", std::string("T")));
    take(host.mount([&](const Scope& root) {
        std::vector<Element> made;
        for (const auto* side : {"left", "right"}) made.push_back(take(part.compose(names, root.child(side))));
        return Column(std::move(made));
    }));
    take(host.activate("left/first/slider"));
    check(take(host.semantic("left/first/slider")).name == "Count: 4" &&
              take(host.semantic("right/first/slider")).name == "Count: 3",
          "One view composed in two scopes must keep two states");
}

// Slot props: a component passes its own state, the item it repeats and a command to the content its caller writes.
void slot_props() {
    PlaceholderTextShaper text;
    const std::string source = R"view(
component Listing {
    prop heading: string
    prop go: command
    state chosen: string = "none"
    state open: bool = false
    slot row(label: string, open: binding<bool>, on_row: command)
    slot foot(chosen: string)
    Column {
        Checkbox { id: all  label: heading  checked: bind(open) }
        for item in items {
            Slot { name: row  key: item.id  label: item.label  open: bind(open)  on on_row: go }
        }
        Slot { name: foot  chosen: chosen }
    }
}
component Entry {
    prop label: string
    state count: int = 0
    Column { Slider { id: "count"  label: label  value: bind(count)  min: 0  max: 9  step: 1 } }
}
component Framed {
    prop heading: string
    slot body(label: string)
    Column {
        Listing {
            id: inner
            heading: heading
            on go: app.go
            slot row(label) { Slot { name: body  label: heading + label } }
        }
    }
}
view V {
    Column {
        for owner in owners {
            Listing {
                key: owner
                heading: owner
                on go: app.go
                slot row(label, open, on_row) {
                    Entry { id: entry  label: owner + label }
                    Checkbox { id: "open"  label: "Open"  checked: bind(open) }
                    Button { id: "go"  label: title  on activate: on_row }
                    if open { Text { id: note  text: "Shown" } }
                }
                slot foot(chosen) { Text { id: foot  text: owner + chosen } }
            }
        }
        Framed { id: framed  heading: ">"  slot body(label) { Text { id: line  text: title + label } } }
    }
}
)view";
    Runtime app({.viewport = {600, 2000}, .text = &text});
    int went = 0;
    const auto record = [](const char* id, const char* label) {
        return ViewRecord{{"id", std::string(id)}, {"label", std::string(label)}};
    };
    const auto items = app.state("items", std::vector<ViewRecord>{record("a", "A"), record("b", "B")});
    app.state("owners", std::vector<std::string>{"x", "y"});
    const auto title = app.state("title", std::string("T"));
    take(app.command(Command("app.go", "Go").run([&](Change&) { ++went; })));
    const auto shown = [&](std::string_view id) { return take(app.semantic(id)).name; };
    take(app.mount(take(Runtime::load_view(source, "v.kumihimo"))));
    check(shown("x/a/entry/count") == "xA: 0" && shown("y/b/entry/count") == "yB: 0" && shown("x/foot") == "xnone",
          "Slot content must read its caller's names and what its component passes");
    check(shown("framed/inner/b/line") == "T>B", "A component must pass a slot prop on through its own slot");
    take(app.activate("x/a/entry/count"));
    take(app.activate("x/a/entry/count"));
    take(app.activate("x/b/entry/count"));
    take(app.activate("x/b/open"));
    check(take(app.semantic("x/all")).selected == true && take(app.semantic("x/a/open")).selected == true &&
              take(app.semantic("y/all")).selected != true && app.semantic("x/a/note") && !app.semantic("y/a/note"),
          "A binding slot prop must change its own component's state");
    take(app.activate("y/a/go"));
    check(went == 1, "A command slot prop must request its caller's command");
    take(app.update([&](Change& change) {
        change.set(items, std::vector<ViewRecord>{record("c", "C"), record("b", "B2"), record("a", "A2")});
    }));
    check(shown("x/a/entry/count") == "xA2: 2" && shown("x/b/entry/count") == "xB2: 1" &&
              shown("x/c/entry/count") == "xC: 0" && shown("y/a/entry/count") == "yA2: 0" &&
              shown("framed/inner/a/line") == "T>A2",
          "Reordered slot content must keep its item's state and read its item's values");
    take(app.update([&](Change& change) { change.set(title, std::string("U")); }));
    check(shown("x/c/go") == "U" && shown("framed/inner/c/line") == "U>C",
          "Slot content must follow its caller's names");
    take(app.update([&](Change& change) { change.set(items, std::vector<ViewRecord>{}); }));
    check(!app.semantic("x/a/entry/count") && shown("x/foot") == "xnone",
          "A slot placed for no item must leave its content out without a report");

    // Content that takes no prop is still composed once for each Slot.
    Runtime plain({.viewport = {300, 300}, .text = &text});
    take(plain.mount(take(Runtime::load_view(
        "component C { slot s(a: string) Column { Column { Slot { name: s a: \"1\" } } if true { Slot { name: s a: "
        "\"2\" } } } } view V { C { slot s { Text { text: \"Same\" } } } }",
        "v.kumihimo"))));
    const std::string form = "component C {\n    slot s(a: string, b: binding<bool>)\n    Column { Slot { name: s  a: "
                             "\"1\" } }\n}\n\nview V {\n    C { slot s(a, b) { Text { text: a } } }\n}\n";
    check(take(format_view("component C { slot  s ( a:string,b : binding<bool> ) Column { Slot { name: s  a: \"1\" } "
                           "} } view V { \n C { slot s( a,b ){ Text { text: a } } } }",
                           "v.kumihimo")) == form &&
              take(format_view(form, "v.kumihimo")) == form,
          "format_view must keep slot declarations and the props a fill takes");
}

// A component whose root is a widget of several parts names them by its invocation's ID, also through another
// component, and keeps whether its list is open as state of its own.
void composite_roots() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {400, 600}, .text = &text});
    const auto value = app.state("value", std::string("a"));
    app.state("shared", false);
    for (const auto* name : {"second", "third"}) app.state(name, std::string("a"));
    take(app.mount(take(Runtime::load_view(R"view(
component Choice {
    prop value: binding<string>
    state open: bool = false
    ComboBox {
        label: "Choice"
        selected: bind(value)
        open: bind(open)
        Option { key: a  label: "A" }
        Option { key: b  label: "B" }
    }
}
component Bare {
    ComboBox {
        label: "Bare"
        selected: bind(third)
        open: bind(shared)
        Option { key: a  label: "A" }
        Option { key: b  label: "B" }
    }
}
component Through { Bare { } }
component Named { Column { id: "own" } }
component Renamed { Named { } }
view V {
    Column {
        Choice { id: one  value: bind(value) }
        Choice { id: two  value: bind(second) }
        Through { id: through }
        Named { id: named }
        Renamed { id: renamed }
    }
}
)view",
                                           "v.kumihimo"))));
    take(app.activate("one"));
    check(take(app.semantic("one")).expanded == true && take(app.semantic("two")).expanded != true,
          "A ComboBox at a component's root must take the invocation's ID and open alone");
    take(app.activate("one-option-b"));
    check(value.read() == "b" && take(app.semantic("one")).expanded != true,
          "A ComboBox at a component's root must choose and close");
    const auto there = [&](const char* id) {
        return resolve_target(app.inspection(), AuthorIdTarget{id}).value.has_value();
    };
    check(there("through") && there("through-option-a") && there("named/own") && there("renamed"),
          "A root must take the invocation's ID through another component unless it writes its own");
}

void view_diagnostics() {
    PlaceholderTextShaper text;
    const auto problem = [&](const std::string& source, std::string_view code, std::string_view covered,
                             const char* message) {
        Runtime app({.viewport = {300, 300}, .text = &text});
        app.state("flag", false);
        auto loaded = Runtime::load_view(source, "v.kumihimo");
        const auto errors = loaded ? app.mount(*loaded.value).diagnostics : loaded.diagnostics;
        check(std::any_of(errors.begin(), errors.end(),
                          [&](const Diagnostic& error) {
                              if (error.code != code || !error.source) return false;
                              const auto& span = error.source->location.span;
                              return source.substr(span.begin, span.end - span.begin) == covered;
                          }),
              message);
    };
    const std::string body = " Text { text: \"A\" } } ";
    problem("component C { state on: bool = false" + body + "view V { Column { C { } } }", "view_state", "C { }",
            "An instance without an ID or key must be rejected");
    problem("component C { state on: bool = \"no\"" + body + "view V { Column { C { id: c } } }", "view_value",
            "\"no\"", "A first value of another type must be rejected");
    problem("component C { state on: int = 1.5" + body + "view V { Column { C { id: c } } }", "view_value", "1.5",
            "An int state must start from a whole number");
    problem("component C { state on: bool" + body, "view_syntax", "Text", "A state must have a first value");
    problem("component C { state on: list = 1" + body, "view_syntax", "list", "A state must have a known type");
    problem("component C { state On: bool = true" + body, "view_syntax", "On", "A state must have a bindable name");
    problem("component C { prop on: bool state on: bool = true" + body, "view_syntax", "state on: bool = true",
            "A state must not share a prop's name");
    problem("component C { state on: bool = true prop a: bool" + body, "view_syntax", "prop",
            "Props must come before states");
    // What a Slot passes, reported where it is written.
    const auto slot = [&](std::string_view place, std::string_view fill, std::string_view code,
                          std::string_view covered, const char* message) {
        problem("component C { slot s(a: string, on: binding<bool>) Column { " + std::string(place) +
                    " } } view V { Column { C { " + std::string(fill) + " } } }",
                code, covered, message);
    };
    const std::string_view placed = "Slot { name: s a: \"A\" on: bind(flag) }";
    slot("Slot { name: s a: \"A\" }", "", "view_property", "Slot { name: s a: \"A\" }",
         "A missing slot prop must be reported");
    slot("Slot { name: s a: 4 on: bind(flag) }", "", "view_value", "4", "A slot prop of another type must be reported");
    slot("Slot { name: s a: \"A\" on: true }", "", "view_value", "true", "A binding slot prop must bind a state");
    slot("Slot { name: s a: \"A\" on: bind(flag) b: 1 }", "", "view_property", "b: 1",
         "An unknown slot prop must be reported where the Slot passes it");
    slot(placed, "slot s(b) { }", "view_property", "b", "An unknown slot prop must be reported where a fill takes it");
    slot(placed, "slot s { Text { text: a } }", "view_name", "a", "A fill must name the slot props it reads");
    slot("Slot { }", "", "view_syntax", "slot s(a: string, on: binding<bool>)", "A declared slot must be placed");
    problem("component C { slot s() Column { Slot { name: s } } }", "view_syntax", ")",
            "A slot declaration must pass a prop");
    problem("component C { slot s(a: string = \"b\") Column { Slot { name: s } } }", "view_syntax", "\"b\"",
            "A slot prop must take no default");
    problem("component C { Column { Slot { name: s } } } view V { C { slot s(a) { } } }", "view_property", "a",
            "A slot that passes nothing must give no props");
    const std::string view = "component C { state on: bool = true Column { Checkbox { id: c label: \"C\" checked: "
                             "bind(on) } } } view V { input a: string Column { C { id: c } } }";
    const auto loaded = take(Runtime::load_view(view, "v.kumihimo"));
    check(check_view(loaded).empty(), "check_view must accept a component's own state in a view with an interface");
    check(has(loaded.compose(ViewScope().value("a", Value<std::string>(std::string()))).diagnostics, "view_state"),
          "Composing a component's state without a Scope must be reported");
    // Slot content belongs to the file that writes it, wherever the component that places it is defined.
    const std::string calling = "import \"c.kumihimo\" view V { input names: list<string> binding flag: bool Column { "
                                "C { slot s(a) { Text { text: a } Text { text: wrong } } } } }";
    const auto across = take(LoadedView::parse(calling, "v.kumihimo", [](std::string_view) {
        return std::optional<std::string>("component C { slot s(a: string, on: binding<bool>) Column { for n in "
                                          "names { Slot { name: s a: n on: bind(flag) } } } }");
    }));
    const auto found = check_view(across);
    check(found.size() == 1 && found.front().code == "view_name" && found.front().source &&
              found.front().source->location.file == "v.kumihimo" &&
              found.front().source->location.span.begin == calling.find("wrong"),
          "check_view must check slot content once, where its caller writes it");
    const auto formatted = take(format_view("component C{prop a:string state  on:bool=true Column{}}", "v.kumihimo"));
    check(formatted.find("    state on: bool = true\n") != std::string::npos &&
              take(format_view(formatted, "v.kumihimo")) == formatted,
          "format_view must write a state on its own line");
}

// Keyed instances that come and go for long leave nothing behind.
void churn() {
    Rows rows(true, {{"a", "task"}});
    take(rows.app.activate("a/done"));
    for (int i = 0; i < 150; ++i) {
        const auto id = std::to_string(i);
        take(rows.show({{"a", "task"}, {"r" + id, "task"}, {"s" + id, "note"}, {"t" + id, "task"}}));
    }
    check(rows.done("a/done"), "An instance must keep its state while others come and go");
}
} // namespace

int main() {
    try {
        keyed_instances(false);
        keyed_instances(true);
        parity();
        nested_and_rejected();
        misuse();
        view_states();
        slot_props();
        composite_roots();
        view_diagnostics();
        churn();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "scope, keyed instance, local state, hidden content, reload and diagnostic checks passed\n";
}
