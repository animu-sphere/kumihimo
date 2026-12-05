#include <kumihimo/ui/runtime.hpp>
#include "../check.hpp"
#include <iostream>

using namespace kumihimo;
using namespace kumihimo::authoring;
using kumihimo::test::check;
using kumihimo::test::has;
using namespace std::chrono_literals;

static_assert(!std::is_copy_constructible_v<Runtime>);

namespace {
template<class T> T take(Result<T> result) {
    if (!result) throw std::runtime_error(result.diagnostics.front().code + ": " + result.diagnostics.front().message);
    return std::move(*result.value);
}
constexpr Size viewport{320, 160};

Point center(const Runtime& runtime, std::string_view id) {
    const auto target = take(resolve_target(runtime.inspection(), AuthorIdTarget{std::string(id)}));
    const auto box = runtime.inspection().elements[target.index].geometry->border_box;
    return {box.origin.x + box.size.width / 2, box.origin.y + box.size.height / 2};
}

// Commands run after dispatch from every input route, and application data changes only on acceptance.
void commands_and_routes() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    int count = 0;
    std::vector<CommandSource> sources;
    const auto shown = app.state("shown", 0);
    const auto label = app.computed("label", [shown] { return "Count " + std::to_string(shown.read()); });
    check(app.command(Command("app.add", "Add").action("add").run([&](Change& change) {
                 sources.push_back(change.source());
                 const int next = shown.read() + 1;
                 change.set(shown, next);
                 change.on_accept([&count, next] { count = next; });
             }))
              .empty(),
          "Registration before mount must succeed");
    check(has(app.dispatch({1us, FocusNext{}}, CommandSource::keyboard).diagnostics, "runtime_unmounted", "") &&
              has(app.activate("add").diagnostics, "runtime_unmounted", ""),
          "Input before mount must be rejected");
    check(take(app.mount(Column({Text(label).id("label"), Button("Add", "add").id("add")}).id("form").gap(8))).replaced,
          "Mount must accept the first presentation");
    check(has(app.mount(Text("again")).diagnostics, "runtime_mounted", "") &&
              has(app.command(Command("app.late", "Late")), "runtime_mounted", ""),
          "Mounting twice and late registration must be rejected");
    check(take(app.semantic("label")).name == "Count 0" && !app.focused() && !app.frame().commands.empty(),
          "Initial presentation differs");

    // Logical focus, then keyboard activation.
    check(take(app.dispatch({1us, FocusNext{}}, CommandSource::keyboard)).executions.empty() &&
              app.focused() == "add" && take(app.semantic("add")).focused,
          "Focus movement must update the accepted observation without a command");
    auto update = take(app.dispatch({2us, Activate{}}, CommandSource::keyboard));
    check(update.replaced && update.executions.size() == 1 && update.executions[0].invocation.command == "app.add" &&
              count == 1 && take(app.semantic("label")).name == "Count 1" && app.focused() == "add",
          "Keyboard activation differs");
    // Pointer press and release on the button; a press alone requests nothing.
    const auto add = center(app, "add");
    check(take(app.dispatch({3us, PointerDown{{1}, add}}, CommandSource::pointer)).executions.empty() && count == 1,
          "A pointer press alone must not run the command");
    check(take(app.dispatch({4us, PointerUp{{1}, add}}, CommandSource::pointer)).executions.size() == 1 && count == 2,
          "Pointer release differs");
    // Semantic activation and a node-free request.
    check(take(app.activate("add")).executions.size() == 1 && count == 3, "Semantic activation differs");
    check(take(app.invoke("app.add")).executions.size() == 1 && count == 4 &&
              take(app.semantic("label")).name == "Count 4",
          "Node-free invocation differs");
    check(sources == std::vector<CommandSource>{CommandSource::keyboard, CommandSource::pointer,
                                                CommandSource::accessibility, CommandSource::agent},
          "Command sources differ");
    const auto key = take(app.dispatch({5us, KeyDown{Key::a}}, CommandSource::keyboard));
    check(!key.consumed && !key.replaced && key.executions.empty() && !app.invoke("app.missing"),
          "Keys outside a text field must change nothing, and unknown commands must be rejected");
}

// A disabled command disables its control and rejects every route.
void eligibility() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    const auto allowed = app.state("allowed", false);
    int runs = 0;
    (void)app.command(Command("app.save", "Save").enabled(allowed).run([&](Change&) { ++runs; }));
    take(app.mount(Column({Button("Save", "app.save").id("save")})));
    check(!take(app.semantic("save")).enabled && !app.activate("save") && !app.invoke("app.save") && runs == 0,
          "A disabled command must disable its control and reject requests");
    check(take(app.dispatch({1us, FocusNext{}}, CommandSource::keyboard)).executions.empty() && !app.focused(),
          "A disabled control must not take focus");
    check(take(app.update([&](Change& change) { change.set(allowed, true); })).replaced &&
              take(app.semantic("save")).enabled,
          "A host update must re-read command states");
    check(take(app.activate("save")).executions.size() == 1 && runs == 1, "An enabled command must run");
}

// A rejected replacement restores staged observations and keeps the accepted presentation and data.
void rejection() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    const auto broken = app.state("broken", false);
    const auto status = app.state("status", std::string("Ready"));
    bool applied = false;
    (void)app.command(Command("app.break", "Break").run([&](Change& change) {
        change.set(status, std::string("Broken"));
        change.set(broken, true);
        change.on_accept([&] { applied = true; });
    }));
    (void)app.command(Command("app.refuse", "Refuse").run([&](Change& change) {
        change.set(status, std::string("Refused"));
        change.fail("app_refused", "The application refused the change.");
    }));
    // Composed again for every replacement: an empty Label target fails lowering.
    take(app.mount([&] {
        return Column({Text(status).id("status"), Label("Name", broken.read() ? "" : "status").id("caption")});
    }));
    const auto before = app.inspection();
    const auto failed = app.invoke("app.break");
    check(!failed && has(failed.diagnostics, "label_target", "/root/children/1") && !applied && !broken.read() &&
              status.read() == "Ready" && app.inspection() == before,
          "A rejected replacement must restore observations and keep the accepted presentation");
    const auto refused = take(app.invoke("app.refuse"));
    check(!refused.replaced && refused.executions.size() == 1 &&
              refused.executions[0].outcome.status == CommandOutcomeStatus::error && status.read() == "Ready" &&
              app.inspection() == before,
          "A failed change must write nothing");
    check(take(app.update([&](Change& change) { change.set(status, std::string("Updated")); })).replaced &&
              take(app.semantic("status")).name == "Updated",
          "The runtime must keep working after a rejection");
}

// Resizing lays the same composition out again.
void resize() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    take(app.mount(Column({Text("Wide").id("wide")}).id("root")));
    const auto width = [&] {
        const auto root = take(resolve_target(app.inspection(), AuthorIdTarget{"root"}));
        return app.inspection().elements[root.index].geometry->border_box.size.width;
    };
    check(width() == viewport.width, "Initial width differs");
    check(take(app.resize({200, 100})).replaced && width() == 200 && app.viewport() == Size{200, 100},
          "Resize differs");
    check(!app.resize({-1, 100}) && width() == 200 && app.viewport() == Size{200, 100},
          "An invalid viewport must keep the accepted presentation");
}
Rect box(const Runtime& runtime, std::string_view id) {
    const auto target = take(resolve_target(runtime.inspection(), AuthorIdTarget{std::string(id)}));
    return runtime.inspection().elements[target.index].geometry->border_box;
}
bool inside(Rect inner, Rect outer) {
    return inner.origin.y >= outer.origin.y && inner.origin.y + inner.size.height <= outer.origin.y + outer.size.height;
}

// Offsets live under author IDs: focus moves and command replacements reveal focus, wheels move the boxes
// under the pointer, and a command can request an offset itself.
void scrolling() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto shown = app.state("shown", true);
    int picks = 0;
    (void)app.command(Command("app.pick", "Pick").run([&](Change& change) { change.on_accept([&] { ++picks; }); }));
    (void)app.command(Command("app.top", "Top").run([](Change& change) { change.scroll("list", {}); }));
    (void)app.command(Command("app.bad", "Bad").run([&](Change& change) {
        change.set(shown, false);
        change.scroll("missing", {0, 8});
    }));
    take(app.mount([&] {
        std::vector<Element> items;
        for (int i = 0; i < 6; ++i)
            items.push_back(Button("Item " + std::to_string(i), "app.pick").id("item-" + std::to_string(i)));
        std::vector<Element> rows;
        if (shown.read()) rows.push_back(ScrollView(std::move(items)).id("list").height(60.f).gap(8));
        rows.push_back(Button("After", "app.pick").id("after"));
        return Column(std::move(rows)).id("root");
    }));
    const auto offset = [&] { return app.scroll("list")->offset.y; };
    check(app.scroll("list") && offset() == 0 && !app.scroll("root") && !app.scroll("missing"),
          "Initial scroll geometry differs");

    // Moving focus to a clipped item scrolls it into view without a command.
    for (int i = 0; i < 6; ++i)
        check(take(app.dispatch({at(), FocusNext{}}, CommandSource::keyboard)).executions.empty(),
              "Focus navigation must not run a command");
    check(app.focused() == "item-5" && offset() > 0 && inside(box(app, "item-5"), box(app, "list")),
          "Focus navigation must reveal the focused item");
    const auto revealed = offset();

    // A wheel scrolls the box under the pointer and leaves focus where it is.
    auto wheel = take(app.dispatch({at(), Scroll{center(app, "list"), {0, -4096}}}, CommandSource::pointer));
    check(wheel.replaced && wheel.executions.empty() && offset() == 0 && app.focused() == "item-5" &&
              !inside(box(app, "item-5"), box(app, "list")),
          "A wheel must scroll without moving or revealing focus");
    check(!take(app.dispatch({at(), Scroll{center(app, "after"), {0, 40}}}, CommandSource::pointer)).replaced,
          "A wheel outside every scroll box must not replace the presentation");

    // A host update keeps the offset; a command replacement reveals focus again.
    check(take(app.update([](Change&) {})).replaced && offset() == 0, "A host update must not reveal focus");
    check(take(app.resize({300, 160})).replaced && offset() == 0,
          "A resize must keep focus the user scrolled away from");
    check(take(app.invoke("app.pick")).replaced && picks == 1 && offset() == revealed,
          "A command replacement must reveal focus");
    check(take(app.resize(viewport)).replaced && offset() == revealed, "A resize must keep revealed focus in view");

    // A command can request an offset itself; that replacement does not reveal focus.
    check(take(app.invoke("app.top")).replaced && offset() == 0, "A requested offset must not reveal focus");
    const auto before = app.inspection();
    const auto bad = app.invoke("app.bad");
    check(!bad && has(bad.diagnostics, "runtime_scroll_target", "") && shown.read() && app.inspection() == before,
          "An offset for a missing scroll box must reject the change");

    // A primary press focuses the control it presses; the release runs its command.
    const auto after = center(app, "after");
    check(take(app.dispatch({at(), PointerDown{{1}, after, PointerButton::secondary}}, CommandSource::pointer))
                  .executions.empty() &&
              app.focused() == "item-5",
          "A secondary press must not move focus");
    (void)take(app.dispatch({at(), PointerUp{{1}, after, PointerButton::secondary}}, CommandSource::pointer));
    check(take(app.dispatch({at(), PointerDown{{1}, after}}, CommandSource::pointer)).executions.empty() &&
              app.focused() == "after" && take(app.semantic("after")).focused,
          "A primary press must focus its control");
    check(take(app.dispatch({at(), PointerUp{{1}, after}}, CommandSource::pointer)).executions.size() == 1 &&
              picks == 2,
          "The release must run the pressed control's command");

    // An absent scroll box keeps its offset until its branch returns.
    (void)take(app.dispatch({at(), Scroll{center(app, "list"), {0, 24}}}, CommandSource::pointer));
    const auto kept = offset();
    check(take(app.update([&](Change& change) { change.set(shown, false); })).replaced && !app.scroll("list"),
          "Hiding the list differs");
    check(take(app.update([&](Change& change) { change.set(shown, true); })).replaced && kept > 0 && offset() == kept,
          "A returning scroll box must keep its offset");

    // A wheel over a scroll box without an author ID cannot keep its offset, so it is rejected.
    Runtime unnamed({.viewport = viewport, .text = &text});
    take(unnamed.mount(Column({ScrollView({Text("A"), Text("B"), Text("C"), Text("D"), Text("E")}).height(24.f)})));
    const auto rejected = unnamed.dispatch({at(), Scroll{{8, 8}, {0, 40}}}, CommandSource::pointer);
    check(!rejected && has(rejected.diagnostics, "runtime_scroll_id", ""),
          "A wheel over a scroll box without an author ID must be rejected");
}

// Key and text input on a focused text field become edits of its presented state, run through its command.
void text_editing() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto name = app.state("name", take(make_text_edit_state(1, "Ada")));
    const auto notes = app.state("notes", take(make_text_edit_state(2, "", TextLines::multiple)));
    int presses = 0, edits = 0;
    (void)app.command(Command("app.name", "Name").action("name").run([&](Change& change) {
        if (const auto* edited = change.edited()) {
            change.set(name, *edited);
            ++edits;
        } else {
            ++presses;
        }
    }));
    (void)app.command(Command("app.notes", "Notes").action("notes").run([&](Change& change) {
        if (const auto* edited = change.edited()) change.set(notes, *edited);
    }));
    take(app.mount(Column({authoring::TextInput("Name", name, "name").id("field"),
                           TextEditor("Notes", notes, "notes").id("notes")})
                       .id("form")));
    const auto send = [&](auto data) { return take(app.dispatch({at(), data}, CommandSource::keyboard)); };
    const auto value = [&](std::string_view id) { return take(app.semantic(id)).value.value_or(""); };

    // Without a focused text field, keys and text change nothing.
    const auto unfocused = send(kumihimo::TextInput{"x"});
    check(!unfocused.consumed && !unfocused.replaced && unfocused.executions.empty() && name.read().text == "Ada",
          "Text without a focused field must change nothing");

    // Committed text replaces the selection at the caret; the command accepts the edited state.
    (void)send(FocusNext{});
    auto update = send(kumihimo::TextInput{"!"});
    check(update.consumed && update.replaced && update.executions.size() == 1 &&
              update.executions[0].invocation.command == "app.name" &&
              update.executions[0].invocation.source == CommandSource::keyboard && edits == 1 &&
              name.read().text == "Ada!" && name.read().revision == 2 && value("field") == "Ada!",
          "Text input must edit the focused field through its command");
    // Shift extends the selection, which Backspace erases; Control+A selects everything.
    (void)send(KeyDown{Key::left, {.shift = true}});
    check(name.read().anchor == 4 && name.read().caret == 3, "Shift+Left must extend the selection");
    (void)send(KeyDown{Key::backspace});
    check(name.read().text == "Ada" && name.read().caret == 3, "Backspace must erase the selection");
    (void)send(KeyDown{Key::a, {.control = true}});
    check(name.read().anchor == 0 && name.read().caret == 3, "Control+A must select the whole text");
    (void)send(kumihimo::TextInput{"Grace Hopper"});
    (void)send(KeyDown{Key::backspace, {.control = true}});
    check(name.read().text == "Grace ", "Control+Backspace must erase a word");
    (void)send(KeyDown{Key::home});
    (void)send(KeyDown{Key::right, {.shift = true, .control = true}});
    check(name.read().anchor == 0 && name.read().caret == 6, "Control+Shift+Right must extend by a word");
    (void)send(KeyDown{Key::end});
    (void)send(KeyDown{Key::delete_key});
    check(name.read().text == "Grace " && name.read().caret == 6 && edits == 10,
          "A key at the end of the text still edits, keeping the text");

    // Character keys are taken without an edit, since their text follows; other keys are left to the host.
    const auto character = send(KeyDown{Key::g});
    check(character.consumed && character.executions.empty() && !character.replaced,
          "A character key must be taken without an edit");
    for (const auto& key : {KeyDown{Key::enter}, KeyDown{Key::tab}, KeyDown{Key::escape}, KeyDown{Key::up},
                            KeyDown{Key::s, {.control = true}}, KeyDown{Key::left, {.alt = true}}})
        check(!send(key).consumed && name.read().text == "Grace ", "Keys a text field does not take must not edit");
    check(!send(KeyUp{Key::g}).consumed && edits == 10, "A key release must not edit");

    // A rejected edit is a failed execution: the command's work does not run and nothing changes.
    const auto before = app.inspection();
    const auto rejected = send(kumihimo::TextInput{std::string(max_text_edit_bytes, 'x')});
    check(rejected.consumed && !rejected.replaced && rejected.executions.size() == 1 &&
              rejected.executions[0].outcome.status == CommandOutcomeStatus::error &&
              has(rejected.executions[0].outcome.diagnostics, "text_too_long", "/result/host/edit/text") &&
              edits == 10 && name.read().text == "Grace " && app.inspection() == before,
          "A rejected edit must fail without running the command");

    // A press on the field focuses it and runs the command without an edit.
    (void)send(FocusNext{});
    check(app.focused() == "notes", "Focus must reach the editor");
    const auto field = center(app, "field");
    (void)take(app.dispatch({at(), PointerDown{{1}, field}}, CommandSource::pointer));
    check(app.focused() == "field", "A press must focus the field");
    (void)take(app.dispatch({at(), PointerUp{{1}, field}}, CommandSource::pointer));
    check(presses == 1 && edits == 10 && name.read().text == "Grace ", "A press must run the command without an edit");

    // Enter inserts a line break only in a multiple-line field.
    (void)send(FocusNext{});
    (void)send(kumihimo::TextInput{"one"});
    check(send(KeyDown{Key::enter}).consumed, "Enter must be taken by a multiple-line field");
    (void)send(kumihimo::TextInput{"two"});
    check(notes.read().text == "one\ntwo" && value("notes") == "one\ntwo" && name.read().text == "Grace ",
          "A multiple-line field must take Enter as a line break");
}
} // namespace

int main() {
    try {
        commands_and_routes();
        eligibility();
        rejection();
        resize();
        scrolling();
        text_editing();
        std::cout << "Runtime facade command, input, rejection, resize, scrolling and text editing checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
