#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/input/collection_selection.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/replay/replay_serialization.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include "../check.hpp"
#include <iostream>

using namespace kumihimo;
using namespace kumihimo::authoring;
using kumihimo::test::check;
using kumihimo::test::has;
using namespace std::chrono_literals;

static_assert(!std::is_copy_constructible_v<Runtime>);
template<class T>
concept Bindable = requires(Signal<T> state) { authoring::bind(state); };
static_assert(Bindable<bool> && Bindable<TextEditState> && Bindable<int> && Bindable<float> && Bindable<std::string> &&
                  Bindable<double> && !Bindable<long> && !Bindable<std::vector<std::string>>,
              "Only states a control presents can be bound");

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
    const auto added = app.command(Command("app.add", "Add").action("add").run([&](Change& change) {
        sources.push_back(change.source());
        const int next = shown.read() + 1;
        change.set(shown, next);
        change.on_accept([&count, next] { count = next; });
    }));
    check(added && added.value->id() == "app.add" && added.diagnostics.empty(),
          "Registration before mount must succeed");
    check(has(app.dispatch({1us, FocusNext{}}, CommandSource::keyboard).diagnostics, "runtime_unmounted", "") &&
              has(app.activate("add").diagnostics, "runtime_unmounted", ""),
          "Input before mount must be rejected");
    check(take(app.mount(Column({Text(label).id("label"), Button("Add", "add").id("add")}).id("form").gap(8))).replaced,
          "Mount must accept the first presentation");
    check(has(app.mount(Text("again")).diagnostics, "runtime_mounted", "") &&
              has(app.command(Command("app.late", "Late")).diagnostics, "runtime_mounted", ""),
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
    const auto offset = [&] { return app.scroll("list")->geometry.offset.y; };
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
    for (const auto key : {Key::minus, Key::equal, Key::slash, Key::right_bracket})
        check(send(KeyDown{key}).consumed && !send(KeyDown{key, {.control = true}}).consumed &&
                  name.read().text == "Grace ",
              "A punctuation key must be taken as a letter is, and left to shortcuts with Control");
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

    // A press on the field's value focuses it and places the caret at the pressed offset through its command;
    // moving the pressed pointer extends the selection, clamped to the text, until release.
    (void)send(FocusNext{});
    check(app.focused() == "notes", "Focus must reach the editor");
    const auto pointer = [&](auto data) { return take(app.dispatch({at(), data}, CommandSource::pointer)); };
    const auto shown = box(app, "field-value");
    const Point start{shown.origin.x + 1, shown.origin.y + shown.size.height / 2};
    const Point past{shown.origin.x + shown.size.width + 40, start.y};
    const auto pressed = pointer(PointerDown{{1}, start});
    check(pressed.consumed && app.focused() == "field" && name.read().anchor == 0 && name.read().caret == 0 &&
              edits == 11 && pressed.executions.size() == 1 &&
              pressed.executions[0].invocation.source == CommandSource::pointer,
          "A press must focus the field and place the caret through its command");
    check(pointer(PointerMove{{1}, past}).consumed && name.read().anchor == 0 && name.read().caret == 6 &&
              edits == 12 && app.captured() == std::nullopt,
          "A drag must extend the selection to the offset under the pointer");
    check(pointer(PointerUp{{1}, past}).consumed && edits == 12, "A release at the same offset must change nothing");
    (void)pointer(PointerMove{{1}, start});
    check(edits == 12 && name.read().caret == 6, "A move after release must not extend the selection");
    // Shift extends from the anchor; a press at the text's end collapses the caret there.
    (void)send(KeyDown{Key::home});
    for (int i = 0; i < 3; ++i) (void)send(KeyDown{Key::right});
    const Point third{app.caret()->origin.x, start.y}; // Where offset 3 is presented.
    (void)pointer(PointerDown{{2}, start});
    (void)pointer(PointerUp{{2}, start});
    check(name.read().anchor == 0 && name.read().caret == 0, "A press must collapse the selection");
    (void)pointer(PointerDown{{3}, third, PointerButton::primary, {.shift = true}});
    (void)pointer(PointerUp{{3}, third});
    check(name.read().anchor == 0 && name.read().caret == 3,
          "Shift and a press must extend the selection from its anchor");
    const Point end{shown.origin.x + shown.size.width - 1, start.y};
    (void)pointer(PointerDown{{4}, end});
    (void)pointer(PointerCancel{{4}});
    check(name.read().anchor == 6 && name.read().caret == 6 && presses == 0 && name.read().text == "Grace ",
          "A press at the end must collapse the caret there without an activation");

    // A second press soon after selects the word under the pointer, also on the right half of its last letter, and
    // its drag whole words.
    (void)send(kumihimo::TextInput{"Hopper"});
    const auto presented = box(app, "field-value");
    const float letter = (app.caret()->origin.x - presented.origin.x) / 12;
    const auto within = [&](float column) { return Point{presented.origin.x + column * letter, start.y}; };
    const auto before_words = edits;
    (void)pointer(PointerDown{{5}, within(4.8f)});
    (void)pointer(PointerUp{{5}, within(4.8f)});
    const auto word = pointer(PointerDown{{5}, within(4.8f)});
    check(word.executions.size() == 1 && name.read().anchor == 0 && name.read().caret == 5 && edits == before_words + 2,
          "A double click must select the word through the field's command");
    (void)pointer(PointerMove{{5}, within(7.5f)});
    (void)pointer(PointerUp{{5}, within(7.5f)});
    check(name.read().anchor == 0 && name.read().caret == 12 && name.read().text == "Grace Hopper",
          "A double click's drag must select whole words");
    (void)send(KeyDown{Key::end});
    (void)send(KeyDown{Key::backspace, {.control = true}});

    // Enter inserts a line break only in a multiple-line field.
    (void)send(FocusNext{});
    (void)send(kumihimo::TextInput{"one"});
    check(send(KeyDown{Key::enter}).consumed, "Enter must be taken by a multiple-line field");
    (void)send(kumihimo::TextInput{"two"});
    check(notes.read().text == "one\ntwo" && value("notes") == "one\ntwo" && name.read().text == "Grace ",
          "A multiple-line field must take Enter as a line break");

    // Home, End, Up and Down address the presented rows; successive Up and Down keep the column they began at.
    (void)send(KeyDown{Key::a, {.control = true}});
    (void)send(kumihimo::TextInput{"abcd\nx\nabcd"});
    const auto caret = [&](std::size_t anchor, std::size_t offset) {
        return notes.read().anchor == anchor && notes.read().caret == offset;
    };
    check(caret(11, 11), "Typed rows differ");
    const auto row = send(KeyDown{Key::home});
    check(row.consumed && row.executions.size() == 1 && caret(7, 7), "Home must reach the row's start");
    (void)send(KeyDown{Key::end});
    check(caret(11, 11), "End must reach the row's end");
    (void)send(KeyDown{Key::up});
    check(caret(6, 6), "Up must reach the shorter row above at its end");
    (void)send(KeyDown{Key::up});
    check(caret(4, 4), "A second Up must keep the column Up began at");
    (void)send(KeyDown{Key::down});
    (void)send(KeyDown{Key::down});
    check(caret(11, 11), "Down must return through the same column");
    (void)send(KeyDown{Key::left});
    (void)send(KeyDown{Key::up});
    (void)send(KeyDown{Key::up});
    check(caret(3, 3), "Another edit must start a new column");
    (void)send(KeyDown{Key::down, {.shift = true}});
    check(caret(3, 6), "Shift+Down must extend the selection from its anchor");
    (void)send(KeyDown{Key::home, {.shift = true}});
    check(caret(3, 5), "Shift+Home must extend to the row's start");
    (void)send(KeyDown{Key::end, {.control = true}});
    check(caret(11, 11), "Control+End must reach the buffer's end");
    (void)send(KeyDown{Key::home, {.shift = true, .control = true}});
    check(caret(11, 0), "Control+Shift+Home must extend to the buffer's start");
    (void)send(KeyDown{Key::up});
    check(caret(0, 0) && notes.read().text == "abcd\nx\nabcd", "Up on the first row must stay on it");
}
// frame_with() adds editing state that the host places to the accepted frame, without asking the shaper again.
void host_editing_paint() {
    struct Shaper final : TextShaper {
        PlaceholderTextShaper cells;
        int calls = 0;
        Result<TextMetrics> measure(std::string_view text, const TextStyle& style,
                                    const TextConstraints& constraints) override {
            ++calls;
            return cells.measure(text, style, constraints);
        }
        Result<GlyphRun> shape(std::string_view text, const TextStyle& style,
                               const TextConstraints& constraints) override {
            ++calls;
            return cells.shape(text, style, constraints);
        }
        std::optional<std::uint64_t> shaping_revision() const override { return 1; }
    } text;
    Runtime app({.viewport = viewport, .text = &text, .text_editing = TextEditingLook{}});
    check(has(app.frame_with({}).diagnostics, "runtime_unmounted", ""), "An unmounted runtime has no frame");
    const auto name = app.state("name", take(make_text_edit_state(1, "one two")));
    take(app.mount(Column({authoring::TextInput("Name", bind(name)).id("field"), Text("Below").id("below")})));
    const auto shown = app.presentation();
    TextEditingPaint editing{*shown.tree.find("field-value")};
    editing.selection = {{{0, 0}, {20, 10}}};
    editing.caret = Rect{{20, 0}, {1, 10}};
    text.calls = 0;
    const auto frame = take(app.frame_with(std::array{editing}));
    check(text.calls == 0, "Editing state must not shape the frame's text again");
    check(frame == take(build_paint_list({&shown.tree, shown.styles, &shown.layout, &text, 0, std::array{editing}})),
          "The frame must be the one painted from the start");
    check(frame.commands.size() == app.frame().commands.size() + 2, "Only the selection and the caret are added");

    // The runtime's own caret is not part of it, and the accepted frame stays as it is.
    take(app.update([](Change& change) { change.focus("field"); }));
    const auto focused = app.presentation();
    editing.node = *focused.tree.find("field-value");
    check(
        app.frame() != take(app.frame_with({})) &&
            take(app.frame_with(std::array{editing})) ==
                take(build_paint_list({&focused.tree, focused.styles, &focused.layout, &text, 0, std::array{editing}})),
        "The host's editing state must replace the runtime's");
    editing.node = *focused.tree.find("field");
    check(!app.frame_with(std::array{editing}), "Editing state belongs to a Text node");
}
// RuntimeOptions::text_editing paints the focused field's caret and selection in frame() and nowhere else.
void editing_paint() {
    PlaceholderTextShaper text;
    const auto compose = [](const auto& name) {
        return Column({authoring::TextInput("Name", bind(name)).id("field"), Button("Other", "other").id("other")})
            .id("form");
    };
    const TextEditingLook look{.selection = {0, 1, 0, .5f}, .blink = {.interval = .5, .timeout = 2}};
    Runtime app({.viewport = viewport, .text = &text, .transitions = true, .text_editing = look});
    Runtime plain({.viewport = viewport, .text = &text, .transitions = true});
    const auto name = app.state("name", take(make_text_edit_state(1, "one two")));
    const auto same = plain.state("name", take(make_text_edit_state(1, "one two")));
    for (auto* runtime : {&app, &plain}) (void)runtime->command(Command("app.other", "Other").action("other"));
    take(app.mount(compose(name)));
    take(plain.mount(compose(same)));
    std::int64_t tick = 0;
    // The same input to both; what the option adds are the rectangles that only its frame has.
    const auto send = [&](auto data) {
        const InputEvent event{std::chrono::microseconds{++tick}, data};
        (void)take(plain.dispatch(event, CommandSource::keyboard));
        return take(app.dispatch(event, CommandSource::keyboard));
    };
    const auto advance = [&](double time) {
        (void)take(plain.advance(time));
        return take(app.advance(time));
    };
    const auto added = [&] {
        std::vector<DrawRect> rects;
        const auto& mine = app.frame().commands;
        const auto& theirs = plain.frame().commands;
        auto at = theirs.begin();
        for (const auto& command : mine) {
            if (at != theirs.end() && *at == command)
                ++at;
            else if (const auto* rect = std::get_if<DrawRect>(&command))
                rects.push_back(*rect);
            else
                check(false, "Only rectangles may be added to the frame");
        }
        check(at == theirs.end(), "The frame must keep the presentation's own commands");
        return rects;
    };
    const auto caret_only = [&] {
        const auto rects = added();
        return rects.size() == 1 && rects[0].rect == *app.caret();
    };
    check(added().empty() && !app.caret_changes_at(), "Without focus no caret is painted");
    (void)advance(10);
    check(send(FocusNext{}).replaced && app.focused() == "field" && caret_only() && app.caret_changes_at() == 10.5,
          "Focus must show the caret in a new frame");
    (void)advance(10.3); // The focus ring has eased in.
    const auto node = *app.presentation().tree.find("field-value");
    check(added()[0].color == app.presentation().styles[node.index].color, "The caret must take the text's color");

    // The selection is painted with the caret, in its own color, and only changes make new frames.
    check(send(KeyDown{Key::left, {.shift = true, .control = true}}).replaced, "A selection must make a new frame");
    auto rects = added();
    check(rects.size() == 2 && rects[0].color == look.selection && rects[1].rect == *app.caret() &&
              rects[0].rect.origin == app.caret()->origin && rects[0].rect.size.width == 3 * 8,
          "The selection must cover the selected text");
    check(!send(KeyUp{Key::left}).replaced, "An input that changes nothing must make no frame");

    // The caret blinks on advance()'s clock alone, and an edit shows it again.
    check(!advance(10.7).replaced && advance(10.8).replaced && added().size() == 1 && app.caret_changes_at() == 11.3 &&
              !app.transitioning(),
          "The caret must hide after its interval and keep the selection");
    (void)send(KeyDown{Key::right});
    check(caret_only() && app.caret_changes_at() == 11.3, "A moved caret must show for a whole interval");
    check(advance(11.3).replaced && added().empty() && advance(11.8).replaced && caret_only() &&
              advance(20).replaced == false && !app.caret_changes_at(),
          "The caret must rest, shown, after the timeout");

    // A preedit is underlined instead.
    (void)take(app.ime({ImeStep::Kind::start}));
    (void)take(app.ime({ImeStep::Kind::update, "ab", 1}));
    (void)take(plain.ime({ImeStep::Kind::start}));
    (void)take(plain.ime({ImeStep::Kind::update, "ab", 1}));
    rects = added();
    check(rects.size() == 2 && rects[0].rect.size == Size{16, 2} && rects[0].color == rects[1].color &&
              rects[1].rect == *app.caret(),
          "A preedit must be underlined");
    check(app.candidate_anchor() == app.caret(), "Candidates must open beside the caret before a conversion");
    (void)take(app.ime({ImeStep::Kind::update, "abc", 3, {{0, 1, true}, {1, 3}}}));
    (void)take(plain.ime({ImeStep::Kind::update, "abc", 3, {{0, 1, true}, {1, 3}}}));
    rects = added();
    check(rects.size() == 3 && rects[0].rect.size == Size{6, 2} && rects[1].rect.size == Size{16, 1} &&
              rects[1].rect.origin.x == rects[0].rect.origin.x + 8,
          "Clauses must be underlined by themselves, the converted one more strongly");
    const auto anchor = *app.candidate_anchor();
    check(anchor.origin == Point{rects[0].rect.origin.x, app.caret()->origin.y} && anchor.size.width == 8 &&
              anchor.size.height == app.caret()->size.height,
          "Candidates must open beside the clause being converted");
    (void)take(app.ime({ImeStep::Kind::cancel}));
    (void)take(plain.ime({ImeStep::Kind::cancel}));

    // A recording keeps the caret and its blinks, and an agent's focus shows it like a key's.
    check(app.record({.animation = ReplayAnimation::clock}).empty(), "Recording must start with a shown caret");
    // Playback so far shows the frame, and nothing was recorded that frame() did not show.
    const auto played_frame = [&] {
        const auto recorded = take(app.recording());
        PlaceholderTextShaper own;
        return take(play_replay(recorded, own)).generations.back().paint == app.frame();
    };
    check(played_frame(), "A recording must start with the caret that is shown");
    (void)send(kumihimo::TextInput{"!"});
    check(played_frame() && added().size() == 1, "An edit must record its caret");
    const auto steps = take(app.recording()).steps.size();
    (void)advance(20.4);
    check(take(app.recording()).steps.size() == steps, "A caret that did not change must record nothing");
    (void)advance(20.5);
    check(added().empty() && played_frame(), "Playback must hide the caret when it blinks");
    (void)advance(21);
    check(added().size() == 1 && played_frame(), "Playback must show the caret again");
    (void)send(KeyDown{Key::left, {.shift = true}});
    check(added().size() == 2 && played_frame(), "Playback must show the selection");
    (void)take(app.ime({ImeStep::Kind::start}));
    (void)take(app.ime({ImeStep::Kind::update, "ab", 1}));
    check(played_frame(), "Playback must underline a preedit");
    (void)take(app.ime({ImeStep::Kind::update, "abc", 1, {{0, 1}, {1, 3, true}}}));
    check(played_frame(), "Playback must underline the clauses of a preedit");
    (void)take(app.ime({ImeStep::Kind::cancel}));
    (void)take(plain.ime({ImeStep::Kind::start}));
    (void)take(plain.ime({ImeStep::Kind::cancel}));
    (void)send(KeyDown{Key::end});
    check(send(FocusNext{}).replaced && added().empty() && !app.caret_changes_at(),
          "A field that loses focus must lose its caret in a new frame");
    check(played_frame(), "Playback must lose the caret too");
    (void)take(plain.focus(*plain.presentation().tree.find("field")));
    check(take(app.focus(*app.presentation().tree.find("field"))).replaced && added().size() == 1,
          "Focus from the host must show the caret");
    const auto recording = take(app.stop_recording());
    const auto played = take(play_replay(recording, text));
    check(!played.generations.empty() && played.generations.back().paint == app.frame(),
          "A recording must play back the frame with its caret");

    // Without a clock the caret stays shown, so its blinks record nothing.
    check(app.record().empty(), "Recording without a clock must start");
    (void)send(KeyDown{Key::home});
    const auto still = take(app.recording()).steps.size();
    (void)advance(21.6);
    check(added().empty() && take(app.recording()).steps.size() == still, "A blink must not record without a clock");
    PlaceholderTextShaper own;
    const auto fixed = take(play_replay(take(app.stop_recording()), own));
    (void)send(KeyDown{Key::end});
    (void)send(KeyDown{Key::home});
    check(fixed.generations.back().paint == app.frame(), "Playback without a clock must show the caret");

    // Every text field shows its caret.
    Runtime number({.viewport = viewport, .text = &text, .text_editing = look});
    const auto scale = number.state("scale", take(make_text_edit_state(1, "1.5")));
    (void)number.command(Command("app.scale", "Scale").action("scale"));
    take(number.mount(Column({NumberInput("Scale", scale, "scale").id("scale")})));
    (void)take(number.focus(*number.presentation().tree.find("scale")));
    check(std::ranges::any_of(number.frame().commands,
                              [&](const DrawCommand& command) {
                                  const auto* rect = std::get_if<DrawRect>(&command);
                                  return rect && rect->rect == *number.caret();
                              }),
          "A NumberInput must show its caret too");
}
// A TextEditor with max_field_height scrolls inside its field, and a selection dragged beyond it goes on with the clock.
void editor_scrolling() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {240, 200}, .text = &text});
    std::string rows = "1";
    for (int row = 2; row <= 40; ++row) rows += "\n" + std::to_string(row);
    const auto notes = app.state("notes", take(make_text_edit_state(1, rows, TextLines::multiple)));
    const auto plain = app.state("plain", take(make_text_edit_state(2, rows, TextLines::multiple)));
    // The bounded editor, and one that shows every row inside a page shorter than it.
    const auto bounded = app.state("bounded", true);
    take(app.mount([&] {
        auto editor =
            bounded.read()
                ? TextEditor("Notes", bind(notes),
                             {.node = {.id = "notes"}, .show_selection_details = false, .max_field_height = 100.f})
                : TextEditor("Plain", bind(plain), {.node = {.id = "plain"}});
        return Column({ScrollView({std::move(editor)}).id("page").height(160.f)}).id("root");
    }));
    std::int64_t tick = 0;
    const auto send = [&](auto data) {
        return take(app.dispatch({std::chrono::microseconds{++tick * 1'000'000}, data}, CommandSource::pointer));
    };
    const auto part = [&](const char* id) {
        const auto view = app.presentation();
        const auto node = *view.tree.find(id);
        return *std::ranges::find_if(view.layout.boxes, [&](const LayoutBox& box) { return box.node == node; });
    };
    const auto offset = [&](const char* id) { return part(id).scroll->offset.y; };
    const auto sight = [&](const char* id) { return part(id).visual_padding_box(); };
    const auto in_sight = [&](const char* id) {
        const auto caret = *app.caret();
        const auto area = sight(id);
        return caret.origin.y >= area.origin.y &&
               caret.origin.y + caret.size.height <= area.origin.y + area.size.height;
    };
    const float limit = part("notes-field").scroll_limit().y;
    check(part("notes-field").border_box.size.height == 100 && limit > 0 && offset("notes-field") == 0,
          "The field must stop growing at its height");

    // Focus and keys keep the caret in sight, with the field's padding at either end; a wheel looks elsewhere.
    (void)send(FocusNext{});
    check(offset("notes-field") == limit && in_sight("notes-field"), "Focus must show the caret at the end");
    (void)send(KeyDown{Key::home, {.control = true}});
    check(offset("notes-field") == 0 && in_sight("notes-field"), "The first row must come back whole");
    for (int row = 0; row < 12; ++row) (void)send(KeyDown{Key::down});
    check(offset("notes-field") > 0 && in_sight("notes-field"), "Down must scroll the rows it reaches into sight");
    const auto area = sight("notes-field");
    const Point over{area.origin.x + 30, area.origin.y + 30};
    const auto before = offset("notes-field");
    (void)send(Scroll{over, {0, 200}});
    check(offset("notes-field") == before + 200 && !in_sight("notes-field"), "A wheel must leave the caret behind");
    (void)take(app.ime({ImeStep::Kind::start}));
    (void)take(app.ime({ImeStep::Kind::update, "ab", 2}));
    check(in_sight("notes-field"), "A preedit must bring its caret into sight");
    (void)take(app.ime({ImeStep::Kind::cancel}));
    (void)send(KeyDown{Key::home, {.control = true}});

    // A drag below the field reaches the last row in sight, and the clock takes it on from the next frame.
    check(app.record({.animation = ReplayAnimation::clock}).empty(), "Recording must start");
    (void)send(PointerDown{{1}, over});
    const auto anchor = notes.read().anchor;
    check(!app.scrolls_selection() && !app.transitioning(), "A press inside must not scroll");
    const Point below{over.x, area.origin.y + area.size.height + 20};
    (void)send(PointerMove{{1}, below});
    const auto reached = notes.read().caret;
    check(app.scrolls_selection() && app.transitioning() && !app.transitions_settle() && offset("notes-field") == 0 &&
              reached > anchor && reached < 20,
          "A drag must reach the last row in sight and ask for frames");
    check(!take(app.advance(50)).replaced && offset("notes-field") == 0, "The first frame must only start the time");
    auto update = take(app.advance(50.05));
    check(update.replaced && std::abs(offset("notes-field") - 10) < .01f && app.time() == 50.05,
          "The field must scroll by the distance and the time");
    check(take(app.advance(60)).replaced && std::abs(offset("notes-field") - 30) < .01f &&
              notes.read().caret > reached && notes.read().anchor == anchor,
          "A pause must not make a jump, and the selection must follow");
    double now = 60;
    while (app.scrolls_selection() && now < 90) (void)take(app.advance(now += .1));
    check(offset("notes-field") == limit && notes.read().caret == rows.size() && !app.transitioning(),
          "The drag must end at the last row and ask for no more frames");
    // Above the field it goes back, until the release.
    (void)send(PointerMove{{1}, {over.x, area.origin.y - 400}});
    (void)take(app.advance(now += .1));
    (void)take(app.advance(now += .1));
    check(std::abs(offset("notes-field") - (limit - 120)) < .01f && notes.read().caret < rows.size(),
          "The speed must have a limit");
    (void)send(PointerUp{{1}, {over.x, area.origin.y - 400}});
    const auto rest = offset("notes-field");
    check(!app.scrolls_selection() && !take(app.advance(now += .1)).replaced && offset("notes-field") == rest,
          "A release must end the scrolling");
    const auto recording = take(app.stop_recording());
    const auto played = take(play_replay(recording, text));
    check(!played.generations.empty() && played.generations.back().paint == app.frame(),
          "A recording must play back the scrolled selection");

    // An editor taller than its page keeps its caret in sight there, and a drag scrolls the page.
    (void)take(app.update([&](Change& change) { change.set(bounded, false); }));
    (void)take(app.focus(*app.presentation().tree.find("plain")));
    check(in_sight("page") && offset("page") > 0, "Focus must show the caret of a tall editor");
    (void)send(KeyDown{Key::home, {.control = true}});
    check(in_sight("page"), "The page must follow the caret up");
    for (int row = 0; row < 15; ++row) (void)send(KeyDown{Key::down});
    check(in_sight("page") && offset("page") > 0, "The page must follow the caret down");
    const auto stayed = offset("page");
    (void)send(KeyDown{Key::up});
    check(offset("page") == stayed, "A caret in sight must not move the page");
    const auto page = sight("page");
    (void)send(PointerDown{{1}, {over.x, page.origin.y + 60}});
    (void)send(PointerMove{{1}, {over.x, page.origin.y + page.size.height + 20}});
    (void)take(app.advance(now += .1));
    (void)take(app.advance(now += .1));
    check(std::abs(offset("page") - stayed - 20) < .01f, "A drag below the page must scroll it");
    (void)send(PointerCancel{{1}});
    check(!app.scrolls_selection(), "A cancelled pointer must end the scrolling");
}
// Control+Z, Control+Y and Control+Shift+Z step through the focused field's accepted edits before the host sees them.
void text_undo() {
    PlaceholderTextShaper text;
    std::string board = "pasted";
    const RuntimeClipboard clipboard{[&]() -> Result<std::string> { return {board, {}}; },
                                     [&](std::string_view copied) {
                                         board = copied;
                                         return std::vector<Diagnostic>{};
                                     }};
    Runtime app({.viewport = viewport, .text = &text, .clipboard = clipboard});
    const auto name = app.state("name", take(make_text_edit_state(1, "Ada")));
    const auto city = app.state("city", take(make_text_edit_state(2, "")));
    const auto locked = app.state("locked", false);
    bool refuse = false;
    (void)app.validate(name, [&](TextEditState& value, Change& change) {
        if (refuse || value.text.size() > 12) change.fail("name_limit", "Use at most 12 bytes.");
    });
    take(app.mount([&] {
        return Column({authoring::TextInput("Name", bind(name), {.node = {.id = "name"}, .disabled = locked}),
                       authoring::TextInput("City", bind(city)).id("city")})
            .id("form");
    }));
    std::int64_t tick = 0;
    const auto send = [&](auto data) {
        return take(app.dispatch({std::chrono::microseconds{++tick}, data}, CommandSource::keyboard));
    };
    const auto type = [&](std::string_view typed) {
        for (const char c : typed) (void)send(kumihimo::TextInput{std::string(1, c)});
    };
    const auto undo = [&](bool repeat = false) { return send(KeyDown{Key::z, {.control = true}, repeat}); };
    const auto redo = [&] { return send(KeyDown{Key::y, {.control = true}}); };

    // Without a step the keys are the host's, but not while one is held.
    (void)send(FocusNext{});
    auto update = undo();
    check(!update.consumed && update.executions.empty() && !redo().consumed && undo(true).consumed,
          "Keys without a step must be left to the host");
    type(" B C");
    update = undo();
    check(update.consumed && update.replaced && update.executions.size() == 1 &&
              update.executions[0].invocation.command == "state.name" &&
              update.executions[0].invocation.source == CommandSource::keyboard && name.read().text == "Ada B " &&
              name.read().caret == 6,
          "Undo must request the earlier text through the field's command");
    (void)undo();
    (void)undo();
    check(name.read().text == "Ada" && !undo().consumed && redo().consumed &&
              send(KeyDown{Key::z, {.shift = true, .control = true}}).consumed && name.read().text == "Ada B ",
          "Redo must step forward with either key");

    // A rejected edit makes no step, and a rejected undo keeps its own.
    (void)send(KeyDown{Key::v, {.control = true}});
    check(name.read().text == "Ada B pasted", "The paste must fit");
    type("x");
    check(name.read().text == "Ada B pasted", "The edit must be rejected");
    refuse = true;
    update = undo();
    check(update.consumed && update.executions[0].outcome.status == CommandOutcomeStatus::error &&
              name.read().text == "Ada B pasted",
          "A rejected undo must change nothing");
    refuse = false;
    (void)undo();
    check(name.read().text == "Ada B ", "The next undo must take the same step");

    // Each field has its own steps, which wait while another has focus or the field is disabled.
    (void)send(FocusNext{});
    check(app.focused() == "city" && !undo().consumed, "Another field must not undo this one's text");
    type("Kyoto");
    (void)undo();
    check(city.read().text.empty() && name.read().text == "Ada B ", "Undo must stay in the focused field");
    (void)send(FocusPrevious{});
    (void)redo();
    check(name.read().text == "Ada B pasted", "The steps must wait for the field's focus");
    (void)take(app.update([&](Change& change) { change.set(locked, true); }));
    check(!undo().consumed && name.read().text == "Ada B pasted", "A disabled field must keep its text");
    (void)take(app.update([&](Change& change) { change.set(locked, false); }));
    (void)take(app.focus(*app.presentation().tree.find("name")));

    // An agent's text and an IME commit are steps too; an open composition takes the key and keeps its preedit.
    (void)take(app.set_text(*app.presentation().tree.find("name"), "Grace", CommandSource::agent));
    (void)undo();
    check(name.read().text == "Ada B pasted" && name.read().caret == 12, "A replaced text must return whole");
    (void)redo();
    (void)take(app.ime({ImeStep::Kind::start}));
    (void)take(app.ime({ImeStep::Kind::update, "ab", 1}));
    update = undo();
    check(update.consumed && update.executions.empty() && app.composing() == "name", "A preedit must not be undone");
    (void)take(app.ime({ImeStep::Kind::commit, "ab"}));
    check(name.read().text == "Graceab", "The commit must be accepted");
    check(app.record().empty(), "Recording must start");
    (void)undo();
    check(name.read().text == "Grace", "A commit must be one step");
    const auto played = take(play_replay(take(app.stop_recording()), text));
    check(!played.generations.empty() && played.generations.back().paint == app.frame(),
          "A recording must play back an undo");

    // A text the host loads leaves no step that fits it.
    (void)take(app.update([&](Change& change) {
        auto loaded = name.read();
        loaded.text = "Loaded";
        loaded.anchor = loaded.caret = 6;
        ++loaded.revision;
        change.set(name, loaded);
    }));
    check(!undo().consumed && !redo().consumed && name.read().text == "Loaded", "A loaded text must stand");

    // A host that records text in its own history turns the steps off.
    Runtime plain({.viewport = viewport, .text = &text, .text_undo = false});
    const auto note = plain.state("note", take(make_text_edit_state(1, "")));
    take(plain.mount(Column({authoring::TextInput("Note", bind(note)).id("note")})));
    (void)take(plain.focus(*plain.presentation().tree.find("note")));
    (void)take(plain.dispatch({std::chrono::microseconds{1}, kumihimo::TextInput{"a"}}, CommandSource::keyboard));
    check(!take(plain.dispatch({std::chrono::microseconds{2}, KeyDown{Key::z, {.control = true}}},
                               CommandSource::keyboard))
                  .consumed &&
              note.read().text == "a",
          "Without the option the keys must be the host's");
}
// Control+C, X and V in a focused text field go through the host's clipboard and the field's command.
void clipboard() {
    PlaceholderTextShaper text;
    std::string board;
    int writes = 0;
    std::optional<Diagnostic> broken;
    std::function<void()> during; // Host work the service runs, such as input of its own.
    RuntimeClipboard service{[&]() -> Result<std::string> {
                                 if (during) during();
                                 if (broken) return {std::nullopt, {*broken}};
                                 return {board, {}};
                             },
                             [&](std::string_view copied) {
                                 ++writes;
                                 if (during) during();
                                 if (broken) return std::vector<Diagnostic>{*broken};
                                 board = copied;
                                 return std::vector<Diagnostic>{};
                             }};
    Runtime app({.viewport = viewport, .text = &text, .clipboard = service});
    const auto name = app.state("name", take(make_text_edit_state(1, "Ada\xe6\x9c\xac")));
    const auto notes = app.state("notes", take(make_text_edit_state(2, "", TextLines::multiple)));
    take(app.mount(
        Column({authoring::TextInput("Name", bind(name)).id("field"), TextEditor("Notes", bind(notes)).id("notes")})
            .id("form")));
    std::int64_t tick = 0;
    const auto send = [&](auto data) {
        return take(app.dispatch({std::chrono::microseconds{++tick}, data}, CommandSource::keyboard));
    };
    const auto shortcut = [&](Key key) { return send(KeyDown{key, {.control = true}}); };
    (void)send(FocusNext{});
    check(app.focused() == "field", "Focus must reach the field");

    // A collapsed selection copies nothing; a selection copies its bytes and cut erases them.
    auto update = shortcut(Key::c);
    check(update.consumed && update.executions.empty() && writes == 0, "Copying nothing must not write");
    (void)send(KeyDown{Key::left, {.shift = true}});
    update = shortcut(Key::c);
    check(update.consumed && update.executions.empty() && writes == 1 && board == "\xe6\x9c\xac" &&
              name.read().text == "Ada\xe6\x9c\xac",
          "Copy must write the selected bytes and keep the text");
    update = shortcut(Key::x);
    check(update.consumed && update.executions.size() == 1 && writes == 2 && name.read().text == "Ada" &&
              name.read().caret == 3,
          "Cut must write the selection and erase it through the field's command");
    // Paste inserts at the caret; repeats and other modifiers are not clipboard keys.
    update = shortcut(Key::v);
    check(update.consumed && update.executions.size() == 1 && name.read().text == "Ada\xe6\x9c\xac" &&
              name.read().caret == 6,
          "Paste must insert the clipboard's text through the field's command");
    (void)send(KeyDown{Key::v, {.control = true}, true});
    (void)send(KeyDown{Key::v, {.shift = true, .control = true}});
    check(name.read().text == "Ada\xe6\x9c\xac", "A repeated or Shift+Control+V must not paste");
    // A single-line field rejects a line break as a failed execution; NUL and service failures are reported.
    board = "a\nb";
    update = shortcut(Key::v);
    check(update.executions.size() == 1 && update.executions[0].outcome.status == CommandOutcomeStatus::error &&
              name.read().text == "Ada\xe6\x9c\xac",
          "Pasting a line break into a single-line field must fail its execution");
    board = std::string("a\0b", 3);
    update = shortcut(Key::v);
    check(update.consumed && update.executions.empty() && has(update.diagnostics, "clipboard_nul", ""),
          "Text with NUL must be reported without an edit");
    broken = Diagnostic{"platform_clipboard", Severity::error, "/clipboard", "Busy"};
    update = shortcut(Key::v);
    check(update.consumed && has(update.diagnostics, "platform_clipboard", "/clipboard") &&
              name.read().text == "Ada\xe6\x9c\xac",
          "A failed read must be reported without an edit");
    (void)send(KeyDown{Key::a, {.control = true}});
    update = shortcut(Key::x);
    check(has(update.diagnostics, "platform_clipboard", "/clipboard") && update.executions.empty() &&
              name.read().text == "Ada\xe6\x9c\xac",
          "A failed write must not cut");
    broken.reset();

    // A multiple-line field takes CRLF and CR as LF.
    (void)send(FocusNext{});
    board = "one\r\ntwo\rthree";
    (void)shortcut(Key::v);
    check(notes.read().text == "one\ntwo\nthree", "Paste must turn CRLF and CR into LF in a multiple-line field");

    // A service that moves focus or changes the field leaves the shortcut without an edit.
    during = [&] { (void)app.update([](Change& change) { change.focus("field"); }); };
    board = "late";
    update = shortcut(Key::v);
    check(has(update.diagnostics, "stale_clipboard_target", "") && update.executions.empty() &&
              notes.read().text == "one\ntwo\nthree" && app.focused() == "field",
          "Paste must not edit a field that lost focus during the read");
    during = {};
    (void)send(FocusNext{});
    (void)send(KeyDown{Key::a, {.control = true}});
    during = [&] {
        (void)app.update(
            [&](Change& change) { change.set(notes, take(make_text_edit_state(2, "new", TextLines::multiple))); });
    };
    update = shortcut(Key::x);
    check(has(update.diagnostics, "stale_clipboard_target", "") && board == "one\ntwo\nthree" &&
              notes.read().text == "new",
          "Cut must not erase text that changed during the write");
    during = {};

    // Without a clipboard the keys are taken and reported.
    Runtime bare({.viewport = viewport, .text = &text});
    const auto plain = bare.state("plain", take(make_text_edit_state(3, "x")));
    take(bare.mount(authoring::TextInput("Plain", bind(plain)).id("plain")));
    (void)take(bare.dispatch({std::chrono::microseconds{1}, FocusNext{}}, CommandSource::keyboard));
    const auto missing = take(
        bare.dispatch({std::chrono::microseconds{2}, KeyDown{Key::v, {.control = true}}}, CommandSource::keyboard));
    check(missing.consumed && has(missing.diagnostics, "clipboard_unavailable", "") && plain.read().text == "x",
          "Paste without a clipboard must be reported");
}

// A press on a Slider's track captures that pointer: moves request the stop under it, even outside the track,
// until release or cancellation, and keys step the focused Slider through the same command.
void slider_capture() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto volume = app.state("volume", 50);
    const auto shown = app.state("shown", true);
    std::vector<int> accepted;
    (void)app.command(Command("app.volume", "Volume").action("volume").run([&](Change& change) {
        if (!change.value()) return;
        if (*change.value() > 95) return change.fail("app_loud", "Keep the volume at 95 or below.");
        change.set(volume, *change.value());
        change.on_accept([&accepted, value = *change.value()] { accepted.push_back(value); });
    }));
    (void)app.command(Command("app.other", "Other").action("other"));
    take(app.mount([&] {
        std::vector<Element> rows;
        if (shown.read()) rows.push_back(Slider("Volume", volume.read(), {0, 100, 5}, "volume").id("volume"));
        rows.push_back(Button("Other", "other").id("other"));
        return Column(std::move(rows)).id("root").gap(8);
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::pointer) {
        return take(app.dispatch({at(), data}, source));
    };
    const auto track = box(app, "volume-track");
    const auto at_stop = [&](double fraction) {
        return Point{static_cast<float>(track.origin.x + 4 + (track.size.width - 8) * fraction),
                     track.origin.y + track.size.height / 2};
    };

    auto update = send(PointerDown{{1}, at_stop(.25)});
    check(update.consumed && update.replaced && update.executions.size() == 1 && volume.read() == 25 &&
              app.focused() == "volume" && take(app.semantic("volume")).focused && app.captured() == "volume",
          "A press on the track must focus the Slider, capture the pointer and request the stop under it");
    const auto outside = send(PointerMove{{1}, {track.origin.x + 1000, track.origin.y - 500}});
    check(outside.executions.size() == 1 && outside.executions[0].outcome.status == CommandOutcomeStatus::error &&
              volume.read() == 25 && accepted == std::vector{25},
          "A captured move outside the track must request the last stop, which the command may refuse");
    check(take(app.dispatch({at(), PointerMove{{1}, at_stop(.6)}}, CommandSource::pointer)).executions.size() == 1 &&
              volume.read() == 60,
          "A captured move must follow the pointer");
    const auto same = send(PointerMove{{1}, at_stop(.6)});
    check(same.consumed && same.executions.empty() && !same.replaced, "A move to the same stop must run nothing");
    check(send(PointerUp{{1}, at_stop(0)}).executions.size() == 1 && volume.read() == 0,
          "The release must request the stop under it");
    check(!send(PointerMove{{1}, at_stop(.5)}).consumed && volume.read() == 0 && !app.captured(),
          "A released pointer must not drag the Slider");

    // Cancellation keeps the last accepted value; a second pointer cannot take a held Slider.
    (void)send(PointerDown{{2}, at_stop(.5)});
    (void)send(PointerMove{{2}, at_stop(.75)});
    check(!send(PointerDown{{3}, at_stop(.1)}).consumed && volume.read() == 75,
          "Another pointer must not take a held Slider");
    check(send(PointerCancel{{2}}).consumed && volume.read() == 75 && !send(PointerMove{{2}, at_stop(.2)}).consumed &&
              volume.read() == 75,
          "Cancellation must end the drag at the last accepted value");

    // Keys step the focused Slider; keys it does not use go to the host.
    const auto key = [&](Key name) { return send(KeyDown{name}, CommandSource::keyboard); };
    check(key(Key::right).executions.size() == 1 && volume.read() == 80 && key(Key::down).executions.size() == 1 &&
              volume.read() == 75 && key(Key::home).executions.size() == 1 && volume.read() == 0,
          "Arrow and Home keys must step the focused Slider");
    const auto navigate = [&](Direction direction) { return send(Navigate{direction}, CommandSource::gamepad); };
    check(navigate(Direction::right).executions.size() == 1 && volume.read() == 5 &&
              navigate(Direction::left).executions.size() == 1 && volume.read() == 0 && app.focused() == "volume",
          "Navigate along the track must step the focused Slider and keep its focus");
    const auto held = navigate(Direction::left);
    check(held.consumed && held.executions.empty() && volume.read() == 0 && app.focused() == "volume",
          "Navigate at the limit must be taken without a request or a focus move");
    check(navigate(Direction::down).executions.empty() && volume.read() == 0 && app.focused() == "other" &&
              navigate(Direction::up).executions.empty() && app.focused() == "volume",
          "Navigate across the track must still move focus");
    const auto lowest = key(Key::left);
    check(lowest.consumed && lowest.executions.empty() && volume.read() == 0,
          "A key at the limit must be taken without a request");
    const auto refused = key(Key::end);
    check(refused.executions.size() == 1 && refused.executions[0].outcome.status == CommandOutcomeStatus::error &&
              volume.read() == 0,
          "A refused stop must leave the value");
    check(!key(Key::tab).consumed, "Other keys must go to the host");

    // A drag ends with its Slider.
    (void)send(PointerDown{{4}, at_stop(.5)});
    check(take(app.update([&](Change& change) { change.set(shown, false); })).replaced, "Hiding the Slider differs");
    (void)take(app.update([&](Change& change) { change.set(shown, true); }));
    check(!send(PointerMove{{4}, at_stop(.9)}).consumed && volume.read() == 50,
          "A drag must end when its Slider leaves the presentation");
}

// A SplitPane handle captures a primary press; moves request a first-pane size within the pane minima through
// the SplitPane's command, and keys on the focused handle do the same.
void split_capture() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto size = app.state("size", 120.f);
    (void)app.command(Command("app.split", "Resize").action("split").run([&](Change& change) {
        if (change.size()) change.set(size, *change.size());
    }));
    take(app.mount([&] {
        return Column({HorizontalSplitPane(Text("First"), Text("Second"), size.read(), "split",
                                           {.node = {.id = "panes", .style = {.height = Dimension::points(60)}},
                                            .limits = {80, 80, 8}})})
            .id("root");
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::pointer) {
        return take(app.dispatch({at(), data}, source));
    };
    check(app.split("panes") == 120.f && !app.split("root"), "Initial split size differs");
    auto handle = center(app, "panes-handle");
    const auto pressed = send(PointerDown{{1}, handle});
    check(pressed.consumed && pressed.executions.empty() && app.focused() == "panes-handle" &&
              app.captured() == "panes",
          "A press on the handle must focus and capture it without a request");
    check(send(PointerMove{{1}, {handle.x + 40, handle.y + 300}}).executions.size() == 1 && size.read() == 160 &&
              app.split("panes") == 160.f,
          "A captured move must request the size under the pointer");
    check(send(PointerMove{{1}, {handle.x + 1000, handle.y}}).executions.size() == 1 &&
              size.read() == viewport.width - 8 - 80,
          "A move past the second pane's minimum must request the largest size");
    (void)send(PointerUp{{1}, {handle.x + 1000, handle.y}});
    check(!send(PointerMove{{1}, handle}).consumed && size.read() == viewport.width - 8 - 80 && !app.captured(),
          "A released handle must not follow the pointer");

    // Keys on the focused handle adjust it; cancellation keeps the last accepted size.
    check(send(KeyDown{Key::left}, CommandSource::keyboard).executions.size() == 1 &&
              size.read() == viewport.width - 8 - 80 - 8 &&
              send(KeyDown{Key::home}, CommandSource::keyboard).consumed && size.read() == 80,
          "Keys on the focused handle must request sizes");
    handle = center(app, "panes-handle");
    (void)send(PointerDown{{2}, handle});
    (void)send(PointerMove{{2}, {handle.x + 20, handle.y}});
    check(send(PointerCancel{{2}}).consumed && size.read() == 100 && !send(PointerMove{{2}, handle}).consumed &&
              size.read() == 100,
          "Cancellation must keep the last accepted size");

    // Layout clamps a size the viewport cannot hold; the composed size stays the application's.
    check(take(app.resize({180, 160})).replaced && app.split("panes") == 180.f - 8 - 80 && size.read() == 100,
          "Layout must clamp the presented size without changing the composed one");
}

// A scrollbar composed from Runtime::scroll follows its target in the same replacement, and a drag or key on
// its thumb requests the target's offset before the scrollbar's command runs.
void scrollbar_capture() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    bool refuse = false;
    int runs = 0;
    (void)app.command(Command("app.scroll", "Scroll").action("scrollbar").run([&](Change& change) {
        ++runs;
        if (refuse) change.fail("app_scroll", "Scrolling is paused.");
    }));
    (void)app.command(Command("app.pick", "Pick").action("pick"));
    const auto items = [] {
        std::vector<Element> items;
        for (int i = 0; i < 8; ++i)
            items.push_back(Button("Item " + std::to_string(i), "pick").id("item-" + std::to_string(i)));
        return items;
    };
    take(app.mount([&] {
        const auto list = app.scroll("list").value_or(ScrollBox{});
        return Row({ScrollView(items()).id("list").height(60.f).gap(8),
                    VerticalScrollbar("List scroll", list.viewport.height, list.geometry, "scrollbar",
                                      {.node = {.id = "bar"}, .target = "list"})})
            .id("root");
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::pointer) {
        return take(app.dispatch({at(), data}, source));
    };
    const auto offset = [&] { return app.scroll("list")->geometry.offset.y; };
    const auto maximum = [&] {
        const auto list = *app.scroll("list");
        return list.geometry.extent.height - list.viewport.height;
    };
    check(box(app, "bar").size.height == app.scroll("list")->viewport.height && maximum() > 0 && offset() == 0 &&
              box(app, "bar-thumb").origin.y == box(app, "bar").origin.y,
          "The first presentation must compose the scrollbar from its target");

    // A wheel moves the target, and the same replacement moves the thumb.
    check(send(Scroll{center(app, "list"), {0, 24}}).replaced && offset() == 24 &&
              box(app, "bar-thumb").origin.y > box(app, "bar").origin.y,
          "A wheel must move the thumb in the same replacement");

    // A drag on the thumb captures the pointer and requests offsets through the command.
    auto thumb = center(app, "bar-thumb");
    const auto pressed = send(PointerDown{{1}, thumb});
    check(pressed.consumed && pressed.executions.empty() && app.focused() == "bar-thumb" && offset() == 24 &&
              app.captured() == "bar",
          "A press on the thumb must focus and capture it without a request");
    const auto moved = send(PointerMove{{1}, {thumb.x + 200, thumb.y + 1000}});
    check(moved.executions.size() == 1 && moved.executions[0].invocation.command == "app.scroll" && runs == 1 &&
              offset() == maximum() &&
              box(app, "bar-thumb").origin.y + box(app, "bar-thumb").size.height ==
                  box(app, "bar").origin.y + box(app, "bar").size.height,
          "A captured move must request the target's offset");
    (void)send(PointerUp{{1}, {thumb.x, thumb.y + 1000}});
    check(!send(PointerMove{{1}, thumb}).consumed && offset() == maximum() && !app.captured(),
          "A released thumb must not drag");

    // Keys on the focused thumb request offsets; a refusing command leaves the offset.
    check(send(KeyDown{Key::home}, CommandSource::keyboard).executions.size() == 1 && offset() == 0 && runs == 2,
          "Home on the focused thumb must scroll to the start");
    refuse = true;
    const auto refused = send(KeyDown{Key::end}, CommandSource::keyboard);
    check(refused.consumed && refused.executions.size() == 1 &&
              refused.executions[0].outcome.status == CommandOutcomeStatus::error && offset() == 0,
          "A refused scroll must leave the offset");

    // A scrollbar needs its target, and one that cannot follow it is rejected.
    Runtime untargeted({.viewport = viewport, .text = &text});
    (void)untargeted.command(Command("app.scroll", "Scroll").action("scrollbar"));
    check(has(untargeted.mount(Column({VerticalScrollbar("Bar", 0, {}, "scrollbar", {.node = {.id = "bar"}})}))
                  .diagnostics,
              "runtime_scrollbar_target", ""),
          "A scrollbar without a target must be rejected");
    Runtime fixed({.viewport = viewport, .text = &text});
    (void)fixed.command(Command("app.scroll", "Scroll").action("scrollbar"));
    (void)fixed.command(Command("app.pick", "Pick").action("pick"));
    check(has(fixed
                  .mount(Row({ScrollView(items()).id("list").height(60.f),
                              VerticalScrollbar("Bar", 10, {{0, 10}, {}}, "scrollbar",
                                                {.node = {.id = "bar"}, .target = "list"})}))
                  .diagnostics,
              "runtime_scrollbar", ""),
          "A scrollbar that does not follow its target must be rejected");
}
// A change can focus a control in its replacement, as a Dropdown's command returns focus to its trigger.
void focus_request() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto theme = app.state("theme", std::string("light"));
    const auto open = app.state("open", false);
    std::string target = "theme-trigger";
    (void)app.command(Command("app.toggle", "Open or close").action("toggle").run([&](Change& change) {
        change.set(open, !open.read());
        if (open.read()) change.focus(target);
    }));
    (void)app.command(Command("app.dark", "Dark").action("dark").run([&](Change& change) {
        change.set(theme, std::string("dark"));
        change.set(open, false);
        change.focus("theme-trigger");
    }));
    (void)app.command(Command("app.light", "Light").action("light"));
    take(app.mount([&] {
        std::vector<Element> rows;
        for (int i = 0; i < 6; ++i) rows.push_back(Text("Row " + std::to_string(i)));
        rows.push_back(Dropdown("Theme", theme.read(), {{"light", "Light", "light"}, {"dark", "Dark", "dark"}},
                                "toggle", {.node = {.id = "theme"}, .expanded = open.read()}));
        rows.push_back(Button("After", "light").id("after"));
        return Column({ScrollView(std::move(rows)).id("list").height(60.f).gap(8)}).id("root");
    }));
    const auto send = [&](auto data) { return take(app.dispatch({at(), data}, CommandSource::keyboard)); };
    (void)send(FocusNext{});
    (void)send(Activate{});
    (void)send(FocusNext{});
    (void)send(FocusNext{});
    check(open.read() && app.focused() == "theme-option-dark", "Choices must open and take focus");
    const auto chosen = send(Activate{});
    check(chosen.replaced && theme.read() == "dark" && !open.read() && app.focused() == "theme-trigger" &&
              app.scroll("list")->geometry.offset.y > 0,
          "A requested focus must move to the trigger, not the control after the removed choice, and be revealed");

    // A target that cannot take focus rejects the whole change.
    (void)send(Activate{});
    target = "missing";
    const auto before = app.inspection();
    const auto missing = app.dispatch({at(), Activate{}}, CommandSource::keyboard);
    check(!missing && has(missing.diagnostics, "runtime_focus_target", "") && open.read() && app.inspection() == before,
          "A focus request without a target must reject the replacement");
    target = "theme";
    check(has(app.activate("theme-trigger").diagnostics, "runtime_focus_target", "") && open.read(),
          "A focus request for a control that cannot take focus must reject the replacement");
}
// Hover, presses and focus restyle the accepted tree through the sheet's interaction rules before any command
// runs; a rejected restyle keeps the pointer and focus state, and replacements keep them by author ID.
void interaction_styles() {
    struct Shaper final : TextShaper {
        PlaceholderTextShaper text;
        bool reject = false;
        int measured = 0;
        Result<TextMetrics> measure(std::string_view value, const TextStyle& style,
                                    const TextConstraints& constraints) override {
            ++measured;
            if (reject) return {std::nullopt, {{"test_measure", Severity::error, "", "Rejected measurement."}}};
            return text.measure(value, style, constraints);
        }
        Result<GlyphRun> shape(std::string_view value, const TextStyle& style,
                               const TextConstraints& constraints) override {
            return text.shape(value, style, constraints);
        }
    } text;
    constexpr Color idle{0.5f, 0.5f, 0.5f, 1}, hover{0, 0, 1, 1}, focus{1, 0.5f, 0, 1}, active{0, 0, 0.5f, 1},
        disabled{0.8f, 0.8f, 0.8f, 1};
    StyleSheet sheet;
    sheet.rules = {{StyleSelector::of_class("control"), {.border = Edges{1, 1, 1, 1}, .border_color = idle}},
                   {StyleSelector::of_class("control", {.hover = true}), {.border_color = hover}},
                   {StyleSelector::of_class("control", {.focus = true}), {.border_color = focus}},
                   {StyleSelector::of_class("control", {.active = true}), {.border_color = active}},
                   {StyleSelector::of_class("control", {.disabled = true}), {.border_color = disabled}},
                   // Hovering Load also changes its geometry, so the restyle lays the tree out again.
                   {StyleSelector::of_id("load", {.hover = true}), {.padding = Edges{2, 2, 2, 2}}}};
    Runtime app({.viewport = viewport, .text = &text, .sheet = &sheet});
    const auto allowed = app.state("allowed", true);
    int runs = 0;
    (void)app.command(Command("app.save", "Save").action("save").run([&](Change&) { ++runs; }));
    (void)app.command(Command("app.load", "Load").action("load").enabled(allowed));
    take(app.mount(Column({Button("Save", "save").id("save").classes({"control"}),
                           Button("Load", "load").id("load").classes({"control"})})
                       .id("form")
                       .gap(8)));
    const auto border = [&](std::string_view id) {
        const auto target = take(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)}));
        return app.inspection().elements[target.index].style.border_color;
    };
    auto time = 0us;
    const auto send = [&](decltype(InputEvent::data) data) {
        return app.dispatch({++time, data}, CommandSource::pointer);
    };
    const auto save = center(app, "save"), load = center(app, "load");
    check(border("save") == idle && border("load") == idle, "Controls start idle");

    // The accepted layout is the one a full layout of the accepted styles computes.
    const auto relaid = [&] {
        const auto shown = app.presentation();
        return take(compute_layout({&shown.tree, shown.styles, viewport, &text})) == shown.layout;
    };

    // Hovering a control's generated label restyles its owner; nothing runs and focus stays. A restyle that changes
    // only paint fields keeps the accepted layout without measuring text again.
    const auto idle_frame = app.frame();
    const auto idle_layout = app.presentation().layout;
    const auto idle_measures = text.measured;
    const auto hovered = take(send(PointerMove{{1}, save}));
    check(hovered.replaced && hovered.executions.empty() && border("save") == hover && border("load") == idle &&
              !app.focused() && app.frame() != idle_frame,
          "Hover must restyle its control without running a command or taking focus");
    check(text.measured == idle_measures && app.presentation().layout == idle_layout && relaid(),
          "A paint-only restyle must keep the accepted layout");

    // A rejected restyle keeps the accepted presentation and the earlier pointer state.
    const auto before = app.inspection();
    text.reject = true;
    const auto rejected = send(PointerMove{{1}, load});
    text.reject = false;
    check(!rejected && rejected.diagnostics.front().code == "test_measure" &&
              rejected.diagnostics.front().path.starts_with("/root/") && app.inspection() == before,
          "A rejected restyle must keep the accepted presentation and name document nodes");
    check(take(send(PointerMove{{1}, load})).replaced && border("load") == hover && border("save") == idle,
          "A rejected restyle must not keep the pointer state it was given");
    check(text.measured > idle_measures && app.presentation().layout != idle_layout && relaid(),
          "A restyle that changes geometry must lay the tree out again");
    (void)send(PointerMove{{1}, save});

    // A press focuses its control and outranks focus; it is active only while the pointer is over it.
    check(take(send(PointerDown{{1}, save})).executions.empty() && app.focused() == "save" && border("save") == active,
          "A press must focus its control and show it active");
    (void)send(PointerMove{{1}, {-1, -1}});
    check(border("save") == focus, "A press away from its control must not show it active");
    (void)send(PointerMove{{1}, save});
    check(border("save") == active, "A press back over its control must show it active again");
    (void)send(PointerCancel{{1}});
    check(border("save") == focus && take(send(PointerUp{{1}, save})).executions.empty() && runs == 0,
          "A cancelled press must end its active style without running its command");

    // The release runs the command; the replacement recovers focus and re-targets the stationary pointer.
    (void)send(PointerDown{{1}, save});
    const auto released = take(send(PointerUp{{1}, save}));
    check(released.replaced && released.executions.size() == 1 && runs == 1 && border("save") == focus,
          "A release must run its command and keep focus styling in the replacement");
    const auto next = take(app.dispatch({++time, FocusNext{}}, CommandSource::keyboard));
    check(next.replaced && app.focused() == "load" && border("load") == focus && border("save") == hover,
          "Focus styling must follow focus while the pointer keeps hovering its control");

    // A control that does not take input shows its disabled rule, even under the pointer; focus recovers.
    take(app.update([&](Change& change) { change.set(allowed, false); }));
    (void)send(PointerMove{{1}, load});
    check(border("load") == disabled && !take(app.semantic("load")).enabled && app.focused() == "save" &&
              border("save") == focus,
          "A disabled control must show its disabled rule instead of hover, and focus must recover to a neighbour");

    // Without interaction rules the frame stays as it is: a Switch has no hover look, unlike a Button.
    Runtime plain({.viewport = viewport, .text = &text});
    (void)plain.command(Command("app.save", "Save").action("save"));
    take(plain.mount(Column({Switch("Save", false, "save", {.node = {.id = "save"}})}).id("form")));
    check(!take(plain.dispatch({1us, PointerMove{{1}, center(plain, "save")}}, CommandSource::pointer)).replaced,
          "Hover without interaction rules must not replace the presentation");
}

// A change replaces the sheet and theme together with its replacement; later feedback resolves with them, and a
// rejected replacement keeps the accepted ones.
void appearance() {
    PlaceholderTextShaper text;
    constexpr Color idle{0.5f, 0.5f, 0.5f, 1}, hover{0, 0, 1, 1}, compact_idle{0.2f, 0.2f, 0.2f, 1},
        compact_hover{1, 0, 0, 1};
    const auto look = [](Color border, Color hovered) {
        StyleSheet sheet;
        sheet.rules = {{StyleSelector::of_class("control"), {.border = Edges{1, 1, 1, 1}, .border_color = border}},
                       {StyleSelector::of_class("control", {.hover = true}), {.border_color = hovered}}};
        return sheet;
    };
    const auto spacing = [](ThemeValue gap) {
        Theme theme;
        theme.variables = {{"spacing", std::move(gap)}};
        theme.defaults.rules = {{StyleSelector::of_id("form"), {}, {{"gap", {"spacing", {}}}}}};
        return theme;
    };
    // The borrowed sheet and theme go out of scope once a change replaces them.
    auto comfortable = std::make_unique<StyleSheet>(look(idle, hover));
    auto wide = std::make_unique<Theme>(spacing(12.f));
    Runtime app({.viewport = viewport, .text = &text, .sheet = comfortable.get(), .theme = wide.get()});
    const auto compact = app.state("compact", false);
    int switches = 0;
    std::optional<StyleSheet> broken_sheet;
    std::optional<Theme> broken_theme;
    (void)app.command(Command("app.save", "Save").action("save"));
    (void)app.command(Command("app.look", "Change look").action("look").run([&](Change& change) {
        const bool next = !compact.read();
        change.set(compact, next);
        change.sheet(broken_sheet ? *broken_sheet : next ? look(compact_idle, compact_hover) : look(idle, hover));
        change.theme(broken_theme ? *broken_theme : spacing(next ? 4.f : 12.f));
        change.on_accept([&] { ++switches; });
    }));
    take(app.mount(Column({Button("Save", "save").id("save").classes({"control"}),
                           Button("Look", "look").id("look").classes({"control"})})
                       .id("form")));
    const auto element = [&](std::string_view id) -> const InspectionElement& {
        return app.inspection().elements[take(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)})).index];
    };
    const auto border = [&](std::string_view id) { return element(id).style.border_color; };
    const auto gap = [&] {
        const auto save = element("save").geometry->border_box, next = element("look").geometry->border_box;
        return next.origin.y - (save.origin.y + save.size.height);
    };
    check(border("save") == idle && gap() == 12, "The borrowed sheet and theme must style the first presentation");
    auto time = 0us;
    const auto send = [&](decltype(InputEvent::data) data, CommandSource source = CommandSource::pointer) {
        return app.dispatch({++time, data}, source);
    };
    (void)take(send(FocusNext{}, CommandSource::keyboard));
    (void)take(send(FocusNext{}, CommandSource::keyboard));

    // The command's replacement uses both; the borrowed ones are no longer read.
    const auto switched = take(send(Activate{}, CommandSource::keyboard));
    comfortable.reset();
    wide.reset();
    check(switched.replaced && switched.executions.size() == 1 && compact.read() && switches == 1 &&
              border("save") == compact_idle && border("look") == compact_idle && gap() == 4 && app.focused() == "look",
          "An accepted change must style its replacement with its sheet and theme and keep focus");
    check(take(send(PointerMove{{1}, center(app, "save")})).replaced && border("save") == compact_hover,
          "Feedback after a replacement must resolve with the replaced sheet");

    // A sheet or theme that a stage rejects keeps the accepted ones, the state and the presentation.
    StyleSheet negative;
    negative.rules = {{StyleSelector::of_class("control"), {.corner_radius = -1.f}}};
    for (int invalid = 0; invalid < 2; ++invalid) {
        if (invalid == 0)
            broken_sheet = negative;
        else
            broken_theme = spacing(Color{1, 0, 0, 1});
        const auto before = app.inspection();
        const auto frame = app.frame();
        const auto rejected = app.activate("look");
        broken_sheet.reset();
        broken_theme.reset();
        check(!rejected &&
                  (invalid == 0 ? has(rejected.diagnostics, "out_of_range", "/sheet/rules/0/declarations/corner_radius")
                                : rejected.diagnostics.front().code == "theme_type" &&
                                      rejected.diagnostics.front().path.starts_with("/theme/defaults/rules/0/")) &&
                  compact.read() && switches == 1 && app.inspection() == before && app.frame() == frame,
              "A rejected sheet or theme must keep the accepted state and presentation");
    }
    check(take(send(PointerMove{{1}, center(app, "look")})).replaced && border("look") == compact_hover &&
              border("save") == compact_idle,
          "Feedback after a rejected replacement must resolve with the accepted sheet");

    // A fresh request switches back, and a host update can replace the theme alone.
    check(take(app.activate("look")).replaced && !compact.read() && switches == 2 && border("look") == hover &&
              border("save") == idle && gap() == 12,
          "A fresh request must switch the look back");
    check(take(app.update([&](Change& change) { change.theme(spacing(20.f)); })).replaced && gap() == 20 &&
              border("save") == idle,
          "A host update must replace the theme and keep the sheet");
}

// A command a click requests keeps the offsets; a command that focuses a control still reveals it.
void click_offsets() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    int picks = 0;
    (void)app.command(Command("app.pick", "Pick").run([&](Change& change) { change.on_accept([&] { ++picks; }); }));
    (void)app.command(Command("app.last", "Last").run([](Change& change) { change.focus("item-5"); }));
    take(app.mount([&] {
        std::vector<Element> items;
        for (int i = 0; i < 5; ++i)
            items.push_back(Button("Item " + std::to_string(i), "app.pick").id("item-" + std::to_string(i)));
        items.push_back(Button("Last", "app.last").id("item-5"));
        return Column({ScrollView(std::move(items)).id("list").height(60.f).gap(8)}).id("root");
    }));
    const auto offset = [&] { return app.scroll("list")->geometry.offset.y; };
    // The first item the list clips, pressed at a point it still shows.
    std::string clipped;
    Point visible;
    const auto list = box(app, "list");
    for (int i = 0; i < 5 && clipped.empty(); ++i) {
        const auto id = "item-" + std::to_string(i);
        const auto item = box(app, id);
        if (!inside(item, list)) {
            clipped = id;
            visible = {item.origin.x + 4, item.origin.y + 2};
        }
    }
    check(!clipped.empty() && visible.y < list.origin.y + list.size.height, "The list must clip an item");
    check(app.press_target(visible) == clipped && app.press_target(center(app, "item-0")) == "item-0" &&
              !app.press_target({list.origin.x + 2, list.origin.y + list.size.height + 40}),
          "The press target must name the control a press would press");
    check(take(app.dispatch({at(), PointerDown{{1}, visible}}, CommandSource::pointer)).executions.empty() &&
              app.pressed({1}) == clipped && !app.pressed({2}) && app.focused() == clipped,
          "A primary press must hold and focus its control");
    const auto released = take(app.dispatch({at(), PointerUp{{1}, visible}}, CommandSource::pointer));
    check(released.executions.size() == 1 && picks == 1 && !app.pressed({1}) && offset() == 0,
          "A clicked command must keep the offsets");
    check(take(app.dispatch({at(), Activate{}}, CommandSource::keyboard)).executions.size() == 1 && picks == 2 &&
              offset() > 0 && inside(box(app, clipped), box(app, "list")),
          "A keyboard command must reveal focus");
    (void)take(app.dispatch({at(), Scroll{center(app, "list"), {0, -4096}}}, CommandSource::pointer));
    const auto first = center(app, "item-0");
    (void)take(app.dispatch({at(), PointerDown{{1}, first}}, CommandSource::pointer));
    (void)take(app.update([](Change&) {}));
    check(app.pressed({1}) == "item-0", "A replacement must keep the held press");
    (void)take(app.dispatch({at(), PointerUp{{1}, first}}, CommandSource::pointer));
    check(app.invoke("app.last") && app.focused() == "item-5" && offset() > 0 &&
              inside(box(app, "item-5"), box(app, "list")),
          "A command focusing a control must reveal it");
}

// Host time moves paint alone; later replacements paint at the accepted time.
void frame_time() {
    PlaceholderTextShaper text;
    StyleSheet sheet;
    StyleDeclarations sky;
    sky.background_procedural = ProceduralFill{.shader = "test.sky", .time = .5f, .time_rate = 2};
    sheet.rules.push_back({StyleSelector::of_id("sky"), sky});
    Runtime app({.viewport = viewport, .text = &text, .sheet = &sheet});
    const auto label = app.state("label", std::string("Pick"));
    (void)app.command(
        Command("app.pick", "Pick").run([&](Change& change) { change.set(label, std::string("Picked")); }));
    take(app.mount([&] {
        return Column({Stack({}).id("sky").width(40.f).height(40.f), Button(label, "app.pick").id("pick")}).id("root");
    }));
    const auto shader_time = [&] {
        for (const auto& command : app.frame().commands)
            if (const auto* rect = std::get_if<DrawRect>(&command); rect && rect->procedural)
                return rect->procedural->time;
        throw std::runtime_error("The procedural fill is missing from paint");
    };
    check(app.time() == 0 && shader_time() == .5f, "Paint must start at host time 0");
    const auto before = app.inspection();
    const auto moved = take(app.advance(1.5));
    check(moved.replaced && moved.executions.empty() && app.time() == 1.5 && shader_time() == 3.5f &&
              app.inspection() == before,
          "Advancing must repaint at the new time and keep every other observation");
    check(!take(app.advance(1.5)).replaced && shader_time() == 3.5f, "The same time must not change the frame");
    const auto invalid = app.advance(std::numeric_limits<double>::quiet_NaN());
    check(!invalid && has(invalid.diagnostics, "runtime_time", "") && app.time() == 1.5,
          "A time that is not finite must be rejected and keep the time");
    check(take(app.invoke("app.pick")).replaced && take(app.semantic("pick")).name == "Picked" && shader_time() == 3.5f,
          "A replacement must paint at the accepted time");
    (void)take(app.dispatch({1us, FocusNext{}}, CommandSource::keyboard));
    check(shader_time() == 3.5f, "Feedback must paint at the accepted time");
    check(take(app.advance(100)).replaced && shader_time() == 200.5f, "Paint must follow a later time");
    check(!take(app.advance(100.000002)).replaced && shader_time() == 200.5f,
          "A repaint of the same frame must keep the frame");
}

// A layer effect moves with host time as a fill does, and its declaration checks its element.
void effect_time() {
    PlaceholderTextShaper text;
    ShaderCatalog catalog;
    catalog.effects["test.shake"] = {ShaderProfile::effect_v1, {{"amount", ProceduralValueKind::number}}};
    LayerEffect shake{
        .shader = "test.shake", .time_rate = 2, .named_parameters = NamedShaderParameters{{"amount", 1.f}}};
    Runtime app({.viewport = viewport, .text = &text, .shaders = &catalog});
    const auto moves = app.state("moves", true);
    take(app.mount([&] {
        auto effect = shake;
        if (!moves.read()) effect.time_rate = 0;
        return Column({Column({Text("Vitals")}).id("panel").style({.effect = std::optional{effect}})}).id("root");
    }));
    const auto time = [&] {
        for (const auto& command : app.frame().commands)
            if (const auto* layer = std::get_if<PushLayer>(&command); layer && layer->effect)
                return layer->effect->request.time;
        throw std::runtime_error("The effect is missing from paint");
    };
    check(take(app.advance(1.5)).replaced && time() == 3, "An effect must be painted at the host's time");
    take(app.update([&](Change& change) { change.set(moves, false); }));
    check(time() == 0 && !take(app.advance(2)).replaced, "A still effect must keep the frame");
    auto renamed = catalog;
    renamed.effects["test.shake"].parameters[0].name = "depth";
    const auto refused = app.update([&](Change& change) { change.shaders(renamed); });
    check(!refused && has(refused.diagnostics, "effect_parameter_mismatch", "/root/children/0/effect/parameters/depth"),
          "An effect's declaration must reject a request it does not fit");
}

// A host binds external textures for the runtime's own paint: the image sits above the view's background and
// below its overlay, and binding moves paint alone.
void external_textures() {
    PlaceholderTextShaper text;
    StyleSheet sheet;
    const Color dark{.1f, .1f, .1f, 1};
    sheet.rules.push_back({StyleSelector::of_id("scene"), {.background = dark}});
    bool refuse = false;
    Runtime app({.viewport = viewport,
                 .text = &text,
                 .sheet = &sheet,
                 .prepare = [&](const UiDrawList&) -> std::vector<Diagnostic> {
                     if (refuse) return {{"host_paint", Severity::error, "/paint", "No room for this paint."}};
                     return {};
                 }});
    (void)app.command(Command("app.reset", "Reset"));
    const ExternalTexture scene{"scene", ImageHandle{7}, {64, 32}};
    check(!take(app.bind_external_textures({scene})).replaced && app.external_textures().size() == 1,
          "Binding before mount must keep the bindings for the first presentation");
    take(app.mount([&] {
        return Column({ExternalTextureView("Scene", "scene", {Button("Reset", "app.reset").id("reset")})
                           .id("scene")
                           .width(100.f)
                           .height(50.f)})
            .id("root");
    }));
    const auto image_at = [&]() -> std::optional<std::size_t> {
        const auto& commands = app.frame().commands;
        for (std::size_t i = 0; i < commands.size(); ++i)
            if (const auto* image = std::get_if<DrawImage>(&commands[i]); image && image->image == scene.image)
                return i;
        return std::nullopt;
    };
    const auto background_at = [&]() -> std::optional<std::size_t> {
        const auto& commands = app.frame().commands;
        for (std::size_t i = 0; i < commands.size(); ++i)
            if (const auto* rect = std::get_if<DrawRect>(&commands[i]); rect && rect->color == dark) return i;
        return std::nullopt;
    };
    check(image_at() && background_at() && *background_at() < *image_at() &&
              *image_at() + 1 < app.frame().commands.size(),
          "The bound image must paint above the view's background and below its overlay");

    const auto requests = take(app.external_texture_requests(2));
    check(requests.size() == 1 && requests[0].name == "scene" && requests[0].extent == TextureExtent{200, 100} &&
              requests[0].visible,
          "Requests must size the producer from the accepted presentation");

    const auto before = app.inspection();
    const auto cleared = take(app.bind_external_textures({}));
    check(cleared.replaced && !image_at() && app.inspection() == before,
          "Unbinding must repaint without the image and keep every other observation");
    check(!take(app.bind_external_textures({})).replaced, "The same bindings must not change the frame");

    const auto invalid = app.bind_external_textures({scene, {"scene", ImageHandle{}, {0, 4}}});
    check(!invalid && has(invalid.diagnostics, "duplicate_texture", "/external_textures/1/name") &&
              has(invalid.diagnostics, "invalid_handle", "/external_textures/1/image") &&
              app.external_textures().empty(),
          "Invalid bindings must be rejected at their index and keep the previous bindings");
    refuse = true;
    check(!app.bind_external_textures({scene}) && app.external_textures().empty() && !image_at(),
          "A paint the host cannot prepare must keep the previous bindings and frame");
    refuse = false;

    // Recordings do not carry bindings; binding must not stop a recording.
    check(app.record().empty() && app.recording(), "Recording must start");
    check(take(app.bind_external_textures({scene})).replaced && image_at(), "Binding must repaint while recording");
    check(take(app.resize({300, 150})).replaced && image_at() && bool(app.recording()),
          "A later presentation must keep the bindings and the recording");

    // Host paint over the image follows each frame's binding, under the overlay controls, and is not recorded either.
    auto marked = scene;
    marked.overlay.commands = {DrawRect{{{4, 4}, {2, 2}}, {1, 0, 0, 1}}};
    const auto mark_at = [&]() -> std::optional<std::size_t> {
        const auto& commands = app.frame().commands;
        const auto found = std::ranges::find(commands, marked.overlay.commands.front());
        return found == commands.end() ? std::nullopt : std::optional(std::size_t(found - commands.begin()));
    };
    check(take(app.bind_external_textures({marked})).replaced && mark_at() && *mark_at() > *image_at() &&
              std::ranges::any_of(app.frame().commands.begin() + std::ptrdiff_t(*mark_at()), app.frame().commands.end(),
                                  [](const auto& command) { return std::holds_alternative<DrawGlyphRun>(command); }),
          "Host paint must lie between the image and the controls over it");
    std::get<DrawRect>(marked.overlay.commands.front()).rect.origin.x = 9;
    check(take(app.bind_external_textures({marked})).replaced && mark_at(),
          "New host paint must replace the earlier one");
    check(!take(app.bind_external_textures({marked})).replaced, "The same host paint must not change the frame");
    check(take(app.resize(viewport)).replaced && mark_at() && bool(app.recording()),
          "A later presentation must keep the host paint and the recording");

    Runtime bare({.viewport = viewport, .text = &text});
    check(has(bare.external_texture_requests().diagnostics, "runtime_unmounted", ""),
          "Requests need a mounted runtime");
}

// A text edit state must be seeded with an owner and revision: mount reports an unseeded draft at its state even while no
// control shows it, a change that stages one fails, and text_edit_state() seeds drafts with distinct owners.
void text_edit_seeding() {
    PlaceholderTextShaper text;
    Runtime unseeded({.viewport = viewport, .text = &text});
    (void)unseeded.state("key_x_draft", TextEditState{.text = "0"});
    const auto rejected = unseeded.mount([&] {
        return Column({Text("Light").id("light")}).id("root"); // The draft's control is not shown yet.
    });
    check(!rejected && has(rejected.diagnostics, "text_edit_state", "/states/key_x_draft"),
          "Mount must report an unseeded draft at its state before any control shows it");

    Runtime app({.viewport = viewport, .text = &text});
    const auto first = take(app.text_edit_state("0.5"));
    const auto second = take(app.text_edit_state("0.25"));
    check(first.owner >= (std::uint64_t{1} << 63) && second.owner != first.owner && first.revision == 1 &&
              first.text == "0.5" && kumihimo::validate(first).empty(),
          "Seeded states must be live, each with its own owner");
    check(has(app.text_edit_state("a\nb").diagnostics, "multiline_text", "/edit/text"),
          "A seed must be checked as make_text_edit_state checks it");
    const auto draft = app.state("draft", first);
    take(app.mount([&] { return Column({NumberInput("Bias", bind(draft), {.node = {.id = "bias"}})}).id("root"); }));
    const auto reset = app.update([&](Change& change) { change.set(draft, TextEditState{.text = "1"}); });
    check(!reset && has(reset.diagnostics, "text_edit_state", "") && draft.read().text == "0.5",
          "A change staging an unseeded state must fail and keep the draft");
    const auto fresh = take(app.text_edit_state("1"));
    check(bool(app.update([&](Change& change) { change.set(draft, fresh); })) && draft.read() == fresh,
          "A seeded reset must be accepted");
}

// Switching a standard fill or shape to a Slang one changes paint alone: the tree, layout and focus stay.
void shader_fills() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    const Color navy{.1f, .1f, .3f, 1}, cyan{0, .8f, .9f, 1};
    const auto shaded = app.state("shaded", false);
    (void)app.command(Command("app.shade", "Shade").run([&](Change& change) { change.set(shaded, true); }));
    take(app.mount([&] {
        const bool on = shaded.read();
        const auto card =
            Stack({Text("Card").id("label")})
                .id("card")
                .width(80.f)
                .height(40.f)
                .shape(on ? Shape(Sdf("test.blob").param("rim", .25).fallback(Ellipse())) : RoundedRect(8))
                .fill(on ? Fill(Shader("test.aurora")
                                    .param("intensity", .8)
                                    .param("color", cyan)
                                    .time_rate(1)
                                    .fallback(navy))
                         : Solid(navy));
        return Column({card, Button("Shade", "app.shade").id("shade")}).id("root");
    }));
    const auto card = [&] {
        const auto& frame = app.frame();
        for (const auto& command : frame.commands)
            if (const auto* rect = std::get_if<DrawRect>(&command); rect && rect->rect.size == Size{80, 40})
                return *rect;
        throw std::runtime_error("The card's fill is missing from paint");
    };
    const auto standard = card();
    check(standard.color == navy && standard.corner_radius == 8 && !standard.procedural && !standard.custom_shape,
          "A solid fill in a rounded rectangle must paint as a background");
    (void)take(app.dispatch({1us, FocusNext{}}, CommandSource::keyboard));
    const auto tree = app.inspection().elements.size();
    // Boxes without their handles, which a replacement tree issues again.
    const auto geometry = [&] {
        auto boxes = app.presentation().layout.boxes;
        for (auto& box : boxes) box.node = {};
        return boxes;
    };
    const auto layout = geometry();
    check(take(app.invoke("app.shade")).replaced, "Switching the fill must replace the presentation");
    const auto shaded_card = card();
    check(geometry() == layout && app.inspection().elements.size() == tree && app.focused() == "shade",
          "Switching to a shader must keep the structure, layout and focus");
    check(shaded_card.procedural && shaded_card.procedural->shader == "test.aurora" &&
              shaded_card.procedural->named_parameters->at("color") == ProceduralValue{cyan} &&
              shaded_card.color == navy && shaded_card.custom_shape &&
              shaded_card.custom_shape->shader == "test.blob" && shaded_card.shape == FillShape::ellipse &&
              shaded_card.corner_radius == 0,
          "The shader fill and shape must paint with their declared fallbacks");
    check(time_dependent(app.frame()), "A moving shader fill must ask for frames");
}

// Shader requests are checked against the declarations the host gives the runtime, before any renderer sees them; a
// mismatch, including one that new declarations bring, keeps the accepted presentation and declarations.
void eased_fills() {
    PlaceholderTextShaper text;
    const Color navy{.1f, .1f, .3f, 1}, cyan{0, .8f, .9f, 1};
    const Transition fade{.properties = {.background = true, .width = true}, .duration = 1, .easing = Easing::linear};
    const auto run = [&](bool eases, Transition fade) {
        auto app = std::make_unique<Runtime>(RuntimeOptions{.viewport = viewport, .text = &text, .transitions = eases});
        const auto lit = app->state("lit", false);
        (void)app->command(
            Command("app.toggle", "Toggle").run([lit](Change& change) { change.set(lit, !lit.read()); }));
        take(app->mount([lit, navy, cyan, fade] {
            const bool on = lit.read();
            return Column({Stack({})
                               .id("card")
                               .width(on ? 100.f : 80.f)
                               .height(40.f)
                               .fill(Solid(on ? cyan : navy))
                               .transition(fade),
                           Button("Toggle", "app.toggle").id("toggle")})
                .id("root");
        }));
        return std::pair{std::move(app), lit};
    };
    const auto card = [](const Runtime& app) {
        for (const auto& command : app.frame().commands)
            if (const auto* rect = std::get_if<DrawRect>(&command); rect && rect->rect.size.height == 40) return *rect;
        throw std::runtime_error("The card's fill is missing from paint");
    };
    const auto target = [](const Runtime& app) {
        const auto node = app.presentation().tree.find("card");
        return app.presentation().styles[node->index];
    };

    auto [app, lit] = run(true, fade);
    check(target(*app).transition == fade && card(*app).color == navy && !app->transitioning(),
          "The transition modifier must declare the transition, and a first presentation paints its targets");
    check(!take(app->invoke("app.toggle")).executions.empty() && card(*app).color == navy &&
              card(*app).rect.size.width == 80 && target(*app).background == navy && app->transitioning() &&
              app->transitions_settle() == 1.0,
          "A changed fill and width must start from what was shown, in paint and in the presentation");
    check(take(app->advance(.5)).replaced, "Advancing must repaint a running transition");
    const auto halfway = card(*app).color;
    check(halfway != navy && halfway != cyan && std::abs(halfway.g - .45f) < .02f && card(*app).rect.size.width == 90 &&
              target(*app).background == halfway,
          "Halfway through a linear transition the fill and width must be between their ends");
    (void)take(app->advance(.75));
    const auto turning = card(*app).color;
    check(take(app->invoke("app.toggle")).replaced && card(*app).color == turning && app->transitioning() &&
              app->transitions_settle() == 1.75,
          "An interrupted transition must retarget from the painted color without a jump");
    (void)take(app->advance(1.75));
    check(card(*app).color == navy && !app->transitioning(),
          "A transition must end at its target and stop asking for frames");

    // Playback without a clock shows targets at once, so such a recording stops at the first frame between them; a
    // clocked one reaches it.
    auto [recorded, recorded_lit] = run(true, fade);
    check(recorded->record({}).empty() && take(recorded->advance(.25)).executions.empty() &&
              !take(recorded->invoke("app.toggle")).executions.empty() && take(recorded->advance(.5)).replaced &&
              has(recorded->recording().diagnostics, "runtime_replay", ""),
          "Recording must stop rather than record an eased presentation playback does not reach");
    auto [clocked, clocked_lit] = run(true, fade);
    check(clocked->record({.animation = ReplayAnimation::clock}).empty() && !take(clocked->advance(.25)).replaced &&
              !take(clocked->invoke("app.toggle")).executions.empty() && take(clocked->advance(.5)).replaced,
          "A clocked recording must accept a running transition");
    const auto played = take(play_replay(take(clocked->stop_recording()), text));
    check(played.generations.back().paint == clocked->frame() && card(*clocked).rect.size.width == 85,
          "A clocked recording must start a transition when the runtime did");
    check(has(recorded->stop_recording().diagnostics, "runtime_replay", "") &&
              has(recorded->recording().diagnostics, "runtime_replay_inactive", ""),
          "Stopping a recording that failed must return its diagnostic and leave nothing recorded");
    auto [plain, plain_lit] = run(false, fade);
    check(take(plain->invoke("app.toggle")).replaced && card(*plain).color == cyan && !plain->transitioning() &&
              !plain->transitions_settle(),
          "Without RuntimeOptions::transitions the paint must take the target at once");
}

// Moving boxes, resized ones and children that enter or leave ease on the runtime's clock. Input finds a box where it
// is shown, a child that left takes none, and a clocked recording plays back to every frame.
void eased_geometry() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text, .transitions = true});
    const auto tall = app.state("tall", false), extra = app.state("extra", false);
    int hits = 0;
    (void)app.command(Command("app.hit", "Hit").run([&](Change& change) { change.on_accept([&] { ++hits; }); }));
    const Transition grow{.properties = {.height = true}, .duration = 1, .easing = Easing::linear};
    const Transition glide{.properties = {.layout = true}, .duration = 1, .easing = Easing::linear};
    take(app.mount([=] {
        std::vector<Element> rows{
            Stack({}).id("spacer").width(80.f).height(tall.read() ? 60.f : 20.f).fill(Solid({1, 0, 0, 1})),
            Button("Hit", "app.hit").id("below").transition(glide),
            Stack({})
                .id("bar")
                .width(80.f)
                .height(tall.read() ? 40.f : 10.f)
                .fill(Solid({0, 0, 1, 1}))
                .transition(grow)};
        if (extra.read()) rows.push_back(Button("Extra", "app.hit").id("extra"));
        return Column(std::move(rows))
            .id("root")
            .style({.child_presence = ChildPresence{{1, Easing::linear}, {1, Easing::linear}}});
    }));
    const auto shown = [&](std::string_view id) {
        const auto presentation = app.presentation();
        const auto node = *presentation.tree.find(id);
        for (const auto& box : presentation.layout.boxes)
            if (box.node == node) return box.visual_bounds();
        throw std::runtime_error("The box is not shown");
    };
    const auto opacity = [&] {
        for (const auto& command : app.frame().commands)
            if (const auto* layer = std::get_if<PushLayer>(&command)) return layer->opacity;
        return 1.f;
    };
    check(app.record({.animation = ReplayAnimation::clock}).empty(), "A settled presentation must start a recording");
    std::vector<UiDrawList> frames;
    const auto advance = [&](double time) {
        (void)take(app.advance(time));
        frames.push_back(app.frame());
    };
    const auto below = shown("below"), bar = shown("bar");
    (void)take(app.advance(.123456789)); // An unchanged frame, whose time what follows still starts at.
    check(app.time() == .123457, "The clock must keep whole microseconds");
    (void)take(app.advance(1));
    (void)take(app.update([&](Change& change) {
        change.set(tall, true);
        change.set(extra, true);
    }));
    check(shown("below") == below && shown("bar").size.height == bar.size.height && app.transitions_settle() == 2.0,
          "Boxes must start where they were shown");
    advance(1.5);
    check(shown("below").origin.y == below.origin.y + 20 && shown("bar").size.height == 25 && opacity() == .5f &&
              app.inspection().elements[app.presentation().tree.find("bar")->index].geometry->border_box.size.height ==
                  25,
          "Halfway, boxes and an entering child must be between their ends, in inspection too");
    const auto click = [&](Point point, std::int64_t at) {
        (void)take(app.dispatch({std::chrono::microseconds{at}, PointerDown{{1}, point}}, CommandSource::pointer));
        (void)take(app.dispatch({std::chrono::microseconds{at + 1}, PointerUp{{1}, point}}, CommandSource::pointer));
    };
    const auto middle = shown("below");
    click({middle.origin.x + 4, middle.origin.y + 2}, 1);
    check(hits == 1, "Input must find a moving control where it is shown");
    advance(2);
    check(!app.transitioning() && shown("below").origin.y == below.origin.y + 40 && shown("bar").size.height == 40,
          "Boxes must end at their targets");
    const auto place = shown("extra");
    (void)take(app.update([&](Change& change) { change.set(extra, false); }));
    advance(2.5);
    click({place.origin.x + 4, place.origin.y + 4}, 10);
    check(app.transitioning() && opacity() == .5f && hits == 1, "A child that left must fade and take no input");
    advance(3);
    check(!app.transitioning(), "A finished fade must stop asking for frames");
    const auto back = app.advance(2);
    check(!back && has(back.diagnostics, "runtime_time", "") && app.time() == 3, "An eased clock must not go back");

    const auto recording = take(app.stop_recording());
    const auto played = take(play_replay(recording, text));
    std::size_t reached = 0;
    for (const auto& generation : played.generations)
        if (reached < frames.size() && generation.paint == frames[reached]) ++reached;
    check(reached == frames.size() && played.generations.back().paint == app.frame(),
          "A clocked recording must play back to every eased frame");
}

// A scrollbar is composed for its target's accepted geometry, so input is routed while the target still eases to it.
void eased_scrollbar() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text, .transitions = true});
    const auto tall = app.state("tall", false);
    (void)app.command(Command("app.scroll", "Scroll").action("scrollbar"));
    (void)app.command(Command("app.pick", "Pick").action("pick"));
    take(app.mount([&app, tall] {
        std::vector<Element> items;
        for (int i = 0; i < 8; ++i)
            items.push_back(Button("Item " + std::to_string(i), "pick").id("item-" + std::to_string(i)));
        const auto list = app.scroll("list").value_or(ScrollBox{});
        return Row({ScrollView(std::move(items))
                        .id("list")
                        .height(tall.read() ? 100.f : 60.f)
                        .gap(8)
                        .transition({.properties = {.height = true}, .duration = 1, .easing = Easing::linear}),
                    VerticalScrollbar("List scroll", list.viewport.height, list.geometry, "scrollbar",
                                      {.node = {.id = "bar"}, .target = "list"})})
            .id("root");
    }));
    std::int64_t tick = 0;
    const auto send = [&](auto data) {
        return take(app.dispatch({std::chrono::microseconds{++tick}, data}, CommandSource::pointer));
    };
    (void)take(app.update([&](Change& change) { change.set(tall, true); }));
    (void)take(app.advance(.5));
    check(app.transitioning() && box(app, "list").size.height == 80, "The scroll box must be easing");
    (void)send(PointerMove{{1}, {1, 1}});
    (void)send(Scroll{{10, 10}, {0, 24}});
    check(app.scroll("list")->geometry.offset.y == 24, "A wheel must scroll a box that is easing");
    const auto thumb = center(app, "bar-thumb");
    check(send(PointerDown{{1}, thumb}).consumed && app.captured() == "bar", "A press must take the thumb");
    (void)send(PointerMove{{1}, {thumb.x, thumb.y + 1000}});
    const auto list = *app.scroll("list");
    check(list.geometry.offset.y == list.geometry.extent.height - list.viewport.height,
          "A drag must scroll a box that is easing");
}

// A scroll box that names `scroll` glides to the offsets commands, focus and scrollbar keys request, follows a wheel
// or a dragged thumb at once, takes input where it is shown, and plays back to every frame.
void eased_scroll() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text, .transitions = true});
    std::string picked;
    (void)app.command(Command("app.scroll", "Scroll").action("scrollbar"));
    const auto mount = [&] {
        for (int i = 0; i < 8; ++i)
            (void)app.command(Command("app.pick" + std::to_string(i), "Pick").run([&, i](Change& change) {
                change.on_accept([&, i] { picked += std::to_string(i); });
            }));
        return app.mount([&app] {
            std::vector<Element> items;
            for (int i = 0; i < 8; ++i)
                items.push_back(
                    Button("Item", "app.pick" + std::to_string(i)).id("item-" + std::to_string(i)).height(24.f));
            const auto list = app.scroll("list").value_or(ScrollBox{});
            return Row({ScrollView(std::move(items))
                            .id("list")
                            .height(60.f)
                            .transition({.properties = {.scroll = true}, .duration = 1, .easing = Easing::linear}),
                        VerticalScrollbar("List scroll", list.viewport.height, list.geometry, "scrollbar",
                                          {.node = {.id = "bar"}, .target = "list"})})
                .id("root");
        });
    };
    take(mount());
    const auto shown = [&] {
        const auto presentation = app.presentation();
        const auto node = *presentation.tree.find("list");
        for (const auto& item : presentation.layout.boxes)
            if (item.node == node) return item.scroll->offset.y;
        throw std::runtime_error("The list is not shown");
    };
    const auto target = [&] { return app.scroll("list")->geometry.offset.y; };
    const auto near = [](float a, float b) { return std::abs(a - b) < .01f; };
    std::int64_t tick = 0;
    std::vector<UiDrawList> frames;
    const auto send = [&](auto data, CommandSource source = CommandSource::pointer) {
        auto update = take(app.dispatch({std::chrono::microseconds{++tick}, data}, source));
        frames.push_back(app.frame());
        return update;
    };
    const auto advance = [&](double time) {
        (void)take(app.advance(time));
        frames.push_back(app.frame());
    };
    const auto scroll_to = [&](float y) {
        (void)take(app.update([&](Change& change) { change.scroll("list", {0, y}); }));
        frames.push_back(app.frame());
    };
    // A recording that starts in a scrolled view begins there.
    scroll_to(8);
    (void)take(app.advance(1));
    frames.clear();
    check(shown() == 8 && !app.transitioning(), "The list must have reached its offset");
    check(app.record({.animation = ReplayAnimation::clock}).empty(), "A scrolled view must start a recording");

    // A requested offset.
    scroll_to(48);
    check(target() == 48 && shown() == 8 && app.transitions_settle() == 2.0, "A scroll must start where it was shown");
    advance(1.5);
    check(near(shown(), 28), "Halfway, the content must be between the offsets");
    const auto list = box(app, "list").origin;
    (void)send(PointerDown{{1}, {list.x + 4, list.y + 4}});
    (void)send(PointerUp{{1}, {list.x + 4, list.y + 4}});
    check(picked == "1", "Input must find the row that is shown there");
    // A focus reveal moves on from what is shown.
    (void)take(app.focus(*app.presentation().tree.find("item-7")));
    frames.push_back(app.frame());
    const float end = target();
    check(end > 48 && near(shown(), 28), "A reveal must retarget without a jump");
    advance(2);
    check(near(shown(), 28 + (end - 28) / 2), "A retargeted scroll must take its duration again");
    // The wheel moves what is shown, at once.
    const float from = shown();
    (void)send(Scroll{{list.x + 4, list.y + 4}, {0, -10}});
    check(near(shown(), from - 10) && target() == shown() && !app.transitioning(), "A wheel must not ease");
    advance(2.25);
    // A key on the thumb eases; a drag does not.
    (void)take(app.focus(*app.presentation().tree.find("bar-thumb")));
    const float before = shown();
    (void)send(Navigate{Direction::up}, CommandSource::keyboard);
    check(target() < before && shown() == before, "A key on the thumb must ease");
    advance(2.5);
    check(shown() < before && shown() > target(), "The key's step must be on its way");
    advance(3.5);
    check(shown() == target() && !app.transitioning(), "A scroll must end at its target");
    const auto thumb = center(app, "bar-thumb");
    (void)send(PointerDown{{1}, thumb});
    (void)send(PointerMove{{1}, {thumb.x, thumb.y - 1000}});
    check(target() == 0 && shown() == 0 && !app.transitioning(), "A dragged thumb must move its box at once");
    (void)send(PointerUp{{1}, {thumb.x, thumb.y - 1000}});
    // The same offset as an earlier scroll, from another place.
    scroll_to(48);
    advance(4);
    check(near(shown(), 24), "A repeated scroll must ease again");
    advance(5);

    const auto recording = take(app.stop_recording());
    const auto played = take(play_replay(recording, text));
    std::size_t reached = 0;
    for (const auto& generation : played.generations)
        while (reached < frames.size() && generation.paint == frames[reached]) ++reached;
    check(reached == frames.size() && played.generations.back().paint == app.frame(),
          "A clocked recording must play back to every frame of a scroll");

    // Without motion the offset is shown at once.
    (void)take(app.update([&](Change& change) {
        change.motion(Motion::reduced);
        change.scroll("list", {0, 0});
    }));
    check(shown() == 0 && !app.transitioning(), "Reduced motion must not glide");
}

// A disclosure arrow turns on the runtime's clock, takes input where it is shown and plays back to every frame. A
// turned Slider follows the pointer along its turned track.
void turning() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text, .transitions = true});
    const auto open = app.state("open", false);
    const auto volume = app.state("volume", 0);
    (void)app.command(Command("app.toggle", "Toggle").run([=](Change& change) { change.set(open, !open.read()); }));
    take(app.mount([=] {
        return Row({Button("Go", "app.toggle")
                        .id("arrow")
                        .width(60.f)
                        .height(32.f)
                        .style({.margin = Edges{30, 80, 30, 10},
                                .transition = Transition{{.transform = true}, 1, Easing::linear},
                                .transform = BoxTransform{.rotation = open.read() ? 90.f : 0.f, .origin = {.5f, .5f}}}),
                    Slider("Volume", bind(volume), {0, 100, 1})
                        .id("volume")
                        .width(80.f)
                        .style({.transform = BoxTransform{.rotation = 90}})})
            .id("root")
            .style({.align = Align::start});
    }));
    std::int64_t tick = 0;
    const auto send = [&](auto data) {
        (void)take(app.dispatch({std::chrono::microseconds{++tick}, data}, CommandSource::pointer));
    };
    const auto click = [&](Point point) {
        send(PointerDown{{1}, point});
        send(PointerUp{{1}, point});
    };
    check(app.record({.animation = ReplayAnimation::clock}).empty(), "A settled presentation must start a recording");
    const auto middle = center(app, "arrow");
    const Point right{middle.x + 25, middle.y}, below{middle.x, middle.y + 25};
    click(right);
    check(open.read() && app.transitioning(), "The click must start the turn");
    std::vector<UiDrawList> frames;
    const auto advance = [&](double time) {
        (void)take(app.advance(time));
        frames.push_back(app.frame());
    };
    advance(.5);
    const auto half = box(app, "arrow");
    check(std::abs(half.size.width - (60 + 32) / std::sqrt(2.f)) < .01f, "Halfway, the arrow must point diagonally");
    click({middle.x + 28, middle.y - 28});
    check(open.read(), "A corner of the bounds outside the arrow must take no input");
    advance(1);
    click(right);
    check(open.read(), "The place the arrow left must take no input");
    click(below);
    check(!open.read(), "Input must find the arrow where it points");
    advance(2);
    const auto recording = take(app.stop_recording());
    const auto played = take(play_replay(recording, text));
    std::size_t reached = 0;
    for (const auto& generation : played.generations)
        while (reached < frames.size() && generation.paint == frames[reached]) ++reached;
    check(reached == frames.size(), "A clocked recording must play back to every frame of a turn");

    const auto track = box(app, "volume-track");
    check(track.size.height > track.size.width, "The track must stand upright");
    const float x = track.origin.x + track.size.width / 2;
    send(PointerDown{{1}, {x, track.origin.y + track.size.height / 2}});
    check(std::abs(volume.read() - 50) <= 1, "A press must set a turned Slider along its track");
    send(PointerMove{{1}, {x, track.origin.y + track.size.height + 50}});
    check(volume.read() == 100, "A drag must follow the turned track");
    send(PointerUp{{1}, {x, track.origin.y + track.size.height + 50}});
}

// A scaled text field takes and reports its caret where the text is shown.
void scaled_caret() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    const auto name = app.state("name", take(make_text_edit_state(1, "Kumihimo")));
    take(app.mount(Column({authoring::TextInput("Name", bind(name))
                               .id("field")
                               .style({.transform = BoxTransform{{10, 5}, {.5f, .5f}}})})
                       .id("root")));
    std::int64_t tick = 0;
    const auto press = [&](Point point) {
        const auto at = [&] { return std::chrono::microseconds{++tick}; };
        (void)take(app.dispatch({at(), PointerDown{{1}, point}}, CommandSource::pointer));
        (void)take(app.dispatch({at(), PointerUp{{1}, point}}, CommandSource::pointer));
        return *app.caret();
    };
    const auto shown = box(app, "field-value");
    const auto first = press({shown.origin.x + .1f, shown.origin.y + 2});
    check(name.read().caret == 0 && std::abs(first.origin.x - shown.origin.x) < .01f,
          "The caret must be reported where the scaled text starts");
    for (const std::size_t offset : {3, 6}) {
        const auto run = take(
            text.shape("Kumihimo", app.presentation().styles[app.presentation().tree.find("field-value")->index].text));
        const float x = shown.origin.x + float(offset) * run.metrics.size.width / 8 / 2;
        const auto caret = press({x + .1f, shown.origin.y + 2});
        check(name.read().caret == offset && std::abs(caret.origin.x - x) < .01f,
              "A press must place the caret at the character shown there");
    }
}

// The motion preference reaches the runtime's own easing and the styles it presents, and a rejected change keeps it.
void motion_preferences() {
    PlaceholderTextShaper text;
    const Color navy{.1f, .1f, .3f, 1}, cyan{0, .8f, .9f, 1};
    const Transition fade{.properties = {.background = true, .width = true}, .duration = 1, .easing = Easing::linear};
    Runtime app({.viewport = viewport, .text = &text, .transitions = true, .motion = Motion::reduced});
    const auto lit = app.state("lit", false);
    take(app.mount([=] {
        return Column({Stack({})
                           .id("card")
                           .width(lit.read() ? 100.f : 80.f)
                           .height(40.f)
                           .fill(Solid(lit.read() ? cyan : navy))
                           .transition(fade)})
            .id("root");
    }));
    const auto set = [&](bool value, std::optional<Motion> motion = {}) {
        return app.update([&](Change& change) {
            change.set(lit, value);
            if (motion) change.motion(*motion);
        });
    };
    const auto declared = [&] {
        return app.presentation().styles[app.presentation().tree.find("card")->index].transition;
    };
    (void)take(set(true));
    const Transition reduced{
        .properties = {.background = true}, .duration = reduced_motion_duration, .easing = Easing::linear};
    check(app.motion() == Motion::reduced && declared() == std::optional{reduced} &&
              app.transitions_settle() == double(reduced_motion_duration),
          "Reduced motion must shorten the runtime's fade and the presented declaration");
    const auto rejected = app.update([&](Change& change) {
        change.motion(Motion::none);
        change.focus("missing");
    });
    check(!rejected && app.motion() == Motion::reduced && app.transitioning(),
          "A rejected change must keep the motion preference");
    (void)take(set(false, Motion::none));
    check(app.motion() == Motion::none && !declared() && !app.transitioning(),
          "Switching motion off must present the targets at once");
    (void)take(set(true, Motion::full));
    check(declared() == std::optional{fade} && app.transitioning() && app.transitions_settle() == 1.0,
          "Switching motion on must restore the declared timing");
}

void shader_checks() {
    PlaceholderTextShaper text;
    const ShaderParameters aurora{ShaderProfile::fill_v1,
                                  {{"intensity", ProceduralValueKind::number,
                                    ShaderParameterEditorMetadata{.default_value = ProceduralValue{.5f}}},
                                   {"color", ProceduralValueKind::color}}};
    ShaderCatalog catalog;
    catalog.fills.emplace("test.aurora", aurora);
    Runtime app({.viewport = viewport, .text = &text, .shaders = &catalog});
    const Color cyan{0, .8f, .9f, 1};
    const SourceLocation card_source{"fixture://card.cpp", {4, 30}};
    const auto wrong = app.state("wrong", false);
    (void)app.command(Command("app.break", "Break").run([&](Change& change) { change.set(wrong, true); }));
    take(app.mount([&] {
        auto shader = Shader("test.aurora").defaults(aurora).param("color", cyan);
        if (wrong.read()) shader = shader.param("intensity", cyan);
        return Column({Stack({}).id("card").width(40.f).height(40.f).fill(shader).source(card_source),
                       Stack({}).id("other").width(40.f).height(40.f).fill(Shader("test.other").param("any", 1)),
                       Button("Break", "app.break").id("break")})
            .id("root");
    }));
    const auto intensity = [&] {
        for (const auto& command : app.frame().commands)
            if (const auto* rect = std::get_if<DrawRect>(&command);
                rect && rect->procedural && rect->procedural->shader == "test.aurora")
                return rect->procedural->named_parameters->at("intensity");
        throw std::runtime_error("The declared fill is missing from paint");
    };
    check(intensity() == ProceduralValue{.5f},
          "A request completed from editor defaults must pass, and an undeclared shader must not be checked");
    const auto before = app.inspection();
    const auto frame = app.frame();
    const auto broken = app.invoke("app.break");
    check(!broken &&
              has(broken.diagnostics, "procedural_parameter_mismatch",
                  "/root/children/0/background_procedural/parameters/intensity") &&
              broken.diagnostics[0].source && broken.diagnostics[0].source->location == card_source && !wrong.read() &&
              app.inspection() == before && app.frame() == frame,
          "A mistyped shader value must be rejected at its element and keep the accepted paint");
    auto renamed = catalog;
    renamed.fills["test.aurora"].parameters[0].name = "strength";
    const auto reload = app.update([&](Change& change) { change.shaders(renamed); });
    check(!reload &&
              has(reload.diagnostics, "procedural_parameter_mismatch",
                  "/root/children/0/background_procedural/parameters/strength") &&
              app.inspection() == before && app.frame() == frame,
          "Declarations the presentation does not satisfy must be rejected");
    auto described = catalog;
    described.fills["test.aurora"].parameters[1].editor = ShaderParameterEditorMetadata{.label = "Tint"};
    check(take(app.update([&](Change& change) { change.shaders(described); })).replaced,
          "Compatible declarations must be accepted");
    catalog.fills.clear(); // The runtime keeps its own copy of accepted declarations.
    check(!app.invoke("app.break"), "Later presentations must be checked against the accepted declarations");
}

// A loaded JSON document composes as authored. Its rejections are located in its file, and a host update that
// replaces it keeps focus, a held press and requested offsets on nodes that keep their author IDs.
void documents() {
    PlaceholderTextShaper text;
    StyleSheet sheet;
    StyleDeclarations list, item;
    list.height = Dimension::points(60);
    list.gap = 8.0f;
    list.overflow = Overflow::scroll;
    item.padding = Edges{8, 8, 8, 8};
    sheet.rules = {{StyleSelector::of_id("list"), list}, {StyleSelector::of_class("item"), item}};
    const auto source = [](std::vector<std::string> ids, std::string action = "pick") {
        std::string items;
        for (const auto& id : ids)
            items += std::string(items.empty() ? "" : ",\n") + R"(      {"type": "Box", "id": ")" + id +
                     R"(", "classes": ["item"], "properties": {"focusable": true}, "events": {"activate": ")" +
                     (id == "c" ? action : "pick") + R"("}, "children": [{"type": "Text", "id": ")" + id +
                     R"(-label", "properties": {"text": ")" + id + R"("}}]})";
        return "{\"version\": 1, \"root\": {\"type\": \"Box\", \"id\": \"root\", \"children\": [\n"
               "    {\"type\": \"Box\", \"id\": \"list\", \"children\": [\n" +
               items + "]}]}}";
    };
    const auto load = [](const std::string& json, std::set<std::string, std::less<>> actions = {"pick"}) {
        return take(load_document_with_sources(json, "menu.ui.json", {std::move(actions)}));
    };
    const auto original = source({"a", "b", "c", "d"});
    Runtime app({.viewport = viewport, .text = &text, .sheet = &sheet});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto document = app.state("document", load(original));
    int picks = 0;
    (void)app.command(
        Command("app.pick", "Pick").action("pick").run([&](Change& change) { change.on_accept([&] { ++picks; }); }));
    take(app.mount([&] { return Document(document.read()); }));
    const auto& elements = app.inspection().elements;
    check(elements.size() == 10 && elements[0].id == "root" && elements[2].id == "a" &&
              elements[2].events.at("activate") == "pick" && elements[2].classes == std::vector<std::string>{"item"} &&
              elements[2].source && elements[2].source->span.begin == original.find(R"({"type": "Box", "id": "a")"),
          "A document must compose as authored with its sources");
    const auto offset = [&] { return app.scroll("list")->geometry.offset.y; };
    (void)take(app.dispatch({at(), Scroll{center(app, "list"), {0, 12}}}, CommandSource::pointer));
    const auto held = center(app, "b");
    (void)take(app.dispatch({at(), PointerDown{{1}, held}}, CommandSource::pointer));
    (void)take(app.dispatch({at(), FocusNext{}}, CommandSource::keyboard));
    const auto scrolled = offset();
    check(scrolled > 0 && app.pressed({1}) == "b" && app.focused() == "c", "The document must take input");

    // An edit, then a reorder, keep focus, the press and the offset by author ID.
    const auto generation = app.inspection().generation;
    check(take(app.update([&](Change& change) {
              change.set(document, load(source({"a", "b", "c", "d", "e"})));
          })).replaced &&
              app.inspection().generation != generation && app.inspection().elements.size() == 12 &&
              app.focused() == "c" && app.pressed({1}) == "b" && offset() == scrolled,
          "A replaced document must keep focus, the press and the offset");
    // A document requesting an action no command registers is rejected where the action is authored.
    const auto unknown = source({"a", "b", "c", "d"}, "open");
    const auto kept = app.inspection();
    const auto rejected = app.update([&](Change& change) { change.set(document, load(unknown, {"pick", "open"})); });
    check(!rejected && rejected.diagnostics.front().code == "unknown_action" && rejected.diagnostics.front().source &&
              rejected.diagnostics.front().source->location.file == "menu.ui.json" &&
              rejected.diagnostics.front().source->location.span.begin <= unknown.find("\"open\"") &&
              rejected.diagnostics.front().source->location.span.end > unknown.find("\"open\"") &&
              app.inspection() == kept && document.read().document.root.children[0].children.size() == 5,
          "A rejected document must be located in its file and keep the accepted one");
    // A list that shrinks clamps the offset; growing back returns to the requested one.
    check(take(app.update([&](Change& change) { change.set(document, load(source({"c"}))); })).replaced &&
              offset() == 0 && app.focused() == "c" && app.pressed({1}) == std::nullopt,
          "A shrunk list must clamp its offset and drop the press on a removed control");
    check(take(app.update([&](Change& change) { change.set(document, load(original)); })).replaced &&
              offset() == scrolled && app.focused() == "c",
          "A list that grows back must return to its requested offset");
    (void)take(app.dispatch({at(), Activate{}}, CommandSource::keyboard));
    check(picks == 1, "The restored document must run its commands");
    // A source map of another document would locate diagnostics at the wrong bytes.
    Runtime mismatched({.viewport = viewport, .text = &text});
    (void)mismatched.command(Command("app.pick", "Pick").action("pick"));
    check(!mismatched.mount(Document(SourcedDocument{load(original).document, load(source({"a"})).sources})),
          "A source map of another document must be rejected");
}

// Bound controls request generated commands, which the runtime registers when a presentation first shows them and
// which stage each route's value through the ordinary change path.
void bindings() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto enabled = app.state("enabled", false);
    const auto name = app.state("name", take(make_text_edit_state(1, "Ada")));
    const auto advanced = app.state("advanced", false);
    const auto extra = app.state("extra", false);
    // Modifiers compose each bound control again with its binding.
    take(app.mount([&] {
        std::vector<Element> rows{Checkbox("Enabled", bind(enabled)).id("enabled"),
                                  authoring::TextInput("Name", bind(name)).id("name"),
                                  Switch("Advanced", bind(advanced)).id("advanced")};
        if (advanced.read()) rows.push_back(Checkbox("Extra", bind(extra)).id("extra"));
        return Column(std::move(rows)).id("form");
    }));
    const auto selected = [&](std::string_view id) { return take(app.semantic(id)).selected == true; };
    check(!selected("enabled") && !app.invoke("state.extra"),
          "A bound control's command must wait until a presentation shows the control");

    // Keyboard, pointer, semantic and node-free requests toggle the same state through one generated command.
    (void)take(app.dispatch({at(), FocusNext{}}, CommandSource::keyboard));
    auto update = take(app.dispatch({at(), Activate{}}, CommandSource::keyboard));
    check(update.replaced && update.executions.size() == 1 &&
              update.executions[0].invocation.command == "state.enabled" && enabled.read() && selected("enabled"),
          "Keyboard activation must toggle the bound state");
    const auto box = center(app, "enabled");
    (void)take(app.dispatch({at(), PointerDown{{1}, box}}, CommandSource::pointer));
    (void)take(app.dispatch({at(), PointerUp{{1}, box}}, CommandSource::pointer));
    check(!enabled.read() && !selected("enabled"), "A click must toggle the bound state");
    check(take(app.activate("enabled")).executions.size() == 1 && enabled.read() && selected("enabled"),
          "Semantic activation must toggle the bound state");
    check(take(app.invoke("state.enabled")).executions.size() == 1 && !enabled.read() && !selected("enabled"),
          "A node-free request must toggle the bound state");

    // Text input sets the bound editing state to the runtime's edit; a request without an edit changes nothing.
    (void)take(app.dispatch({at(), FocusNext{}}, CommandSource::keyboard));
    update = take(app.dispatch({at(), kumihimo::TextInput{"!"}}, CommandSource::keyboard));
    check(update.executions.size() == 1 && update.executions[0].invocation.command == "state.name" &&
              name.read().text == "Ada!" && take(app.semantic("name")).value == "Ada!",
          "Text input must edit the bound state");
    const auto edited = name.read();
    update = take(app.activate("name"));
    check(update.executions.size() == 1 && update.executions[0].outcome.status == CommandOutcomeStatus::success &&
              name.read() == edited,
          "A request without an edit must leave a bound field's state");

    // A control shown later registers its command then, and the command stays registered when it leaves.
    (void)take(app.activate("advanced"));
    check(advanced.read() && take(app.activate("extra")).executions.size() == 1 && extra.read(),
          "A bound control shown by a replacement must run its generated command");
    (void)take(app.activate("advanced"));
    check(!app.semantic("extra") && take(app.invoke("state.extra")).executions.size() == 1 && !extra.read(),
          "A generated command must stay registered after its control leaves");

    // A rejected replacement restores the bound state and keeps the accepted presentation.
    Runtime broken_app({.viewport = viewport, .text = &text});
    const auto broken = broken_app.state("broken", false);
    take(broken_app.mount([&] {
        return Column({Checkbox("Broken", bind(broken)).id("broken"), Label("Caption", broken.read() ? "" : "broken")});
    }));
    const auto before = broken_app.inspection();
    check(has(broken_app.activate("broken").diagnostics, "label_target", "/root/children/1") && !broken.read() &&
              broken_app.inspection() == before,
          "A rejected bound change must restore the state");

    // State that cannot be bound is reported where the control is lowered.
    const auto rejected = [&](auto compose, std::string_view code, std::string_view path = "/root") {
        Runtime other({.viewport = viewport, .text = &text});
        return has(compose(other).diagnostics, code, path);
    };
    check(rejected(
              [](Runtime& other) {
                  return other.mount(Checkbox("Saved", bind(other.state("save-result", false))).id("saved"));
              },
              "binding_name"),
          "A state name that is no command segment must be rejected");
    const auto nested = authoring::detail::state_action("/reactive/root/owners/row/values/open");
    check(!nested && has(nested.diagnostics, "binding_state", ""), "State of another owner must be rejected");
    check(rejected(
              [](Runtime& other) {
                  const auto state = other.state("enabled", false);
                  (void)other.command(Command("state.enabled", "Taken"));
                  return other.mount(Checkbox("Enabled", bind(state)).id("enabled"));
              },
              "runtime_binding", ""),
          "A registered command with a generated ID must reject the binding");
    Signal<bool> expired;
    {
        Runtime gone({.viewport = viewport, .text = &text});
        expired = gone.state("enabled", false);
    }
    check(rejected([&](Runtime& other) { return other.mount(Checkbox("Gone", bind(expired)).id("gone")); },
                   "expired_reactive_runtime"),
          "An expired state handle must be rejected");

    // Lowering alone reports the binding for a host to map.
    Session session;
    const auto shown = session.state("shown", true);
    const auto lowered = take(session.lower(Switch("Shown", bind(shown)).id("shown")));
    check(lowered.bindings.size() == 1 && lowered.bindings.contains("state.shown") &&
              lowered.document.root.events.at("activate") == "state.shown",
          "Lowering must report the bound control's generated action");
}

// Controls that take their state as a plain value compose from bound state as lowering reads it, so an element
// composed once still presents the state, and their generated commands take each route's value.
void value_bindings() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 240}, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto volume = app.state("volume", 50);
    const auto size = app.state("size", 120.f);
    const auto theme = app.state("theme", std::string("system"));
    const auto open = app.state("open", false);
    const auto coarse = app.state("coarse", false);
    // Composed once: modifiers compose each bound control again with its binding.
    take(app.mount([&] {
        const SliderRange range = coarse.read() ? SliderRange{0, 100, 10} : SliderRange{0, 100, 5};
        return Column(
                   {Slider("Volume", bind(volume), range).id("volume"),
                    Dropdown("Theme", bind(theme), {{"system", "System"}, {"dark", "Dark"}}, bind(open)).id("theme"),
                    HorizontalSplitPane(Text("First"), Text("Second"), bind(size),
                                        {.node = {.style = {.height = Dimension::points(40)}}, .limits = {80, 80, 8}})
                        .id("panes")})
            .id("form");
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::pointer) {
        return take(app.dispatch({at(), data}, source));
    };
    const auto name = [&](std::string_view id) { return take(app.semantic(id)).name; };

    // Slider: a press, a drag and keys request stops; a request without one steps up, stopping at the maximum.
    const auto track = box(app, "volume-track");
    const auto at_stop = [&](double fraction) {
        return Point{static_cast<float>(track.origin.x + 4 + (track.size.width - 8) * fraction),
                     track.origin.y + track.size.height / 2};
    };
    auto update = send(PointerDown{{1}, at_stop(.25)});
    check(update.executions.size() == 1 && update.executions[0].invocation.command == "state.volume" &&
              volume.read() == 25 && name("volume") == "Volume: 25",
          "A press on a bound Slider must set its state to the stop");
    check(send(PointerMove{{1}, at_stop(.6)}).executions.size() == 1 && volume.read() == 60,
          "A drag must follow the pointer through the generated command");
    (void)send(PointerUp{{1}, at_stop(.6)});
    check(send(KeyDown{Key::right}, CommandSource::keyboard).executions.size() == 1 && volume.read() == 65,
          "A key must step the bound Slider");
    check(take(app.activate("volume")).executions.size() == 1 && volume.read() == 70 && name("volume") == "Volume: 70",
          "Semantic activation must step the bound Slider up");
    (void)take(app.update([&](Change& change) { change.set(volume, 100); }));
    check(take(app.invoke("state.volume")).executions.size() == 1 && volume.read() == 100,
          "A step at the maximum must stay there");
    // The accepted presentation's range decides the step from then on.
    (void)take(app.update([&](Change& change) {
        change.set(coarse, true);
        change.set(volume, 50);
    }));
    check(take(app.invoke("state.volume")).executions.size() == 1 && volume.read() == 60,
          "The generated command must step by the range of the accepted presentation");
    check(!app.update([&](Change& change) { change.set(volume, 55); }) && volume.read() == 60 &&
              name("volume") == "Volume: 60",
          "An off-step bound value must reject the replacement and restore the state");

    // SplitPane: drags and keys request sizes; a request without one changes nothing.
    const auto handle = center(app, "panes-handle");
    (void)send(PointerDown{{2}, handle});
    check(send(PointerMove{{2}, {handle.x + 40, handle.y}}).executions.size() == 1 && size.read() == 160 &&
              app.split("panes") == 160.f,
          "A handle drag must set the bound size");
    (void)send(PointerUp{{2}, {handle.x + 40, handle.y}});
    check(send(KeyDown{Key::home}, CommandSource::keyboard).executions.size() == 1 && size.read() == 80,
          "A key on the handle must set the bound size");
    update = take(app.invoke("state.size"));
    check(update.executions.size() == 1 && update.executions[0].outcome.status == CommandOutcomeStatus::success &&
              size.read() == 80,
          "A request without a size must leave the bound size");

    // Dropdown: the trigger toggles the open state; an option selects its key, closes and focuses the trigger.
    check(take(app.activate("theme-trigger")).executions.size() == 1 && open.read() &&
              app.semantic("theme-option-dark"),
          "The trigger must open the bound choices");
    update = take(app.activate("theme-option-dark"));
    check(update.executions.size() == 1 && update.executions[0].invocation.command == "state.theme.dark" &&
              theme.read() == "dark" && !open.read() && app.focused() == "theme-trigger" &&
              name("theme-trigger").starts_with("Theme: Dark"),
          "An option must select its key, close the choices and focus the trigger");
    (void)take(app.activate("theme-trigger"));
    while (app.focused() != "theme-option-system") (void)send(FocusNext{}, CommandSource::keyboard);
    check(take(app.invoke("state.open")).executions.size() == 1 && !open.read() && app.focused() == "theme-trigger",
          "Closing the choices must return focus to the trigger");
    while (app.focused() != "theme-trigger") (void)send(FocusNext{}, CommandSource::keyboard);
    (void)send(Activate{}, CommandSource::keyboard);
    (void)send(FocusNext{}, CommandSource::keyboard);
    check(app.focused() == "theme-option-system" && send(Activate{}, CommandSource::gamepad).executions.size() == 1 &&
              theme.read() == "system" && !open.read(),
          "Keyboard and gamepad must open and choose through the same commands");

    // Misuse is reported where the bound control is lowered.
    const auto rejected = [&](auto compose, std::string_view code, std::string_view path = "/root") {
        Runtime other({.viewport = viewport, .text = &text});
        return has(compose(other).diagnostics, code, path);
    };
    const std::vector<DropdownOption> plain{{"system", "System"}};
    check(rejected(
              [&](Runtime& other) {
                  return other.mount(Dropdown("Theme", bind(other.state("theme", std::string("system"))),
                                              {{"system", "System", "app.theme"}}, bind(other.state("open", false))));
              },
              "binding_action"),
          "A bound Dropdown option with its own action must be rejected");
    check(rejected(
              [&](Runtime& other) {
                  return other.mount(Dropdown("Theme", bind(other.state("theme", std::string("system"))), plain,
                                              bind(other.state("open", false)), {.expanded = true}));
              },
              "binding_expanded"),
          "A bound Dropdown that also sets expanded must be rejected");
    check(rejected(
              [&](Runtime& other) {
                  return other.mount(Dropdown("Theme", bind(other.state("theme", std::string("Dark"))),
                                              {{"Dark", "Dark"}}, bind(other.state("open", false))));
              },
              "binding_key"),
          "A Dropdown key that is no command segment must be rejected");
    check(rejected(
              [&](Runtime& other) {
                  const auto level = other.state("level", 0);
                  return other.mount(Column({Slider("Level", bind(level), {0, 10, 1}).id("a"),
                                             Slider("Level", bind(level), {0, 10, 2}).id("b")}));
              },
              "binding_conflict", "/root/children/1"),
          "Controls requesting one generated command for different work must be rejected");
    check(rejected([&](Runtime& other) { return other.mount(Slider("Volume", bind(volume), {0, 100, 5}).id("v")); },
                   "foreign_reactive_runtime"),
          "State of another runtime must be rejected");
    Signal<float> expired;
    {
        Runtime gone({.viewport = viewport, .text = &text});
        expired = gone.state("size", 100.f);
    }
    check(rejected(
              [&](Runtime& other) {
                  return other.mount(HorizontalSplitPane(Text("A"), Text("B"), bind(expired)).id("panes"));
              },
              "expired_reactive_runtime"),
          "An expired state handle must be rejected");

    // Lowering alone reports what each generated command does.
    Session session;
    const auto level = session.state("level", 4);
    const auto lowered = take(session.lower(Slider("Level", bind(level), {0, 10, 2}).id("level")));
    check(lowered.bindings.size() == 1 && lowered.bindings.at("state.level").range == SliderRange{0, 10, 2} &&
              lowered.sliders.at("level").value == 4,
          "Lowering must present the bound value and report its range");
}
} // namespace

// A registered command's handle requests it from a Button or scrollbar without spelling its ID again.
// Several Buttons request one registered command, each with its own arguments from CommandHandle::with: a press,
// a key and a semantic activation of one row run the command alike with that row's validated arguments, modifiers
// keep them, a Button that gives arguments needs an ID, and arguments the parameters reject run nothing.
void command_arguments() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    std::vector<std::string> removed;
    const auto remove = take(app.command(
        Command("app.remove", "Remove")
            .parameter({.name = "id", .type = CommandParameterType::string})
            .parameter(
                {.name = "undo", .type = CommandParameterType::boolean, .required = false, .default_value = true})
            .run([&](Change& change) {
                const auto& arguments = change.arguments();
                removed.push_back(std::get<std::string>(arguments.at("id")) +
                                  (std::get<bool>(arguments.at("undo")) ? "" : "!"));
            })));
    check(remove.with({{"id", std::string("a")}}).id() == remove.id() && remove.arguments().empty() &&
              !(remove.with({{"id", std::string("a")}}) == remove.with({{"id", std::string("b")}})),
          "A handle with arguments must name the same command and differ only in its arguments");
    take(app.mount([&] {
        std::vector<Element> rows;
        for (const std::string id : {"a", "b", "c"})
            rows.push_back(Button("Remove " + id, remove.with({{"id", id}})).id("remove-" + id).classes({"row"}));
        rows.push_back(
            Button("Remove for good", remove.with({{"id", std::string("d")}, {"undo", false}})).id("remove-d"));
        return Column(std::move(rows)).id("root");
    }));
    (void)take(app.dispatch({at(), PointerDown{{1}, center(app, "remove-b")}}, CommandSource::pointer));
    (void)take(app.dispatch({at(), PointerUp{{1}, center(app, "remove-b")}}, CommandSource::pointer));
    (void)take(app.update([](Change& change) { change.focus("remove-c"); }));
    (void)take(app.dispatch({at(), Activate{}}, CommandSource::keyboard));
    (void)take(app.activate("remove-a", CommandSource::accessibility));
    (void)take(app.activate("remove-d"));
    check((removed == std::vector<std::string>{"b", "c", "a", "d!"}),
          "A press, a key and a semantic activation must each request the shared command with their row's "
          "arguments, with the parameters' defaults");
    const auto activation = take(app.activate("remove-b"));
    check(activation.executions.size() == 1 &&
              std::get<std::string>(activation.executions.front().invocation.arguments.at("id")) == "b" &&
              removed.back() == "b",
          "An execution must record the arguments it ran with");

    // A Button without an ID cannot record its arguments.
    Runtime unnamed({.viewport = viewport, .text = &text});
    const auto other = take(unnamed.command(
        Command("app.remove", "Remove").parameter({.name = "id", .type = CommandParameterType::string})));
    const auto unnamed_mount =
        unnamed.mount([&] { return Column({Button("Remove", other.with({{"id", std::string("a")}}))}); });
    check(!unnamed_mount && std::any_of(unnamed_mount.diagnostics.begin(), unnamed_mount.diagnostics.end(),
                                        [](const Diagnostic& error) { return error.code == "button_id"; }),
          "A Button that gives arguments must need an author ID");

    // Arguments the parameters reject run nothing; a Button without them lacks the required one.
    Runtime rejecting({.viewport = viewport, .text = &text});
    int ran = 0;
    const auto strict = take(rejecting.command(Command("app.remove", "Remove")
                                                   .parameter({.name = "id", .type = CommandParameterType::string})
                                                   .run([&](Change&) { ++ran; })));
    take(rejecting.mount([&] {
        return Column({Button("Wrong", strict.with({{"id", 3.0}})).id("wrong"),
                       Button("Unknown", strict.with({{"id", std::string("a")}, {"extra", true}})).id("unknown"),
                       Button("Missing", strict).id("missing")});
    }));
    for (const auto* id : {"wrong", "unknown", "missing"})
        check(!rejecting.activate(id), "Arguments the command's parameters reject must fail the activation");
    check(ran == 0, "A rejected request must run nothing");
    // A recording declares each view's arguments, so playback reports the arguments each request carried, also
    // after a replacement that changes only them.
    Runtime recorded({.viewport = viewport, .text = &text});
    const auto which = recorded.state("which", std::string("a"));
    std::vector<std::string> requested;
    const auto pick = take(recorded.command(Command("app.pick", "Pick")
                                                .parameter({.name = "id", .type = CommandParameterType::string})
                                                .run([&](Change& change) {
                                                    const auto id = std::get<std::string>(change.arguments().at("id"));
                                                    requested.push_back(id);
                                                    change.set(which, std::string("b"));
                                                })));
    take(recorded.mount(
        [&] { return Column({Button("Pick", pick.with({{"id", which.read()}})).id("pick")}).id("root"); }));
    check(recorded.record().empty(), "Recording must start");
    (void)take(recorded.activate("pick"));
    (void)take(recorded.activate("pick"));
    const auto recording = take(recorded.recording());
    check(recording.arguments.at("pick") == CommandArguments{{"id", std::string("a")}},
          "A recording must declare its initial view's arguments");
    const auto played = take(play_replay(recording, text));
    check(requested == std::vector<std::string>{"a", "b"} && played.actions.size() == 2 &&
              played.actions[0].arguments == CommandArguments{{"id", std::string("a")}} &&
              played.actions[1].arguments == CommandArguments{{"id", std::string("b")}},
          "Playback must report the arguments each request carried, after a replacement that changes only them");
}
// Controls other than Button request one registered command each with its own arguments: a Checkbox and a Switch
// given a handle with arguments, a ListView, TreeView, Menu, MenuBar and CommandPalette row given them, and a
// scrollbar thumb, whose arguments a modifier keeps.
void control_command_arguments() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {480, 640}, .text = &text});
    std::vector<std::string> picked;
    const auto pick = take(app.command(
        Command("app.pick", "Pick")
            .parameter({.name = "id", .type = CommandParameterType::string})
            .run([&](Change& change) { picked.push_back(std::get<std::string>(change.arguments().at("id"))); })));
    const auto with = [&](std::string id) { return pick.with({{"id", std::move(id)}}); };
    const auto args = [](std::string id) { return CommandArguments{{"id", std::move(id)}}; };
    take(app.mount([&] {
        const auto list = app.scroll("list").value_or(ScrollBox{});
        std::vector<Element> lines;
        for (int i = 0; i < 8; ++i) lines.push_back(Text("Line " + std::to_string(i)));
        auto bar = MenuBar("Application menu",
                           {{.key = "file",
                             .label = "File",
                             .action = "app.pick",
                             .items = {{.key = "new", .label = "New", .action = "app.pick", .arguments = args("bar")}},
                             .disabled = false}},
                           {.node = {.id = "bar"}, .open = std::string("file")});
        std::vector<Element> children{
            Checkbox("Check", false, with("check")).id("check").padding(2),
            Switch("Switch", false, with("switch"), {.node = {.id = "switch"}}),
            ListView("Rows", std::nullopt,
                     {{.key = "a", .label = "A", .action = "app.pick", .arguments = args("list")}},
                     {.node = {.id = "list-view"}}),
            TreeView("Tree", std::nullopt,
                     {{.key = "t", .label = "T", .action = "app.pick", .arguments = args("tree")}},
                     {.node = {.id = "tree"}}),
            Button("Open", "app.pick").id("opener"),
            Menu("Menu", "opener", {{.key = "m", .label = "M", .action = "app.pick", .arguments = args("menu")}},
                 {.node = {.id = "menu"}, .open = true}),
            Row({ScrollView(std::move(lines)).id("list").height(40.f).grow(1),
                 VerticalScrollbar("List scroll", list.viewport.height, list.geometry, with("scroll"),
                                   {.node = {.id = "scroll"}, .target = "list"})
                     .padding(0)}),
            std::move(bar.bar)};
        for (auto& menu : bar.menus) children.push_back(std::move(menu));
        return Column(std::move(children)).id("root");
    }));
    for (const auto* id :
         {"check", "switch", "list-view-item-a", "tree-item-t", "menu-item-m", "bar-file-menu-item-new"})
        (void)take(app.activate(id));
    check((picked == std::vector<std::string>{"check", "switch", "list", "tree", "menu", "bar"}),
          "A Checkbox, Switch and each collection and menu row must request the command with its own arguments");
    (void)take(app.update([](Change& change) { change.focus("scroll-thumb"); }));
    const auto moved = take(app.dispatch({1us, KeyDown{Key::end}}, CommandSource::keyboard));
    check(moved.executions.size() == 1 &&
              std::get<std::string>(moved.executions[0].invocation.arguments.at("id")) == "scroll",
          "A scrollbar given a handle with arguments must request its command with them");

    Runtime palette({.viewport = {480, 640}, .text = &text});
    std::vector<std::string> ran;
    const auto query = palette.state("query", take(make_text_edit_state(1, "")));
    (void)take(palette.command(Command("palette.query", "Search")));
    (void)take(palette.command(
        Command("app.run", "Run")
            .parameter({.name = "id", .type = CommandParameterType::string})
            .run([&](Change& change) { ran.push_back(std::get<std::string>(change.arguments().at("id"))); })));
    take(palette.mount([&] {
        return Column({CommandPalette("Commands", query.read(), "palette.query",
                                      {{.key = "x", .label = "X", .action = "app.run", .arguments = args("palette")}},
                                      std::string("x"), {.node = {.id = "palette"}, .open = true})})
            .id("root");
    }));
    (void)take(palette.activate("palette-list-item-x"));
    check((ran == std::vector<std::string>{"palette"}),
          "A CommandPalette row must request its command with its arguments");
}
void command_handles() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    int applies = 0, scrolls = 0;
    const auto apply = take(app.command(Command("app.apply", "Apply").action("apply").run([&](Change& change) {
        change.on_accept([&] { ++applies; });
    })));
    const auto scroll = take(app.command(Command("app.scroll", "Scroll").run([&](Change&) { ++scrolls; })));
    const auto copy = apply;
    check(apply.id() == "app.apply" && copy == apply && !(scroll == apply),
          "A handle must name the command it registered, and copies the same one");
    take(app.mount([&] {
        const auto list = app.scroll("list").value_or(ScrollBox{});
        std::vector<Element> items;
        for (int i = 0; i < 8; ++i) items.push_back(Text("Line " + std::to_string(i)));
        return Column({Button("Apply", apply, {.node = {.id = "apply"}}),
                       // A modifier composes the Button again from the same handle.
                       Button("Again", apply).id("again").padding(4),
                       Row({ScrollView(std::move(items)).id("list").height(40.f).grow(1),
                            VerticalScrollbar("List scroll", list.viewport.height, list.geometry, scroll,
                                              {.node = {.id = "bar"}, .target = "list"})})})
            .id("root");
    }));
    const auto pressed = take(app.activate("apply"));
    const auto again = take(app.activate("again"));
    check(pressed.executions.size() == 1 && pressed.executions[0].invocation.command == "app.apply" &&
              again.executions.size() == 1 && again.executions[0].invocation.command == "app.apply" && applies == 2,
          "A Button given a handle must request its command, also when a modifier composes it again");
    check(take(app.invoke(apply)).executions.size() == 1 && applies == 3, "invoke must take a handle");
    check(take(app.dispatch({1us, FocusNext{}}, CommandSource::keyboard)).executions.empty() &&
              take(app.dispatch({2us, FocusNext{}}, CommandSource::keyboard)).executions.empty() &&
              take(app.dispatch({3us, FocusNext{}}, CommandSource::keyboard)).executions.empty() &&
              app.focused() == "bar-thumb",
          "Tab must reach the scrollbar thumb");
    const auto moved = take(app.dispatch({4us, KeyDown{Key::end}}, CommandSource::keyboard));
    check(moved.executions.size() == 1 && moved.executions[0].invocation.command == "app.scroll" && scrolls == 1 &&
              app.scroll("list")->geometry.offset.y > 0,
          "A scrollbar given a handle must request its command");

    // A handle names a command of the runtime that registered it; another runtime rejects it like any unknown
    // action, and a registration after mount returns none.
    Runtime other({.viewport = viewport, .text = &text});
    check(has(other.mount(Column({Button("Apply", apply).id("apply")})).diagnostics, "unknown_action",
              "/root/children/0/events/activate"),
          "A handle from another runtime must be rejected as an unknown action");
    const auto late = app.command(Command("app.late", "Late"));
    check(!late && has(late.diagnostics, "runtime_mounted", ""), "A late registration must return no handle");
}
// A state's rules check and normalize every value a change stages for it and run host work once it is accepted,
// so a bound control validates its value and reaches application data without a hand-written command.
void state_rules() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 240}, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto volume = app.state("volume", 50);
    const auto name = app.state("name", take(make_text_edit_state(1, "Ada")));
    const auto muted = app.state("muted", false);
    const auto changes = app.state("changes", 0);
    std::vector<std::string> log;
    // Volume moves in tens, rounding up, and never past 80.
    check(app.validate(volume,
                       [](int& value, Change& change) {
                           value = (value + 9) / 10 * 10;
                           if (value > 80) change.fail("volume_limit", "Keep the volume at 80 or below.");
                       })
                  .empty() &&
              app.on_accept(volume, [&](const int& value) { log.push_back("volume " + std::to_string(value)); })
                  .empty() &&
              app.on_accept(volume, [&](const int&) { log.push_back("again"); }).empty(),
          "A runtime's own state must take rules");
    // A name holds at most 8 bytes.
    (void)app.validate(name, [](TextEditState& value, Change& change) {
        if (value.text.size() > 8) change.fail("name_length", "Use at most 8 bytes.");
    });
    (void)app.on_accept(name, [&](const TextEditState& value) { log.push_back("name " + value.text); });
    // A check can stage other states, and a set of its own state inside it stages without checking again.
    (void)app.validate(muted, [&](bool& value, Change& change) {
        change.set(changes, changes.read() + 1);
        if (value) change.set(volume, 0);
        change.set(muted, value);
    });
    (void)app.command(Command("app.reset", "Reset").run([&](Change& change) {
        change.set(volume, 33);
        change.on_accept([&] { log.push_back("reset"); });
    }));
    take(app.mount([&] {
        return Column({Slider("Volume", bind(volume), {0, 100, 5}).id("volume"),
                       authoring::TextInput("Name", bind(name)).id("name"), Checkbox("Muted", bind(muted)).id("muted")})
            .id("form");
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::keyboard) {
        return take(app.dispatch({at(), data}, source));
    };
    check(volume.read() == 50 && log.empty(), "Rules must not check the initial value");

    // A bound Slider's request is normalized before it is staged, from every route.
    check(take(app.activate("volume")).executions.size() == 1 && volume.read() == 60 &&
              take(app.semantic("volume")).name == "Volume: 60" &&
              log == std::vector<std::string>{"volume 60", "again"},
          "A check must normalize a bound control's value, and accepted work must follow");
    (void)send(FocusNext{});
    check(app.focused() == "volume" && send(KeyDown{Key::left}).executions.size() == 1 && volume.read() == 60,
          "A key's stop must be normalized as well");
    log.clear();
    const auto end = send(KeyDown{Key::end});
    check(end.executions.size() == 1 && end.executions[0].outcome.status == CommandOutcomeStatus::error &&
              end.executions[0].outcome.diagnostics[0].code == "volume_limit" && volume.read() == 60 && log.empty(),
          "A rejected value must fail the execution, write nothing and run no accepted work");
    const auto track = box(app, "volume-track");
    const Point far{track.origin.x + track.size.width - 4, track.origin.y + track.size.height / 2};
    check(send(PointerDown{{1}, far}, CommandSource::pointer).executions[0].outcome.status ==
                  CommandOutcomeStatus::error &&
              volume.read() == 60,
          "A rejected drag must keep the accepted value");
    (void)send(PointerCancel{{1}}, CommandSource::pointer);

    // Registered commands and host updates are checked too, and accepted work runs after the change's own.
    log.clear();
    check(take(app.invoke("app.reset")).executions.size() == 1 && volume.read() == 40 &&
              log == std::vector<std::string>{"reset", "volume 40", "again"},
          "A command's value must be checked, and state work must run after the change's own work");
    const auto refused = app.update([&](Change& change) { change.set(volume, 85); });
    check(!refused && has(refused.diagnostics, "volume_limit", "") && volume.read() == 40,
          "A host update must be checked");

    // A text field's edit is checked; a rejected one keeps the field.
    (void)send(FocusNext{});
    log.clear();
    check(app.focused() == "name" &&
              send(kumihimo::TextInput{"Lovelace"}).executions[0].outcome.status == CommandOutcomeStatus::error &&
              name.read().text == "Ada" && log.empty(),
          "An edit past the limit must be rejected");
    check(send(kumihimo::TextInput{"!"}).executions.size() == 1 && name.read().text == "Ada!" &&
              log == std::vector<std::string>{"name Ada!"},
          "An edit within the limit must be accepted");

    // A check stages other states, whose own checks run, and its own state once.
    log.clear();
    check(take(app.activate("muted")).executions.size() == 1 && muted.read() && changes.read() == 1 &&
              volume.read() == 0 && log == std::vector<std::string>{"volume 0", "again"},
          "A check must stage other states through their own rules");

    // Rules need the runtime's own state.
    PlaceholderTextShaper other_text;
    Runtime other({.viewport = viewport, .text = &other_text});
    const auto foreign = other.state("volume", 0);
    check(has(app.validate(foreign, [](int&, Change&) {}), "foreign_reactive_runtime", "/reactive") &&
              has(app.on_accept(foreign, [](const int&) {}), "foreign_reactive_runtime", "/reactive"),
          "Another runtime's state must be rejected");
}
// A decimal Slider and Tabs bound to state request generated commands, from every route.
void decimal_and_tab_bindings() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 240}, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto roughness = app.state("roughness", .5f);
    const auto section = app.state("section", std::string("general"));
    take(app.mount([&] {
        return Column({Slider("Roughness", bind(roughness), {0, 1, .1}).id("roughness"),
                       Tabs("Sections", bind(section), {{"general", "General"}, {"audio", "Audio"}, {"about", "About"}},
                            {Text("Panel " + section.read()).id("panel-text")})
                           .id("tabs")})
            .id("form");
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::keyboard) {
        return take(app.dispatch({at(), data}, source));
    };
    const auto name = [&](std::string_view id) { return take(app.semantic(id)).name; };
    check(name("roughness") == "Roughness: 0.5", "A decimal Slider must show its stop");

    // Activation steps up one stop; keys move between stops; decimal places follow the range, so 0.1 + 0.2 is 0.3.
    auto update = take(app.activate("roughness"));
    check(update.executions.size() == 1 && update.executions[0].invocation.command == "state.roughness" &&
              roughness.read() == .6f && name("roughness") == "Roughness: 0.6",
          "Activation must step a decimal Slider up one stop");
    (void)send(FocusNext{});
    check(app.focused() == "roughness" && send(KeyDown{Key::end}).executions.size() == 1 && roughness.read() == 1.f,
          "End must reach the maximum");
    check(take(app.invoke("state.roughness")).executions.size() == 1 && roughness.read() == 1.f,
          "A step at the maximum must stay there");
    (void)send(KeyDown{Key::home});
    (void)send(KeyDown{Key::right});
    (void)send(KeyDown{Key::right});
    (void)send(KeyDown{Key::right});
    check(roughness.read() == .3f && name("roughness") == "Roughness: 0.3", "Keys must step by the decimal step");

    // A press and a drag request the nearest stop.
    const auto track = box(app, "roughness-track");
    const auto at_stop = [&](double fraction) {
        return Point{static_cast<float>(track.origin.x + 4 + (track.size.width - 8) * fraction),
                     track.origin.y + track.size.height / 2};
    };
    check(send(PointerDown{{1}, at_stop(.2)}, CommandSource::pointer).executions.size() == 1 &&
              roughness.read() == .2f && app.captured() == "roughness",
          "A press must request the nearest decimal stop");
    check(send(PointerMove{{1}, at_stop(.7)}, CommandSource::pointer).executions.size() == 1 && roughness.read() == .7f,
          "A drag must follow the pointer between decimal stops");
    (void)send(PointerUp{{1}, at_stop(.7)}, CommandSource::pointer);

    // A value off the stops is rejected and restored.
    check(!app.update([&](Change& change) { change.set(roughness, .25f); }) && roughness.read() == .7f &&
              name("roughness") == "Roughness: 0.7",
          "An off-stop decimal value must reject the replacement and restore the state");

    // Tabs: a press, Activate and a focus move along the list select through state.section.<key>.
    update = take(app.activate("tabs-tab-audio"));
    check(update.executions.size() == 1 && update.executions[0].invocation.command == "state.section.audio" &&
              section.read() == "audio" && take(app.semantic("tabs-tab-audio")).selected == true &&
              name("panel-text") == "Panel audio",
          "Activating a bound tab must select it");
    const auto about = center(app, "tabs-tab-about");
    (void)send(PointerDown{{2}, about}, CommandSource::pointer);
    (void)send(PointerUp{{2}, about}, CommandSource::pointer);
    check(section.read() == "about" && app.focused() == "tabs-tab-about", "A click on a bound tab must select it");
    update = send(Navigate{Direction::right, false}, CommandSource::keyboard);
    check(update.executions.size() == 1 && section.read() == "general" && app.focused() == "tabs-tab-general",
          "A focus move along the tab list must select the focused tab");

    // Misused bindings are rejected where the control is lowered.
    Runtime misuse({.viewport = viewport, .text = &text});
    const auto other = misuse.state("other", std::string("a"));
    const auto level = misuse.state("level", .5f);
    check(has(misuse.mount(Tabs("Bad", bind(other), {{"a", "A", "app.a"}}, {}).id("bad")).diagnostics, "binding_action",
              "/root"),
          "A bound tab with its own action must be rejected");
    Runtime keys({.viewport = viewport, .text = &text});
    const auto keyed = keys.state("keyed", std::string("a"));
    check(has(keys.mount(Tabs("Bad", bind(keyed), {{"a", "A"}, {"Big", "Big"}}, {}).id("bad")).diagnostics,
              "binding_key", "/root"),
          "A bound tab whose key is no command segment must be rejected");
    check(has(misuse.mount(Slider("Level", bind(level), {0, 1, .3}).id("level")).diagnostics, "slider_range", "/root"),
          "A decimal step that does not divide the range must be rejected");
    Runtime off({.viewport = viewport, .text = &text});
    const auto between = off.state("between", .25f);
    check(has(off.mount(Slider("Level", bind(between), {0, 1, .1}).id("level")).diagnostics, "slider_value", "/root"),
          "A decimal state off the stops must be rejected");
}
// A continuous Slider presents a value between its stops where it is, and requests only stops.
void continuous_slider() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 240}, .text = &text});
    std::int64_t tick = 0;
    const auto time = app.state("time", 1.437f);
    // The last step, from 10 to 10.5, is shorter than the others.
    take(app.mount([&] {
        return Column({Slider("Time", bind(time), {0, 10.5, 1}, {.continuous = true}).id("time")}).id("form");
    }));
    const auto send = [&](auto data) {
        return take(app.dispatch({std::chrono::microseconds{++tick}, data}, CommandSource::keyboard));
    };
    const auto name = [&] { return take(app.semantic("time")).name; };
    const auto set = [&](float value) { return app.update([&](Change& change) { change.set(time, value); }); };
    const auto track = box(app, "time-track");
    const auto along = [&](double fraction) {
        return static_cast<float>(track.origin.x + 8 + (track.size.width - 16) * fraction);
    };
    const auto thumb = [&] {
        const auto knob = box(app, "time-thumb");
        return knob.origin.x + knob.size.width / 2;
    };
    const auto at_value = [&](double value) { return std::abs(thumb() - along(value / 10.5)) < .01f; };
    check(name() == "Time: 1.437" && at_value(1.437), "A continuous Slider must show the value between its stops");

    // Keys move to the next stop on their side, and Activate to the next one up.
    (void)send(FocusNext{});
    (void)send(KeyDown{Key::right});
    check(time.read() == 2 && name() == "Time: 2", "Right must move up to the next stop");
    take(set(1.437f));
    (void)send(Navigate{Direction::left});
    check(time.read() == 1, "Left must move down to the next stop");
    take(set(1.8f));
    (void)take(app.activate("time"));
    check(time.read() == 2, "Activate must move up to the next stop, not past it");

    // The maximum is a stop although the step does not reach it.
    (void)send(KeyDown{Key::end});
    check(time.read() == 10.5f && at_value(10.5), "End must reach a maximum between steps");
    const auto limit = send(KeyDown{Key::right});
    check(limit.consumed && limit.executions.empty(), "A key at the maximum must request nothing");
    (void)send(KeyDown{Key::left});
    check(time.read() == 10 && at_value(10), "Left must leave the maximum for the last whole step");

    // A pointer requests the nearest stop, also when the value lies nearest to that stop already.
    take(set(4.2f));
    const auto y = track.origin.y + track.size.height / 2;
    const auto press = [&](double value) {
        (void)send(PointerDown{{1}, {along(value / 10.5), y}});
        (void)send(PointerUp{{1}, {along(value / 10.5), y}});
        return time.read();
    };
    check(press(4.3) == 4 && press(10.2) == 10 && press(10.3) == 10.5f, "A press must request the nearest stop");

    check(has(set(10.6f).diagnostics, "slider_value", "/root/children/0") && time.read() == 10.5f,
          "A value outside the range must be rejected");

    // A long range takes a fine step.
    Runtime wide({.viewport = {320, 240}, .text = &text});
    const auto frame = wide.state("frame", 100000.25f);
    take(wide.mount(Slider("Frame", bind(frame), {.25, 100001, .5}, {.continuous = true}).id("frame")));

    // A double shows and sets what a float would round.
    Runtime exact({.viewport = {320, 240}, .text = &text});
    const auto code = exact.state("code", 16777217.25);
    const auto share = exact.state("share", 0.1);
    take(exact.mount([&] {
        return Column({Slider("Code", bind(code), {16777200, 16777300, 1}, {.continuous = true}).id("code"),
                       Slider("Share", bind(share), {0, 1, .1}).id("share")});
    }));
    const auto told = [&](std::string_view id) { return take(exact.semantic(id)).name; };
    check(told("code") == "Code: 16777217.25" && told("share") == "Share: 0.1", "A double must show every digit");
    (void)take(exact.activate("code"));
    (void)take(exact.activate("share"));
    (void)take(exact.activate("share"));
    check(code.read() == 16777218. && share.read() == 0.3, "A step must set the stop's double");
    (void)take(exact.activate("code"));
    check(code.read() == 16777219., "A step from a stop must reach the next one");
    check(!exact.update([&](Change& change) { change.set(share, .25); }) && share.read() == 0.3,
          "A double off the stops must be rejected");
    check(take(wide.semantic("frame")).name == "Frame: 100000.25", "A long range must keep its stops");
    (void)take(wide.activate("frame"));
    check(frame.read() == 100000.75f, "A long range must step from its stops");

    Runtime misuse({.viewport = {320, 240}, .text = &text});
    const auto count = misuse.state("count", 5);
    const auto level = misuse.state("level", .5f);
    check(has(misuse.mount(Slider("Count", bind(count), {0, 10, 1}, {.continuous = true}).id("count")).diagnostics,
              "slider_continuous", "/root"),
          "An integer Slider must reject continuous");
    check(has(misuse.mount(Slider("Level", bind(level), {0, 1, 1e-7}, {.continuous = true}).id("level")).diagnostics,
              "slider_range", "/root"),
          "A continuous Slider must bound its stops");
}
// A RadioGroup bound to state checks its options through generated commands, from every route; the empty key
// checks none.
void radio_binding() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 240}, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto quality = app.state("quality", std::string());
    take(app.mount(
        RadioGroup("Quality", bind(quality), {{"low", "Low"}, {"high", "High"}, {"ultra", "Ultra"}}).id("quality")));
    const auto checked = [&](std::string_view key) {
        return take(app.semantic("quality-option-" + std::string(key))).selected == true;
    };
    check(!checked("low") && !checked("high") && !checked("ultra"), "The empty key must check no option");
    auto update = take(app.activate("quality-option-high"));
    check(update.executions.size() == 1 && update.executions[0].invocation.command == "state.quality.high" &&
              quality.read() == "high" && checked("high") && !checked("low"),
          "Activating a bound option must check it");
    const auto low = center(app, "quality-option-low");
    (void)take(app.dispatch({at(), PointerDown{{1}, low}}, CommandSource::pointer));
    (void)take(app.dispatch({at(), PointerUp{{1}, low}}, CommandSource::pointer));
    check(quality.read() == "low" && app.focused() == "quality-option-low", "A click on a bound option must check it");
    update = take(app.dispatch({at(), Navigate{Direction::down, false}}, CommandSource::keyboard));
    check(update.executions.size() == 1 && quality.read() == "high" && app.focused() == "quality-option-high",
          "An arrow move must check the newly focused option");
    (void)take(app.update([&](Change& change) { change.set(quality, std::string()); }));
    check(!checked("high") && app.focused() == "quality-option-high", "Clearing the state must uncheck every option");
    // A state rule that refuses a key keeps the accepted choice, whatever the route.
    check(app.validate(quality,
                       [](std::string& key, Change& change) {
                           if (key == "ultra") change.fail("app_quality", "Ultra is unavailable.");
                       })
              .empty(),
          "The quality rule was refused");
    const auto refused = take(app.activate("quality-option-ultra"));
    check(refused.executions.size() == 1 && refused.executions[0].outcome.status == CommandOutcomeStatus::error &&
              quality.read().empty() && !checked("ultra"),
          "A refused key must keep the accepted choice");

    // Misused bindings are rejected where the control is lowered.
    Runtime misuse({.viewport = viewport, .text = &text});
    const auto own = misuse.state("own", std::string());
    check(has(misuse.mount(RadioGroup("Bad", bind(own), {{"a", "A", "app.a"}}).id("bad")).diagnostics, "binding_action",
              "/root"),
          "A bound option with its own action must be rejected");
    Runtime missing({.viewport = viewport, .text = &text});
    const auto absent = missing.state("absent", std::string("z"));
    check(has(missing.mount(RadioGroup("Bad", bind(absent), {{"a", "A"}}).id("bad")).diagnostics,
              "radio_group_selection", "/root"),
          "A key no option has must be rejected");
}
// A ComboBox list routes input before ordinary dispatch: opening and closing request the trigger's command.
void combobox_popups() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 240}, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto size = app.state("size", std::string("medium"));
    const auto open = app.state("open", false);
    int resets = 0;
    const auto toggle = take(app.command(
        Command("size.toggle", "Toggle size").run([&](Change& change) { change.set(open, !open.read()); })));
    for (const auto* key : {"small", "medium", "large"})
        (void)take(app.command(Command(std::string("size.") + key, key).run([&, key](Change& change) {
            change.set(size, std::string(key));
            change.set(open, false);
        })));
    const auto reset = take(app.command(Command("app.reset", "Reset").run([&](Change&) { ++resets; })));
    take(app.mount([&] {
        auto parts = ComboBox(
            "Size", size.read(),
            {{"small", "Small", "size.small"}, {"medium", "Medium", "size.medium"}, {"large", "Large", "size.large"}},
            toggle.id(), {.node = {.id = "size"}, .open = open.read()});
        // The gap keeps Reset clear of the open list.
        return Column({std::move(parts.field), Button("Reset", reset).id("reset"), std::move(parts.list)})
            .id("form")
            .gap(100);
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::keyboard) {
        return take(app.dispatch({at(), data}, source));
    };
    const auto click = [&](std::string_view id) {
        const auto point = center(app, id);
        auto down = send(PointerDown{{1}, point}, CommandSource::pointer);
        auto up = send(PointerUp{{1}, point}, CommandSource::pointer);
        down.executions.insert(down.executions.end(), up.executions.begin(), up.executions.end());
        return down;
    };

    // A click on the trigger opens the list through its command and focuses the selected option.
    auto update = click("size");
    check(update.executions.size() == 1 && update.executions[0].invocation.command == "size.toggle" && open.read() &&
              app.focused() == "size-option-medium",
          "Opening a ComboBox must focus its selected option");
    update = send(PointerMove{{1}, center(app, "size-option-large")}, CommandSource::pointer);
    check(update.executions.empty() && app.focused() == "size-option-large", "Hovering an option must focus it");
    update = send(KeyDown{Key::escape});
    check(update.consumed && update.executions.size() == 1 && !open.read() && app.focused() == "size",
          "Escape must close the list through the trigger's command and focus the trigger");
    update = send(KeyDown{Key::down, {.alt = true}});
    check(update.consumed && update.executions.size() == 1 && open.read() && app.focused() == "size-option-medium",
          "Alt+Down on the trigger must open the list");
    update = click("reset");
    check(update.executions.size() == 1 && !open.read() && resets == 0 && app.focused() == "size",
          "A press outside the list must close it without reaching what it presses");
    (void)click("size");
    update = click("size");
    check(update.executions.size() == 1 && !open.read() && app.focused() == "size",
          "A press on the open trigger must close the list once");

    // Choosing stays on the ordinary command path; the closed list returns focus to the trigger.
    (void)send(Activate{});
    check(open.read() && app.focused() == "size-option-medium", "Activate on the trigger must open the list");
    (void)send(Navigate{Direction::down, false});
    update = send(Activate{});
    check(update.executions.size() == 1 && update.executions[0].invocation.command == "size.large" &&
              size.read() == "large" && !open.read() && app.focused() == "size" &&
              take(app.semantic("size")).value == "Large",
          "Choosing an option must select it and return focus to the trigger");

    // Tab closes the list and leaves the key to the host; FocusNext closes and moves on from the trigger.
    (void)send(Activate{});
    update = send(KeyDown{Key::tab});
    check(!update.consumed && update.executions.size() == 1 && !open.read() && app.focused() == "size",
          "Tab must close the list and leave the key unconsumed");
    (void)send(Activate{});
    update = send(FocusNext{});
    check(update.executions.size() == 1 && !open.read() && app.focused() == "reset",
          "FocusNext must close the list and move on from the trigger");
}
// A bound ComboBox opens, closes and chooses through generated commands, routed as any ComboBox list.
void combobox_binding() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 240}, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto size = app.state("size", std::string("medium"));
    const auto open = app.state("open", false);
    const std::vector<ComboBoxOption> sizes{{"small", "Small"}, {"medium", "Medium"}, {"large", "Large"}};
    // Composed once: both parts follow the states.
    auto parts = ComboBox("Size", bind(size), sizes, bind(open), {.node = {.id = "size"}});
    take(app.mount(Column({parts.field, Text("Below").id("below"), parts.list}).id("form").gap(100)));
    const auto send = [&](auto data, CommandSource source = CommandSource::keyboard) {
        return take(app.dispatch({at(), data}, source));
    };
    const auto press = [&](Point point) {
        auto down = send(PointerDown{{1}, point}, CommandSource::pointer);
        auto up = send(PointerUp{{1}, point}, CommandSource::pointer);
        down.executions.insert(down.executions.end(), up.executions.begin(), up.executions.end());
        return down;
    };

    auto update = press(center(app, "size"));
    check(update.executions.size() == 1 && update.executions[0].invocation.command == "state.open" && open.read() &&
              app.focused() == "size-option-medium" && take(app.semantic("size")).expanded == true,
          "A click on a bound trigger must open the list on the selected option");
    update = press(center(app, "size-option-large"));
    check(update.executions.size() == 1 && update.executions[0].invocation.command == "state.size.large" &&
              size.read() == "large" && !open.read() && app.focused() == "size" &&
              take(app.semantic("size")).value == "Large",
          "A click on an option must select it, close the list and focus the trigger");
    (void)send(KeyDown{Key::down, {.alt = true}});
    check(open.read() && app.focused() == "size-option-large", "Alt+Down must open the list on the new selection");
    update = send(KeyDown{Key::escape});
    check(update.consumed && update.executions.size() == 1 && update.executions[0].invocation.command == "state.open" &&
              !open.read() && app.focused() == "size",
          "Escape must close the list through the generated command");
    (void)send(Activate{});
    update = press(center(app, "below"));
    check(update.executions.size() == 1 && !open.read() && app.focused() == "size",
          "A press outside must close the list");
    (void)send(Activate{});
    (void)send(Navigate{Direction::up, false});
    update = send(Activate{}, CommandSource::gamepad);
    check(update.executions.size() == 1 && size.read() == "medium" && !open.read() && app.focused() == "size",
          "Keyboard and gamepad must choose through the same commands");

    // Misuse is reported on the field where it is lowered.
    const auto rejected = [&](auto compose, std::string_view code) {
        Runtime other({.viewport = viewport, .text = &text});
        auto parts = compose(other);
        return has(other.mount(Column({parts.field, parts.list})).diagnostics, code, "/root/children/0");
    };
    const auto make = [](std::vector<ComboBoxOption> options, ComboBoxProps props = {.node = {.id = "pick"}}) {
        return [options, props](Runtime& other) {
            return ComboBox("Pick", bind(other.state("pick", options.front().key)), options,
                            bind(other.state("open", false)), props);
        };
    };
    check(rejected(make({{"a", "A", "app.a"}}), "binding_action"),
          "A bound ComboBox option with its own action must be rejected");
    check(rejected(make({{"a", "A"}}, {.node = {.id = "pick"}, .open = true}), "binding_expanded"),
          "A bound ComboBox that also sets open must be rejected");
    check(rejected(make({{"Big", "Big"}}), "binding_key"),
          "A ComboBox key that is no command segment must be rejected");
    check(rejected(
              [&](Runtime& other) {
                  auto parts = make({{"a", "A"}})(other);
                  parts.field = parts.field.width(80);
                  return parts;
              },
              "modifier_unsupported"),
          "A bound ComboBox part must not be composed again");

    // Lowering alone reports what each generated command does.
    Session session;
    const auto pick = session.state("pick", std::string("b"));
    const auto shown = session.state("shown", false);
    auto lowered_parts = ComboBox("Pick", bind(pick), {{"a", "A"}, {"b", "B"}}, bind(shown), {.node = {.id = "pick"}});
    const auto lowered = take(session.lower(Column({lowered_parts.field, lowered_parts.list})));
    check(lowered.bindings.size() == 3 && lowered.bindings.at("state.shown").focus == "pick" &&
              lowered.bindings.at("state.pick.a").key == "a" && lowered.bindings.at("state.pick.a").closes &&
              lowered.comboboxes.contains("pick"),
          "Lowering must report the toggle, each option's selection and the routed ComboBox");
}
// IME steps compose in the focused text field through its command; leaving the field ends the composition.
void ime_routing() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto name = app.state("name", take(make_text_edit_state(1, "Ada")));
    const auto notes = app.state("notes", take(make_text_edit_state(2, "", TextLines::multiple)));
    const auto shown = app.state("shown", true);
    const auto notes_on = app.state("notes_on", true);
    (void)app.command(Command("app.notes", "Notes").action("notes").enabled(notes_on).run([&](Change& change) {
        if (const auto* edited = change.edited()) change.set(notes, *edited);
    }));
    take(app.mount([&] {
        std::vector<Element> rows;
        if (shown.read()) rows.push_back(authoring::TextInput("Name", bind(name)).id("name"));
        rows.push_back(TextEditor("Notes", notes, "notes").id("notes"));
        return Column(std::move(rows)).id("form");
    }));
    using Kind = ImeStep::Kind;
    const auto ime = [&](Kind kind, std::string text = {}, std::size_t caret = 0) {
        return app.ime({kind, std::move(text), caret});
    };
    const auto send = [&](auto data) { return take(app.dispatch({at(), data}, CommandSource::keyboard)); };
    const auto value = [&](std::string_view id) { return take(app.semantic(id)).value.value_or(""); };
    const auto coded = [](const std::vector<Diagnostic>& diagnostics, std::string_view code) {
        return std::any_of(diagnostics.begin(), diagnostics.end(),
                           [&](const Diagnostic& diagnostic) { return diagnostic.code == code; });
    };
    const auto failed = [&](const RuntimeUpdate& update, std::size_t index, std::string_view code) {
        return update.executions.size() > index &&
               update.executions[index].outcome.status == CommandOutcomeStatus::error &&
               coded(update.executions[index].outcome.diagnostics, code);
    };

    // Without a focused text field nothing composes.
    check(!app.editing() && !app.caret() && coded(ime(Kind::start).diagnostics, "runtime_ime_target") &&
              coded(ime(Kind::update, "x").diagnostics, "runtime_ime_closed") &&
              coded(ime(Kind::commit, "x").diagnostics, "runtime_ime_closed") &&
              take(ime(Kind::cancel)).executions.empty(),
          "IME steps without a focused field must change nothing");

    // Start and update present the preedit through the bound field's command without committing it.
    (void)send(FocusNext{});
    const auto before = app.caret();
    check(app.editing() && before && !app.composing(), "A focused field must report editing and its caret");
    auto update = take(ime(Kind::start));
    check(update.replaced && update.executions.size() == 1 && update.executions[0].invocation.command == "state.name" &&
              update.executions[0].invocation.source == CommandSource::keyboard && app.composing() == "name" &&
              name.read().composition && name.read().text == "Ada",
          "Start must open a composition through the field's command");
    const std::string nihon = "\xe3\x81\xab\xe3\x81\xbb\xe3\x82\x93"; // nihon
    update = take(ime(Kind::update, nihon, 6));
    check(update.executions.size() == 1 && name.read().text == "Ada" && name.read().composition->preedit == nihon &&
              value("name") == "Ada" + nihon && app.caret()->origin.x > before->origin.x &&
              app.caret()->origin.y == before->origin.y,
          "Update must present the preedit and move the caret within it");
    // Key and text input cannot edit committed text during the composition.
    check(failed(send(kumihimo::TextInput{"x"}), 0, "composition_active") && name.read().text == "Ada",
          "Text input must not edit during a composition");
    const std::string japan = "\xe6\x97\xa5\xe6\x9c\xac"; // Nihon in kanji
    update = take(ime(Kind::commit, japan));
    check(update.executions.size() == 1 && name.read().text == "Ada" + japan && !name.read().composition &&
              !app.composing() && value("name") == "Ada" + japan,
          "Commit must replace the captured range with the result once");

    // Cancel discards the preedit; a restarted session replaces an open one.
    (void)take(ime(Kind::start));
    (void)take(ime(Kind::update, nihon, 9));
    update = take(ime(Kind::start));
    check(update.executions.size() == 2 && name.read().composition && name.read().composition->preedit.empty(),
          "A restarted session must cancel the open preedit first");
    (void)take(ime(Kind::update, nihon, 9));
    update = take(ime(Kind::cancel));
    check(update.executions.size() == 1 && !name.read().composition && name.read().text == "Ada" + japan &&
              !app.composing(),
          "Cancel must keep the committed text");

    // A rejected preedit keeps the composition; a rejected commit also cancels it.
    (void)take(ime(Kind::start));
    (void)take(ime(Kind::update, nihon, 9));
    const std::string long_text(max_text_edit_bytes, 'x');
    update = take(ime(Kind::update, long_text, 0));
    check(failed(update, 0, "text_too_long") && name.read().composition->preedit == nihon && app.composing() == "name",
          "A rejected preedit must keep the composition open");
    update = take(ime(Kind::commit, long_text));
    check(failed(update, 0, "text_too_long") && update.executions.size() == 2 &&
              update.executions[1].outcome.status == CommandOutcomeStatus::success && !name.read().composition &&
              name.read().text == "Ada" + japan && !app.composing(),
          "A rejected commit must cancel the composition and keep the committed text");

    // Moving focus away cancels the composition before the call returns.
    (void)take(ime(Kind::start));
    (void)take(ime(Kind::update, nihon, 9));
    update = send(FocusNext{});
    check(app.focused() == "notes" && !name.read().composition && !app.composing() && update.executions.size() == 1 &&
              update.executions[0].invocation.command == "state.name" && value("name") == "Ada" + japan,
          "A focus move must cancel the composition in the field it leaves");

    // A field that leaves the presentation has its composition cancelled through its command.
    (void)send(FocusPrevious{});
    (void)take(ime(Kind::start));
    (void)take(ime(Kind::update, nihon, 9));
    update = take(app.update([&](Change& change) { change.set(shown, false); }));
    check(!app.composing() && !name.read().composition && name.read().text == "Ada" + japan &&
              update.executions.size() == 1 && update.executions[0].invocation.command == "state.name",
          "A field leaving the presentation must have its composition cancelled");
    (void)take(app.update([&](Change& change) { change.set(shown, true); }));

    // While a disabled command cannot cancel, the preedit stays; the next call after it is enabled cancels it.
    (void)take(app.update([&](Change& change) { change.focus("notes"); }));
    (void)take(ime(Kind::start));
    (void)take(ime(Kind::update, "ab", 1));
    check(notes.read().composition && value("notes") == "ab" && app.caret(), "The editor must compose");
    update = take(app.update([&](Change& change) { change.set(notes_on, false); }));
    check(app.composing() == "notes" && notes.read().composition && update.executions.empty() &&
              app.focused() != "notes",
          "A composition whose command is disabled must stay until it can be cancelled");
    check(coded(ime(Kind::cancel).diagnostics, "disabled_command") && app.composing() == "notes",
          "Cancelling through a disabled command must report it");
    update = take(app.update([&](Change& change) { change.set(notes_on, true); }));
    check(!app.composing() && !notes.read().composition && notes.read().text.empty() && update.executions.size() == 1 &&
              update.executions[0].invocation.command == "app.notes",
          "Enabling the command must let the runtime cancel the composition");
}
// A recording plays back to every presentation the runtime accepts: input it re-dispatches, and reloads with
// requested offsets and focus steps for the presentations playback does not reach by itself.
// The one Tooltip that shows follows hover and focus without its host: a press or Cancel hides it, a delay follows the
// runtime's time, and an open popup, a drag or another state of the anchor keeps it away.
void tooltips() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {360, 240}, .text = &text});
    std::int64_t tick = 0;
    const auto open = app.state("open", false);
    const auto forced = app.state("forced", false);
    const auto named = app.state("named", true);
    const auto level = app.state("level", 40.f);
    (void)app.command(Command("app.pick", "Pick").run([](Change&) {}));
    (void)app.command(Command("menu.open", "Open").run([&](Change& c) { c.set(open, true); }));
    (void)app.command(Command("menu.close", "Close").run([&](Change& c) { c.set(open, false); }));
    take(app.mount([&] {
        std::vector<Element> children{
            Row({Button("Cut", "app.pick").id("cut"), Button("Copy", "app.pick").id("copy"),
                 Button("Paste", "app.pick").id("paste"), Button("Edit", "menu.open").id("edit")})
                .gap(8),
            Slider("Level", bind(level), {0, 100, 10}).id("level"),
            Tooltip("cut", "Removes it", {.node = {.id = "tip-cut"}}),
            Tooltip("copy", {Text("Copy"), Text("Keeps the original")}, {.node = {.id = "tip-copy"}, .delay = 0.5f}),
            Tooltip("level", "How much", {.node = {.id = "tip-level"}}),
            Tooltip("edit", "More commands", {.node = {.id = "tip-edit"}}),
            Tooltip("paste", "Its host decides", {.node = {.id = "tip-paste"}, .open = forced.read()}),
            Menu("Edit", "edit", {{"all", "Select all", "app.pick"}}, {.node = {.id = "menu"}, .open = open.read()},
                 {.close = "menu.close"})};
        if (!named.read()) children.erase(children.begin() + 2);
        return Column(std::move(children)).id("root").gap(8);
    }));
    const auto shown = [&] {
        std::string ids;
        for (const auto& element : app.inspection().elements)
            if (element.id && element.id->starts_with("tip-") && element.geometry) ids += element.id->substr(4) + " ";
        return ids;
    };
    std::vector<UiDrawList> frames;
    const auto send = [&](decltype(InputEvent::data) data, CommandSource source = CommandSource::pointer) {
        const auto before = app.frame();
        const auto update = take(app.dispatch({std::chrono::microseconds{++tick}, std::move(data)}, source));
        check(update.replaced == (app.frame() != before), "An update must say whether a Tooltip changed the frame");
        frames.push_back(app.frame());
        return shown();
    };
    const auto over = [&](std::string_view id) { return send(PointerMove{{1}, center(app, id)}); };
    check(app.record().empty() && shown().empty(), "A Tooltip must start hidden");

    check(over("cut") == "cut ", "Hover must show the Tooltip");
    check(send(PointerMove{{1}, {355, 235}}).empty(), "Leaving the anchor must hide it");
    (void)over("cut");
    check(send(PointerDown{{1}, center(app, "cut")}).empty() && send(PointerUp{{1}, center(app, "cut")}).empty() &&
              app.focused() == "cut",
          "A press must hide it, though it focuses its anchor");
    check(over("edit") == "edit " && send(PointerMove{{1}, {355, 235}}).empty(),
          "A pressed anchor's Tooltip must stay hidden while the anchor keeps focus");

    // Focus by a gamepad, with the pointer away.
    (void)take(app.advance(1));
    const auto pad = [&](decltype(InputEvent::data) data) { return send(std::move(data), CommandSource::gamepad); };
    check(pad(Navigate{Direction::right}).empty() && app.focused() == "copy" && app.transitioning() &&
              app.transitions_settle() == 1.5,
          "A delayed Tooltip must wait, and say until when");
    check(!take(app.advance(1.4)).replaced && shown().empty(), "It must stay hidden before its delay ends");
    check(take(app.advance(1.5)).replaced && shown() == "copy " && !app.transitioning(),
          "Its delay must end on the runtime's clock");
    frames.push_back(app.frame());
    check(pad(Navigate{Direction::left}) == "cut " && pad(Navigate{Direction::right}) == "copy ",
          "Once one shows, moving to the next anchor must take no delay");
    check(pad(Cancel{}).empty() && pad(Navigate{Direction::right}).empty() &&
              pad(Navigate{Direction::right}) == "edit ",
          "Cancel must hide it, and only the host shows one it controls");
    // A pointer that rests on another anchor does not take over from focus until it moves.
    check(over("cut") == "cut " && pad(Navigate{Direction::left}).empty() && app.focused() == "paste",
          "The last input must decide between hover and focus");

    // An open menu keeps every Tooltip but its own content's away.
    (void)take(app.update([&](Change& c) { c.focus("edit"); }));
    check(shown() == "edit ", "Focus a program moves must show the Tooltip too");
    check(pad(Activate{}).empty() && open.read() && over("cut").empty(), "An open menu must hide Tooltips");
    check(pad(Cancel{}).empty() && !open.read(), "Closing the menu by Cancel must leave them hidden");

    // A drag holds its control without a Tooltip.
    check(over("level") == "level " && send(PointerDown{{1}, center(app, "level-track")}).empty() &&
              send(PointerMove{{1}, center(app, "cut")}).empty(),
          "A drag must show no Tooltip");
    (void)send(PointerUp{{1}, center(app, "cut")});
    check(over("cut") == "cut ", "Hover must show one again after the drag");

    // Replacements keep it by its anchor, and one that leaves is gone.
    (void)take(app.update([&](Change& c) { c.set(forced, true); }));
    check(shown() == "cut paste ", "A replacement must keep the shown Tooltip, and the host shows its own");
    (void)take(app.update([&](Change& c) { c.set(named, false); }));
    check(shown() == "paste ", "A Tooltip that leaves the composition must be gone");

    const auto output = take(play_replay(take(app.stop_recording()), text));
    check(output.generations.back().paint == app.frame() &&
              std::ranges::all_of(frames,
                                  [&](const UiDrawList& frame) {
                                      return std::ranges::any_of(output.generations, [&](const auto& generation) {
                                          return generation.paint == frame;
                                      });
                                  }),
          "Playback must show the same Tooltips");

    Session session;
    const auto rejected = [&](Element tooltip, std::string_view code) {
        return has(session.lower(Column({Text("A", {.id = "a"}), std::move(tooltip)})).diagnostics, code,
                   "/root/children/1");
    };
    check(rejected(Tooltip("a", "A", {.delay = -1}), "tooltip_delay") &&
              rejected(Tooltip("a", {Button("B", "app.pick")}), "tooltip_content"),
          "A Tooltip must reject a delay it cannot wait and content that takes input");
}
// What a Dialog's controls open is declared in the Dialog and stands beside them: a ComboBox list and a Tooltip.
void dialog_popups() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {360, 360}, .text = &text});
    std::int64_t tick = 0;
    const auto asking = app.state("asking", true);
    const auto open = app.state("open", false);
    const auto quality = app.state("quality", std::string("low"));
    (void)app.command(Command("dialog.close", "Close").run([&](Change& c) { c.set(asking, false); }));
    take(app.mount([&] {
        auto choice = ComboBox("Quality", bind(quality), {{"low", "Low"}, {"high", "High"}}, bind(open),
                               {.node = {.id = "quality"}});
        return Column({Button("Behind", "dialog.close").id("behind"),
                       Dialog("Settings",
                              {std::move(choice.field), std::move(choice.list),
                               Button("Close", "dialog.close").id("close"),
                               Tooltip("close", "Leaves it", {.node = {.id = "tip"}})},
                              {.node = {.id = "settings"}, .open = asking.read(), .close = "dialog.close"})})
            .id("root");
    }));
    const auto send = [&](decltype(InputEvent::data) data, CommandSource source) {
        (void)take(app.dispatch({std::chrono::microseconds{++tick}, std::move(data)}, source));
    };
    const auto click = [&](std::string_view id) {
        const auto at = center(app, id);
        send(PointerMove{{1}, at}, CommandSource::pointer);
        send(PointerDown{{1}, at}, CommandSource::pointer);
        send(PointerUp{{1}, at}, CommandSource::pointer);
    };
    const auto placed = [&](std::string_view id) {
        return std::ranges::any_of(app.inspection().elements,
                                   [&](const auto& element) { return element.id == id && element.geometry; });
    };
    click("quality");
    check(open.read() && placed("quality-list"), "A ComboBox in a Dialog must open its list above the Dialog");
    click("quality-option-high");
    check(quality.read() == "high" && !open.read() && asking.read(), "Its option must be chosen by pointer");
    send(Activate{}, CommandSource::gamepad);
    send(Cancel{}, CommandSource::gamepad);
    check(!open.read() && asking.read(), "Cancel must close the list before the Dialog");
    send(PointerMove{{1}, center(app, "close")}, CommandSource::pointer);
    check(placed("tip"), "A Tooltip must show for a control in the Dialog");
    send(Cancel{}, CommandSource::gamepad);
    check(!asking.read() && !placed("tip"), "Closing the Dialog must take its Tooltip with it");
}
// A control can be named apart from its label, by a value that follows a state, through every modifier and observer.
void accessible_names() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    const auto place = app.state("place", std::string("Empty slot 1"));
    const auto on = app.state("on", false);
    int used = 0;
    const auto use = take(app.command(Command("app.use", "Use").run([&](Change&) { ++used; })));
    const std::string icon = "<svg viewBox=\"0 0 8 8\"><rect width=\"8\" height=\"8\"/></svg>";
    take(app.mount([&] {
        return Column(
                   {Button("Empty", use, {.accessible_name = Value<std::string>(place)}).id("slot").classes({"cell"}),
                    Button("", use, {.node = {.id = "close"}, .icon = icon, .accessible_name = "Close"}),
                    Button("Save", use).id("save"),
                    Checkbox("Mute", bind(on), {.node = {.id = "mute"}, .accessible_name = "Mute the lamp"}),
                    Switch("", bind(on), {.node = {.id = "dim"}, .accessible_name = "Dim the lamp"})})
            .id("root");
    }));
    const auto name = [&](std::string_view id) { return take(app.semantic(id)).name; };
    check(name("slot") == "Empty slot 1" && name("close") == "Close" && name("save") == "Save" &&
              name("mute") == "Mute the lamp" && name("dim") == "Dim the lamp",
          "A control must take its accessible name, and its label without one");
    const auto frame = app.frame();
    check(app.record().empty(), "Recording must start");
    (void)take(app.update([&](Change& c) { c.set(place, std::string("Empty slot 2")); }));
    check(name("slot") == "Empty slot 2" && app.frame() == frame, "The name must follow its state and paint nothing");
    (void)take(app.activate("slot"));
    check(used == 1, "Naming a control must leave its action");
    const auto output = take(play_replay(take(app.stop_recording()), text));
    check(std::ranges::any_of(output.semantics.back().nodes,
                              [](const auto& node) { return node.name == "Empty slot 2"; }),
          "Playback must keep the name");

    Session session;
    const ValidationContext actions{{"use"}};
    const auto rejected = [&](Element control) {
        return has(session.lower(Column({std::move(control)}), actions).diagnostics, "accessible_name",
                   "/root/children/0");
    };
    check(rejected(Button("", "use", {.node = {.id = "a"}})) &&
              rejected(Button("A", "use", {.node = {.id = "a"}, .accessible_name = ""})) &&
              rejected(Button("A", "use", {.accessible_name = "Named"})),
          "A control must be named by its label or by a name under its ID");
}
// A Slider whose caption a style does not display keeps its name and value in semantics, or is rejected without a name.
void slider_names() {
    PlaceholderTextShaper text;
    const StyleSheet sheet{{{StyleSelector::of_class("Bare::caption"), {.display = Display::none}, {}},
                            {StyleSelector::of_class("Silent::label"), {.display = Display::none}, {}},
                            {StyleSelector::of_class("Silent::value"), {.display = Display::none}, {}},
                            {StyleSelector::of_class("Value::label"), {.display = Display::none}, {}}}};
    Runtime app({.viewport = viewport, .text = &text, .sheet = &sheet});
    const auto level = app.state("level", 5);
    const auto time = app.state("time", 1.5f);
    const auto place = app.state("place", std::string("Frames"));
    const auto silent = app.state("silent", false);
    take(app.mount([&] {
        auto quiet = Slider("Quiet", bind(level), {0, 10, 1}).id("quiet");
        return Column({Slider("Frames", bind(level), {0, 10, 1}, {.accessible_name = Value<std::string>(place)})
                           .id("frames")
                           .classes({"Bare"}),
                       Slider("", bind(time), {0, 10, .5}, {.accessible_name = "Time"}).id("time"),
                       Slider("Level", bind(level), {0, 10, 1}).id("level").classes({"Value"}),
                       silent.read() ? quiet.classes({"Silent"}) : quiet})
            .id("root");
    }));
    const auto shown = [&](std::string_view id) {
        const auto entry = take(app.semantic(id));
        return std::pair(entry.name, entry.value);
    };
    using Shown = std::pair<std::string, std::optional<std::string>>;
    check(shown("frames") == Shown{"Frames", "5"} && shown("time") == Shown{"Time", "1.5"},
          "A named Slider must report its name and its value apart");
    check(shown("level") == Shown{"5", std::nullopt} && shown("quiet") == Shown{"Quiet: 5", std::nullopt},
          "A Slider without a name must be named by what its caption displays");
    check(app.record().empty(), "Recording must start");
    (void)take(app.dispatch({1us, FocusNext{}}, CommandSource::keyboard));
    (void)take(app.dispatch({2us, Navigate{Direction::right}}, CommandSource::keyboard));
    (void)take(app.update([&](Change& c) { c.set(place, std::string("Time")); }));
    check(level.read() == 6 && shown("frames") == Shown{"Time", "6"}, "Name and value must follow their states");
    const auto output = take(play_replay(take(app.stop_recording()), text));
    check(std::ranges::any_of(output.semantics.back().nodes,
                              [](const auto& node) { return node.name == "Time" && node.value == "6"; }),
          "Playback must keep the name and the value");
    const auto rejected = app.update([&](Change& c) { c.set(silent, true); });
    check(has(rejected.diagnostics, "accessible_name", "/root/children/3") && !silent.read() &&
              shown("quiet") == Shown{"Quiet: 6", std::nullopt},
          "A Slider that displays no caption and has no name must be rejected");

    Session session;
    const ValidationContext actions{{"use"}};
    check(has(session.lower(Slider("", 5, {0, 10, 1}, "use", {.node = {.id = "a"}}), actions).diagnostics,
              "accessible_name", "/root"),
          "A Slider without a label needs a name");
    auto document =
        take(session.lower(Slider("A", 5, {0, 10, 1}, "use", {.node = {.id = "a"}, .accessible_name = "B"}), actions))
            .document;
    check(take(load_document(take(save_document(document, actions)), actions)) == document,
          "A Slider's value must survive UI JSON v1");
    document.root.events.clear();
    check(has(validate(document, actions), "edit_value", "/root/properties/edit_value"),
          "A box without an action must not carry a value");
}
void replay_recording() {
    PlaceholderTextShaper text;
    constexpr Color idle{0.5f, 0.5f, 0.5f, 1}, hover{0, 0, 1, 1}, focus{1, 0.5f, 0, 1};
    StyleSheet sheet;
    sheet.rules = {{StyleSelector::of_class("control"), {.border = Edges{1, 1, 1, 1}, .border_color = idle}},
                   {StyleSelector::of_class("control", {.hover = true}), {.border_color = hover}},
                   {StyleSelector::of_class("control", {.focus = true}), {.border_color = focus}}};
    Runtime app({.viewport = viewport, .text = &text, .sheet = &sheet});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto enabled = app.state("enabled", false);
    const auto extra = app.state("extra", false);
    const auto name = app.state("name", take(make_text_edit_state(1, "Ada")));
    int picks = 0;
    const auto pick = take(app.command(Command("app.pick", "Pick").run([&](Change&) { ++picks; })));
    take(app.mount([&] {
        std::vector<Element> items;
        for (int i = 0; i < 6; ++i)
            items.push_back(
                Button("Item " + std::to_string(i), pick).id("item-" + std::to_string(i)).classes({"control"}));
        std::vector<Element> rows{ScrollView(std::move(items)).id("list").height(60.f).gap(8),
                                  Checkbox("Enabled", bind(enabled)).id("enabled").classes({"control"}),
                                  authoring::TextInput("Name", bind(name)).id("name")};
        if (enabled.read()) rows.push_back(Checkbox("Extra", bind(extra)).id("extra"));
        return Column(std::move(rows)).id("root");
    }));
    check(has(app.recording().diagnostics, "runtime_replay_inactive", ""), "Nothing is recorded before record()");
    ReplayEnvironment slots;
    slots.host = {{"slot", "root"}};
    check(has(app.record(slots), "runtime_replay_host", ""), "The runtime records no host slots");

    // Start with focus and a scrolled list, which playback reaches through a focus step and a reload.
    for (int i = 0; i < 6; ++i) (void)take(app.dispatch({at(), FocusNext{}}, CommandSource::keyboard));
    check(app.scroll("list")->geometry.offset.y > 0, "The fixture must start scrolled");
    check(app.record().empty() && app.recording(), "Recording must start from the accepted presentation");
    std::vector<UiDrawList> frames{app.frame()};
    const auto keep = [&](const Result<RuntimeUpdate>& update) {
        check(bool(update) && bool(app.recording()), "Recording must follow every accepted presentation");
        if (frames.back() != app.frame()) frames.push_back(app.frame());
    };
    keep(app.dispatch({at(), Scroll{center(app, "list"), {0, -20}}}, CommandSource::pointer));
    keep(app.dispatch({at(), PointerMove{{1}, center(app, "enabled")}}, CommandSource::pointer));
    keep(app.dispatch({at(), PointerDown{{1}, center(app, "enabled")}}, CommandSource::pointer));
    keep(app.dispatch({at(), PointerUp{{1}, center(app, "enabled")}}, CommandSource::pointer));
    check(enabled.read() && app.focused() == "enabled", "A click must toggle and focus the bound Checkbox");
    keep(app.activate("extra")); // A control the first presentation lacked adds its generated action.
    keep(app.dispatch({at(), FocusNext{}}, CommandSource::keyboard));
    keep(app.dispatch({at(), kumihimo::TextInput{"!"}}, CommandSource::keyboard));
    keep(app.ime({ImeStep::Kind::start}));
    keep(app.ime({ImeStep::Kind::update, "x", 1}));
    keep(app.ime({ImeStep::Kind::commit, "y"}));
    // A press on the field's value places the caret, which playback reaches through a reload.
    const auto shown = box(app, "name-value");
    const Point start{shown.origin.x + 1, shown.origin.y + shown.size.height / 2};
    keep(app.dispatch({at(), PointerDown{{2}, start}}, CommandSource::pointer));
    keep(app.dispatch({at(), PointerUp{{2}, start}}, CommandSource::pointer));
    check(name.read().caret == 0, "A press must place the caret while recording");
    keep(app.invoke(pick));
    keep(app.update([&](Change& change) { change.focus("item-2"); }));
    keep(app.resize({300, 200}));
    check(name.read().text == "Ada!y" && extra.read() && picks == 1, "The session must change the application");

    const auto recorded = take(app.recording());
    check(recorded.context.actions.contains("state.extra") && recorded.policy.press_focus &&
              recorded.policy.reveal_focus && recorded.policy.compatible_pointer,
          "The recording must declare every action and the runtime's input policies");
    const auto offsets = std::any_of(recorded.steps.begin(), recorded.steps.end(), [](const ReplayStep& step) {
        const auto* reload = std::get_if<ReplayReload>(&step);
        return reload && reload->offsets && reload->offsets->contains("list") && reload->offsets->at("list").y > 0;
    });
    const auto focuses = std::count_if(recorded.steps.begin(), recorded.steps.end(), [](const ReplayStep& step) {
        return std::holds_alternative<ReplayFocus>(step);
    });
    const auto inputs = std::count_if(recorded.steps.begin(), recorded.steps.end(),
                                      [](const ReplayStep& step) { return std::holds_alternative<InputEvent>(step); });
    check(offsets && focuses >= 1 && inputs == 7 && frames.size() > 8,
          "Reloads must carry requested offsets, focus must be stepped, and keys and text must not be recorded");
    const auto output = take(play_replay(recorded, text));
    std::size_t found = 0;
    for (const auto& generation : output.generations)
        if (found < frames.size() && generation.paint == frames[found]) ++found;
    check(found == frames.size(), "Playback must present every accepted frame in order");
    check(output.generations.back().paint == app.frame() && output.semantics.back().focused &&
              take(app.semantic("item-2")).focused,
          "Playback must end at the accepted presentation and focus");
    check(std::any_of(output.actions.begin(), output.actions.end(),
                      [](const ReplayAction& action) { return action.id == "extra"; }),
          "A semantic activation must be recorded as a semantic action step");
    check(take(load_replay(take(save_replay(recorded)))) == recorded, "The recording must save and load unchanged");

    // Stopping returns the recording so far and keeps no session: later calls record nothing until record() again.
    check(take(app.stop_recording()) == recorded, "Stopping must return the recording so far");
    check(has(app.recording().diagnostics, "runtime_replay_inactive", "") &&
              has(app.stop_recording().diagnostics, "runtime_replay_inactive", ""),
          "Nothing must be recorded after stopping");
    check(take(app.dispatch({at(), FocusNext{}}, CommandSource::keyboard)).replaced &&
              has(app.recording().diagnostics, "runtime_replay_inactive", ""),
          "A later replacement must not start recording again");
    check(app.record().empty(), "record() must start a new recording after stopping");
    const auto restarted = take(app.recording());
    check(restarted.steps.size() < recorded.steps.size() &&
              take(play_replay(restarted, text)).generations.back().paint == app.frame(),
          "A new recording must start from the accepted presentation");
}
// A host that routes some input with dispatchers of its own observes the accepted presentation, marks its own
// interaction state, prepares paint resources, publishes the object IDs its typed commands take and asks for
// reveals; the runtime marks the control a drag holds and tells a command which control requested it.
void host_integration() {
    PlaceholderTextShaper text;
    std::vector<std::string> active;
    bool target = false, refuse = false;
    int prepared = 0;
    constexpr Color dropping{0, 1, 0, 1};
    StyleSheet sheet;
    sheet.rules = {{StyleSelector::of_id("item-0", {.drop_target = true}), {.border_color = dropping}}};
    Runtime app({.viewport = {320, 240},
                 .text = &text,
                 .sheet = &sheet,
                 .marks =
                     [&](const UiTree& tree, InteractionState& state) {
                         active.clear();
                         for (const auto node : state.active) active.push_back(tree.get(node)->id.value_or(""));
                         if (const auto item = tree.find("item-0"); target && item) state.drop_targets.push_back(*item);
                     },
                 .prepare = [&](const UiDrawList&) -> std::vector<Diagnostic> {
                     ++prepared;
                     if (refuse) return {{"host_paint", Severity::error, "/paint", "No room for this paint."}};
                     return {};
                 }});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto volume = app.state("volume", 50);
    const auto saved = app.state("saved", true);
    const auto ids = app.state("ids", CommandObjectIds{"a", "b"});
    std::string control, moved;
    (void)app.command(Command("app.add", "Add").action("add").run([&](Change& change) { control = change.control(); }));
    (void)app.command(Command("app.save", "Save")
                          .enabled(app.computed("unsaved", [&] { return !saved.read(); }))
                          .reason(app.computed("save_reason", [&] {
                              return saved.read() ? std::string("Nothing to save.") : std::string();
                          })));
    (void)app.command(
        Command("app.move", "Move")
            .parameter({.name = "item", .type = CommandParameterType::object_id})
            .run([&](Change& change) { moved = std::get<CommandObjectId>(change.arguments().at("item")).value; }));
    (void)app.command(Command("app.volume", "Volume").action("volume").run([&](Change& change) {
        if (change.value()) change.set(volume, *change.value());
    }));
    check(app.objects(app.computed("objects", [&] { return ids.read(); })).empty(), "Publishing object IDs differs");
    take(app.mount([&] {
        std::vector<Element> items;
        for (int i = 0; i < 6; ++i)
            items.push_back(Button("Item " + std::to_string(i), "add").id("item-" + std::to_string(i)));
        return Column({Slider("Volume", volume.read(), {0, 100, 5}, "volume").id("volume"),
                       ScrollView(std::move(items)).id("list").height(60.f).gap(8)})
            .id("root");
    }));
    check(prepared == 1, "The first presentation's paint must be prepared");

    // The presentation exposes the stages a host dispatcher reads.
    const auto shown = app.presentation();
    check(shown.tree.find("item-0") && !shown.focused && shown.styles.size() == shown.tree.size() &&
              shown.layout.boxes.size() == shown.tree.size() && shown.commands.lookup("app.add"),
          "The presentation must expose the accepted stages");
    const auto save = take(shown.commands.lookup("app.save"));
    check(!save.state.enabled && save.state.disabled_reason == "Nothing to save.",
          "A disabled command must publish its reason");
    (void)take(app.update([&](Change& change) { change.set(saved, false); }));
    check(take(app.presentation().commands.lookup("app.save")).state.enabled, "An enabled command has no reason");

    // Typed commands take the published object IDs only.
    check(take(app.invoke("app.move", {{"item", CommandObjectId{"b"}}})).executions.size() == 1 && moved == "b",
          "A published object ID must be accepted");
    check(!app.invoke("app.move", {{"item", CommandObjectId{"c"}}}) && moved == "b",
          "An unpublished object ID must be rejected");
    (void)take(app.update([&](Change& change) { change.set(ids, CommandObjectIds{"c"}); }));
    check(take(app.invoke("app.move", {{"item", CommandObjectId{"c"}}})).executions.size() == 1 && moved == "c",
          "Object IDs must follow the state they are computed from");

    // A command learns which control requested it; a node-free request names none.
    (void)take(app.activate("item-2"));
    check(control == "item-2", "Activation must name the requesting control");
    (void)take(app.invoke("app.add"));
    check(control.empty(), "A node-free request must name no control");

    // A reveal scrolls a control into view without focusing it; an absent one fails the change.
    const auto offset = [&] { return app.scroll("list")->geometry.offset.y; };
    check(take(app.update([](Change& change) { change.reveal("item-5"); })).replaced && offset() > 0 && !app.focused(),
          "A reveal must scroll the control into view without focus");
    check(has(app.update([](Change& change) { change.reveal("missing"); }).diagnostics, "runtime_reveal_target", ""),
          "Revealing an absent control must fail");

    // Host marks style each presentation; refused paint rejects the change and keeps the accepted state.
    const auto border = [&] {
        const auto current = app.presentation();
        return current.styles[current.tree.find("item-0")->index].border_color;
    };
    check(border() != dropping, "An unmarked item must not match the drop rule");
    target = true;
    (void)take(app.update([&](Change& change) { change.set(saved, true); }));
    check(border() == dropping, "A host mark must match its interaction rule");
    refuse = true;
    const auto refused = app.update([&](Change& change) { change.set(saved, false); });
    check(has(refused.diagnostics, "host_paint", "/paint") && saved.read(),
          "Refused paint must reject the change and keep the state");
    refuse = false;

    // A Slider drag is active from its press until its release or cancellation, even while it holds still.
    const auto track = box(app, "volume-track");
    const Point stop{track.origin.x + 4 + (track.size.width - 8) / 2, track.origin.y + track.size.height / 2};
    (void)take(app.dispatch({at(), PointerDown{{1}, stop}}, CommandSource::pointer));
    check(volume.read() == 50 && std::find(active.begin(), active.end(), "volume") != active.end(),
          "A stationary Slider drag must be active");
    (void)take(app.dispatch({at(), PointerCancel{{1}}}, CommandSource::pointer));
    check(std::find(active.begin(), active.end(), "volume") == active.end(), "Cancellation must end the active mark");

    // Home and End move focus within a collection outside a text field.
    Runtime tabs({.viewport = viewport, .text = &text});
    const auto section = tabs.state("section", std::string("general"));
    take(
        tabs.mount(Tabs("Sections", bind(section), {{"general", "General"}, {"audio", "Audio"}, {"about", "About"}}, {})
                       .id("tabs")));
    (void)take(tabs.update([](Change& change) { change.focus("tabs-tab-audio"); }));
    (void)take(tabs.dispatch({at(), KeyDown{Key::end}}, CommandSource::keyboard));
    check(tabs.focused() == "tabs-tab-about", "End must focus the last tab");
    (void)take(tabs.dispatch({at(), KeyDown{Key::home}}, CommandSource::keyboard));
    check(tabs.focused() == "tabs-tab-general", "Home must focus the first tab");
}

// A pointer scrub over a NumberInput or VectorInput component requests its command with the draft it presented when
// the scrub started and the whole steps from it; the component is active while the scrub holds it.
void number_scrub() {
    PlaceholderTextShaper text;
    constexpr Color idle{0.5f, 0.5f, 0.5f, 1}, active{0, 0, 0.5f, 1};
    StyleSheet sheet;
    sheet.rules = {{StyleSelector::of_class("number"), {.border = Edges{1, 1, 1, 1}, .border_color = idle}},
                   {StyleSelector::of_class("number", {.active = true}), {.border_color = active}}};
    Runtime app({.viewport = {320, 200}, .text = &text, .sheet = &sheet});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    constexpr NumberRange range{0, 10, .5};
    const auto draft = [](std::string text, std::uint64_t owner = 1) {
        return TextEditState{.owner = owner, .revision = 1, .text = text, .anchor = text.size(), .caret = text.size()};
    };
    const auto scale = app.state("scale", draft("1"));
    const auto offset = app.state("offset", draft("0", 2));
    const auto offset_y = app.state("offset_y", draft("0", 3));
    const auto shown = app.state("shown", true);
    std::vector<Scrub> scrubs;
    // A scrub steps from its origin and accepts the canonical text; an origin that is not a number fails.
    const auto scrubbing = [&](const Signal<TextEditState>& field) {
        return [&, field](Change& change) {
            if (const auto* typed = change.edited()) return change.set(field, *typed);
            const auto* scrub = change.scrub();
            if (!scrub) return;
            scrubs.push_back(*scrub);
            auto origin = parse_number(range, scrub->origin);
            if (!origin) return change.fail(origin.diagnostics.front().code, origin.diagnostics.front().message);
            auto next = draft(format_number(take(step_number(range, *origin.value, scrub->steps))), field.read().owner);
            next.revision = field.read().revision + 1;
            change.set(field, std::move(next));
        };
    };
    (void)app.command(Command("app.scale", "Scale").action("scale").run(scrubbing(scale)));
    (void)app.command(Command("app.offset", "Offset").action("offset").run(scrubbing(offset)));
    (void)app.command(Command("app.offset_y", "Offset Y").action("offset.y").run(scrubbing(offset_y)));
    take(app.mount([&] {
        std::vector<Element> rows;
        if (shown.read()) rows.push_back(NumberInput("Scale", scale.read(), "scale").id("scale").classes({"number"}));
        rows.push_back(
            VectorInput("Offset", {{"x", "X", offset.read(), "offset"}, {"y", "Y", offset_y.read(), "offset.y"}})
                .id("offset"));
        return Column(std::move(rows)).id("root").gap(8);
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::pointer) {
        return take(app.dispatch({at(), data}, source));
    };
    const auto border = [&](std::string_view id) {
        const auto target = take(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)}));
        return app.inspection().elements[target.index].style.border_color;
    };
    const auto start = center(app, "scale-label");
    const auto to = [&](float dx) { return Point{start.x + dx, start.y}; };

    auto pressed = send(PointerDown{{1}, start});
    check(pressed.consumed && pressed.executions.empty() && app.focused() == "scale" && app.captured() == "scale" &&
              !app.pressed({1}) && border("scale") == active,
          "A press on the label must focus the field, hold the pointer and show it active without a command");
    check(send(PointerMove{{1}, to(2)}).executions.empty() && scrubs.empty(),
          "Travel below the threshold must not scrub");
    auto stepped = send(PointerMove{{1}, to(12)});
    check(stepped.consumed && stepped.executions.size() == 1 && scrubs.back() == Scrub{"1", 3} &&
              scale.read().text == "2.5" && border("scale") == active,
          "Scrubbing must request whole steps from the draft the field presented at the start");
    check(send(PointerMove{{1}, to(13)}).executions.empty(), "An unchanged step count must request nothing");
    (void)send(PointerMove{{1}, to(-8)});
    check(scrubs.back() == Scrub{"1", -2} && scale.read().text == "0", "Every step must start from the same origin");
    auto cancelled = send(KeyDown{Key::escape}, CommandSource::keyboard);
    check(cancelled.consumed && scrubs.back() == Scrub{"1", 0} && scale.read().text == "1" && !app.captured() &&
              border("scale") == idle,
          "Escape must request the start again and end the scrub");
    check(send(PointerUp{{1}, to(30)}).executions.empty() && scale.read().text == "1",
          "The release after cancellation must request nothing");

    // A release applies its own steps; a click only focuses.
    (void)send(PointerDown{{2}, start});
    check(send(PointerUp{{2}, to(20)}).executions.size() == 1 && scale.read().text == "3.5" && !app.captured() &&
              border("scale") == idle,
          "A release must apply its own steps and end the scrub");
    const auto count = scrubs.size();
    (void)send(PointerDown{{3}, start});
    check(send(PointerUp{{3}, to(1)}).executions.empty() && scrubs.size() == count && app.focused() == "scale",
          "A click on the label must only focus the field");

    // PointerCancel keeps the last request; a rejected request ends the scrub.
    (void)send(PointerDown{{4}, start});
    (void)send(PointerMove{{4}, to(8)});
    check(send(PointerCancel{{4}}).consumed && scale.read().text == "4.5" && !app.captured(),
          "PointerCancel must keep the last request");
    (void)take(app.update([&](Change& change) { change.set(scale, draft("4,5")); }));
    (void)send(PointerDown{{5}, start});
    const auto rejected = send(PointerMove{{5}, to(8)});
    check(rejected.executions.size() == 1 &&
              rejected.executions.front().outcome.status == CommandOutcomeStatus::error && scale.read().text == "4,5" &&
              !app.captured() && border("scale") == idle,
          "A rejected request must keep the draft and end the scrub");
    check(send(PointerMove{{5}, to(20)}).executions.empty() && !send(PointerUp{{5}, to(20)}).consumed,
          "A rejected scrub must not resume");

    // Other keys end the scrub and are routed on; a VectorInput component scrubs through its own command.
    const auto x = center(app, "offset-x-label");
    (void)send(PointerDown{{6}, x});
    (void)send(PointerMove{{6}, {x.x - 20, x.y}});
    check(app.focused() == "offset-x" && app.captured() == "offset-x" && scrubs.back() == Scrub{"0", -5} &&
              offset.read().text == "0",
          "A VectorInput component must scrub through its own command");
    (void)send(PointerMove{{6}, {x.x + 20, x.y}});
    check(offset.read().text == "2.5", "The component must follow the pointer");
    (void)send(FocusNext{}, CommandSource::keyboard);
    check(!app.captured() && app.focused() == "offset-y" && offset.read().text == "2.5",
          "Logical input must end the scrub, keep its value and move focus");
    check(send(PointerMove{{6}, {x.x + 40, x.y}}).executions.empty() && !send(PointerUp{{6}, x}).consumed,
          "Moves after an ended scrub must request nothing");

    // A replacement without the scrubbed field ends the scrub.
    (void)send(PointerDown{{7}, start});
    check(app.captured() == "scale", "The last scrub differs");
    (void)take(app.update([&](Change& change) { change.set(shown, false); }));
    check(!app.captured() && !send(PointerUp{{7}, to(8)}).consumed,
          "A replacement without the scrubbed field must end the scrub");
}

// A NumberInput bound to its draft and value commits the draft through its generated command: keys step, apply and
// revert it, a scrub steps from its origin, and a draft that is not a number in the range fails and stays as typed.
void number_binding() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 120}, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto draft = app.state("bias_draft", take(make_text_edit_state(1, "0.5")));
    const auto bias = app.state("bias", 0.5f);
    take(app.mount([&] {
        return Column({NumberInput("Bias", bind(draft), bind(bias), NumberRange{0, 1, 0.01}, {.node = {.id = "bias"}})})
            .id("root");
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::keyboard) {
        return take(app.dispatch({at(), data}, source));
    };
    (void)take(app.update([](Change& change) { change.focus("bias"); }));
    (void)send(KeyDown{Key::up});
    check(draft.read().text == "0.51" && bias.read() == 0.51f, "Up must step the value and show its text");
    (void)send(KeyDown{Key::down});
    (void)send(KeyDown{Key::down});
    check(draft.read().text == "0.49" && bias.read() == 0.49f, "Down must step the value down");
    (void)send(kumihimo::TextInput{"9"});
    check(draft.read().text == "0.499" && bias.read() == 0.49f, "Typing must change only the draft");
    (void)send(KeyDown{Key::enter});
    check(draft.read().text == "0.499" && bias.read() == 0.499f, "Enter must apply the draft");
    (void)send(kumihimo::TextInput{"x"});
    const auto rejected = send(KeyDown{Key::enter});
    check(rejected.executions.size() == 1 && rejected.executions[0].outcome.status == CommandOutcomeStatus::error &&
              draft.read().text == "0.499x" && bias.read() == 0.499f,
          "A draft that is not a number must fail and stay as typed");
    (void)send(KeyDown{Key::escape});
    check(draft.read().text == "0.499" && bias.read() == 0.499f, "Escape must restore the value's text");
    (void)take(app.update([&](Change& change) { change.set(bias, 0.3f); }));
    (void)send(KeyDown{Key::escape});
    check(draft.read().text == "0.3", "A revert must show the value's shortest text");
    (void)send(KeyDown{Key::up});
    (void)send(KeyDown{Key::up});
    check(draft.read().text == "0.32" && bias.read() == 0.32f, "A step must start from the draft");

    // A scrub steps from the draft it started from; Escape restores it.
    const auto start = center(app, "bias-label");
    (void)send(PointerDown{{1}, start}, CommandSource::pointer);
    (void)send(PointerMove{{1}, {start.x + 12, start.y}}, CommandSource::pointer);
    check(draft.read().text == "0.35" && bias.read() == 0.35f, "A scrub must step the value from its origin");
    (void)send(KeyDown{Key::escape});
    check(draft.read().text == "0.32" && bias.read() == 0.32f && !app.captured(),
          "Escape must return a scrub to its origin and end it");
    (void)send(PointerUp{{1}, {start.x + 12, start.y}}, CommandSource::pointer);

    // A range that holds no number is rejected where the control is lowered.
    Runtime wrong({.viewport = {320, 120}, .text = &text});
    const auto wrong_draft = wrong.state("wrong_draft", take(make_text_edit_state(1, "0")));
    const auto wrong_value = wrong.state("wrong_value", 0.f);
    const auto mounted = wrong.mount(
        NumberInput("Bad", bind(wrong_draft), bind(wrong_value), NumberRange{1, 0, 1}, {.node = {.id = "bad"}}));
    check(!mounted && mounted.diagnostics.front().code == "number_range", "An empty range must be rejected");

    // A double keeps what a float rounds: typed, stepped, scrubbed, and at limits beyond a float's digits.
    Runtime exact({.viewport = {320, 160}, .text = &text});
    const auto frame_draft = exact.state("frame_draft", take(exact.text_edit_state("5")));
    const auto part_draft = exact.state("part_draft", take(exact.text_edit_state("0.1")));
    const auto frame = exact.state("frame", 5.0);
    const auto part = exact.state("part", 0.1);
    const auto whole_draft = exact.state("whole_draft", take(exact.text_edit_state("1")));
    const auto whole = exact.state("whole", 1.f);
    take(exact.mount([&] {
        return Column(
                   {NumberInput("Frame", bind(frame_draft), bind(frame), {-16777217, 1e15, 1},
                                {.node = {.id = "frame"}}),
                    VectorInput("Parts",
                                {{"a", "A", bind(part_draft), bind(part)}, {"b", "B", bind(whole_draft), bind(whole)}},
                                {0, 1, 0.1}, {.node = {.id = "parts"}})})
            .id("root");
    }));
    const auto press = [&](auto data, CommandSource source = CommandSource::keyboard) {
        (void)take(exact.dispatch({at(), data}, source));
    };
    const auto type = [&](const char* written) {
        (void)take(exact.update([](Change& change) { change.focus("frame"); }));
        press(KeyDown{Key::a, {.control = true}});
        press(kumihimo::TextInput{written});
        press(KeyDown{Key::enter});
    };
    type("16777217");
    check(frame.read() == 16777217. && frame_draft.read().text == "16777217", "A double must take the typed integer");
    press(KeyDown{Key::up});
    press(KeyDown{Key::up});
    check(frame.read() == 16777219. && frame_draft.read().text == "16777219", "Steps must keep double precision");
    const auto grip = center(exact, "frame-label");
    press(PointerDown{{1}, grip}, CommandSource::pointer);
    press(PointerMove{{1}, {grip.x + 8, grip.y}}, CommandSource::pointer);
    press(PointerUp{{1}, {grip.x + 8, grip.y}}, CommandSource::pointer);
    check(frame.read() == 16777221., "A scrub must keep double precision");
    type("12.1");
    check(frame.read() == 12.1, "A typed decimal must arrive as typed");
    type("-16777217");
    check(frame.read() == -16777217., "A limit must keep double precision");
    (void)take(exact.update([&](Change& change) { change.set(frame, 0.1 + 0.2); }));
    press(KeyDown{Key::escape});
    check(frame_draft.read().text == "0.30000000000000004", "A revert must show the double's shortest text");
    (void)take(exact.update([](Change& change) { change.focus("parts-a"); }));
    press(KeyDown{Key::up});
    press(KeyDown{Key::up});
    check(part.read() == 0.3 && part_draft.read().text == "0.3", "A component must step a double");

    // Each component of a bound VectorInput commits its own draft to its own value within the shared range.
    Runtime vector({.viewport = {320, 120}, .text = &text});
    const auto x_draft = vector.state("x_draft", take(make_text_edit_state(1, "0")));
    const auto y_draft = vector.state("y_draft", take(make_text_edit_state(2, "1")));
    const auto x = vector.state("x", 0.f);
    const auto y = vector.state("y", 1.f);
    take(vector.mount(VectorInput("Direction", {{"x", "X", bind(x_draft), bind(x)}, {"y", "Y", bind(y_draft), bind(y)}},
                                  NumberRange{-1, 1, 0.25}, {.node = {.id = "direction"}})));
    (void)take(vector.update([](Change& change) { change.focus("direction-y"); }));
    (void)take(vector.dispatch({at(), KeyDown{Key::down}}, CommandSource::keyboard));
    (void)take(vector.dispatch({at(), kumihimo::TextInput{"x"}}, CommandSource::keyboard));
    const auto refused = take(vector.dispatch({at(), KeyDown{Key::enter}}, CommandSource::keyboard));
    check(y.read() == 0.75f && y_draft.read().text == "0.75x" && x.read() == 0 && x_draft.read().text == "0" &&
              refused.executions.size() == 1 && refused.executions[0].outcome.status == CommandOutcomeStatus::error,
          "A bound VectorInput component must step its own value and keep a draft that is not a number");
    (void)take(vector.dispatch({at(), KeyDown{Key::escape}}, CommandSource::keyboard));
    check(y_draft.read().text == "0.75", "Escape must restore the component's value text");
}

// ComboBoxes that show a key and request one command: an option's own action, a Modal over the open list, and what the
// composition rejects. The view tests cover the lists' routing.
void kept_lists() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {420, 320}, .text = &text});
    const auto shown = app.state("shown", std::map<std::string, std::string>{{"a", "x"}, {"b", "y"}});
    const auto asking = app.state("asking", false);
    int own = 0;
    const auto choose = take(app.command(Command("app.choose", "Choose")
                                             .parameter({.name = "of", .type = CommandParameterType::string})
                                             .run([&](Change& change) {
                                                 if (!change.chosen())
                                                     return change.fail("app_no_option", "Choose an option.");
                                                 auto next = shown.read();
                                                 next[std::get<std::string>(change.arguments().at("of"))] =
                                                     *change.chosen();
                                                 change.set(shown, next);
                                             })));
    const auto more = take(app.command(Command("app.more", "More").run([&](Change&) { ++own; })));
    const auto close =
        take(app.command(Command("app.close", "Close").run([&](Change& change) { change.set(asking, false); })));
    take(app.mount([&] {
        std::vector<Element> rows;
        for (const auto& [name, key] : shown.read()) {
            auto parts = ComboBox(name, key, {{"x", "X"}, {"y", "Y"}, {"more", "More", more.id()}},
                                  choose.with({{"of", name}}), {.node = {.id = name}});
            rows.push_back(std::move(parts.field));
            rows.push_back(std::move(parts.list));
        }
        rows.push_back(Dialog("Ask", {Button("Close", close).id("close")},
                              {.node = {.id = "ask"}, .open = asking.read(), .close = close.id()}));
        return Column(std::move(rows)).id("root");
    }));
    const auto expanded = [&](const char* id) { return take(app.semantic(id)).expanded.value_or(false); };
    (void)take(app.activate("a"));
    check(expanded("a") && !expanded("b"), "The runtime must open the activated ComboBox's list");
    (void)take(app.activate("a-option-y"));
    check(shown.read().at("a") == "y" && !expanded("a") && app.focused() == "a", "A choice must close the list");
    (void)take(app.activate("a"));
    (void)take(app.activate("a-option-more"));
    check(own == 1 && shown.read().at("a") == "y" && !expanded("a"), "An option's own action must run in its place");
    (void)take(app.activate("b"));
    (void)take(app.update([&](Change& change) { change.set(asking, true); }));
    (void)take(app.activate("close"));
    check(!expanded("b"), "A list whose trigger a Modal blocks must close");
    const auto direct = take(app.invoke("app.choose", {{"of", std::string("b")}}));
    check(direct.executions[0].outcome.status == CommandOutcomeStatus::error,
          "A command requested by ID has no option");

    const auto code = [](const Result<Presentation>& lowered) {
        return lowered.diagnostics.empty() ? std::string() : lowered.diagnostics.front().code;
    };
    Session bare;
    check(code(bare.lower(ComboBox("C", "x", {{"x", "X"}}, choose, {.node = {.id = "c"}}).field)) == "combobox_runtime",
          "Without the runtime facade nothing keeps the list open");
    check(code(bare.lower(ComboBox("C", "x", {{"x", "X"}}, choose, {.node = {.id = "c"}, .open = true}).field)) ==
              "binding_expanded",
          "The open state must be left to the runtime");
}

// A bound number input with apply_on_blur commits what was typed when focus leaves it by any way, and returns an
// invalid draft to the value; an untouched draft requests nothing.
void number_blur() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 260}, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto state = [&](const char* name, const char* shown) {
        return app.state(name, take(app.text_edit_state(shown)));
    };
    const auto draft = state("draft", "5"), x_draft = state("x_draft", "0.10"), y_draft = state("y_draft", "1"),
               plain_draft = state("plain_draft", "5");
    const auto frame = app.state("frame", 5.f), x = app.state("x", 0.1f), plain = app.state("plain", 5.f);
    const auto y = app.state("y", 1.0);
    const auto off = app.state("off", false), open = app.state("open", false), shown = app.state("shown", true);
    const auto close =
        take(app.command(Command("app.close", "Close").run([&](Change& change) { change.set(open, false); })));
    int pressed = 0;
    const auto go = take(app.command(Command("app.go", "Go").run([&](Change&) { pressed = int(frame.read()); })));
    take(app.mount([&] {
        std::vector<Element> rows;
        if (shown.read())
            rows.push_back(NumberInput("Frame", bind(draft), bind(frame), NumberRange{0, 100, 1},
                                       {.node = {.id = "frame"}, .disabled = off, .apply_on_blur = true}));
        rows.push_back(VectorInput("At", {{"x", "X", bind(x_draft), bind(x)}, {"y", "Y", bind(y_draft), bind(y)}},
                                   NumberRange{0, 9, 0.1}, {.node = {.id = "at"}, .apply_on_blur = true}));
        rows.push_back(NumberInput("Plain", bind(plain_draft), bind(plain), NumberRange{}, {.node = {.id = "plain"}}));
        rows.push_back(Button("Go", go).id("go"));
        if (open.read())
            rows.push_back(Dialog("Ask", {Button("Close", close).id("close")},
                                  {.node = {.id = "ask"}, .open = true, .close = close.id()}));
        return Column(std::move(rows)).id("root");
    }));
    check(app.record().empty(), "The fixture must record");
    const auto send = [&](auto data, CommandSource source = CommandSource::keyboard) {
        return take(app.dispatch({at(), data}, source));
    };
    const auto focus = [&](const char* id) { return take(app.update([&](Change& change) { change.focus(id); })); };
    const auto type = [&](const char* id, const char* written) {
        (void)focus(id);
        (void)send(KeyDown{Key::a, {.control = true}});
        (void)send(kumihimo::TextInput{written});
    };
    const auto value = [&](const char* expected, float number, const char* what) {
        check(draft.read().text == expected && frame.read() == number, what);
    };

    type("frame", "7");
    value("7", 5, "Typing must change only the draft");
    check(send(FocusNext{}).executions.size() == 1 && app.focused() == "at-x", "Tab must run the input's command once");
    value("7", 7, "Tab must apply the draft");
    type("frame", "8.0");
    const auto down = send(PointerDown{{1}, center(app, "go")}, CommandSource::pointer);
    check(down.executions.size() == 1, "A press elsewhere must run the input's command");
    value("8", 8, "A press elsewhere must apply the draft, in the value's text");
    (void)send(PointerUp{{1}, center(app, "go")}, CommandSource::pointer);
    check(pressed == 8, "The control pressed instead must see the applied value");
    type("frame", "9");
    check(focus("go").executions.size() == 1, "A host's focus change must run the input's command");
    value("9", 9, "A host's focus change must apply the draft");

    for (const auto* invalid : {"", "abc", "101"}) {
        type("frame", "1");
        (void)send(KeyDown{Key::a, {.control = true}});
        if (*invalid)
            (void)send(kumihimo::TextInput{invalid});
        else
            (void)send(KeyDown{Key::backspace});
        const auto left = send(FocusNext{});
        check(left.executions.size() == 1 && left.executions[0].outcome.status == CommandOutcomeStatus::success,
              "Leaving an invalid draft must request a revert");
        value("9", 9, "An invalid draft must return to the value");
    }

    type("frame", "3");
    (void)send(KeyDown{Key::escape});
    check(send(FocusNext{}).executions.empty(), "A reverted draft must request nothing");
    value("9", 9, "Escape must still revert");
    type("frame", "4");
    (void)send(KeyDown{Key::enter});
    check(send(FocusNext{}).executions.empty(), "An applied draft must request nothing more");
    value("4", 4, "Enter must still apply");
    (void)focus("frame");
    check(send(FocusNext{}).executions.empty(), "An untouched draft must request nothing");
    // The host moves only the value, such as while a timeline plays: the draft nobody edited must not undo it.
    (void)focus("frame");
    (void)take(app.update([&](Change& change) { change.set(frame, 6.f); }));
    check(send(FocusNext{}).executions.empty() && frame.read() == 6,
          "An untouched draft must keep a value the host moved");

    // A preedit is dropped with its focus, and what was typed before it is applied.
    type("frame", "2");
    (void)take(app.ime({ImeStep::Kind::start}));
    (void)take(app.ime({ImeStep::Kind::update, "3", 1}));
    (void)focus("go");
    value("2", 2, "Leaving a composition must apply the committed text");

    // A Modal that takes focus blocks the input, whose draft still applies.
    type("frame", "12");
    (void)take(app.update([&](Change& change) { change.set(open, true); }));
    value("12", 12, "A Modal that opens must apply the draft it takes focus from");
    (void)take(app.activate("close"));

    // One that is disabled or gone leaves its draft as typed.
    type("frame", "13");
    (void)take(app.update([&](Change& change) { change.set(off, true); }));
    value("13", 12, "A disabled input must request nothing");
    (void)take(app.update([&](Change& change) { change.set(off, false); }));
    type("frame", "14");
    (void)take(app.update([&](Change& change) { change.set(shown, false); }));
    value("14", 12, "An input that leaves the presentation must request nothing");

    (void)focus("at-x");
    check(send(FocusNext{}).executions.empty() && x_draft.read().text == "0.10",
          "A draft that writes its value otherwise must stay");
    type("at-x", "2.5");
    (void)send(FocusNext{});
    check(app.focused() == "at-y" && x.read() == 2.5f && y.read() == 1, "A component must apply its own draft");
    type("at-y", "x");
    (void)send(FocusNext{});
    check(y.read() == 1 && y_draft.read().text == "1", "A component must return an invalid draft to its value");
    type("plain", "7");
    check(send(FocusNext{}).executions.empty() && plain.read() == 5 && plain_draft.read().text == "7",
          "Without the option, a draft must stay pending");
    check(bool(app.recording()), "Recording must follow drafts applied by focus");

    Runtime wrong({.viewport = {320, 120}, .text = &text});
    const auto alone = wrong.state("alone", take(wrong.text_edit_state("0")));
    check(has(wrong.mount(NumberInput("Bad", bind(alone), {.node = {.id = "bad"}, .apply_on_blur = true})).diagnostics,
              "number_apply_on_blur", "/root"),
          "An input without a bound value must reject the option");
}

// Escape that closes the FloatingPanel or Dialog around an input with apply_on_blur takes back what was typed, whether
// the host keeps the closed layer composed or not; every other way out applies it.
void number_blur_escape() {
    PlaceholderTextShaper text;
    for (const bool dialog : {false, true})
        for (const bool removed : {false, true}) {
            Runtime app({.viewport = {400, 300}, .text = &text});
            std::int64_t tick = 0;
            const auto open = app.state("open", true), usable = app.state("usable", true);
            const auto value = app.state("value", 5.);
            const auto draft = app.state("draft", take(app.text_edit_state("5")));
            const auto close = take(app.command(
                Command("panel.close", "Close").enabled(usable).run([=](Change& change) { change.set(open, false); })));
            take(app.mount([&] {
                std::vector<Element> parts;
                parts.push_back(Button("Other", close).id("other"));
                if (open.read() || !removed) {
                    std::vector<Element> body;
                    body.push_back(NumberInput("Near", bind(draft), bind(value), NumberRange{0, 100, 1},
                                               {.node = {.id = "near"}, .apply_on_blur = true}));
                    body.push_back(Button("Done", close).id("done"));
                    parts.push_back(
                        dialog ? Dialog("Camera", std::move(body),
                                        {.node = {.id = "panel"}, .open = open.read(), .close = close.id()})
                               : FloatingPanel("Camera", std::move(body),
                                               {.node = {.id = "panel"}, .open = open.read(), .close = close.id()}));
                }
                return Column(std::move(parts)).id("root");
            }));
            check(app.record().empty(), "The fixture must record");
            const auto send = [&](auto data) {
                return take(app.dispatch({std::chrono::microseconds{++tick}, data}, CommandSource::keyboard));
            };
            const auto type = [&](const char* written) {
                (void)take(app.update([&](Change& change) {
                    change.set(open, true);
                    change.focus("near");
                }));
                (void)send(KeyDown{Key::a, {.control = true}});
                if (*written)
                    (void)send(kumihimo::TextInput{written});
                else
                    (void)send(KeyDown{Key::backspace});
            };
            const auto shows = [&](const char* expected, double number, const char* what) {
                check(draft.read().text == expected && value.read() == number, what);
            };
            for (const auto* written : {"9", "abc", ""}) {
                type(written);
                check(send(KeyDown{Key::escape}).consumed && !open.read(), "Escape must close the layer");
                shows("5", 5, "Escape that closes the layer must take back the draft");
            }
            type("9");
            check(send(Cancel{}).consumed && !open.read(), "Cancel must close the layer");
            shows("5", 5, "Cancel that closes the layer must take back the draft");

            type("8");
            (void)take(app.ime({ImeStep::Kind::start}));
            (void)take(app.ime({ImeStep::Kind::update, "3", 1}));
            (void)send(Cancel{});
            check(!open.read() && !draft.read().composition, "Cancel must end a composition with the layer");
            shows("5", 5, "Cancel must take back what was typed before a composition");

            type("7");
            (void)take(app.update([&](Change& change) { change.set(usable, false); }));
            check(send(Cancel{}).consumed && open.read(), "A disabled close command must keep the layer open");
            shows("7", 5, "A layer that stays open must keep the draft");
            (void)take(app.update([&](Change& change) { change.set(usable, true); }));

            (void)send(FocusNext{});
            shows("7", 7, "Tab must still apply the draft");
            type("6");
            const auto done = center(app, "done");
            (void)send(PointerDown{{1}, done});
            (void)send(PointerUp{{1}, done});
            check(!open.read(), "The button must close the layer");
            shows("6", 6, "A press on a button that closes the layer must apply the draft");
            check(bool(app.recording()), "Recording must follow a draft that Escape takes back");
        }
}

// Up, Down, Enter and Escape on a focused NumberInput or VectorInput component, and a press on a NumberInput's step
// part, request the field's command with Change::adjust() instead of an edit.
void number_adjust() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 200}, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    constexpr NumberRange range{0, 100, .5};
    const auto draft = [](std::string text, std::uint64_t owner, std::uint64_t revision = 1) {
        return TextEditState{
            .owner = owner, .revision = revision, .text = text, .anchor = text.size(), .caret = text.size()};
    };
    const auto scale = app.state("scale", draft("1", 1));
    const auto offset = app.state("offset", draft("0", 2));
    const auto offset_y = app.state("offset_y", draft("0", 3));
    const auto accepted = app.state("accepted", 1.0);
    const auto allowed = app.state("allowed", true);
    const auto disabled = app.state("disabled", false);
    std::vector<NumberAdjust> adjusts;
    // Apply and step parse the draft, revert restores the accepted value; a draft that is not a number fails.
    const auto adjusting = [&](const Signal<TextEditState>& field, bool keeps) {
        return [&, field, keeps](Change& change) {
            if (const auto* typed = change.edited()) return change.set(field, *typed);
            const auto adjust = change.adjust();
            if (!adjust) return;
            adjusts.push_back(*adjust);
            double value = accepted.read();
            if (adjust->kind != NumberAdjust::Kind::revert) {
                auto parsed = parse_number(range, field.read().text);
                if (!parsed) return change.fail(parsed.diagnostics.front().code, parsed.diagnostics.front().message);
                value = take(step_number(range, *parsed.value, adjust->steps));
            }
            if (keeps) change.set(accepted, value);
            change.set(field, draft(format_number(value), field.read().owner, field.read().revision + 1));
        };
    };
    (void)app.command(Command("app.scale", "Scale").action("scale").enabled(allowed).run(adjusting(scale, true)));
    (void)app.command(Command("app.offset", "Offset").action("offset").run(adjusting(offset, false)));
    take(app.mount([&] {
        return Column(
                   {NumberInput("Scale", scale.read(), "scale", {.node = {.id = "scale"}, .disabled = disabled.read()}),
                    VectorInput("Offset", {{"x", "X", offset.read(), "offset"}, {"y", "Y", offset_y.read(), "offset"}})
                        .id("offset")})
            .id("root")
            .gap(8);
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::keyboard) {
        return take(app.dispatch({at(), data}, source));
    };
    using Kind = NumberAdjust::Kind;
    (void)take(app.update([](Change& change) { change.focus("scale"); }));
    auto up = send(KeyDown{Key::up});
    check(up.consumed && up.executions.size() == 1 && adjusts.back() == NumberAdjust{Kind::step, 1} &&
              scale.read().text == "1.5" && accepted.read() == 1.5,
          "Up must request one step up through the field's command");
    (void)send(KeyDown{Key::down, {}, true});
    check(adjusts.back() == NumberAdjust{Kind::step, -1} && scale.read().text == "1",
          "A repeated Down must request one step down");
    (void)send(kumihimo::TextInput{"0"});
    check(scale.read().text == "10" && adjusts.size() == 2, "Typing must stay an edit");
    (void)send(KeyDown{Key::escape});
    check(adjusts.back() == NumberAdjust{Kind::revert} && scale.read().text == "1", "Escape must request a revert");
    (void)send(kumihimo::TextInput{"2"});
    auto applied = send(KeyDown{Key::enter});
    check(applied.consumed && adjusts.back() == NumberAdjust{Kind::apply} && scale.read().text == "12" &&
              accepted.read() == 12,
          "Enter must request the draft's application");
    const auto count = adjusts.size();
    check(send(KeyDown{Key::enter, {}, true}).consumed && send(KeyDown{Key::escape, {}, true}).executions.empty() &&
              adjusts.size() == count,
          "Enter and Escape repeats must be taken without a request");
    check(!send(KeyDown{Key::up, {.shift = true}}).consumed && adjusts.size() == count,
          "Modified arrows must not adjust the field");
    // A draft the command rejects keeps the draft as typed.
    (void)send(kumihimo::TextInput{"x"});
    const auto rejected = send(KeyDown{Key::up});
    check(rejected.executions.size() == 1 && rejected.executions[0].outcome.status == CommandOutcomeStatus::error &&
              scale.read().text == "12x",
          "A rejected adjustment must keep the draft");
    (void)send(KeyDown{Key::escape});

    // A press on a step part focuses the field and steps once; its release activates nothing.
    (void)take(app.update([](Change& change) { change.focus("offset-x"); }));
    const auto increase = center(app, "scale-increase");
    auto pressed = send(PointerDown{{1}, increase}, CommandSource::pointer);
    check(pressed.consumed && pressed.executions.size() == 1 && app.focused() == "scale" &&
              adjusts.back() == NumberAdjust{Kind::step, 1} && scale.read().text == "12.5" && !app.pressed({1}),
          "A press on the increase part must focus the field and step it once");
    check(send(PointerUp{{1}, increase}, CommandSource::pointer).executions.empty(),
          "The step part's release must activate nothing");
    (void)send(PointerDown{{2}, center(app, "scale-decrease")}, CommandSource::pointer);
    (void)send(PointerUp{{2}, center(app, "scale-decrease")}, CommandSource::pointer);
    check(adjusts.back() == NumberAdjust{Kind::step, -1} && scale.read().text == "12", "Decrease must step down");

    // A VectorInput component takes the keys through its own command.
    (void)take(app.update([](Change& change) { change.focus("offset-x"); }));
    (void)send(KeyDown{Key::up});
    check(offset.read().text == "0.5" && accepted.read() == 12, "A VectorInput component must step its own draft");

    // A disabled command or field takes no step part press.
    for (bool authored : {false, true}) {
        (void)take(app.update([&](Change& change) {
            change.set(allowed, authored);
            change.set(disabled, authored);
        }));
        const auto before = adjusts.size();
        (void)send(PointerDown{{3}, increase}, CommandSource::pointer);
        (void)send(PointerUp{{3}, increase}, CommandSource::pointer);
        check(adjusts.size() == before && scale.read().text == "12" && app.focused() != "scale",
              "A disabled field's step part must not adjust it");
    }
}

// A ColorPicker's panel opens and closes through its trigger's command, focuses its area on opening and its trigger on
// closing, and requests colors through the area's and hue strip's commands with Change::color().
void color_picker_routing() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 320}, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto color = app.state("color", HsvColor{0, 0.5, 0.5});
    const auto open = app.state("open", false);
    const auto allowed = app.state("allowed", true);
    std::vector<HsvColor> requested;
    (void)app.command(
        Command("tint.toggle", "Toggle tint").run([&](Change& change) { change.set(open, !open.read()); }));
    const auto choose = [&](Change& change) {
        if (!change.color()) return;
        requested.push_back(*change.color());
        if (change.color()->value > 0.95) return change.fail("app_bright", "Keep the tint below full value.");
        change.set(color, *change.color());
    };
    (void)app.command(Command("tint.area", "Tint area").enabled(allowed).run(choose));
    (void)app.command(Command("tint.hue", "Tint hue").enabled(allowed).run(choose));
    (void)app.command(Command("app.other", "Other").action("other"));
    take(app.mount([&] {
        auto parts = ColorPicker("Tint", color.read(), {"tint.toggle", "tint.area", "tint.hue"},
                                 {.node = {.id = "tint"}, .open = open.read()});
        // Other sits above the trigger, so the panel opening below never covers it.
        return Column({Button("Other", "other").id("other"), std::move(parts.field), std::move(parts.panel)})
            .id("form")
            .gap(8);
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::keyboard) {
        return take(app.dispatch({at(), data}, source));
    };
    const auto press = [&](PointerId pointer, Point point) {
        return send(PointerDown{pointer, point}, CommandSource::pointer);
    };

    // A click on the trigger opens the panel through its command and focuses the area.
    (void)press({1}, center(app, "tint"));
    const auto opened = send(PointerUp{{1}, center(app, "tint")}, CommandSource::pointer);
    check(opened.executions.size() == 1 && open.read() && app.focused() == "tint-area",
          "Opening must run the trigger's command and focus the area");
    // Keys step the focused area; Tab moves to the hue strip.
    const auto right = send(KeyDown{Key::right});
    check(right.consumed && right.executions.size() == 1 && color.read() == HsvColor{0, 0.55, 0.5},
          "Right must request more saturation through the area's command");
    check(send(KeyDown{Key::tab}).consumed && app.focused() == "tint-hue" && open.read(),
          "Tab must move to the hue strip and keep the panel open");
    check(send(KeyDown{Key::end}).executions.size() == 1 && color.read().hue == 360, "End must select hue 360");
    // A press on the area focuses it, holds the pointer and requests the color under it until release.
    const auto area = box(app, "tint-area");
    const Point corner{area.origin.x + 1, area.origin.y + 1};
    const auto pressed = press({2}, corner);
    check(pressed.consumed && pressed.executions.size() == 1 && app.focused() == "tint-area" &&
              requested.back().value > 0.95 && pressed.executions.front().outcome.status == CommandOutcomeStatus::error,
          "A press must focus the area and request the color under it, which the command may refuse");
    const auto middle = center(app, "tint-area");
    check(send(PointerMove{{2}, middle}, CommandSource::pointer).executions.size() == 1 &&
              std::abs(color.read().value - 0.5) < 0.05,
          "A held move must follow the pointer");
    check(send(PointerUp{{2}, middle}, CommandSource::pointer).executions.empty() &&
              !send(PointerMove{{2}, corner}, CommandSource::pointer).consumed,
          "An unchanged release requests nothing, and the released pointer moves nothing");
    // Escape closes the panel through the trigger's command and focuses the trigger.
    const auto closed = send(KeyDown{Key::escape});
    check(closed.consumed && closed.executions.size() == 1 && !open.read() && app.focused() == "tint",
          "Escape must close the panel and focus the trigger");
    // Alt+Down opens it; Shift+Tab past the area closes it and continues from the trigger.
    check(send(KeyDown{Key::down, {.alt = true}}).executions.size() == 1 && open.read() && app.focused() == "tint-area",
          "Alt+Down on the trigger must open the panel");
    (void)send(FocusPrevious{});
    check(!open.read() && app.focused() != "tint-area" && app.focused() != "tint-hue",
          "Leaving the panel by focus must close it and move on");
    // A press outside an open panel closes it and goes no further.
    (void)take(app.update([&](Change& change) { change.set(open, true); }));
    const auto outside = press({3}, center(app, "other"));
    check(outside.consumed && !open.read() && !app.pressed({3}), "A press outside must close the panel");
    (void)send(PointerUp{{3}, center(app, "other")}, CommandSource::pointer);

    // A bound ColorPicker leaves the open state to its binding.
    Runtime other({.viewport = {320, 320}, .text = &text});
    auto bound = ColorPicker("Tint", bind(other.state("tint", HsvColor{})), bind(other.state("tint_open", false)),
                             {.node = {.id = "tint"}, .open = true});
    check(has(other.mount(Column({bound.field, bound.panel})).diagnostics, "binding_expanded", "/root/children/0"),
          "A bound ColorPicker that also sets open must be rejected");
}

// A SearchableComboBox's list opens and closes through its field's toggle command, keeps focus in the field, moves its
// active option through the active command with Change::active() and chooses through the option's command.
void searchable_combobox_routing() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 320}, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const std::vector<ComboBoxOption> all{
        {"brick", "Brick", "mat.brick"}, {"glass", "Glass", "mat.glass"}, {"wood", "Wood", "mat.wood"}};
    const auto query = app.state("query", take(make_text_edit_state(1, "")));
    const auto chosen = app.state("chosen", std::string("brick"));
    const auto open = app.state("open", false);
    const auto active = app.state("active", std::string());
    const auto shown = [&] { return search_options(all, query.read().text); };
    // The host makes the preferred option active while it is shown, else the first one.
    const auto activate = [&](Change& change, std::string preferred) {
        change.set(active, active_option(shown(), preferred).value_or(""));
    };
    (void)app.command(Command("mat.search", "Search").run([&](Change& change) {
        if (const auto* edited = change.edited()) {
            change.set(query, *edited);
            change.set(open, true);
            change.set(active, active_option(search_options(all, edited->text)).value_or(""));
        }
    }));
    (void)app.command(Command("mat.toggle", "Toggle").run([&](Change& change) {
        change.set(open, !open.read());
        activate(change, chosen.read());
    }));
    (void)app.command(Command("mat.active", "Highlight").run([&](Change& change) {
        if (change.active()) change.set(active, *change.active());
    }));
    for (const auto& option : all)
        (void)app.command(Command(option.action, option.label).run([&, key = option.key](Change& change) {
            change.set(chosen, key);
            change.set(open, false);
        }));
    (void)app.command(Command("app.other", "Other").action("other"));
    take(app.mount([&] {
        const auto highlighted = open.read() && !active.read().empty() ? std::optional(active.read()) : std::nullopt;
        auto parts = SearchableComboBox("Material", query.read(), chosen.read(), shown(),
                                        {"mat.search", "mat.toggle", "mat.active"},
                                        {.node = {.id = "mat"}, .open = open.read(), .active = highlighted});
        // The button comes first, so the list below the field leaves it uncovered.
        return Column({Button("Other", "other").id("other"), std::move(parts.field), std::move(parts.list)})
            .id("form")
            .gap(8);
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::keyboard) {
        return take(app.dispatch({at(), data}, source));
    };
    const auto command = [](const RuntimeUpdate& update, std::size_t index = 0) {
        return update.executions.size() > index ? update.executions[index].invocation.command : std::string();
    };

    // Down on the focused field opens the list through the expand action; focus stays in the field.
    (void)send(FocusNext{});
    (void)send(FocusNext{});
    const auto opened = send(KeyDown{Key::down});
    check(opened.consumed && command(opened) == "mat.toggle" && open.read() && active.read() == "brick" &&
              app.focused() == "mat",
          "Down must open the list through the toggle command and keep focus in the field");
    // Up and Down request the active command with the option to make active, without wrapping.
    const auto down = send(KeyDown{Key::down});
    check(down.consumed && command(down) == "mat.active" && active.read() == "glass" && chosen.read() == "brick" &&
              app.focused() == "mat",
          "Down must request the next option through the active command");
    (void)send(KeyDown{Key::down});
    check(send(KeyDown{Key::down}).executions.empty() && active.read() == "wood", "Down must stop at the last option");
    // Enter chooses the active option through its own command.
    const auto chose = send(KeyDown{Key::enter});
    check(chose.consumed && command(chose) == "mat.wood" && chosen.read() == "wood" && !open.read() &&
              app.focused() == "mat",
          "Enter must run the active option's command");
    // Typing stays text editing; the host opens the list at its first match.
    const auto typed = send(kumihimo::TextInput{"gl"});
    check(command(typed) == "mat.search" && open.read() && active.read() == "glass" && query.read().text == "gl",
          "Typing must edit the query through its command");
    // Escape closes the list through the collapse action and goes no further.
    const auto escaped = send(KeyDown{Key::escape});
    check(escaped.consumed && command(escaped) == "mat.toggle" && !open.read() && app.focused() == "mat",
          "Escape must close the list through the toggle command");
    // Hover makes an option active; a click chooses it.
    (void)take(app.update([&](Change& change) {
        auto cleared = query.read();
        cleared.text.clear();
        cleared.anchor = cleared.caret = 0;
        ++cleared.revision;
        change.set(query, std::move(cleared));
        change.set(open, true);
        change.set(active, std::string("wood"));
    }));
    const auto glass = center(app, "mat-option-glass");
    const auto hovered = send(PointerMove{{1}, glass}, CommandSource::pointer);
    check(command(hovered) == "mat.active" && hovered.executions.front().invocation.source == CommandSource::pointer &&
              active.read() == "glass",
          "Hover must request the hovered option through the active command");
    (void)send(PointerDown{{1}, glass}, CommandSource::pointer);
    const auto clicked = send(PointerUp{{1}, glass}, CommandSource::pointer);
    check(command(clicked) == "mat.glass" && chosen.read() == "glass" && !open.read(),
          "A click on an option must choose it");
    // A press on the arrow opens the list; a press outside closes it without reaching what it presses.
    const auto arrow = center(app, "mat-arrow");
    check(command(send(PointerDown{{2}, arrow}, CommandSource::pointer)) == "mat.toggle" && open.read() &&
              app.focused() == "mat",
          "A press on the arrow must open the list");
    (void)send(PointerUp{{2}, arrow}, CommandSource::pointer);
    const auto outside = send(PointerDown{{3}, center(app, "other")}, CommandSource::pointer);
    check(outside.consumed && command(outside) == "mat.toggle" && outside.executions.size() == 1 && !open.read() &&
              !app.pressed({3}),
          "A press outside must close the list without pressing through");
    (void)send(PointerUp{{3}, center(app, "other")}, CommandSource::pointer);
    // Shift+Tab closes the list and moves on from the field.
    (void)send(KeyDown{Key::down, {.alt = true}});
    check(open.read(), "Alt+Down must open the list");
    const auto left = send(FocusPrevious{});
    check(command(left) == "mat.toggle" && !open.read() && app.focused() == "other",
          "FocusPrevious must close the list and move focus on from the field");

    // A presentation whose active command is not registered is rejected.
    PlaceholderTextShaper other_text;
    Runtime bare({.viewport = {320, 320}, .text = &other_text});
    const auto bare_query = bare.state("query", take(make_text_edit_state(1, "")));
    (void)bare.command(Command("mat.search", "Search"));
    (void)bare.command(Command("mat.toggle", "Toggle"));
    for (const auto& option : all) (void)bare.command(Command(option.action, option.label));
    auto parts = SearchableComboBox("Material", bare_query.read(), std::nullopt, all,
                                    {"mat.search", "mat.toggle", "mat.missing"}, {.node = {.id = "mat"}});
    const auto mounted = bare.mount(Column({std::move(parts.field), std::move(parts.list)}).id("form"));
    check(!mounted && std::any_of(mounted.diagnostics.begin(), mounted.diagnostics.end(),
                                  [](const Diagnostic& diagnostic) {
                                      return diagnostic.code == "runtime_searchable_combobox";
                                  }),
          "An unregistered active command must reject the presentation");
}

// A Menu and a ContextMenu with a close action open, close and focus through the runtime: closing requests the close
// command, a secondary press or Shift+F10 requests the ContextMenu's open command with Change::position(), and items
// stay on the ordinary command path.
void menu_routing() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 320}, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    // 0 closed, 1 the Menu, 2 the ContextMenu.
    const auto open = app.state("open", 0);
    const auto position = app.state("position", Point{});
    const auto gone = app.state("gone", false);
    std::vector<std::string> controls;
    (void)app.command(Command("menu.open", "Open").run([&](Change& change) { change.set(open, 1); }));
    (void)app.command(Command("menu.close", "Close").run([&](Change& change) {
        controls.push_back(change.control());
        change.set(open, 0);
    }));
    (void)app.command(Command("menu.context", "Open here").run([&](Change& change) {
        if (!change.position()) return;
        change.set(open, 2);
        change.set(position, *change.position());
    }));
    int chosen = 0;
    (void)app.command(Command("item.one", "One").run([&](Change& change) {
        ++chosen;
        change.set(open, 0);
    }));
    (void)app.command(Command("item.two", "Two"));
    (void)app.command(Command("app.other", "Other").action("other"));
    const std::vector<MenuItem> items{{"one", "One", "item.one"}, {"two", "Two", "item.two"}};
    take(app.mount([&] {
        std::vector<Element> children{Button("Open", "menu.open").id("opener"), Button("Other", "other").id("other")};
        if (!gone.read()) children.push_back(Button("Asset", "other").id("asset"));
        children.push_back(Menu("Commands", "opener", items, {.node = {.id = "menu"}, .open = open.read() == 1},
                                {.close = "menu.close"}));
        children.push_back(ContextMenu("Commands", "asset", position.read(), items,
                                       {.node = {.id = "context"}, .open = open.read() == 2},
                                       {.close = "menu.close", .open = "menu.context"}));
        return Column(std::move(children)).id("form").gap(8);
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::keyboard) {
        return take(app.dispatch({at(), data}, source));
    };
    const auto click = [&](std::string_view id, PointerButton button = PointerButton::primary) {
        const auto point = center(app, id);
        auto pressed = send(PointerDown{{1}, point, button}, CommandSource::pointer);
        (void)send(PointerUp{{1}, point, button}, CommandSource::pointer);
        return pressed;
    };
    const auto command = [](const RuntimeUpdate& update) {
        return update.executions.empty() ? std::string() : update.executions.front().invocation.command;
    };

    // The anchor's command opens the Menu, which focuses its first item; hovering another focuses it.
    (void)click("opener");
    check(open.read() == 1 && app.focused() == "menu-item-one", "An opened Menu must focus its first item");
    (void)send(PointerMove{{1}, center(app, "menu-item-two")}, CommandSource::pointer);
    check(app.focused() == "menu-item-two", "Hovering an item must focus it");
    // Escape requests the close command and returns focus to the anchor.
    const auto escaped = send(KeyDown{Key::escape});
    check(escaped.consumed && command(escaped) == "menu.close" && open.read() == 0 && app.focused() == "opener" &&
              controls.back() == "menu",
          "Escape must close the Menu through its close command and focus the anchor");
    // A press outside closes it without pressing what it lands on.
    (void)click("opener");
    const auto outside = send(PointerDown{{2}, center(app, "other")}, CommandSource::pointer);
    check(outside.consumed && command(outside) == "menu.close" && open.read() == 0 && !app.pressed({2}),
          "A press outside must close the Menu and go no further");
    (void)send(PointerUp{{2}, center(app, "other")}, CommandSource::pointer);
    // FocusNext closes it and moves on from the anchor.
    (void)click("opener");
    const auto next = send(FocusNext{});
    check(command(next) == "menu.close" && open.read() == 0 && app.focused() == "other",
          "FocusNext must close the Menu and move on from its anchor");
    // A secondary press on the target opens the ContextMenu at the press.
    const auto asset = center(app, "asset");
    const auto secondary = click("asset", PointerButton::secondary);
    check(secondary.consumed && command(secondary) == "menu.context" && open.read() == 2 && position.read() == asset &&
              app.focused() == "context-item-one",
          "A secondary press must open the ContextMenu at the press through its open command");
    // Activating an item runs its own command, which closes the menu.
    const auto activated = send(Activate{});
    check(command(activated) == "item.one" && chosen == 1 && open.read() == 0, "An item must run its own command");
    // Shift+F10 on the focused target opens it below the target.
    (void)take(app.update([&](Change& change) { change.focus("asset"); }));
    const auto keyed = send(KeyDown{Key::f10, {.shift = true}});
    const auto target = box(app, "asset");
    check(keyed.consumed && open.read() == 2 &&
              position.read() == Point{target.origin.x, target.origin.y + target.size.height},
          "Shift+F10 must open the ContextMenu below its target");
    // A ContextMenu whose target leaves closes through its close command before the call returns.
    const auto left = take(app.update([&](Change& change) { change.set(gone, true); }));
    check(open.read() == 0 && left.executions.size() == 1 && command(left) == "menu.close" &&
              controls.back() == "context",
          "A menu whose anchor leaves must close through its close command");

    // A Menu cannot have an open action, and menu commands must be registered.
    PlaceholderTextShaper other_text;
    Runtime bare({.viewport = {320, 320}, .text = &other_text});
    (void)bare.command(Command("item.one", "One"));
    (void)bare.command(Command("item.two", "Two"));
    const auto code_of = [](const auto& result, std::string_view code) {
        return std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                           [&](const Diagnostic& diagnostic) { return diagnostic.code == code; });
    };
    const auto unregistered =
        bare.mount(Column({Button("Open", "item.two").id("opener"),
                           Menu("Commands", "opener", items, {.node = {.id = "menu"}}, {.close = "menu.missing"})})
                       .id("form"));
    check(!unregistered && code_of(unregistered, "runtime_menu"), "An unregistered close command must reject");
    const auto opened = bare.mount(
        Column({Button("Open", "item.two").id("opener"),
                Menu("Commands", "opener", items, {.node = {.id = "menu"}}, {.close = "item.two", .open = "item.one"})})
            .id("form"));
    check(!opened && code_of(opened, "menu_actions"), "A Menu with an open action must reject");
}

// A MenuBar's triggers and submenu items open, switch and close its menus through their own commands, closing requests
// the open trigger's command, and focus follows the bar: the first item on opening, the origin or trigger on closing.
void menu_bar_routing() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {360, 320}, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto open = app.state("open", std::string());
    const auto submenu = app.state("submenu", std::string());
    for (const auto* key : {"file", "edit"})
        (void)app.command(Command(std::string("bar.") + key, key).run([&, key = std::string(key)](Change& change) {
            change.set(open, open.read() == key ? std::string() : key);
            change.set(submenu, std::string());
        }));
    (void)app.command(Command("sub.recent", "Recent").run([&](Change& change) {
        change.set(open, std::string("file"));
        change.set(submenu, submenu.read() == "recent" ? std::string() : std::string("recent"));
    }));
    int ran = 0;
    for (const auto* id : {"item.new", "item.first", "item.undo"})
        (void)app.command(Command(id, id).run([&](Change& change) {
            ++ran;
            change.set(open, std::string());
            change.set(submenu, std::string());
        }));
    (void)app.command(Command("app.other", "Other").action("other"));
    take(app.mount([&] {
        auto bar = MenuBar("Application menu",
                           {{"file",
                             "File",
                             "bar.file",
                             {{"new", "New", "item.new"},
                              {"recent", "Recent", "sub.recent", false, {{"first", "First", "item.first"}}}}},
                            {"edit", "Edit", "bar.edit", {{"undo", "Undo", "item.undo"}}}},
                           {.node = {.id = "bar"},
                            .open = open.read().empty() ? std::nullopt : std::optional(open.read()),
                            .submenus = submenu.read().empty() ? std::vector<std::string>{}
                                                               : std::vector<std::string>{submenu.read()}});
        std::vector<Element> children{std::move(bar.bar), Button("Other", "other").id("other")};
        for (auto& menu : bar.menus) children.push_back(std::move(menu));
        return Column(std::move(children)).id("form").gap(8);
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::keyboard) {
        return take(app.dispatch({at(), data}, source));
    };
    const auto click = [&](std::string_view id) {
        const auto point = center(app, id);
        auto pressed = send(PointerDown{{1}, point}, CommandSource::pointer);
        auto released = send(PointerUp{{1}, point}, CommandSource::pointer);
        return std::pair{std::move(pressed), std::move(released)};
    };
    const auto commands = [](const RuntimeUpdate& update) {
        std::vector<std::string> ids;
        for (const auto& execution : update.executions) ids.push_back(execution.invocation.command);
        return ids;
    };
    using Ids = std::vector<std::string>;

    // F10 enters the bar from the focused control; Down opens the focused trigger's menu at its first item.
    (void)take(app.update([&](Change& change) { change.focus("other"); }));
    const auto entered = send(KeyDown{Key::f10});
    check(entered.consumed && entered.executions.empty() && app.focused() == "bar-file",
          "F10 must focus the first trigger");
    const auto opened = send(KeyDown{Key::down});
    check(commands(opened) == Ids{"bar.file"} && open.read() == "file" && app.focused() == "bar-file-menu-item-new",
          "Down must open the trigger's menu through its command and focus its first item");
    // Right on a submenu item opens its submenu through the item's command.
    (void)send(Navigate{Direction::down});
    check(app.focused() == "bar-file-menu-item-recent", "Down must reach the submenu item");
    const auto nested = send(KeyDown{Key::right});
    check(commands(nested) == Ids{"sub.recent"} && submenu.read() == "recent" &&
              app.focused() == "bar-file-menu-item-recent-menu-item-first",
          "Right must open the submenu through its item's command and focus its first item");
    const auto back = send(KeyDown{Key::left});
    check(commands(back) == Ids{"sub.recent"} && submenu.read().empty() && app.focused() == "bar-file-menu-item-recent",
          "Left must close the submenu through its item's command");
    // Right on an ordinary item switches to the next menu.
    (void)send(Navigate{Direction::up});
    const auto switched = send(KeyDown{Key::right});
    check(commands(switched) == Ids{"bar.edit"} && open.read() == "edit" && app.focused() == "bar-edit-menu-item-undo",
          "Right must switch to the next menu through its trigger's command");
    // Escape closes it through the open trigger's command and focuses that trigger.
    const auto escaped = send(KeyDown{Key::escape});
    check(escaped.consumed && commands(escaped) == Ids{"bar.edit"} && open.read().empty() &&
              app.focused() == "bar-edit",
          "Escape must close the menu through its trigger's command");
    // F10 leaves the bar for the control focused before it was entered.
    (void)send(KeyDown{Key::f10});
    check(app.focused() == "other", "F10 must return to the origin");
    // A trigger click opens its menu; an item click runs its command, and focus returns to the origin.
    (void)click("bar-file");
    check(open.read() == "file" && app.focused() == "bar-file-menu-item-new", "A trigger click must open its menu");
    (void)click("bar-file-menu-item-new");
    check(ran == 1 && open.read().empty() && app.focused() == "other", "An item click must run its command");
    // A press outside closes the menu without pressing what it lands on.
    (void)click("bar-edit");
    const auto outside = send(PointerDown{{2}, center(app, "other")}, CommandSource::pointer);
    check(outside.consumed && commands(outside) == Ids{"bar.edit"} && open.read().empty() && !app.pressed({2}),
          "A press outside must close the menu through its trigger's command and go no further");
    (void)send(PointerUp{{2}, center(app, "other")}, CommandSource::pointer);
    // Tab closes the menu and moves on past the bar, one Tab stop.
    (void)click("bar-file");
    const auto tabbed = send(FocusNext{});
    check(commands(tabbed) == Ids{"bar.file"} && open.read().empty() && app.focused() == "other",
          "FocusNext must close the menu and move on past the bar");
}

// With several MenuBars, F10 enters the first in document order that can take it, whatever their IDs, and leaves the bar
// or menu that has the focus for the control focused before any bar.
void several_menu_bars() {
    for (const auto& [window, camera] : {std::pair<std::string, std::string>{"a", "z"}, {"z", "a"}}) {
        PlaceholderTextShaper text;
        Runtime app({.viewport = {360, 320}, .text = &text});
        std::int64_t tick = 0;
        const auto open = app.state("open", std::string());
        const auto locked = app.state("locked", false);
        for (const auto& id : {window, camera})
            (void)app.command(Command("open." + id, "Open").run([&, id = id](Change& change) {
                change.set(open, open.read() == id ? std::string() : id);
            }));
        (void)app.command(Command("item.run", "Run").run([](Change&) {}));
        (void)app.command(Command("app.other", "Other").action("other"));
        take(app.mount([&] {
            std::vector<Element> children, menus;
            for (const auto& id : {window, camera}) {
                auto bar = MenuBar(
                    "Menus " + id,
                    {{"m", "Menu", "open." + id, {{"run", "Run", "item.run"}}, id == window && locked.read()}},
                    {.node = {.id = id}, .open = open.read() == id ? std::optional<std::string>("m") : std::nullopt});
                children.push_back(std::move(bar.bar));
                for (auto& menu : bar.menus) menus.push_back(std::move(menu));
            }
            children.push_back(Button("Other", "other").id("other"));
            for (auto& menu : menus) children.push_back(std::move(menu));
            return Column(std::move(children)).id("form").gap(8);
        }));
        const auto send = [&](auto data) {
            return take(app.dispatch({std::chrono::microseconds{++tick}, data}, CommandSource::keyboard));
        };
        const auto focus = [&](const std::string& id) {
            (void)take(app.update([&](Change& change) { change.focus(id); }));
        };
        (void)send(KeyDown{Key::f10});
        check(app.focused() == window + "-m", "F10 must enter the first bar in document order whatever its ID");
        focus("other");
        (void)send(KeyDown{Key::f10});
        check(app.focused() == window + "-m", "F10 must enter the first bar from a control");
        (void)send(KeyDown{Key::f10});
        check(app.focused() == "other", "A second F10 must return to the control, not enter the other bar");
        // Tab moves between the bars, which are no place to return to.
        (void)send(KeyDown{Key::f10});
        (void)send(FocusNext{});
        check(app.focused() == camera + "-m", "Tab must reach the second bar");
        (void)send(FocusPrevious{});
        (void)send(FocusNext{});
        (void)send(KeyDown{Key::f10});
        check(app.focused() == "other", "F10 must leave the second bar for the control focused before the bars");
        // From the second bar's open menu, F10 closes that menu and enters no bar.
        focus(camera + "-m");
        (void)send(KeyDown{Key::down});
        check(open.read() == camera, "Down must open the second bar's menu");
        const auto closed = send(KeyDown{Key::f10});
        check(closed.consumed && open.read().empty() && app.focused() == "other",
              "F10 must close the open menu and return to the control");
        // A bar whose triggers are all disabled is passed over.
        (void)take(app.update([&](Change& change) { change.set(locked, true); }));
        (void)send(KeyDown{Key::f10});
        check(app.focused() == camera + "-m", "F10 must enter the first bar that has an enabled trigger");
    }
}

// Rows do not nest in the document, so a virtual tree shows, reveals, selects and expands items far below the document's
// depth limit, and a disabled item still disables everything below it.
void deep_virtual_tree() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {300, 200}, .text = &text});
    const auto open = app.state("open", false);
    const auto locked = app.state("locked", false);
    const auto chosen = app.state("chosen", std::string());
    (void)app.command(Command("item.toggle", "Toggle").run([&](Change& change) { change.set(open, !open.read()); }));
    (void)app.command(Command("item.select", "Select").run([&](Change& change) {
        change.set(chosen, change.control().substr(std::string_view("scene-item-").size()));
    }));
    const int levels = 200;
    take(app.mount([&] {
        TreeItem item{.key = "leaf", .label = "Leaf", .action = "item.select"};
        for (int i = levels - 1; i > 0; --i) {
            TreeItem parent{.key = "l" + std::to_string(i),
                            .label = "Level " + std::to_string(i),
                            .action = "item.select",
                            .toggle_action = "item.toggle",
                            .expanded = i < levels - 1 || open.read()};
            parent.disabled = i == 100 && locked.read();
            parent.children.push_back(std::move(item));
            item = std::move(parent);
        }
        return Column({TreeView("Scene", chosen.read().empty() ? std::nullopt : std::optional(chosen.read()), {item},
                                {.node = {.id = "scene", .style = {.height = Dimension::points(160)}},
                                 .virtual_rows = VirtualRows{.layout = app.virtual_layout("scene")}})})
            .id("form");
    }));
    const auto deepest = "scene-item-l" + std::to_string(levels - 1);
    const auto shown = [&](const std::string& id) {
        const auto target = resolve_target(app.inspection(), AuthorIdTarget{id});
        if (!target) return false;
        const auto& geometry = app.inspection().elements[target.value->index].geometry;
        return geometry && geometry->clip && geometry->border_box.origin.y >= geometry->clip->origin.y &&
               geometry->border_box.origin.y < geometry->clip->origin.y + geometry->clip->size.height;
    };
    const auto reveal = [&](const std::string& key) {
        (void)take(app.update([&](Change& change) {
            change.reveal_item("scene", key);
            change.focus("scene-item-" + key);
        }));
    };
    reveal("l" + std::to_string(levels - 1));
    check(app.focused() == deepest && shown(deepest), "A virtual tree must scroll to an item 199 levels deep");
    (void)take(app.dispatch({std::chrono::microseconds{1}, Navigate{Direction::right}}, CommandSource::keyboard));
    check(open.read(), "Right must expand the deep item");
    reveal("leaf");
    (void)take(app.dispatch({std::chrono::microseconds{2}, Activate{}}, CommandSource::keyboard));
    check(chosen.read() == "leaf", "An item 200 levels deep must be selectable");
    const auto semantics = app.inspection().semantics;
    const auto at =
        std::ranges::find(semantics.nodes, std::optional<std::string>("scene-item-leaf"), &SemanticNode::id);
    check(at != semantics.nodes.end() && at->enabled, "The deep item must have a semantic entry");
    int level = 0;
    for (auto entry = std::uint32_t(at - semantics.nodes.begin());
         semantics.nodes[entry].role == SemanticRole::tree_item; entry = semantics.nodes[entry].parent)
        ++level;
    check(level == levels, "Semantics must keep the item's level");
    (void)take(app.update([&](Change& change) { change.set(locked, true); }));
    const auto disabled = app.inspection().semantics;
    for (const auto& entry : disabled.nodes)
        if (entry.role == SemanticRole::tree_item)
            check(entry.enabled == (entry.id->starts_with("scene-item-l") && *entry.id != "scene-item-leaf" &&
                                    std::stoi(entry.id->substr(12)) < 100),
                  "A disabled item must disable every item below it and none above");
}

// An open CommandPalette with actions is a Modal the runtime routes: it focuses its search box and returns focus to
// the opener, Up/Down request its active command with the next row, wrapping, Enter runs the active row while it is
// enabled, and Escape requests its close command.
void command_palette_routing() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {360, 360}, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto open = app.state("open", false);
    const auto query = app.state("query", take(make_text_edit_state(1, "")));
    const auto active = app.state("active", std::string("one"));
    std::vector<std::string> controls;
    (void)app.command(Command("palette.search", "Search").run([&](Change& change) {
        if (const auto* edited = change.edited()) change.set(query, *edited);
    }));
    (void)app.command(Command("palette.close", "Close").run([&](Change& change) {
        controls.push_back(change.control());
        change.set(open, false);
    }));
    (void)app.command(Command("palette.active", "Highlight").run([&](Change& change) {
        if (change.active()) change.set(active, *change.active());
    }));
    int ran = 0, opened = 0;
    (void)app.command(Command("cmd.one", "One").run([&](Change& change) {
        ++ran;
        change.set(open, false);
    }));
    (void)app.command(Command("cmd.two", "Two").enabled(app.state("two", false)));
    (void)app.command(Command("cmd.three", "Three").run([&](Change& change) {
        ++ran;
        change.set(open, false);
    }));
    (void)app.command(Command("app.open", "Open").action("opener").run([&](Change&) { ++opened; }));
    take(app.mount([&] {
        std::vector<CommandPaletteItem> items{{"one", "One", "", "", "cmd.one"},
                                              {"two", "Two", "", "", "cmd.two", true},
                                              {"three", "Three", "", "", "cmd.three"}};
        return Column({Button("Opener", "opener").id("opener"),
                       CommandPalette("Commands", query.read(), "palette.search", std::move(items), active.read(),
                                      {.node = {.id = "palette"},
                                       .open = open.read(),
                                       .actions = {.close = "palette.close", .active = "palette.active"}})})
            .id("form");
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::keyboard) {
        return take(app.dispatch({at(), data}, source));
    };
    const auto command = [](const RuntimeUpdate& update) {
        return update.executions.empty() ? std::string() : update.executions.front().invocation.command;
    };
    const auto show = [&] {
        (void)take(app.update([&](Change& change) {
            change.set(open, true);
            change.set(active, std::string("one"));
        }));
    };

    // Opening focuses the search box; the background takes no input.
    (void)take(app.update([&](Change& change) { change.focus("opener"); }));
    show();
    check(app.focused() == "palette-search", "An opened palette must focus its search box");
    const auto opener = center(app, "opener");
    (void)send(PointerDown{{1}, opener}, CommandSource::pointer);
    (void)send(PointerUp{{1}, opener}, CommandSource::pointer);
    check(opened == 0 && app.focused() == "palette-search", "The background must take no input");
    // Up and Down request the active command with the neighboring row, wrapping, disabled rows included.
    const auto down = send(KeyDown{Key::down});
    check(down.consumed && command(down) == "palette.active" && active.read() == "two" && controls.empty(),
          "Down must request the next row through the active command");
    // Enter on a disabled row runs nothing.
    const auto refused = send(KeyDown{Key::enter});
    check(refused.consumed && refused.executions.empty() && open.read(), "Enter must not run a disabled row");
    (void)send(KeyDown{Key::down});
    (void)send(Navigate{Direction::down});
    check(active.read() == "one", "Down must wrap to the first row");
    (void)send(KeyDown{Key::up});
    check(active.read() == "three", "Up must wrap to the last row");
    // Enter runs the active row's command, which closes the palette; focus returns to the opener.
    const auto entered = send(KeyDown{Key::enter});
    check(command(entered) == "cmd.three" && ran == 1 && !open.read() && app.focused() == "opener",
          "Enter must run the active row and closing must return focus to the opener");
    // Escape requests the close command.
    show();
    const auto escaped = send(KeyDown{Key::escape});
    check(escaped.consumed && command(escaped) == "palette.close" && controls.back() == "palette" && !open.read() &&
              app.focused() == "opener",
          "Escape must close the palette through its close command");
    // Typing stays text input in the search box.
    show();
    check(command(send(kumihimo::TextInput{"t"})) == "palette.search" && query.read().text == "t",
          "Typing must edit the query");

    // Both actions are needed, and both commands must be registered.
    PlaceholderTextShaper other_text;
    Runtime bare({.viewport = {360, 360}, .text = &other_text});
    const auto bare_query = bare.state("query", take(make_text_edit_state(1, "")));
    (void)bare.command(Command("palette.search", "Search"));
    (void)bare.command(Command("palette.close", "Close"));
    const auto code_of = [](const auto& result, std::string_view code) {
        return std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                           [&](const Diagnostic& diagnostic) { return diagnostic.code == code; });
    };
    const auto rooted = [&](CommandPaletteActions actions) {
        return Column({Button("Opener", "palette.close").id("opener"),
                       CommandPalette("Commands", bare_query.read(), "palette.search", {}, std::nullopt,
                                      {.node = {.id = "palette"}, .actions = std::move(actions)})})
            .id("form");
    };
    const auto half = bare.mount(rooted({.close = "palette.close"}));
    check(!half && code_of(half, "palette_actions"), "A palette with one action must reject");
    const auto unregistered = bare.mount(rooted({.close = "palette.close", .active = "palette.missing"}));
    check(!unregistered && code_of(unregistered, "runtime_palette"), "An unregistered palette command must reject");
}

// A Modal or Dialog with a close command is routed by the runtime: it takes focus, keeps the background from input,
// closes through that command and returns focus to its opener, whether it stays composed while closed or not.
void modal_routing(bool kept) {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {360, 360}, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto open = app.state("open", false);
    const auto hidden = app.state("hidden", false);
    const auto may_close = app.state("may_close", true);
    const auto retry = app.state("retry", true);
    const auto level = app.state("level", 5);
    std::vector<std::string> closed;
    int opened = 0, quit = 0;
    const auto ask = take(app.command(Command("game.ask_quit", "Quit").run([&](Change& change) {
        ++opened;
        change.set(open, true);
    })));
    const auto cancel = take(app.command(Command("game.stay", "Stay").enabled(may_close).run([&](Change& change) {
        closed.push_back(change.control());
        change.set(open, false);
    })));
    const auto confirm = take(app.command(Command("game.quit", "Quit to title").run([&](Change& change) {
        ++quit;
        change.set(open, false);
    })));
    take(app.mount([&] {
        std::vector<Element> root{Button("Resume", ask).id("resume"), Button("Quit", ask).id("quit")};
        if (kept || open.read()) {
            std::vector<Element> content{Button("Stay", cancel).id("stay"),
                                         Button("Quit to title", confirm).id("leave"),
                                         Slider("Level", bind(level), {0, 10, 1}).id("level")};
            if (retry.read()) content.push_back(Button("Retry", confirm).id("retry"));
            root.push_back(Column({Dialog("Quit to title?", std::move(content),
                                          {.node = {.id = "confirm"}, .open = open.read(), .close = cancel.id()})})
                               .id("owner")
                               .style({.display = hidden.read() ? Display::none : Display::flex}));
        }
        return Column(std::move(root)).id("form");
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::gamepad) {
        return take(app.dispatch({at(), data}, source));
    };
    const auto show = [&] {
        (void)take(app.update([&](Change& change) { change.focus("quit"); }));
        (void)send(Activate{});
        check(open.read() && app.focused() == "stay", "An opened Dialog must focus its first control");
    };

    // By gamepad alone: open, move inside, cancel, open again and confirm.
    show();
    const auto background = center(app, "resume");
    const int asked = opened;
    (void)send(PointerDown{{1}, background}, CommandSource::pointer);
    (void)send(PointerUp{{1}, background}, CommandSource::pointer);
    check(opened == asked && app.focused() == "stay", "The background must take no input");
    (void)send(FocusPrevious{});
    check(app.focused() == "retry", "Focus must wrap inside the Dialog");
    const auto cancelled = send(Cancel{});
    check(cancelled.consumed && cancelled.executions.size() == 1 && closed == std::vector<std::string>{"confirm"} &&
              !open.read() && app.focused() == "quit",
          "Cancel must request the close command once and return focus to the opener");
    show();
    (void)send(Navigate{Direction::down});
    check(app.focused() == "leave", "Navigate must move inside the Dialog");
    (void)send(Activate{});
    check(quit == 1 && !open.read() && app.focused() == "quit", "Confirming must close and return focus");
    check(!send(Cancel{}).consumed && closed.size() == 1, "A closed Dialog must leave Cancel alone");

    // Focus stays inside when the focused control leaves the open Dialog.
    show();
    (void)take(app.update([&](Change& change) { change.focus("retry"); }));
    (void)take(app.update([&](Change& change) { change.set(retry, false); }));
    check(app.focused() == "level", "Focus must recover beside the control that left");
    // Escape ends a drag inside the Dialog first, then closes it.
    const auto track = center(app, "level-track");
    (void)send(PointerDown{{1}, track}, CommandSource::pointer);
    check(send(KeyDown{Key::escape}, CommandSource::keyboard).consumed && open.read(),
          "Escape must end the drag and leave the Dialog open");
    (void)send(PointerUp{{1}, track}, CommandSource::pointer);
    // A close command that is disabled keeps it open; a held press then activates nothing.
    (void)take(app.update([&](Change& change) { change.set(may_close, false); }));
    const auto leave = center(app, "leave");
    (void)send(PointerDown{{1}, leave}, CommandSource::pointer);
    const auto refused = send(KeyDown{Key::escape}, CommandSource::keyboard);
    (void)send(PointerUp{{1}, leave}, CommandSource::pointer);
    check(refused.consumed && open.read() && quit == 1 && closed.size() == 1,
          "A disabled close command must keep the Dialog open and end the press");
    (void)take(app.update([&](Change& change) { change.set(may_close, true); }));
    check(send(KeyDown{Key::escape}, CommandSource::keyboard).consumed && !open.read() && app.focused() == "quit",
          "Escape must close the Dialog");

    // An owner that is hidden closes the open Dialog through its command.
    show();
    const auto count = closed.size();
    (void)take(app.update([&](Change& change) { change.set(hidden, true); }));
    check(!open.read() && closed.size() == count + 1 && app.focused() == "quit",
          "A Dialog whose owner is hidden must close");
}

// A confirmation opens above a pause menu by gamepad alone: Cancel closes one at a time, each returning focus to its
// opener, a confirmed quit closes both, and the recording plays back to the same end.
void stacked_modal_routing(bool kept) {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {360, 360}, .text = &text});
    std::int64_t tick = 0;
    const auto paused = app.state("paused", false);
    const auto asking = app.state("asking", false);
    std::vector<std::string> closed;
    const auto set = [&](const char* id, const char* label, Signal<bool> state, bool value) {
        return take(app.command(Command(id, label).run([&closed, state, value](Change& change) {
            if (!value) closed.push_back(change.control());
            change.set(state, value);
        })));
    };
    const auto pause = set("game.pause", "Pause", paused, true), resume = set("game.resume", "Resume", paused, false);
    const auto ask = set("game.ask", "Quit", asking, true), stay = set("game.stay", "Stay", asking, false);
    const auto quit = take(app.command(Command("game.quit", "Quit to title").run([&](Change& change) {
        change.set(paused, false);
        change.set(asking, false);
    })));
    take(app.mount([&] {
        // The confirmation is declared first in the menu, and still stacks above it.
        std::vector<Element> menu;
        if (kept || asking.read())
            menu.push_back(Dialog("Quit to title?", {Button("Stay", stay).id("stay"), Button("Quit", quit).id("leave")},
                                  {.node = {.id = "confirm"}, .open = asking.read(), .close = stay.id()}));
        menu.push_back(Button("Resume", resume).id("resume"));
        menu.push_back(Button("Quit", ask).id("quit"));
        std::vector<Element> root{Button("Options", pause).id("options"), Button("Pause", pause).id("pause")};
        if (kept || paused.read())
            root.push_back(Dialog("Paused", std::move(menu),
                                  {.node = {.id = "menu"}, .open = paused.read(), .close = resume.id()}));
        return Column(std::move(root)).id("game");
    }));
    const auto send = [&](auto data) {
        return take(app.dispatch({std::chrono::microseconds{++tick}, data}, CommandSource::gamepad));
    };
    const auto open_both = [&] {
        (void)send(Activate{});
        check(app.focused() == "resume", "The pause menu must focus its first control");
        (void)send(Navigate{Direction::down});
        (void)send(Activate{});
        check(asking.read() && paused.read() && app.focused() == "stay" && closed.empty(),
              "The confirmation must open above the pause menu and take focus");
    };
    (void)take(app.update([&](Change& change) { change.focus("pause"); }));
    check(app.record().empty(), "Recording must start");
    open_both();
    (void)send(FocusPrevious{});
    check(app.focused() == "leave", "Focus must stay inside the confirmation");
    check(send(Cancel{}).consumed && !asking.read() && paused.read() && app.focused() == "quit",
          "Cancel must close the confirmation alone and return to its opener");
    check(send(Cancel{}).consumed && !paused.read() && app.focused() == "pause" &&
              closed == std::vector<std::string>{"confirm", "menu"},
          "Cancel must then close the pause menu and return to its opener");
    closed.clear();
    open_both();
    (void)send(FocusNext{});
    (void)send(Activate{});
    check(!asking.read() && !paused.read() && closed.empty() && app.focused() == "pause",
          "Confirming must close both without their close commands and return focus past the menu");
    open_both();
    const auto output = take(play_replay(take(app.stop_recording()), text));
    check(output.generations.back().paint == app.frame(), "Playback must end at the same stacked frame");
}

// A command reads the modifiers of the input that requested it, so a list's rows select several without the host
// watching its events; no other request has any.
void requested_modifiers() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {400, 300}, .text = &text});
    const std::vector<ListItem> items{
        {.key = "a", .label = "A"}, {.key = "b", .label = "B"}, {.key = "c", .label = "C"}, {.key = "d", .label = "D"}};
    const auto chosen = app.state("chosen", CollectionSelection{});
    std::vector<Modifiers> seen;
    const auto select = take(app.command(Command("rows.select", "Select").run([&](Change& c) {
        seen.push_back(c.modifiers());
        if (c.control().empty()) return;
        const auto next = select_items(selectable_keys(items), chosen.read(), c.control().substr(10),
                                       selection_gesture(c.modifiers()));
        if (next) c.set(chosen, *next);
    })));
    take(app.mount([&] {
        return Column({ListView("Rows", MultipleSelection{chosen.read().keys}, items,
                                {.node = {.id = "rows"}, .select = select})})
            .id("root");
    }));
    check(app.record().empty(), "Recording must start");
    std::int64_t tick = 0;
    const auto send = [&](auto data, CommandSource source = CommandSource::keyboard) {
        return take(app.dispatch({std::chrono::microseconds{++tick}, data}, source));
    };
    const auto click = [&](std::string_view row, Modifiers held) {
        // The release tells, as for the press it ends.
        send(PointerDown{{1}, center(app, row)}, CommandSource::pointer);
        send(PointerUp{{1}, center(app, row), PointerButton::primary, held}, CommandSource::pointer);
    };
    const auto shows = [&](std::vector<std::string> keys, const char* when) {
        check(chosen.read().keys == keys, (std::string("The selection must follow ") + when).c_str());
    };
    const Modifiers shift{.shift = true}, control{.control = true}, both{.shift = true, .control = true};
    click("rows-item-b", {});
    shows({"b"}, "a click");
    click("rows-item-d", shift);
    shows({"b", "c", "d"}, "Shift+click");
    click("rows-item-c", control);
    shows({"b", "d"}, "Control+click");
    check(seen == std::vector<Modifiers>{{}, shift, control}, "Each request must have its own release's modifiers");
    // From the keyboard: the runtime takes the modified Space, and a host may translate it.
    send(Navigate{Direction::up});
    const auto space = send(KeyDown{Key::space, control});
    check(space.consumed && space.claimed && space.executions.size() == 1, "Control+Space must activate the row");
    shows({"d"}, "Control+Space");
    check(!send(KeyDown{Key::space, control, true}).consumed && !send(KeyDown{Key::space, {.alt = true}}).consumed &&
              !send(KeyDown{Key::space}).consumed && !send(KeyDown{Key::enter, control}).consumed,
          "Other keys must be the host's");
    send(Navigate{Direction::up});
    send(Activate{shift});
    shows({"a", "b"}, "a translated Shift+Space");
    send(Navigate{Direction::down});
    send(Navigate{Direction::down});
    send(KeyDown{Key::space, both});
    shows({"a", "b", "c"}, "Control+Shift+Space");
    // Requests that no event made have none, whatever was held last.
    take(app.activate("rows-item-d"));
    shows({"d"}, "an agent's request");
    check(seen.back() == Modifiers{}, "An agent's request must have no modifiers");
    take(app.invoke("rows.select"));
    check(seen.back() == Modifiers{}, "An invoked command must have no modifiers");
    // The recording holds what each Activate carried.
    const auto json = take(save_replay(take(app.recording())));
    check(json.find("\"shift\":true") != std::string::npos && take(load_replay(json)) == take(app.recording()),
          "A recording must keep an Activate's modifiers");
}

// Directions alone reach every control of a gamepad screen both ways: a group is left where nothing of it lies in
// the direction, while keyboard arrows keep wrapping and stopping.
// What a host that shares its input with a world keeps from it: a toolbar over a world, with a Dialog above both.
void claimed_input() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {400, 400}, .text = &text});
    std::int64_t tick = 0;
    const auto open = app.state("open", false);
    const auto tools = app.state("tools", true);
    const auto name = app.state("name", take(app.text_edit_state("")));
    int ran = 0;
    const auto use = take(app.command(Command("tool.use", "Use").run([&](Change& c) {
        ++ran;
        c.set(open, true);
    })));
    const auto fails = take(app.command(Command("tool.fail", "Fail").run([](Change& c) { c.fail("no", "No"); })));
    const auto close = take(app.command(Command("tool.close", "Close").run([&](Change& c) { c.set(open, false); })));
    take(app.mount([&] {
        std::vector<Element> bar;
        if (tools.read()) {
            bar.push_back(Button("Use", use).id("use"));
            bar.push_back(Button("Fail", fails).id("fail"));
            bar.push_back(Button("Off", use, {.disabled = true}).id("off"));
            bar.push_back(kumihimo::authoring::TextInput("Name", bind(name)).id("name"));
        }
        std::vector<Element> root{Column(std::move(bar), {.id = "bar", .pointer_through = true})};
        if (open.read())
            root.push_back(Dialog("Sure?", {Button("Close", close).id("close")},
                                  {.node = {.id = "ask"}, .open = true, .close = close.id()}));
        return Column(std::move(root), {.id = "root",
                                        .style = {.width = Dimension::percent(100), .height = Dimension::percent(100)},
                                        .pointer_through = true});
    }));
    const auto send = [&](auto data) {
        return take(app.dispatch({std::chrono::microseconds{++tick}, data}, CommandSource::keyboard));
    };
    const auto claims = [&](auto data) {
        const auto update = send(data);
        check(update.claimed || !update.consumed, "What a control consumed must be claimed");
        return update.claimed;
    };
    const PointerId mouse{1}, finger{2};
    const Point world{390, 390};
    const auto button = center(app, "use"), off = center(app, "off");

    // Without focus the UI leaves logical input and keys alone.
    check(!claims(Activate{}) && !claims(Cancel{}) && !claims(KeyDown{Key::d}) && !claims(KeyUp{Key::d}) &&
              !claims(kumihimo::TextInput{"d"}),
          "Nothing in the UI wants this input");
    check(!claims(PointerMove{mouse, world}) && claims(PointerMove{mouse, button}) && claims(PointerMove{mouse, off}),
          "A pointer must be claimed over what takes hits, disabled or not");
    check(!claims(Scroll{world, {0, 10}}) && claims(Scroll{button, {0, 10}}), "A wheel must be claimed over the UI");

    // A press decides for its moves and release, for each button and pointer.
    check(claims(PointerDown{mouse, off}) && claims(PointerMove{mouse, world}) && claims(PointerUp{mouse, world}),
          "A press on a disabled control must keep its drag from the world");
    check(!claims(PointerDown{mouse, world}) && !claims(PointerMove{mouse, button}),
          "A world's drag must stay its own");
    check(claims(PointerDown{finger, off}) && !claims(PointerMove{mouse, off}) && claims(PointerMove{finger, world}) &&
              claims(PointerCancel{finger}),
          "Each pointer must follow its own press");
    check(claims(PointerDown{mouse, off, PointerButton::secondary}) &&
              claims(PointerUp{mouse, world, PointerButton::secondary}) && !claims(PointerUp{mouse, button}) &&
              ran == 0,
          "Each button must follow its own press, and the world's must activate nothing");
    check(claims(PointerMove{mouse, button}), "A released pointer must be claimed by where it is");
    check(!claims(PointerDown{mouse, world}) && !claims(PointerCancel{mouse}) && !claims(PointerMove{mouse, world}),
          "A lost press must go where the press went");
    const auto failing = center(app, "fail");
    check(claims(PointerDown{mouse, failing}) && claims(PointerUp{mouse, failing}) &&
              !claims(PointerMove{mouse, world}),
          "A failed command's press is the UI's and is let go of");

    // A press on a control that a change takes away is the UI's to its end.
    check(claims(PointerDown{mouse, off}), "A press must be claimed");
    (void)take(app.update([&](Change& c) { c.set(tools, false); }));
    check(claims(PointerMove{mouse, button}) && claims(PointerUp{mouse, button}) && !claims(PointerMove{mouse, button}),
          "A replacement must not hand a press over to the world");
    (void)take(app.update([&](Change& c) { c.set(tools, true); }));

    // Focus takes directions and Activate, and a text field keys as well, consumed or not.
    (void)take(app.update([](Change& c) { c.focus("use"); }));
    check(claims(Navigate{Direction::up}) && !claims(KeyDown{Key::d}) && !claims(Cancel{}),
          "A focused control must keep directions, and leave what it does not use");
    (void)take(app.update([](Change& c) { c.focus("name"); }));
    const auto enter = send(KeyDown{Key::enter});
    check(enter.claimed && !enter.consumed && claims(KeyDown{Key::d}) && claims(kumihimo::TextInput{"d"}) &&
              !claims(KeyUp{Key::d}),
          "Typing must not reach the world, though the host still translates Enter");

    // An open Modal claims everything but the end of a press the world has.
    (void)take(app.update([](Change& c) { c.focus("use"); }));
    check(!claims(PointerDown{mouse, world}) && claims(Activate{}) && open.read(), "Activate must open the Dialog");
    check(!claims(PointerMove{mouse, button}) && !claims(PointerUp{mouse, world}),
          "The world must hear the end of its press");
    check(claims(PointerMove{mouse, world}) && claims(PointerDown{mouse, world}) && claims(PointerUp{mouse, world}) &&
              claims(Scroll{world, {0, 10}}) && claims(KeyDown{Key::d}) && claims(kumihimo::TextInput{"d"}),
          "An open Modal must keep everything else from the world");
    check(claims(Cancel{}) && !open.read(), "The Cancel that closes a Dialog must be claimed");
    check(!claims(PointerMove{mouse, world}), "The world must have the pointer back");
    check(!take(app.update([](Change&) {})).claimed, "Only input is claimed");
}

// How a host ends a press the world has: by dispatching it to its release, or by one cancellation before it keeps the
// rest to itself. Either way the next click is whole.
void world_press_ends() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {400, 400}, .text = &text});
    std::int64_t tick = 0;
    int ran = 0;
    const auto pause = take(app.command(Command("game.pause", "Pause").run([&](Change&) { ++ran; })));
    take(app.mount([&] {
        return Column({Button("Pause", pause).id("pause")},
                      {.id = "root",
                       .style = {.width = Dimension::percent(100), .height = Dimension::percent(100)},
                       .pointer_through = true});
    }));
    const auto claims = [&](auto data) {
        return take(app.dispatch({std::chrono::microseconds{++tick}, data}, CommandSource::pointer)).claimed;
    };
    const PointerId mouse{1};
    const Point world{390, 390}, button = center(app, "pause");
    const auto click = [&](const std::string& after) {
        const int before = ran;
        check(claims(PointerDown{mouse, button}) && claims(PointerUp{mouse, button}) && ran == before + 1,
              "One click must run the command once after " + after);
    };

    check(!claims(PointerDown{mouse, world}) && !claims(PointerUp{mouse, world}),
          "A click beside the UI is the world's");
    click("a click in the world");
    check(!claims(PointerDown{mouse, world}) && !claims(PointerMove{mouse, button}) &&
              !claims(PointerUp{mouse, button}) && ran == 1,
          "A drag that ends on a control must end in the world and press nothing");
    click("a drag that ended on the control");

    // The host keeps the rest of the press, so the UI hears neither its moves nor its release.
    check(!claims(PointerDown{mouse, world}) && !claims(PointerCancel{mouse}) && ran == 2,
          "The world must keep a press that the host ended for the UI");
    click("a press that the host kept");
    // Every button of the pointer ends with it.
    check(!claims(PointerDown{mouse, world}) && !claims(PointerDown{mouse, world, PointerButton::secondary}) &&
              !claims(PointerCancel{mouse}),
          "The world must keep both buttons");
    click("two buttons that the host kept");
}

void gamepad_leaves_groups() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {360, 480}, .text = &text});
    std::int64_t tick = 0;
    const auto quality = app.state("quality", std::string("low"));
    const auto size = app.state("size", std::string("small"));
    const auto section = app.state("section", std::string("one"));
    (void)app.command(Command("app.pick", "Pick").action("pick").run([](Change&) {}));
    take(app.mount([&] {
        return Column({Button("First", "pick").id("first"),
                       RadioGroup("Quality", bind(quality), {{"low", "Low"}, {"high", "High"}}).id("quality"),
                       RadioGroup("Size", bind(size), {{"small", "Small"}, {"large", "Large"}},
                                  {.node = {.style = {.direction = FlexDirection::row}}})
                           .id("size"),
                       ListView("Saves", std::nullopt, {{"a", "Slot A", "pick"}, {"b", "Slot B", "pick"}},
                                {.node = {.id = "saves"}}),
                       TreeView("Quests", std::nullopt, {{.key = "main", .label = "Main", .action = "pick"}},
                                {.node = {.id = "quests"}}),
                       Toolbar("Tools", {Button("Sort", "pick").id("sort"), Button("Drop", "pick").id("drop")},
                               {.id = "tools"}),
                       Tabs("Sections", bind(section), {{"one", "One"}, {"two", "Two"}},
                            {Button("Inside", "pick").id("inside")})
                           .id("sections"),
                       Button("Last", "pick").id("last")})
            .id("screen");
    }));
    const auto move = [&](Direction direction, CommandSource source = CommandSource::gamepad) {
        (void)take(app.dispatch({std::chrono::microseconds{++tick}, Navigate{direction}}, source));
        return app.focused().value_or("");
    };
    const auto walk = [&](Direction direction) {
        std::vector<std::string> path;
        for (auto at = move(direction); path.empty() || path.back() != at; at = move(direction)) {
            check(path.size() < 20, "A direction must not cycle");
            path.push_back(at);
        }
        return path;
    };
    (void)take(app.update([&](Change& change) { change.focus("first"); }));
    check(app.record().empty(), "Recording must start");
    const auto down = walk(Direction::down);
    check(down == std::vector<std::string>{"quality-option-low", "quality-option-high", "size-option-small",
                                           "saves-item-a", "saves-item-b", "quests-item-main", "sort",
                                           "sections-tab-one", "inside", "last"},
          "Down must reach every row of the screen");
    check(quality.read() == "low" && size.read() == "small" && section.read() == "one",
          "Passing through a group must choose nothing");
    const auto up = walk(Direction::up);
    check(up == std::vector<std::string>{"inside", "sections-tab-one", "sort", "quests-item-main", "saves-item-b",
                                         "saves-item-a", "size-option-small", "quality-option-high",
                                         "quality-option-low", "first"},
          "Up must go back the same way");

    // Along a horizontal group a direction moves, and at its end stays when nothing lies beyond.
    (void)move(Direction::down);
    (void)move(Direction::down);
    (void)move(Direction::down);
    check(move(Direction::right) == "size-option-large" && size.read() == "small" &&
              move(Direction::right) == "size-option-large",
          "Right must reach the next option without choosing it, and not wrap");
    (void)take(app.dispatch({std::chrono::microseconds{++tick}, Activate{}}, CommandSource::gamepad));
    check(size.read() == "large" && app.focused() == "size-option-large", "Activate must choose the focused option");
    (void)take(app.update([&](Change& change) { change.focus("sections-tab-one"); }));
    check(move(Direction::right) == "sections-tab-two" && section.read() == "two",
          "Reaching a tab must still show its panel");
    (void)take(app.update([&](Change& change) { change.focus("size-option-large"); }));
    const auto output = take(play_replay(take(app.stop_recording()), text));
    check(output.generations.back().paint == app.frame(), "Playback must leave the same groups");

    // A keyboard has Tab to leave a group with.
    const auto arrow = [&](Direction direction) { return move(direction, CommandSource::keyboard); };
    check(arrow(Direction::right) == "size-option-small" && size.read() == "small" &&
              arrow(Direction::down) == "size-option-large",
          "Keyboard arrows must keep wrapping in a RadioGroup");
    (void)take(app.update([&](Change& change) { change.focus("saves-item-b"); }));
    check(arrow(Direction::down) == "saves-item-b", "Keyboard arrows must keep stopping at a list's end");
    (void)take(app.update([&](Change& change) { change.focus("drop"); }));
    check(arrow(Direction::right) == "sort", "Keyboard arrows must keep wrapping in a Toolbar");
}

void modal_routing() {
    modal_routing(true);
    modal_routing(false);

    stacked_modal_routing(true);
    stacked_modal_routing(false);

    // The change that opens a Modal chooses its first focus, and an unregistered close command rejects.
    PlaceholderTextShaper text;
    Runtime app({.viewport = {360, 360}, .text = &text});
    const auto open = app.state("open", false);
    (void)app.command(Command("menu.close", "Close").run([&](Change& change) { change.set(open, false); }));
    const auto form = [&](std::string close) {
        return Column({Button("Pause", "menu.close").id("pause"),
                       Modal({Column({Button("First", "menu.close").id("first"),
                                      Button("Second", "menu.close").id("second")})},
                             {.node = {.id = "menu"}, .open = open.read(), .close = std::move(close)})})
            .id("form");
    };
    const auto unregistered = app.mount(form("menu.missing"));
    check(!unregistered && std::any_of(unregistered.diagnostics.begin(), unregistered.diagnostics.end(),
                                       [](const Diagnostic& error) { return error.code == "runtime_modal"; }),
          "An unregistered close command must reject");
    take(app.mount([&] { return form("menu.close"); }));
    (void)take(app.update([&](Change& change) { change.focus("pause"); }));
    (void)take(app.update([&](Change& change) {
        change.set(open, true);
        change.focus("second");
    }));
    check(app.focused() == "second", "The change that opens a Modal must choose its focus");
    (void)take(app.dispatch({std::chrono::microseconds{1}, Cancel{}}, CommandSource::gamepad));
    check(!open.read() && app.focused() == "pause", "Closing must return focus past the chosen control");
}

// Typed drags of a DragDropRoute stage the drag on its state, whose checks can clear a target, and a release over the
// target the state holds requests the route's command once with the arguments the route makes.
void typed_drag_drop() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 240}, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto drag = app.state("drag", std::optional<TypedDrag>{});
    const auto painted = app.state("painted", std::vector<std::string>{});
    const auto source_shown = app.state("source_shown", true);
    const auto allowed = app.state("allowed", true);
    std::vector<std::string> pressed;
    (void)app.command(Command("app.press", "Press").action("press").run([&](Change& change) {
        pressed.push_back(change.control());
    }));
    (void)app.command(Command("app.paint", "Paint")
                          .parameter({.name = "target", .type = CommandParameterType::string})
                          .enabled(allowed)
                          .run([&](Change& change) {
                              auto next = painted.read();
                              next.push_back(std::get<std::string>(change.arguments().at("target")));
                              change.set(painted, std::move(next));
                          }));
    constexpr std::string_view color = "application/x-color";
    check(
        app.drag_drop(
               {.scope = app.computed("scope",
                                      [&] {
                                          DragDropScope scope;
                                          if (source_shown.read())
                                              scope.sources.push_back({"swatch", std::string(color), {.copy = true}});
                                          for (const auto* row : {"a", "b", "c"})
                                              scope.targets.push_back({row, {std::string(color)}, {.copy = true}});
                                          return scope;
                                      }),
                .drag = drag,
                .command = "app.paint",
                .arguments = [](const TypedDrag& value) { return CommandArguments{{"target", value.target->target}}; }})
            .empty(),
        "Routing typed drags differs");
    check(
        app.drag_drop({.scope = DragDropScope{}, .drag = drag, .command = "app.paint", .arguments = {}}).front().code ==
            "drag_drop_route",
        "A route without arguments must be refused");
    // Row c never takes the color.
    check(app.validate(drag,
                       [](std::optional<TypedDrag>& value, Change&) {
                           if (value && value->target && value->target->target == "c") value->target.reset();
                       })
              .empty(),
          "Checking the drag state differs");
    take(app.mount([&] {
        std::vector<Element> children;
        if (source_shown.read()) children.push_back(Button("Swatch", "press").id("swatch"));
        for (const auto* row : {"a", "b", "c"}) children.push_back(Button(row, "press").id(row));
        return Column(std::move(children)).id("root").gap(4);
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::pointer) {
        return take(app.dispatch({at(), data}, source));
    };
    const auto swatch = center(app, "swatch");

    check(!send(PointerDown{{1}, swatch}).consumed && app.pressed({1}) == "swatch" && app.focused() == "swatch",
          "A press on the source must stay ordinary");
    check(!send(PointerMove{{1}, {swatch.x + 2, swatch.y}}).consumed && !drag.read() && !app.captured(),
          "Travel below the threshold must not drag");
    const auto started = send(PointerMove{{1}, center(app, "b")});
    check(started.consumed && started.executions.empty() && app.captured() == "swatch" && !app.pressed({1}) &&
              drag.read() && drag.read()->source.id == "swatch" && drag.read()->position == center(app, "b") &&
              drag.read()->target == DragOver{"b", DragOperation::copy} && drag.read()->targets.size() == 3,
          "A drag must stage its source, pointer, target and reachable targets and end the ordinary press");
    check(send(PointerMove{{1}, center(app, "c")}).consumed && drag.read() && !drag.read()->target,
          "A target the state's checks clear must show none");
    check(send(PointerMove{{1}, center(app, "c")}).executions.empty(), "An unchanged drag must stage nothing");
    (void)send(PointerMove{{1}, center(app, "a")});
    const auto dropped = send(PointerUp{{1}, center(app, "a")});
    check(dropped.consumed && dropped.executions.size() == 1 &&
              dropped.executions.front().outcome.status == CommandOutcomeStatus::success &&
              painted.read() == std::vector<std::string>{"a"} && !drag.read() && !app.captured() && pressed.empty(),
          "A release over the target must clear the drag and request the command once, activating nothing");

    // Escape, PointerCancel and a release over a cleared target end the drag without a command.
    const auto cancelled = [&](InputEvent ending, CommandSource source) {
        (void)send(PointerDown{{2}, swatch});
        (void)send(PointerMove{{2}, center(app, "b")});
        check(drag.read() && drag.read()->target, "The second drag differs");
        const auto ended = take(app.dispatch(ending, source));
        check(ended.consumed && ended.executions.empty() && !drag.read() && !app.captured() &&
                  painted.read() == std::vector<std::string>{"a"},
              "Ending a drag without a drop must change nothing");
    };
    cancelled({at(), KeyDown{Key::escape}}, CommandSource::keyboard);
    cancelled({at(), PointerCancel{{2}}}, CommandSource::pointer);
    (void)send(PointerDown{{3}, swatch});
    (void)send(PointerMove{{3}, center(app, "c")});
    check(send(PointerUp{{3}, center(app, "c")}).executions.empty() && !drag.read() && pressed.empty(),
          "A release over a cleared target must request nothing");

    // Tab ends the drag and continues through ordinary routing.
    (void)send(PointerDown{{4}, swatch});
    (void)send(PointerMove{{4}, center(app, "b")});
    check(drag.read() && !send(FocusNext{}, CommandSource::keyboard).consumed && !drag.read() && app.focused() == "a",
          "Logical input must end the drag and still move focus");
    (void)send(PointerUp{{4}, center(app, "b")});

    // A disabled command drags nothing, so the press stays a click.
    (void)take(app.update([&](Change& change) { change.set(allowed, false); }));
    (void)send(PointerDown{{5}, swatch});
    check(!send(PointerMove{{5}, center(app, "b")}).consumed && !drag.read(), "A disabled command must drag nothing");
    (void)send(PointerCancel{{5}});
    (void)take(app.update([&](Change& change) { change.set(allowed, true); }));

    // A replacement without the source ends the drag.
    (void)send(PointerDown{{6}, swatch});
    (void)send(PointerMove{{6}, center(app, "b")});
    check(drag.read().has_value(), "The last drag differs");
    (void)take(app.update([&](Change& change) { change.set(source_shown, false); }));
    check(!drag.read() && !app.captured() && !send(PointerUp{{6}, center(app, "b")}).consumed &&
              painted.read() == std::vector<std::string>{"a"},
          "A replacement without the source must end the drag");

    // The route's command must be registered, its state the runtime's own and its scope valid.
    const auto rejected = [&](auto route, std::string_view code) {
        Runtime other({.viewport = viewport, .text = &text});
        (void)other.command(Command("app.press", "Press").action("press"));
        (void)other.command(Command("app.paint", "Paint"));
        auto errors = route(other);
        auto result = errors.empty() ? other.mount(Button("Swatch", "press").id("swatch")) : Result<RuntimeUpdate>{};
        if (!errors.empty()) result.diagnostics = errors;
        check(std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                          [&](const Diagnostic& diagnostic) { return diagnostic.code == code; }),
              std::string(code) + " differs");
    };
    const auto arguments = [](const TypedDrag&) { return CommandArguments{}; };
    rejected(
        [&](Runtime& other) {
            return other.drag_drop(
                {DragDropScope{}, other.state("drag", std::optional<TypedDrag>{}), "app.other", arguments});
        },
        "runtime_drag_drop");
    rejected([&](Runtime& other) { return other.drag_drop({DragDropScope{}, drag, "app.paint", arguments}); },
             "foreign_reactive_runtime");
    rejected(
        [&](Runtime& other) {
            return other.drag_drop({DragDropScope{{{"swatch", "Not a type", {.copy = true}}}, {}},
                                    other.state("drag", std::optional<TypedDrag>{}), "app.paint", arguments});
        },
        "invalid_drag_type");
    rejected(
        [&](Runtime& other) {
            const auto state = other.state("drag", std::optional<TypedDrag>{});
            (void)other.drag_drop({DragDropScope{}, state, "app.paint", arguments});
            return other.drag_drop({DragDropScope{}, state, "app.paint", arguments});
        },
        "drag_drop_route");

    // A scope is checked again whenever its value changes, and only the accepted one routes.
    {
        Runtime changing({.viewport = viewport, .text = &text});
        const auto state = changing.state("drag", std::optional<TypedDrag>{});
        const auto type = changing.state("type", std::string("app/x"));
        const auto other = changing.state("other", 0);
        (void)changing.command(Command("app.press", "Press").action("press"));
        (void)changing.command(Command("app.paint", "Paint"));
        int made = 0;
        const auto scope = changing.computed("scope", [&, type] {
            ++made;
            return DragDropScope{{{"swatch", type.read(), {.copy = true}}}, {{"spot", {"app/y"}, {.copy = true}}}};
        });
        check(changing.drag_drop({scope, state, "app.paint", arguments}).empty(), "The changing route differs");
        (void)take(changing.mount(
            [] { return Column({Button("Swatch", "press").id("swatch"), Button("Spot", "press").id("spot")}); }));
        const auto set = [&](const char* value) {
            return changing.update([&](Change& change) { change.set(type, std::string(value)); });
        };
        const auto targeted = [&](std::uint32_t pointer) {
            const PointerId id{pointer};
            (void)take(changing.dispatch({at(), PointerDown{id, center(changing, "swatch")}}, CommandSource::pointer));
            (void)take(changing.dispatch({at(), PointerMove{id, center(changing, "spot")}}, CommandSource::pointer));
            const bool over = state.read() && state.read()->target;
            (void)take(changing.dispatch({at(), PointerCancel{id}}, CommandSource::pointer));
            return over;
        };
        check(!targeted(1), "A target must refuse another type");
        for (int i = 0; i < 2; ++i) {
            const auto refused = set("bad");
            check(!refused && has(refused.diagnostics, "invalid_drag_type", "/sources/0/type") &&
                      type.read() == "app/x" && !targeted(i == 0 ? 2 : 3),
                  "An invalid scope must be refused each time and leave the accepted one");
        }
        (void)take(set("app/y"));
        check(targeted(4), "The changed scope must route");
        const auto before = made;
        (void)take(changing.update([&](Change& change) { change.set(other, 1); }));
        check(made == before && targeted(5), "An unchanged scope must stand");
    }
}

// A click restyles its control for the release before its command runs, so what the command removes or eases starts from
// the released look, and a clocked recording does too.
void recorded_clicks() {
    PlaceholderTextShaper text;
    constexpr ChildPresence fades{{.2f, Easing::ease_out}, {.2f, Easing::ease_out}};
    for (const bool eased : {false, true})
        for (const bool removes : {true, false}) {
            const auto at =
                std::string(eased ? " with" : " without") + " a transition, " + (removes ? "leaving" : "staying");
            Runtime app({.viewport = {400, 300}, .text = &text, .transitions = true});
            const auto on = app.state("on", true);
            (void)take(app.command(Command("app.go", "Go").run([&](Change& change) { change.set(on, false); })));
            StyleDeclarations look;
            if (eased) look.transition = Transition{{.background = true}, .2f, Easing::linear};
            (void)take(app.mount([&] {
                std::vector<Element> children;
                if (on.read() || !removes) {
                    auto style = look;
                    if (!on.read()) style.background = Color{.8f, .2f, .2f, 1};
                    children.push_back(Column({Button("Go", "app.go").id("b").style(style)}, {.id = "t"}));
                } else {
                    children.push_back(Text("done"));
                }
                return Stack(std::move(children), {.id = "root",
                                                   .style = {.width = Dimension::percent(100),
                                                             .height = Dimension::percent(100),
                                                             .child_presence = fades}});
            }));
            check(app.record({.animation = ReplayAnimation::clock}).empty(), "The recording must start" + at);
            std::vector<UiDrawList> frames;
            const auto keep = [&] {
                const auto recording = app.recording();
                check(recording.value.has_value(), "The click must keep the recording" + at);
                frames.push_back(app.frame());
            };
            const auto spot = center(app, "b");
            (void)take(app.advance(.5));
            (void)take(app.dispatch({1us, PointerDown{{1}, spot}}, CommandSource::pointer));
            keep();
            (void)take(app.advance(.6)); // In the middle of the press's own transition, when it has one.
            keep();
            (void)take(app.dispatch({2us, PointerUp{{1}, spot}}, CommandSource::pointer));
            check(!on.read(), "The click must run the command" + at);
            keep();
            for (const double time : {.65, .7, 1.}) {
                (void)take(app.advance(time));
                keep();
            }
            const auto played = take(play_replay(take(app.stop_recording()), text));
            for (const auto& frame : frames)
                check(std::ranges::any_of(played.generations, [&](const auto& shown) { return shown.paint == frame; }),
                      "Playback must show the same frames" + at);
            check(played.generations.back().paint == app.frame(), "Playback must end at the same frame" + at);
        }
}

// An update that sets every state to the value it has replaces nothing where the runtime knows all that the
// composition reads, and everything else still composes again.
void equal_updates() {
    PlaceholderTextShaper text;
    enum class Mount { function, declared, element, view };
    for (const auto mount : {Mount::function, Mount::declared, Mount::element, Mount::view}) {
        const bool skips = mount != Mount::function;
        const auto at = " (mount " + std::to_string(static_cast<int>(mount)) + ")";
        Runtime app({.viewport = {320, 240}, .text = &text, .composes_from_state = mount == Mount::declared});
        const auto label = app.state("label", std::string("one"));
        const auto count = app.state("count", 0);
        const auto text_of = app.computed("text_of", [=] { return label.read() + std::to_string(count.read()); });
        int accepted = 0, composed = 0;
        check(app.on_accept(count, [&](const int&) { ++accepted; }).empty(), "The accepted work differs");
        const auto compose = [&] {
            ++composed;
            return Column({Text(text_of).id("text"), Button("Go", "app.go").id("go")});
        };
        const auto go =
            take(app.command(Command("app.go", "Go").run([&](Change& change) { change.set(count, count.read()); })));
        if (mount == Mount::element)
            (void)take(app.mount(compose()));
        else if (mount == Mount::view) {
            (void)take(app.mount(take(Runtime::load_view(R"(view V {
    input text_of: string
    command app.go
    Column {
        Text { id: text  text: text_of }
        Button { id: go  label: "Go"  on activate: app.go }
    }
}
)",
                                                         "v.kumihimo"))));
        } else
            (void)take(app.mount(compose));
        const auto shown = [&] { return app.presentation().tree.root(); };
        const auto update = [&](auto&& work) {
            const auto before = shown();
            const bool replaced = take(app.update(work)).replaced;
            check(replaced == (shown() != before), "replaced must say whether a presentation was accepted" + at);
            return replaced;
        };
        const auto same = [&](Change& change) {
            change.set(label, label.read());
            change.set(count, count.read());
        };
        int ran = 0;
        const auto before = composed;
        check(update([&](Change& change) {
                  same(change);
                  change.on_accept([&] { ++ran; });
              }) != skips &&
                  ran == 1 && accepted == 1 && (composed == before) == (skips || mount == Mount::view),
              "An equal update must replace only what may read more, and run its accepted work" + at);
        // What a change asks for besides, or nothing at all, composes again.
        check(update([](Change&) {}), "An empty update must compose again" + at);
        check(update([&](Change& change) {
                  same(change);
                  change.focus("go");
              }) &&
                  app.focused() == "go",
              "An equal update that moves focus must replace" + at);
        check(update([&](Change& change) {
                  same(change);
                  change.motion(Motion::reduced);
              }) &&
                  app.motion() == Motion::reduced,
              "An equal update that changes the look must replace" + at);
        check(take(app.invoke("app.go")).replaced, "A command must replace as before" + at);
        // One changed value is enough, and a value the host wrote itself is shown by the next update.
        check(update([&](Change& change) {
                  same(change);
                  change.set(count, 1);
              }) &&
                  take(app.semantic("text")).name == "one1",
              "A changed value must be shown" + at);
        (void)label.write("two");
        check(update(same) && take(app.semantic("text")).name == "two1", "A written value must be shown" + at);
        // A refused change leaves the values, and the next equal update stands on them.
        check(!app.update([&](Change& change) {
            change.set(count, 2);
            change.focus("missing");
        }) && count.read() == 1,
              "A refused change must write its values back" + at);
        (void)update(same);
        check(update(same) != skips && take(app.semantic("text")).name == "two1",
              "An equal update after a refused one must settle" + at);
    }

    // The host's marks are its own data, which the runtime cannot know to be the same.
    Runtime marked({.viewport = {320, 240}, .text = &text, .marks = [](const UiTree&, InteractionState&) {}});
    const auto label = marked.state("label", std::string("one"));
    (void)take(marked.mount(Text(label)));
    check(take(marked.update([&](Change& change) { change.set(label, std::string("one")); })).replaced,
          "An update must read the host's marks again");
}

// Row drags in a ListView with CollectionProps::reorder stage the drag on its state, whose checks refuse a source or
// clear a target, and a release over the target the state holds requests the typed move command once.
std::vector<std::string> moved_order(std::vector<std::string> order, const std::string& item,
                                     const CollectionDropTarget& target) {
    order.erase(std::find(order.begin(), order.end(), item));
    auto at = std::find(order.begin(), order.end(), target.key);
    if (at == order.end()) return order;
    order.insert(target.placement == DropPlacement::after ? std::next(at) : at, item);
    return order;
}
void row_reorder() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {320, 240}, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    const auto order = app.state("order", std::vector<std::string>{"a", "b", "c", "d"});
    const auto drag = app.state("drag", std::optional<CollectionDrag>{});
    const auto movable = app.state("movable", true);
    std::vector<std::string> picked;
    (void)app.objects(app.computed("rows", [&] {
        const auto rows = order.read();
        return CommandObjectIds(rows.begin(), rows.end());
    }));
    (void)app.command(
        Command("list.pick", "Pick").action("pick").run([&](Change& change) { picked.push_back(change.control()); }));
    (void)app.command(
        Command("list.move", "Move")
            .parameter({.name = "item", .type = CommandParameterType::object_id})
            .parameter({.name = "target", .type = CommandParameterType::object_id})
            .parameter({.name = "placement", .type = CommandParameterType::enumeration, .choices = {"before", "after"}})
            .enabled(movable)
            .run([&](Change& change) {
                const auto& arguments = change.arguments();
                const CollectionDropTarget target{std::get<CommandObjectId>(arguments.at("target")).value,
                                                  std::get<std::string>(arguments.at("placement")) == "after"
                                                      ? DropPlacement::after
                                                      : DropPlacement::before};
                change.set(order,
                           moved_order(order.read(), std::get<CommandObjectId>(arguments.at("item")).value, target));
            }));
    // The first row stays first, and a target that would leave the order as it is shows none.
    check(app.validate(drag,
                       [&](std::optional<CollectionDrag>& value, Change& change) {
                           if (!value) return;
                           if (value->source == "a") return change.fail("fixed_row", "The first row stays first.");
                           if (value->target &&
                               moved_order(order.read(), value->source, *value->target) == order.read())
                               value->target.reset();
                       })
              .empty(),
          "Checking the drag state differs");
    take(app.mount([&] {
        std::vector<ListItem> rows;
        for (const auto& key : order.read()) rows.push_back({key, key, "pick"});
        return Column({ListView("Items", std::nullopt, std::move(rows),
                                {.node = {.id = "items"}, .reorder = CollectionReorder{drag, "list.move"}})})
            .id("root");
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::pointer) {
        return take(app.dispatch({at(), data}, source));
    };
    const auto top = [&](std::string_view key) {
        const auto row = box(app, "items-item-" + std::string(key));
        return Point{row.origin.x + 10, row.origin.y + 2};
    };
    const auto bottom = [&](std::string_view key) {
        const auto row = box(app, "items-item-" + std::string(key));
        return Point{row.origin.x + 10, row.origin.y + row.size.height - 2};
    };

    // A press stays an ordinary press until it travels the threshold.
    auto b = center(app, "items-item-b");
    check(!send(PointerDown{{1}, b}).consumed && app.pressed({1}) == "items-item-b", "A row press must stay ordinary");
    check(!send(PointerMove{{1}, {b.x, b.y + 2}}).consumed && !drag.read() && !app.captured(),
          "Travel below the threshold must not drag");
    const auto started = send(PointerMove{{1}, bottom("d")});
    check(started.consumed && started.replaced && started.executions.empty() && app.captured() == "items" &&
              !app.pressed({1}) &&
              drag.read() == CollectionDrag{"b", bottom("d"), CollectionDropTarget{"d", DropPlacement::after}},
          "A drag must stage its source, pointer and target and end the ordinary press");
    check(send(PointerMove{{1}, top("c")}).consumed && drag.read() && drag.read()->source == "b" &&
              !drag.read()->target,
          "A target the state's checks clear must show none");
    check(send(PointerMove{{1}, top("c")}).executions.empty(), "An unchanged drag must stage nothing");
    (void)send(PointerMove{{1}, bottom("d")});
    const auto dropped = send(PointerUp{{1}, bottom("d")});
    check(dropped.consumed && dropped.executions.size() == 1 &&
              dropped.executions.front().outcome.status == CommandOutcomeStatus::success &&
              order.read() == std::vector<std::string>{"a", "c", "d", "b"} && !drag.read() && !app.captured() &&
              picked.empty(),
          "A release over the target must clear the drag and request one move, activating no row");

    // A release over a cleared target, Escape and PointerCancel end the drag without a command.
    const auto cancelled = [&](InputEvent ending, CommandSource source) {
        const auto row = center(app, "items-item-c");
        (void)send(PointerDown{{2}, row});
        (void)send(PointerMove{{2}, top("a")});
        check(drag.read() && drag.read()->target == CollectionDropTarget{"a", DropPlacement::before},
              "The second drag differs");
        const auto ended = take(app.dispatch(ending, source));
        check(ended.consumed && ended.executions.empty() && !drag.read() && !app.captured() &&
                  order.read() == std::vector<std::string>{"a", "c", "d", "b"},
              "Ending a drag without a drop must change no order");
    };
    cancelled({at(), KeyDown{Key::escape}}, CommandSource::keyboard);
    cancelled({at(), PointerCancel{{2}}}, CommandSource::pointer);
    (void)send(PointerDown{{3}, center(app, "items-item-d")});
    (void)send(PointerMove{{3}, top("b")});
    check(send(PointerUp{{3}, bottom("c")}).executions.empty() && !drag.read() &&
              order.read() == std::vector<std::string>{"a", "c", "d", "b"},
          "A release over a cleared target must request nothing");

    // Tab ends the drag and continues through ordinary routing.
    (void)send(PointerDown{{4}, center(app, "items-item-d")});
    (void)send(PointerMove{{4}, top("c")});
    check(drag.read() && !send(KeyDown{Key::tab}, CommandSource::keyboard).consumed && !drag.read(),
          "Tab must end the drag unconsumed");
    (void)send(PointerUp{{4}, top("c")});

    // A refused source stays an ordinary press, so its release activates the row.
    const auto a = center(app, "items-item-a");
    (void)send(PointerDown{{5}, a});
    check(!send(PointerMove{{5}, {a.x + 5, a.y}}).consumed && !drag.read() && !app.captured() &&
              app.pressed({5}) == "items-item-a",
          "A refused drag must leave the press");
    check(send(PointerUp{{5}, {a.x + 5, a.y}}).executions.size() == 1 &&
              picked == std::vector<std::string>{"items-item-a"},
          "A refused drag's release must activate the row");

    // A disabled command drags nothing.
    (void)take(app.update([&](Change& change) { change.set(movable, false); }));
    (void)send(PointerDown{{6}, center(app, "items-item-c")});
    check(!send(PointerMove{{6}, bottom("b")}).consumed && !drag.read(), "A disabled command must drag nothing");
    (void)send(PointerCancel{{6}});
    (void)take(app.update([&](Change& change) { change.set(movable, true); }));

    // A replacement without the dragged row ends the drag.
    (void)send(PointerDown{{7}, center(app, "items-item-c")});
    (void)send(PointerMove{{7}, bottom("b")});
    check(drag.read() && drag.read()->target == CollectionDropTarget{"b", DropPlacement::after},
          "The last drag differs");
    (void)take(app.update([&](Change& change) { change.set(order, std::vector<std::string>{"a", "d", "b"}); }));
    check(!drag.read() && !app.captured() && !send(PointerUp{{7}, bottom("b")}).consumed,
          "A replacement without the dragged row must end the drag");

    // The collection's command must be registered, and its state the runtime's own.
    const auto rejected = [&](auto mount, std::string_view code) {
        Runtime other({.viewport = viewport, .text = &text});
        (void)other.command(Command("list.pick", "Pick").action("pick"));
        auto result = mount(other);
        check(!result && std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                                     [&](const Diagnostic& diagnostic) { return diagnostic.code == code; }),
              std::string(code) + " differs");
    };
    rejected(
        [&](Runtime& other) {
            const auto state = other.state("drag", std::optional<CollectionDrag>{});
            return other.mount(ListView("Items", std::nullopt, {{"a", "A", "pick"}},
                                        {.node = {.id = "items"}, .reorder = CollectionReorder{state, "list.move"}}));
        },
        "runtime_reorder");
    rejected(
        [&](Runtime& other) {
            return other.mount(ListView("Items", std::nullopt, {{"a", "A", "pick"}},
                                        {.node = {.id = "items"}, .reorder = CollectionReorder{drag, "list.move"}}));
        },
        "foreign_reactive_runtime");
    rejected(
        [&](Runtime& other) {
            const auto state = other.state("drag", std::optional<CollectionDrag>{});
            return other.mount(ListView("Items", std::nullopt, {{"a", "A", "pick"}},
                                        {.node = {.id = "items"}, .reorder = CollectionReorder{state, ""}}));
        },
        "collection_reorder");
}

// Tab drags in a DockSpace with DockSpaceProps::rearrange stage the drag on its state, whose checks refuse a panel or
// clear a target, and a release over the target the state holds requests the typed move command once.
void tab_rearrange() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {420, 320}, .text = &text});
    std::int64_t tick = 0;
    const auto at = [&] { return std::chrono::microseconds{++tick}; };
    // a | b,c with c shown.
    const auto layout =
        app.state("layout", DockLayout{dock_split("main", DockAxis::horizontal, 120, dock_stack("left", {"a"}),
                                                  dock_stack("right", {"b", "c"}, "c"))});
    const auto drag = app.state("drag", std::optional<DockDrag>{});
    const auto movable = app.state("movable", true);
    const auto docked = app.state("docked", true);
    std::vector<std::string> showed;
    for (const auto* panel : {"a", "b", "c"})
        (void)app.command(Command(std::string("show.") + panel, "Show")
                              .action(std::string("show.") + panel)
                              .run([&, panel = std::string(panel)](Change& change) {
                                  showed.push_back(panel);
                                  change.set(layout, take(activate_panel(layout.read(), panel)));
                              }));
    (void)app.command(Command("dock.resize", "Resize").action("resize").run([&](Change& change) {
        if (change.size()) change.set(layout, take(resize_split(layout.read(), "main", *change.size())));
    }));
    (void)app.command(Command("dock.move", "Move")
                          .parameter({.name = "panel", .type = CommandParameterType::string})
                          .parameter({.name = "target", .type = CommandParameterType::string})
                          .parameter({.name = "placement",
                                      .type = CommandParameterType::enumeration,
                                      .choices = {"center", "left", "right", "top", "bottom"}})
                          .enabled(movable)
                          .run([&](Change& change) {
                              const auto& arguments = change.arguments();
                              const auto placement = std::get<std::string>(arguments.at("placement"));
                              check(placement == "bottom", "Only the bottom drop must move a panel");
                              change.set(layout,
                                         take(move_panel(layout.read(), {std::get<std::string>(arguments.at("panel")),
                                                                         std::get<std::string>(arguments.at("target")),
                                                                         DockPlacement::bottom, 100})));
                          }));
    // Panel b stays where it is, and a left edge shows no target.
    check(app.validate(drag,
                       [&](std::optional<DockDrag>& value, Change& change) {
                           if (!value) return;
                           if (value->panel == "b") return change.fail("fixed_panel", "Panel b stays.");
                           if (value->target && value->target->placement == DockPlacement::left) value->target.reset();
                       })
              .empty(),
          "Checking the drag state differs");
    take(app.mount([&] {
        std::vector<Element> content;
        if (docked.read()) {
            std::vector<DockPanel> panels;
            for (const auto* panel : {"a", "b", "c"})
                panels.push_back({panel,
                                  std::string("Panel ") + panel,
                                  std::string("show.") + panel,
                                  {Text(std::string("Content ") + panel)}});
            const auto shown = drag.read();
            content.push_back(
                DockSpace("Panels", layout.read(), std::move(panels),
                          {.node = {.id = "dock", .style = {.height = Dimension::points(300)}},
                           .resize_action = "resize",
                           .indicator = shown && shown->target ? std::optional{shown->target->indicator} : std::nullopt,
                           .rearrange = DockRearrange{drag, "dock.move"}}));
        }
        return Column(std::move(content)).id("root");
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::pointer) {
        return take(app.dispatch({at(), data}, source));
    };
    const auto point = [&](std::string_view id, float fx, float fy) {
        const auto rect = box(app, id);
        return Point{rect.origin.x + rect.size.width * fx, rect.origin.y + rect.size.height * fy};
    };
    const auto shows = [&](std::string_view id) {
        return resolve_target(app.inspection(), AuthorIdTarget{std::string(id)}).value.has_value();
    };

    // A press stays an ordinary press until it travels the threshold.
    const auto a = center(app, "dock-stack-left-tab-a");
    check(!send(PointerDown{{1}, a}).consumed && app.pressed({1}) == "dock-stack-left-tab-a",
          "A tab press must stay ordinary");
    check(!send(PointerMove{{1}, {a.x + 2, a.y}}).consumed && !drag.read() && !app.captured(),
          "Travel below the threshold must not drag");
    const auto bottom = point("dock-stack-right", .5f, .95f);
    const auto started = send(PointerMove{{1}, bottom});
    check(started.consumed && started.replaced && started.executions.empty() && app.captured() == "dock" &&
              !app.pressed({1}) && drag.read() && drag.read()->panel == "a" && drag.read()->position == bottom &&
              drag.read()->target && drag.read()->target->stack == "right" &&
              drag.read()->target->placement == DockPlacement::bottom && shows("dock-indicator"),
          "A drag must stage its panel, pointer and target and end the ordinary press");
    check(send(PointerMove{{1}, point("dock-stack-right", .08f, .6f)}).consumed && drag.read() &&
              drag.read()->panel == "a" && !drag.read()->target && !shows("dock-indicator"),
          "A target the state's checks clear must show none");
    check(send(PointerMove{{1}, point("dock-stack-right", .08f, .6f)}).executions.empty(),
          "An unchanged drag must stage nothing");
    (void)send(PointerMove{{1}, bottom});
    const auto dropped = send(PointerUp{{1}, bottom});
    check(dropped.consumed && dropped.executions.size() == 1 &&
              dropped.executions.front().outcome.status == CommandOutcomeStatus::success &&
              dock_panel_stack(layout.read(), "a") != "left" && !shows("dock-stack-left") && !drag.read() &&
              !app.captured() && showed.empty(),
          "A release over the target must clear the drag and request one move, showing no panel");
    const auto moved = *dock_panel_stack(layout.read(), "a");
    const auto tab = "dock-stack-" + moved + "-tab-a";

    // A release over a cleared target, Escape and PointerCancel end the drag without a command.
    const auto cancelled = [&](InputEvent ending, CommandSource source) {
        (void)send(PointerDown{{2}, center(app, tab)});
        (void)send(PointerMove{{2}, point("dock-stack-right", .5f, .6f)});
        check(drag.read() && drag.read()->target && drag.read()->target->placement == DockPlacement::center,
              "The second drag differs");
        const auto ended = take(app.dispatch(ending, source));
        check(ended.consumed && ended.executions.empty() && !drag.read() && !app.captured() &&
                  dock_panel_stack(layout.read(), "a") == moved,
              "Ending a drag without a drop must move no panel");
    };
    cancelled({at(), KeyDown{Key::escape}}, CommandSource::keyboard);
    cancelled({at(), PointerCancel{{2}}}, CommandSource::pointer);
    (void)send(PointerDown{{3}, center(app, tab)});
    (void)send(PointerMove{{3}, point("dock-stack-right", .08f, .6f)});
    check(send(PointerUp{{3}, point("dock-stack-right", .08f, .6f)}).executions.empty() && !drag.read() &&
              dock_panel_stack(layout.read(), "a") == moved,
          "A release over a cleared target must request nothing");

    // Tab ends the drag and continues through ordinary routing.
    (void)send(PointerDown{{4}, center(app, tab)});
    (void)send(PointerMove{{4}, point("dock-stack-right", .5f, .6f)});
    check(drag.read() && !send(KeyDown{Key::tab}, CommandSource::keyboard).consumed && !drag.read(),
          "Tab must end the drag unconsumed");
    (void)send(PointerUp{{4}, point("dock-stack-right", .5f, .6f)});

    // A refused panel stays an ordinary press, so its release shows the panel.
    const auto b = center(app, "dock-stack-right-tab-b");
    (void)send(PointerDown{{5}, b});
    check(!send(PointerMove{{5}, {b.x + 6, b.y}}).consumed && !drag.read() && !app.captured() &&
              app.pressed({5}) == "dock-stack-right-tab-b",
          "A refused drag must leave the press");
    check(send(PointerUp{{5}, {b.x + 6, b.y}}).executions.size() == 1 && showed == std::vector<std::string>{"b"},
          "A refused drag's release must show the panel");

    // A disabled command drags nothing.
    (void)take(app.update([&](Change& change) { change.set(movable, false); }));
    (void)send(PointerDown{{6}, center(app, tab)});
    check(!send(PointerMove{{6}, point("dock-stack-right", .5f, .6f)}).consumed && !drag.read(),
          "A disabled command must drag nothing");
    (void)send(PointerCancel{{6}});
    (void)take(app.update([&](Change& change) { change.set(movable, true); }));

    // A replacement that shows the dragged tab in another stack keeps the drag; one without the DockSpace ends it.
    (void)send(PointerDown{{7}, center(app, tab)});
    (void)send(PointerMove{{7}, point("dock-stack-right", .5f, .6f)});
    check(drag.read() && drag.read()->panel == "a", "The last drag differs");
    (void)take(app.update([&](Change& change) {
        change.set(layout, take(move_panel(layout.read(), {"a", "right", DockPlacement::center})));
    }));
    check(drag.read() && drag.read()->panel == "a" && app.captured() == "dock" && shows("dock-stack-right-tab-a"),
          "A replacement that still shows the tab must keep the drag");
    (void)take(app.update([&](Change& change) { change.set(docked, false); }));
    check(!drag.read() && !app.captured() && !send(PointerUp{{7}, {10, 10}}).consumed,
          "A replacement without the DockSpace must end the drag");

    // The DockSpace's command must be registered, and its state the runtime's own.
    const auto rejected = [&](auto state_of, std::string command, std::string_view code) {
        Runtime other({.viewport = viewport, .text = &text});
        (void)other.command(Command("show.a", "Show").action("show.a"));
        (void)other.command(Command("dock.resize", "Resize").action("resize"));
        const auto state = state_of(other);
        auto result = other.mount(DockSpace("Panels", DockLayout{dock_stack("only", {"a"})}, {{"a", "A", "show.a", {}}},
                                            {.node = {.id = "dock"},
                                             .resize_action = "resize",
                                             .rearrange = DockRearrange{state, std::move(command)}}));
        check(!result && std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                                     [&](const Diagnostic& diagnostic) { return diagnostic.code == code; }),
              std::string(code) + " differs");
    };
    const auto own = [](Runtime& other) { return other.state("drag", std::optional<DockDrag>{}); };
    rejected(own, "dock.move", "runtime_rearrange");
    rejected([&](Runtime&) { return drag; }, "dock.move", "foreign_reactive_runtime");
    rejected(own, "", "dock_space_rearrange");
}

// The close button beside a DockSpace's tabs, and Delete on a tab, request the panel's close command.
void tab_close() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {420, 320}, .text = &text});
    std::int64_t tick = 0;
    const auto layout =
        app.state("layout", DockLayout{dock_split("main", DockAxis::horizontal, 120, dock_stack("left", {"a"}),
                                                  dock_stack("right", {"b", "c"}, "c"))});
    const auto closable = app.state("closable", true);
    (void)app.command(Command("dock.resize", "Resize").action("resize"));
    for (const auto* panel : {"a", "b", "c"}) {
        (void)app.command(Command(std::string("show.") + panel, "Show")
                              .action(std::string("show.") + panel)
                              .run([&, panel = std::string(panel)](Change& change) {
                                  change.set(layout, take(activate_panel(layout.read(), panel)));
                              }));
        (void)app.command(Command(std::string("close.") + panel, "Close")
                              .action(std::string("close.") + panel)
                              .enabled(closable)
                              .run([&, panel = std::string(panel)](Change& change) {
                                  change.set(layout, take(close_panel(layout.read(), panel)));
                              }));
    }
    // Panel a cannot be closed.
    take(app.mount([&] {
        std::vector<DockPanel> panels;
        for (const auto* panel : {"a", "b", "c"})
            panels.push_back({panel,
                              std::string("Panel ") + panel,
                              std::string("show.") + panel,
                              {Text(std::string("Content ") + panel)},
                              std::string(panel) == "a" ? std::string() : std::string("close.") + panel});
        return DockSpace(
            "Panels", layout.read(), std::move(panels),
            {.node = {.id = "dock", .style = {.height = Dimension::points(300)}}, .resize_action = "resize"});
    }));
    const auto send = [&](auto data, CommandSource source = CommandSource::keyboard) {
        return take(app.dispatch({std::chrono::microseconds{++tick}, data}, source));
    };
    const auto shows = [&](std::string_view id) {
        return resolve_target(app.inspection(), AuthorIdTarget{std::string(id)}).value.has_value();
    };
    const auto focus = [&](std::string id) {
        (void)take(app.update([&](Change& change) { change.focus(id); }));
        check(app.focused() == id, "The tab must take focus");
    };
    const auto before = layout.read();

    // A panel without a close command, a held key, a modifier and a disabled command close nothing.
    focus("dock-stack-left-tab-a");
    check(!shows("dock-stack-left-close") && send(KeyDown{Key::delete_key}).executions.empty(),
          "A panel without a close command must stay");
    focus("dock-stack-right-tab-c");
    check(send(KeyDown{Key::delete_key, {}, true}).executions.empty() &&
              send(KeyDown{Key::delete_key, {.control = true}}).executions.empty(),
          "A repeat and a modifier must close nothing");
    (void)take(app.update([&](Change& change) { change.set(closable, false); }));
    const auto refused = send(KeyDown{Key::delete_key});
    check(refused.consumed && refused.executions.empty() && layout.read() == before,
          "A disabled close command must close nothing");
    (void)take(app.update([&](Change& change) { change.set(closable, true); }));

    const auto closed = send(KeyDown{Key::delete_key});
    check(closed.consumed && closed.executions.size() == 1 && !dock_panel_open(layout.read(), "c") &&
              shows("dock-stack-right-tab-b") && !shows("dock-stack-right-tab-c"),
          "Delete must close the focused tab's panel once");
    const auto button = center(app, "dock-stack-right-close");
    (void)send(PointerDown{{1}, button}, CommandSource::pointer);
    check(send(PointerUp{{1}, button}, CommandSource::pointer).executions.size() == 1 && !shows("dock-stack-right") &&
              box(app, "dock-stack-left").size.width == box(app, "dock").size.width,
          "The close button must close the shown panel, and its empty stack leave");
    (void)take(app.update([&](Change& change) {
        change.set(layout, take(activate_panel(take(activate_panel(layout.read(), "b")), "c")));
    }));
    check(layout.read() == before && shows("dock-stack-right-close"), "Closed panels must open where they were");

    Runtime other({.viewport = viewport, .text = &text});
    (void)other.command(Command("dock.show", "Show").action("show"));
    (void)other.command(Command("dock.resize", "Resize").action("resize"));
    (void)other.command(Command("dock.close", "Close").action("close"));
    // Panel b, which is not shown, names a command that is not registered.
    const auto result = other.mount(DockSpace("Panels", DockLayout{dock_stack("only", {"a", "b"})},
                                              {{"a", "A", "show", {}, "close"}, {"b", "B", "show", {}, "missing"}},
                                              {.node = {.id = "dock"}, .resize_action = "resize"}));
    check(!result && std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                                 [](const Diagnostic& diagnostic) { return diagnostic.code == "runtime_dock_close"; }),
          std::string("An unregistered panel close command must reject: ") +
              (result.diagnostics.empty() ? "nothing" : result.diagnostics[0].code));
}

namespace {
// A clock that moves one nanosecond per reading, so every measured stage takes time.
class TickingClock final : public ProfileClock {
public:
    std::uint64_t now() noexcept override { return ++time; }
    std::uint64_t time = 0;
};
} // namespace

// The inspection is captured when it is read, and says what a capture of the accepted presentation says.
void lazy_inspection() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = viewport, .text = &text});
    const auto count = app.state("count", 0);
    (void)app.command(Command("app.add", "Add").run([count](Change& change) { change.set(count, count.read() + 1); }));
    take(app.mount([count] {
        return Column({Text("Count " + std::to_string(count.read())).id("count"), Button("Add", "app.add").id("add"),
                       Button("More", "app.add").id("more")});
    }));
    const auto matches = [&] {
        const auto shown = app.presentation();
        const auto expected = take(capture_inspection({&shown.tree, shown.styles, &shown.layout, {}, shown.focused}));
        const auto& actual = app.inspection();
        if (actual.generation != expected.generation || actual.semantics != expected.semantics ||
            actual.elements.size() != expected.elements.size())
            return false;
        for (std::size_t i = 0; i < expected.elements.size(); ++i) {
            auto element = actual.elements[i];
            element.source.reset();
            if (element != expected.elements[i]) return false;
        }
        return true;
    };
    const auto entry = [&](std::string_view id) {
        const auto& all = app.inspection();
        const auto node = take(resolve_target(all, AuthorIdTarget{std::string(id)}));
        return all.semantics.nodes[*all.elements[node.index].semantic];
    };
    check(matches(), "A mounted presentation is captured when it is read");
    take(app.invoke("app.add"));
    take(app.invoke("app.add"));
    check(take(app.semantic("count")).name == "Count 2" && matches(), "The capture follows the last replacement");
    const auto& held = app.inspection();
    for (const auto* id : {"add", "more"}) {
        take(app.dispatch({1us, FocusNext{}}, CommandSource::keyboard));
        const auto read = take(app.semantic(id));
        check(app.focused() == id && read.focused && read == entry(id) && matches(),
              "A focus move is in the semantic entry and in the capture");
    }
    check(held.generation == app.inspection().generation, "A reference stays valid across focus moves");
    check(!app.semantic("absent") && app.semantic("absent").diagnostics.front().code == "target_not_found",
          "An unknown author ID keeps its diagnostic");
}

// A host-owned profiler records each call as a frame with its stages, outcome and counters, and changes nothing the
// runtime presents.
void profiling() {
    PlaceholderTextShaper text;
    TickingClock clock;
    auto profiler = take(FrameProfiler::create({.enabled = true, .clock = &clock}));
    std::size_t prepared = 0;
    // The Button look's focus border is held at its unfocused color and its focus ring removed, so a focus move
    // changes no style.
    const StyleSheet unfocused{{{StyleSelector::of_id("add", {.focus = true}),
                                 {.border_color = std::get<Color>(default_token_value(WidgetToken::border)),
                                  .outline = std::optional<Outline>{}},
                                 {}}}};
    const auto run = [&](FrameProfiler* recorder) {
        auto app = std::make_unique<Runtime>(RuntimeOptions{.viewport = viewport,
                                                            .text = &text,
                                                            .sheet = &unfocused,
                                                            .prepare =
                                                                [&](const UiDrawList&) {
                                                                    ++prepared;
                                                                    return std::vector<Diagnostic>{};
                                                                },
                                                            .profiler = recorder});
        const auto broken = app->state("broken", false);
        const auto count = app->state("count", 0);
        (void)app->command(
            Command("app.add", "Add").run([count](Change& change) { change.set(count, count.read() + 1); }));
        (void)app->command(Command("app.break", "Break").run([broken](Change& change) { change.set(broken, true); }));
        (void)app->command(Command("app.refuse", "Refuse").run([](Change& change) {
            change.fail("app_refused", "The application refused the change.");
        }));
        (void)app->command(Command("app.idle", "Idle").run([](Change&) {}));
        take(app->mount([count, broken] {
            return Column({Text("Count " + std::to_string(count.read())).id("count"),
                           Button("Add", "app.add").id("add"),
                           Label("Name", broken.read() ? "" : "count").id("caption")});
        }));
        return app;
    };
    const auto frames = [&] { return profiler.snapshot().frames; };
    const auto last = [&] { return frames().back(); };
    const auto available = [](const FrameProfile& frame, CpuStage stage) {
        return frame.stage(stage).calls > 0 && frame.stage(stage).exclusive.status == SampleStatus::available;
    };
    const auto skipped = [](const FrameProfile& frame, CpuStage stage) {
        return frame.stage(stage).calls == 0 && frame.stage(stage).exclusive.status == SampleStatus::skipped;
    };

    auto app = run(&profiler);
    auto frame = last();
    check(frames().size() == 1 && frame.outcome == FrameOutcome::accepted &&
              frame.generation == app->inspection().generation,
          "Mounting records one accepted frame with the presentation's generation");
    check(frame.counter(WorkCounter::nodes) == app->presentation().tree.size() &&
              frame.counter(WorkCounter::draw_commands) == app->frame().commands.size() &&
              frame.counter(WorkCounter::semantic_nodes) == app->inspection().semantics.nodes.size() &&
              frame.counter(WorkCounter::layout_passes) >= 1u && !frame.counter(WorkCounter::commands),
          "Mounting counts the presentation's nodes, paint, semantics and layout passes, and no commands");
    for (const auto stage : {CpuStage::document_update, CpuStage::style, CpuStage::layout, CpuStage::semantics,
                             CpuStage::paint, CpuStage::render_prepare})
        check(available(frame, stage), "Mounting times every presentation stage");
    for (const auto stage :
         {CpuStage::commands, CpuStage::reactive, CpuStage::text, CpuStage::command_record, CpuStage::scalar_raster})
        check(skipped(frame, stage), "Stages the runtime does not run or separate are skipped");
    check(frame.stage(CpuStage::document_update).inclusive == frame.stage(CpuStage::document_update).exclusive,
          "The document update stage closes before styles resolve");

    check(take(app->invoke("app.add")).replaced, "The command replaces the presentation");
    frame = last();
    check(frame.stage(CpuStage::style).calls == 1, "Without hover, press or focus a replacement resolves styles once");
    check(frame.outcome == FrameOutcome::accepted && available(frame, CpuStage::commands) &&
              frame.counter(WorkCounter::commands) == 1u && frame.generation == app->inspection().generation,
          "A command's frame times its handler and counts it");

    const auto generation = app->inspection().generation;
    check(!app->invoke("app.break"), "A replacement that fails lowering is rejected");
    frame = last();
    check(frame.outcome == FrameOutcome::rejected && !frame.generation && !frame.counter(WorkCounter::nodes) &&
              frame.counter(WorkCounter::commands) == 1u && available(frame, CpuStage::document_update) &&
              app->inspection().generation == generation,
          "A rejected attempt records its work without a generation");
    check(!take(app->invoke("app.refuse")).replaced && last().outcome == FrameOutcome::unchanged &&
              skipped(last(), CpuStage::document_update),
          "A failed command changes nothing and composes nothing");
    check(!take(app->dispatch({1us, KeyDown{Key::a}}, CommandSource::keyboard)).replaced &&
              last().outcome == FrameOutcome::unchanged,
          "Input that changes nothing is an unchanged frame");
    const auto focused = take(app->dispatch({2us, FocusNext{}}, CommandSource::keyboard));
    check(app->focused() == "add" && !focused.replaced && last().outcome == FrameOutcome::unchanged &&
              available(last(), CpuStage::style) && skipped(last(), CpuStage::semantics) &&
              skipped(last(), CpuStage::paint) && take(app->semantic("add")).focused,
          "A focus move that changes no style runs no stage after styles, and is still observed");
    // Nothing here follows time, so the frame stands at a new time without being painted again.
    check(!take(app->advance(.5)).replaced && !take(app->advance(.5)).replaced, "Advancing keeps a static frame");
    const auto all = frames();
    const auto& advanced = all[all.size() - 2];
    for (const auto* still : {&advanced, &all.back()})
        for (const auto stage :
             {CpuStage::style, CpuStage::layout, CpuStage::semantics, CpuStage::paint, CpuStage::render_prepare})
            check(still->outcome == FrameOutcome::unchanged && skipped(*still, stage),
                  "Advancing a frame that does not follow time runs no stage");
    check(app->time() == .5, "Advancing keeps the time it was given");

    // A host frame around several calls records one frame, accepted when any call accepted.
    const auto recorded = profiler.snapshot().recorded;
    profiler.begin(77);
    (void)take(app->invoke("app.add"));
    (void)take(app->invoke("app.idle"));
    profiler.end(FrameOutcome::unchanged);
    frame = last();
    check(profiler.snapshot().recorded == recorded + 1 && frame.host_frame == 77u &&
              frame.outcome == FrameOutcome::accepted && frame.counter(WorkCounter::commands) == 2u &&
              frame.stage(CpuStage::commands).calls == 2,
          "A host frame around several calls records one frame with both calls' work");

    // Profiling off, and no profiler, present the same.
    profiler.enable(false);
    const auto readings = clock.time;
    (void)take(app->invoke("app.add"));
    check(clock.time == readings && profiler.snapshot().recorded == recorded + 1,
          "A disabled profiler reads no clock and records nothing");
    auto plain = run(nullptr);
    for (int i = 0; i < 3; ++i) (void)take(plain->invoke("app.add"));
    (void)take(plain->dispatch({2us, FocusNext{}}, CommandSource::keyboard));
    (void)take(plain->advance(.5));
    check(plain->frame() == app->frame() && take(plain->semantic("count")).name == "Count 3" &&
              take(app->semantic("count")).name == "Count 3" && plain->focused() == app->focused(),
          "Profiling changes neither paint nor semantics");
    check(prepared > 0, "The host's preparation ran");
}

// What the accepted presentation shows equals what every stage computes from scratch for its styles, whichever stages
// an update skipped. Copied styles and layout are a snapshot nothing holds, so nothing is shared with the runtime.
void check_full_stages(const Runtime& app, TextShaper& text, std::string_view step) {
    const auto shown = app.presentation();
    const std::vector<ResolvedStyle> styles(shown.styles.begin(), shown.styles.end());
    const LayoutResult layout = shown.layout;
    std::vector<Point> offsets(shown.tree.size());
    for (const auto& box : layout.boxes)
        if (box.scroll) offsets[box.node.index] = box.scroll->offset;
    const std::string at(step);
    check(take(compute_layout({&shown.tree, styles, app.viewport(), &text, offsets})) == layout,
          "Layout differs from the full stage: " + at);
    check(take(build_semantic_tree({&shown.tree, styles, &layout, shown.focused})) == app.inspection().semantics,
          "Semantics differ from the full stage: " + at);
    for (std::size_t i = 0; i < styles.size(); ++i)
        check(app.inspection().elements[i].style == styles[i], "Inspected styles differ: " + at);
    check(take(build_paint_list({&shown.tree, styles, &layout, &text, app.time()})) == app.frame(),
          "Paint differs from the full stage: " + at);
    for (float y = 1; y < app.viewport().height; y += 9)
        for (float x = 1; x < app.viewport().width; x += 13)
            check(take(hit_test({&shown.tree, styles, &layout}, {x, y})).target ==
                      take(hit_test(shown.hit(), {x, y})).target,
                  "Hit testing differs from the full stage: " + at);
}

// Interaction and time run only the stages the changed style fields reach, and present what the full stages do.
void stage_invalidation() {
    PlaceholderTextShaper text;
    TickingClock clock;
    auto profiler = take(FrameProfiler::create({.enabled = true, .clock = &clock}));
    const auto declared = [](auto set) {
        StyleDeclarations result;
        set(result);
        return result;
    };
    const auto place = [&](float left, std::int32_t order) {
        return declared([&](auto& d) {
            d.position = Position::absolute;
            d.left = std::optional<float>{left};
            d.top = std::optional<float>{0.f};
            d.z_index = order;
        });
    };
    // Hovering `paint` recolors it, `raise` moves it over its overlapping neighbor and `grow` lays out again.
    const StyleSheet sheet{{
        {StyleSelector::of_id("under"), place(10, 1), {}},
        {StyleSelector::of_id("raise"), place(0, 0), {}},
        {StyleSelector::of_id("paint", {.hover = true}),
         declared([](auto& d) { d.background = Color{1, 0, 0, 1}; }),
         {}},
        {StyleSelector::of_id("raise", {.hover = true}), declared([](auto& d) { d.z_index = 2; }), {}},
        {StyleSelector::of_id("grow", {.hover = true}), declared([](auto& d) { d.padding = Edges{9, 9, 9, 9}; }), {}},
    }};
    for (const bool eases : {false, true}) {
        Runtime app(
            {.viewport = viewport, .text = &text, .sheet = &sheet, .transitions = eases, .profiler = &profiler});
        (void)take(app.command(Command("app.go", "Go").run([](Change&) {})));
        const Transition fade{.properties = {.opacity = true, .background = true, .border_color = true, .color = true},
                              .duration = 1,
                              .easing = Easing::linear};
        take(app.mount(Column({Button("Paint", "app.go").id("paint").transition(fade),
                               Column({Button("Raise", "app.go").id("raise"), Button("Under", "app.go").id("under")})
                                   .id("pile")
                                   .height(30),
                               Button("Grow", "app.go").id("grow"), Button("Last", "app.go").id("last")})
                           .id("form")));
        const auto ran = [&](CpuStage stage) { return profiler.snapshot().frames.back().stage(stage).calls > 0; };
        std::int64_t now = 0;
        const auto move = [&](Point to) {
            return take(app.dispatch({std::chrono::microseconds(++now), PointerMove{{1}, to}}, CommandSource::pointer))
                .replaced;
        };
        check_full_stages(app, text, "mount");

        check(move(center(app, "paint")) && ran(CpuStage::style) && ran(CpuStage::paint) && !ran(CpuStage::layout) &&
                  !ran(CpuStage::semantics),
              "A recolored control must run style and paint alone");
        check_full_stages(app, text, "paint");
        if (eases) {
            check(app.transitioning(), "The recolored control must ease");
            for (const double time : {.25, .5}) {
                check(take(app.advance(time)).replaced && ran(CpuStage::paint) && !ran(CpuStage::style) &&
                          !ran(CpuStage::layout) && !ran(CpuStage::semantics),
                      "A frame of an easing color must run paint alone");
                check_full_stages(app, text, "easing");
            }
            take(app.advance(2));
            check_full_stages(app, text, "eased");
        }
        check(!take(app.advance(3)).replaced && !ran(CpuStage::paint) && app.time() == 3,
              "A settled frame must stand at a later time");

        // The left edge of the pile shows `raise` alone, the overlap whichever is over the other.
        const auto pile = take(resolve_target(app.inspection(), AuthorIdTarget{"raise"}));
        const auto corner = app.inspection().elements[pile.index].geometry->border_box.origin;
        const Point overlap{corner.x + 14, corner.y + 4};
        const auto over = [&] { return app.press_target(overlap); };
        check(over() == "under", "The later control must start over its neighbor");
        check(move({corner.x + 4, corner.y + 4}) && !ran(CpuStage::layout) && !ran(CpuStage::semantics) &&
                  over() == "raise",
              "A raised control must take input where it is shown, without layout");
        check_full_stages(app, text, "raise");

        check(move(center(app, "grow")) && ran(CpuStage::layout) && ran(CpuStage::semantics) && over() == "under",
              "A padded control must run layout and what reads it");
        check_full_stages(app, text, "grow");
        for (int i = 0; i < 5; ++i) {
            (void)take(app.dispatch({std::chrono::microseconds(++now), FocusNext{}}, CommandSource::keyboard));
            check_full_stages(app, text, "focus");
        }
        // A replacement resolves the pointer's and focus's states over the candidate's own resolution.
        (void)take(app.invoke("app.go"));
        check_full_stages(app, text, "replacement");
        (void)take(app.dispatch({std::chrono::microseconds(++now), PointerDown{{1}, center(app, "paint")}},
                                CommandSource::pointer));
        check_full_stages(app, text, "press");
        (void)take(app.dispatch({std::chrono::microseconds(++now), PointerUp{{1}, center(app, "paint")}},
                                CommandSource::pointer));
        check_full_stages(app, text, "release");
    }
}

// Replacements take the styles and layout that stand from the accepted presentation, and present what the full stages do.
void replacement_invalidation() {
    PlaceholderTextShaper text;
    TickingClock clock;
    auto profiler = take(FrameProfiler::create({.enabled = true, .clock = &clock}));
    StyleDeclarations hot;
    hot.padding = Edges{6, 6, 6, 6};
    const StyleSheet sheet{{{StyleSelector::of_id("grow", {.hover = true}), hot, {}}}};
    for (const bool eases : {false, true}) {
        Runtime app(
            {.viewport = {200, 150}, .text = &text, .sheet = &sheet, .transitions = eases, .profiler = &profiler});
        const auto label = app.state("label", std::string("Count 10"));
        const auto rows = app.state("rows", 6);
        const auto off = app.state("off", false);
        const auto wide = app.state("wide", false);
        (void)take(app.command(Command("app.go", "Go").run([](Change&) {})));
        take(app.mount([=] {
            std::vector<Element> items;
            for (int i = 0; i < rows.read(); ++i)
                items.push_back(
                    Row({Text("Row " + std::to_string(i)), Button("Go", "app.go").id("go" + std::to_string(i))}));
            return Column({Text(label).id("label"), Button("Grow", "app.go", {.disabled = off}).id("grow"),
                           Column(std::move(items)).id("list").style([] {
                               StyleDeclarations scrolls;
                               scrolls.overflow = Overflow::scroll;
                               scrolls.height = Dimension::points(60);
                               return scrolls;
                           }())})
                .id("root")
                .padding(wide.read() ? 8.f : 2.f);
        }));
        const auto passes = [&] {
            const auto frame = profiler.snapshot(1).frames.back();
            return frame.counter(WorkCounter::layout_passes).value_or(0);
        };
        const auto change = [&](const auto& signal, auto value) {
            (void)take(app.update([&](Change& change) { change.set(signal, value); }));
        };
        std::int64_t now = 0;
        const auto hover = [&](Point position) {
            (void)take(
                app.dispatch({std::chrono::microseconds(++now), PointerMove{{1}, position}}, CommandSource::pointer));
        };
        const auto run = [&](std::string_view held) {
            const std::string at(held);
            if (eases) take(app.advance(app.time() + 5));
            change(label, std::string("Count 10"));
            change(label, std::string("Count 11"));
            check(passes() == 0, "Text of the same size must keep the layout: " + at);
            check_full_stages(app, text, "same size, " + at);
            change(label, std::string("Count 1000"));
            check(passes() > 0, "Text of another size must be laid out: " + at);
            check_full_stages(app, text, "another size, " + at);
            change(off, true);
            check(passes() == 0, "A disabled control must keep the layout: " + at);
            check_full_stages(app, text, "disabled, " + at);
            change(off, false);
            check_full_stages(app, text, "enabled, " + at);
            change(rows, 9);
            check(passes() > 0, "Added rows must be laid out: " + at);
            check_full_stages(app, text, "added, " + at);
            change(rows, 6);
            check_full_stages(app, text, "removed, " + at);
            change(wide, true);
            check(passes() > 0, "Another padding must be laid out: " + at);
            check_full_stages(app, text, "padded, " + at);
            change(wide, false);
            check_full_stages(app, text, "unpadded, " + at);
            (void)take(app.update([](Change& change) { change.scroll("list", {0, 20}); }));
            check(passes() > 0 && app.scroll("list")->geometry.offset.y == 20,
                  "A scrolled box must be laid out: " + at);
            check_full_stages(app, text, "scrolled, " + at);
            (void)take(app.update([](Change&) {}));
            check(passes() == 0, "An unchanged presentation must keep the layout: " + at);
            check_full_stages(app, text, "unchanged, " + at);
            (void)take(app.update([](Change& change) { change.theme(dark_theme()); }));
            check_full_stages(app, text, "another theme, " + at);
            (void)take(app.update([](Change& change) {
                change.scroll("list", {0, 0});
                change.theme({});
            }));
            check_full_stages(app, text, "no theme, " + at);
        };
        run("at rest");
        hover(center(app, "go1"));
        run("hovering");
        hover(center(app, "grow"));
        (void)take(app.dispatch({std::chrono::microseconds(++now), FocusNext{}}, CommandSource::keyboard));
        change(label, std::string("Count 12"));
        check_full_stages(app, text, "hovering a control that grows");
        change(rows, 8);
        check_full_stages(app, text, "added while a control grows");
        // A rejected replacement leaves what the next one follows.
        check(!app.update([](Change& change) { change.reveal("missing"); }), "An unknown target must be rejected");
        change(label, std::string("Count 13"));
        check_full_stages(app, text, "after a rejection");
    }
}

// A change may bring the sheet and theme it already has each time, as an application that derives them from its state does.
void equal_appearance() {
    PlaceholderTextShaper text;
    const auto recolored = [](Color color) {
        StyleDeclarations hot;
        hot.background = color;
        return StyleSheet{{{StyleSelector::of_id("go", {.hover = true}), hot, {}}}};
    };
    const Color red{1, 0, 0, 1}, blue{0, 0, 1, 1};
    auto sheet = std::make_unique<StyleSheet>(recolored(red));
    auto theme = std::make_unique<Theme>(dark_theme());
    Runtime app({.viewport = viewport, .text = &text, .sheet = sheet.get(), .theme = theme.get()});
    const auto label = app.state("label", std::string("Go"));
    (void)take(app.command(Command("app.go", "Go").run([](Change&) {})));
    take(app.mount(Column({Text(label), Button("Go", "app.go").id("go")})));
    (void)take(
        app.dispatch({std::chrono::microseconds(1), PointerMove{{1}, center(app, "go")}}, CommandSource::pointer));
    const auto shown = [&] {
        const auto node = take(resolve_target(app.inspection(), AuthorIdTarget{"go"}));
        return app.presentation().styles[node.index].background;
    };
    const auto bring = [&](Color color, std::string value) {
        (void)take(app.update([&](Change& change) {
            change.sheet(recolored(color));
            change.theme(dark_theme());
            change.set(label, value);
        }));
        check(shown() == color, "The brought sheet must style the control");
        check_full_stages(app, text, value);
    };
    // The lent sheet and theme may go once a change that brings their equals is accepted.
    bring(red, "First");
    sheet.reset();
    theme.reset();
    bring(red, "Second");
    bring(red, "Third");
    bring(blue, "Fourth");
    bring(blue, "Fifth");
    bring(red, "Sixth");
}

// Texts are measured and shaped again only when they or their widths differ, or the shaper's revision does.
void kept_text() {
    struct Shaper final : TextShaper {
        PlaceholderTextShaper text;
        std::optional<std::uint64_t> revision = 1;
        float scale = 1;
        int measured = 0, shaped = 0;
        std::optional<std::uint64_t> shaping_revision() const override { return revision; }
        TextStyle scaled(TextStyle style) const {
            style.size *= scale;
            return style;
        }
        Result<TextMetrics> measure(std::string_view value, const TextStyle& style,
                                    const TextConstraints& constraints) override {
            ++measured;
            return text.measure(value, scaled(style), constraints);
        }
        Result<GlyphRun> shape(std::string_view value, const TextStyle& style,
                               const TextConstraints& constraints) override {
            ++shaped;
            return text.shape(value, scaled(style), constraints);
        }
    } text;
    StyleDeclarations hot, scrolls;
    hot.padding = Edges{9, 9, 9, 9};
    scrolls.overflow = Overflow::scroll;
    scrolls.height = Dimension::points(60);
    const StyleSheet sheet{{{StyleSelector::of_id("grow", {.hover = true}), hot, {}}}};
    Runtime app({.viewport = {200, 150}, .text = &text, .sheet = &sheet, .transitions = true});
    const auto label = app.state("label", std::string("Label"));
    const auto rows = app.state("rows", 8);
    (void)take(app.command(Command("app.go", "Go").run([](Change&) {})));
    take(app.mount([=] {
        std::vector<Element> items;
        for (int i = 0; i < rows.read(); ++i) items.push_back(Text("Row " + std::to_string(i)));
        return Column({Text(label),
                       Button("Grow", "app.go").id("grow").transition({.properties = {.padding = true}, .duration = 1}),
                       Column(std::move(items)).id("list").style(scrolls)})
            .id("root");
    }));
    // How often the work measured and shaped, once its frame proves equal to a full one.
    const auto count = [&](std::string_view name, auto work) {
        text.measured = text.shaped = 0;
        work();
        const std::pair counts{text.measured, text.shaped};
        check_full_stages(app, text, name);
        return counts;
    };
    using Counts = std::pair<int, int>;
    const auto scroll = [&](float y) {
        return [&app, y] { (void)take(app.update([&](Change& change) { change.scroll("list", {0, y}); })); };
    };
    const auto change = [&](const auto& signal, auto value) {
        return [&app, &signal, value] { (void)take(app.update([&](Change& c) { c.set(signal, value); })); };
    };
    check(count("scrolled text", scroll(10)) == Counts{0, 0}, "Scrolling measured or shaped a text");
    // Once to see that the accepted layout does not stand, then at each width it is laid out with.
    const auto renamed = count("renamed text", change(label, std::string("Longer label")));
    check(renamed.first > 0 && renamed.first <= 4 && renamed.second == 1, "Only the renamed text is measured");
    const auto added = count("added text", change(rows, 9));
    check(added.first > 0 && added.first <= 3 && added.second == 1, "Only the added text is measured");
    check(count("removed text", change(rows, 6)) == Counts{0, 0}, "Removing texts measured one");
    count("revealed text", [&] { (void)take(app.update([](Change& c) { c.reveal("grow"); })); });
    const auto grown = count("grown text", [&] {
        (void)take(app.dispatch({std::chrono::microseconds(1), PointerMove{{1}, center(app, "grow")}},
                                CommandSource::pointer));
    });
    check(grown.first <= 4, "A hovered control measured the texts around it");
    for (const double time : {.25, .5}) {
        const auto eased = count("eased text", [&] { take(app.advance(time)); });
        check(eased.first <= 4, "An easing control measured the texts around it");
    }
    take(app.advance(3));
    text.scale = 1.5f;
    text.revision = 2;
    check(count("another font", scroll(5)).first >= 8, "Another font must be measured");
    text.scale = 1;
    text.revision = std::nullopt;
    check(count("no promise", scroll(7)).first >= 8 && count("still none", scroll(9)).first >= 8,
          "A shaper that promises nothing must measure every text");
}

// An element the composition holds again lowers to what it lowered to before, with its values bound again: the
// presentation equals that of a runtime that composes every element afresh.
void repeated_elements() {
    PlaceholderTextShaper text;
    struct States {
        std::optional<Signal<std::string>> label;
        std::optional<Signal<bool>> off, checked, enabled;
        std::optional<Signal<float>> amount;
        std::optional<Signal<int>> extra;
    };
    const auto make = [](Runtime& app, States& states) {
        states.label = app.state("label", std::string("First"));
        states.off = app.state("off", false);
        states.checked = app.state("checked", false);
        states.enabled = app.state("enabled", true);
        states.amount = app.state("amount", .25f);
        states.extra = app.state("extra", 0);
        (void)take(app.command(Command("app.go", "Go").enabled(*states.enabled).run([](Change&) {})));
    };
    // The Slider is composed while lowering, from its state, and the loaded control binds nothing; the others bind theirs.
    UiDocument loaded;
    loaded.root.id = "loaded";
    loaded.root.properties["focusable"] = true;
    loaded.root.properties["disabled"] = false;
    loaded.root.events["activate"] = "app.go";
    loaded.root.children.push_back({.kind = NodeKind::text, .properties = {{"text", std::string("Loaded")}}});
    const auto compose = [&](const States& states) {
        return Column({Text(*states.label).id("label"), Button("Go", "app.go").id("go"),
                       Button("Off", "app.go", {.disabled = *states.off}).id("off"),
                       Checkbox("Check", bind(*states.checked), {.node = {.id = "check"}}),
                       Row({Slider("Amount", bind(*states.amount), {.minimum = 0, .maximum = 1, .step = .05f},
                                   {.node = {.id = "amount"}}),
                            Text("After")}),
                       Document(loaded)})
            .id("held");
    };
    Runtime held({.viewport = {300, 260}, .text = &text}), fresh({.viewport = {300, 260}, .text = &text});
    States held_states, fresh_states;
    make(held, held_states);
    make(fresh, fresh_states);
    const auto extras = [](int count) {
        std::vector<Element> items;
        for (int i = 0; i < count; ++i) items.push_back(Text("Extra " + std::to_string(i)));
        return Column(std::move(items));
    };
    const auto kept = compose(held_states);
    // The held element moves to another place when there are extras, and is the whole composition when there are none.
    take(held.mount([&, extra = *held_states.extra]() -> Element {
        return extra.read() == 0 ? kept : Column({extras(extra.read()), kept});
    }));
    take(fresh.mount([&, extra = *fresh_states.extra]() -> Element {
        return extra.read() == 0 ? compose(fresh_states) : Column({extras(extra.read()), compose(fresh_states)});
    }));
    std::int64_t now = 0;
    const auto both = [&](std::string_view step, auto work) {
        for (auto [app, states] : {std::pair{&held, &held_states}, std::pair{&fresh, &fresh_states}})
            work(*app, *states);
        const std::string at(step);
        check(held.presentation().tree.document() == fresh.presentation().tree.document(),
              "A held element must lower to the document a fresh one does: " + at);
        check(held.presentation().layout.boxes.size() == fresh.presentation().layout.boxes.size() &&
                  held.frame() == fresh.frame(),
              "A held element must paint what a fresh one does: " + at);
    };
    const auto set = [](auto member, auto value) {
        return [=](Runtime& app, States& states) {
            (void)take(app.update([&](Change& change) { change.set(*(states.*member), value); }));
        };
    };
    for (const int extra : {0, 2}) {
        both("extras", set(&States::extra, extra));
        both("text", set(&States::label, std::string("Second, longer")));
        both("text back", set(&States::label, std::string("First")));
        both("disabled value", set(&States::off, true));
        // Eligibility disables controls in the accepted document; a repeated one must not keep that.
        both("command disabled", set(&States::enabled, false));
        both("text while disabled", set(&States::label, std::string("Third")));
        both("command enabled", set(&States::enabled, true));
        both("enabled value", set(&States::off, false));
        both("checked", set(&States::checked, true));
        both("amount", set(&States::amount, .75f));
        ++now;
        both("focus", [&](Runtime& app, States&) {
            (void)take(app.dispatch({std::chrono::microseconds(now), FocusNext{}}, CommandSource::keyboard));
        });
        both("unchanged", [](Runtime& app, States&) { (void)take(app.update([](Change&) {})); });
        // Text a value brings is still checked.
        for (auto [app, states] : {std::pair{&held, &held_states}, std::pair{&fresh, &fresh_states}})
            check(std::ranges::any_of(
                      app->update([&](Change& change) { change.set(*states->label, std::string("\xff")); }).diagnostics,
                      [](const Diagnostic& error) { return error.code == "invalid_utf8"; }),
                  "A bound text must be valid UTF-8");
        both("after a rejection", set(&States::label, std::string("First")));
        both("unchecked", set(&States::checked, false));
        both("amount back", set(&States::amount, .25f));
    }
}

int main() {
    try {
        commands_and_routes();
        eligibility();
        rejection();
        resize();
        scrolling();
        text_editing();
        host_editing_paint();
        editor_scrolling();
        text_undo();
        editing_paint();
        clipboard();
        slider_capture();
        split_capture();
        scrollbar_capture();
        focus_request();
        interaction_styles();
        appearance();
        click_offsets();
        frame_time();
        effect_time();
        external_textures();
        text_edit_seeding();
        shader_fills();
        shader_checks();
        eased_fills();
        eased_geometry();
        eased_scrollbar();
        eased_scroll();
        turning();
        scaled_caret();
        motion_preferences();
        documents();
        bindings();
        value_bindings();
        command_handles();
        command_arguments();
        control_command_arguments();
        state_rules();
        decimal_and_tab_bindings();
        continuous_slider();
        radio_binding();
        combobox_popups();
        combobox_binding();
        color_picker_routing();
        searchable_combobox_routing();
        menu_routing();
        menu_bar_routing();
        several_menu_bars();
        deep_virtual_tree();
        command_palette_routing();
        modal_routing();
        claimed_input();
        world_press_ends();
        requested_modifiers();
        gamepad_leaves_groups();
        tooltips();
        dialog_popups();
        accessible_names();
        slider_names();
        number_scrub();
        number_adjust();
        number_binding();
        number_blur();
        number_blur_escape();
        kept_lists();
        typed_drag_drop();
        equal_updates();
        recorded_clicks();
        row_reorder();
        tab_rearrange();
        tab_close();
        ime_routing();
        replay_recording();
        host_integration();
        lazy_inspection();
        profiling();
        stage_invalidation();
        replacement_invalidation();
        equal_appearance();
        kept_text();
        repeated_elements();
        std::cout
            << "Runtime facade command, input, rejection, resize, scrolling, text editing, clipboard, caret placement, capture, focus, "
               "interaction style, appearance, click offset, frame time, document, binding, command handle, command argument, state rule, decimal, tab and radio binding, ComboBox popup and binding, ColorPicker, SearchableComboBox, menu, menu bar, command palette, number scrub, adjustment and binding, typed drag and drop, row reorder, tab rearrange, IME routing, replay recording, host integration, profiling and stage invalidation "
               "checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
