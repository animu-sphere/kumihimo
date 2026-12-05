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
    check(has(app.dispatch({5us, KeyDown{Key::a}}, CommandSource::keyboard).diagnostics, "runtime_input", "") &&
              !app.invoke("app.missing"),
          "Unsupported input and unknown commands must be rejected");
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
} // namespace

int main() {
    try {
        commands_and_routes();
        eligibility();
        rejection();
        resize();
        std::cout << "Runtime facade command, input, rejection and resize checks passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
