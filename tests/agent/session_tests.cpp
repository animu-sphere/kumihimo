#include <kumihimo/agent/session.hpp>
#include "../check.hpp"
#include <iostream>
#include <source_location>

using namespace kumihimo;
using namespace kumihimo::authoring;
using kumihimo::agent::Action;
using kumihimo::agent::Entry;

using kumihimo::agent::Status;
using kumihimo::test::check;
using kumihimo::test::has;

namespace {
template<class T> T take(Result<T> result) {
    if (!result) throw std::runtime_error(result.diagnostics.front().code + ": " + result.diagnostics.front().message);
    return std::move(*result.value);
}
AuthorIdTarget id(std::string value) { return {std::move(value)}; }

// A small form with one of each kind of control the actions differ on.
struct Form {
    PlaceholderTextShaper text;
    Runtime app{{.viewport = {320, 480}, .text = &text}};
    Signal<bool> enabled = app.state("enabled", false);
    Signal<TextEditState> name = app.state("name", take(make_text_edit_state(1, "Ada")));
    Signal<TextEditState> bias_draft = app.state("bias_draft", take(make_text_edit_state(2, "0.5")));
    Signal<float> bias = app.state("bias", 0.5f);
    Signal<bool> open = app.state("open", false);
    Signal<bool> dialog = app.state("dialog", false);
    Signal<std::string> picked = app.state("picked", std::string("root"));
    int saves = 0;
    agent::Session session{app};

    Form() {
        (void)app.command(Command("form.save", "Save").run([this](Change&) { ++saves; }));
        (void)app.command(Command("form.fail", "Fail").run([](Change& change) {
            change.fail("form_failed", "The form refused the change.");
        }));
        (void)app.command(Command("form.break", "Break").run([](Change& change) { change.focus("missing"); }));
        (void)app.command(Command("form.locked", "Locked").enabled(false));
        (void)app.command(Command("tree.pick", "Pick")
                              .parameter({.name = "key", .type = CommandParameterType::string})
                              .run([this](Change& change) {
                                  change.set(picked, std::get<std::string>(change.arguments().at("key")));
                              }));
        (void)app.command(
            Command("tree.toggle", "Toggle").run([this](Change& change) { change.set(open, !open.read()); }));
        (void)app.command(
            Command("form.dialog", "Dialog").run([this](Change& change) { change.set(dialog, !dialog.read()); }));
    }
    void mount() {
        take(app.mount([this] {
            const auto item = [](std::string key, std::string label, std::vector<TreeItem> children = {}) {
                TreeItem result;
                result.key = key;
                result.label = std::move(label);
                result.action = "tree.pick";
                result.children = std::move(children);
                result.arguments = {{"key", key}};
                return result;
            };
            auto root = item("root", "Scene", {item("leaf", "Lamp")});
            root.toggle_action = "tree.toggle";
            root.expanded = open.read();
            return Column({Column({Checkbox("Enabled", bind(enabled)).id("enabled"),
                                   authoring::TextInput("Name", bind(name)).id("name"),
                                   NumberInput("Bias", bind(bias_draft), bind(bias), NumberRange{0, 1, 0.01},
                                               {.node = {.id = "bias"}})})
                               .id("fields"),
                           TreeView("Items", picked.read(), {root}, {.node = {.id = "items"}}),
                           Column({Button("Save", "form.save").id("save"), Button("Locked", "form.locked").id("locked"),
                                   Button("Same", "form.save"), Button("Same", "form.save")})
                               .id("buttons"),
                           Dialog("Confirm", {Button("Close", "form.dialog").id("close")},
                                  {.node = {.id = "confirm"}, .open = dialog.read()})})
                .id("form");
        }));
    }
    std::vector<Entry> query(const agent::Query& query = {}) { return take(session.query(query)).entries; }
    Entry only(const agent::Query& filter, std::source_location at = std::source_location::current()) {
        auto found = query(filter);
        check(found.size() == 1, "The query at line " + std::to_string(at.line()) + " must match one entry, not " +
                                     std::to_string(found.size()));
        return found.front();
    }
};

void queries() {
    Form form;
    check(has(form.session.query().diagnostics, "runtime_unmounted", "") &&
              form.session.act({id("save")}).status == Status::refused &&
              has(form.session.invoke("form.save").diagnostics, "runtime_unmounted", ""),
          "Requests before mount must be refused");
    form.mount();
    const auto all = form.query();
    check(all.size() == take(capture_semantics(form.app.presentation().semantic(), 1)).nodes.size(),
          "An empty query must read every entry");

    const auto name = form.only({.id = "name"});
    check(name.role == SemanticRole::text_input && name.name == "Name" && name.value == "Ada" && name.enabled &&
              name.actions == std::vector{Action::activate, Action::focus, Action::set_value},
          "A text field's entry differs");
    check(form.only({.role = SemanticRole::button, .name = "Save"}).id == "save" &&
              form.query({.role = SemanticRole::button, .name = "Same"}).size() == 2 &&
              form.query({.name = "Nothing"}).empty(),
          "Role and name filters differ");
    const auto locked = form.only({.role = SemanticRole::button, .enabled = false});
    check(locked.id == "locked" && locked.actions.empty(), "A disabled control must be listed without actions");
    check(form.query({.action = Action::set_value}).size() == 2 &&
              form.only({.action = Action::expand}).name == "Scene" && form.query({.focused = true}).empty(),
          "Action and state filters differ");
    check(form.only({.selected = true}).name == "Scene" && form.only({.expanded = false}).name == "Scene",
          "Selection and expansion filters must skip entries without the state");
    check(form.query({.role = SemanticRole::button, .within = "buttons"}).size() == 4 &&
              form.query({.role = SemanticRole::button, .within = "fields"}).empty() &&
              form.query({.id = "name", .within = "name"}).empty(),
          "A scope must read the entries below an element, which needs no entry of its own");
    check(has(form.session.query({.within = "missing"}).diagnostics, "target_not_found", "/within"),
          "A missing scope must be reported");

    // A row the tree nests only logically is below its parent row.
    check(form.session.act({id("items-item-root"), Action::expand}).status == Status::succeeded &&
              form.only({.role = SemanticRole::tree_item, .within = "items-item-root"}).name == "Lamp" &&
              form.only({.name = "Lamp"}).parent == form.only({.name = "Scene"}).identity,
          "A scope must follow the semantic hierarchy");
}

void actions() {
    Form form;
    form.mount();
    auto& session = form.session;

    auto outcome = session.act({SemanticTarget{SemanticRole::checkbox, "Enabled"}});
    check(outcome.status == Status::succeeded && outcome.changed && form.enabled.read() &&
              outcome.executions.size() == 1 && outcome.executions[0].invocation.command == "state.enabled" &&
              outcome.executions[0].invocation.source == CommandSource::agent && outcome.diagnostics.empty(),
          "Activation by role and name differs");
    outcome = session.act({id("save")});
    check(outcome.status == Status::succeeded && !outcome.changed && form.saves == 1,
          "A command that changes no meaning must succeed unchanged");

    outcome = session.act({id("name"), Action::focus});
    check(outcome.status == Status::succeeded && outcome.changed && outcome.executions.empty() &&
              form.app.focused() == "name" && form.only({.focused = true}).id == "name",
          "Focus differs");
    check(!session.act({id("name"), Action::focus}).changed, "Focusing the focused control must change nothing");

    // Setting a value leaves focus where it is.
    outcome = session.act({id("bias"), Action::set_value, "0.25"});
    check(outcome.status == Status::succeeded && outcome.changed && form.bias.read() == 0.25f &&
              form.bias_draft.read().text == "0.25" && outcome.executions.size() == 2 && form.app.focused() == "name",
          "A number input must apply the value it is given");
    outcome = session.act({id("bias"), Action::set_value, "wide"});
    check(outcome.status == Status::failed && outcome.changed && !outcome.diagnostics.empty() &&
              form.bias.read() == 0.25f && form.bias_draft.read().text == "wide",
          "Text that is not a number must fail and stay as the draft");
    check(session.act({id("name"), Action::set_value, ""}).status == Status::succeeded &&
              form.name.read().text.empty() && form.only({.id = "name"}).value == "",
          "An empty value must clear a field");
    outcome = session.act({id("name"), Action::set_value, "a\nb"});
    check(outcome.status == Status::failed && !outcome.changed && form.name.read().text.empty(),
          "A line break in a single-line field must fail");
    take(form.app.ime({ImeStep::Kind::start}));
    check(has(session.act({id("name"), Action::set_value, "x"}).diagnostics, "composition_active",
              "/result/host/edit/operation") &&
              form.app.composing() == "name",
          "Setting a value must not end a person's composition");
    take(form.app.ime({ImeStep::Kind::cancel}));

    // An item is selected by activating it, and a branch lists only the expansion it can make now.
    check(session.act({id("items-item-root"), Action::expand}).status == Status::succeeded && form.open.read() &&
              session.act({id("items-item-leaf")}).status == Status::succeeded && form.picked.read() == "leaf" &&
              form.only({.role = SemanticRole::tree_item, .selected = true}).name == "Lamp",
          "Tree actions differ");
    check(has(session.act({id("items-item-root"), Action::expand}).diagnostics, "unsupported_action", "/action") &&
              session.act({id("items-item-root"), Action::collapse}).status == Status::succeeded && !form.open.read(),
          "An open branch must accept only collapse");

    // An entry without an author ID is named by the identity it was read with, until a replacement.
    const auto same = form.query({.name = "Same"});
    check(session.act({same[1].identity}).status == Status::succeeded && form.saves == 2,
          "An identity must address an entry without an author ID");
    outcome = session.act({same[1].identity});
    check(outcome.status == Status::refused && has(outcome.diagnostics, "stale_target", "/target") && form.saves == 2,
          "An identity read before a replacement must be stale");
}

void refusals() {
    Form form;
    form.mount();
    auto& session = form.session;
    const auto before = form.app.inspection();
    const auto refused = [&](const agent::Request& request, std::string_view code, std::string_view path) {
        const auto outcome = session.act(request);
        return outcome.status == Status::refused && !outcome.changed && outcome.executions.empty() &&
               has(outcome.diagnostics, code, path);
    };
    check(refused({id("missing")}, "target_not_found", "/target") &&
              refused({SemanticTarget{SemanticRole::link, "Save"}}, "target_not_found", "/target") &&
              refused({SemanticTarget{SemanticRole::button, "Same"}}, "ambiguous_target", "/target") &&
              refused({SemanticIdentity{99, 0}}, "stale_target", "/target"),
          "Missing, ambiguous and stale targets must be refused");
    check(refused({id("locked")}, "disabled_target", "/target") &&
              refused({id("confirm")}, "hidden_target", "/target") &&
              refused({id("fields")}, "unsupported_target", "/target"),
          "Disabled, hidden and container targets must be refused");
    check(refused({id("save"), Action::set_value, "x"}, "unsupported_action", "/action") &&
              refused({id("save"), Action::expand}, "unsupported_action", "/action") &&
              refused({id("name"), Action::set_value}, "missing_value", "/value") &&
              refused({id("save"), Action::activate, "x"}, "unexpected_value", "/value"),
          "Actions and values a target does not take must be refused");
    const auto invoked = [&](std::string_view command, CommandArguments arguments = {}) {
        return session.invoke(command, std::move(arguments));
    };
    check(invoked("form.missing").status == Status::refused && invoked("form.locked").status == Status::refused &&
              invoked("tree.pick").status == Status::refused &&
              invoked("tree.pick", {{"key", true}}).status == Status::refused && form.app.inspection() == before,
          "Unknown and disabled commands and wrong arguments must be refused without a change");

    // A request that ran is a failure, not a refusal.
    const auto failed = invoked("form.fail");
    check(failed.status == Status::failed && !failed.changed && failed.executions.size() == 1 &&
              failed.diagnostics.front().code == "form_failed",
          "A command that fails must report its diagnostic");
    const auto rejected = invoked("form.break");
    check(rejected.status == Status::failed && !rejected.changed && rejected.executions.empty() &&
              has(rejected.diagnostics, "runtime_focus_target", ""),
          "A rejected replacement must be reported as a failure");
    check(invoked("tree.pick", {{"key", std::string("leaf")}}).status == Status::succeeded &&
              form.picked.read() == "leaf",
          "A command must take typed arguments");

    // An open Modal blocks the controls behind it.
    check(invoked("form.dialog").changed && refused({id("save")}, "disabled_target", "/target") &&
              session.act({id("close")}).status == Status::succeeded &&
              session.act({id("save")}).status == Status::succeeded,
          "Controls behind a Modal must be refused while it is open");
}

void revisions() {
    Form form;
    check(!form.session.revision() && form.session.act({id("save")}).revision == 0, "Nothing is numbered before mount");
    form.mount();
    auto& session = form.session;
    check(take(session.revision()) == 1 && take(session.query()).revision == 1, "Revisions must start at one");
    // A command that changes no meaning replaces the presentation without a new revision.
    check(session.act({id("save")}).revision == 1 && take(session.revision()) == 1 &&
              take(session.changes_since(1)).diff.empty(),
          "A revision must not advance without a change");
    const auto edited = session.act({id("name"), Action::set_value, "Grace", 1});
    check(edited.revision == 2 && edited.changed, "An edit must advance the revision once");
    const auto changes = take(session.changes_since(1));
    const auto* value = changes.diff.find("name", SemanticChangeKind::value_changed);
    check(changes.from == 1 && changes.to == 2 && changes.diff.changes().size() == 1 && value &&
              std::get<std::string>(value->before) == "Ada" && std::get<std::string>(value->after) == "Grace" &&
              session.act({SemanticIdentity{changes.diff.to_generation(), *value->after_node}, Action::focus}).status ==
                  Status::succeeded,
          "The change since a revision must name what changed and address it");
    check(take(session.changes_since(1, {.kinds = {SemanticChangeKind::focus_changed}})).diff.changes().size() == 1 &&
              take(session.changes_since(1, {.scope = "items"})).diff.empty(),
          "Scope and kind filters must apply");

    // A person's change makes an earlier decision stale, in actions and commands alike.
    take(form.app.update([&](Change& change) { change.set(form.enabled, true); }));
    const auto saves = form.saves;
    const auto stale = session.act({.target = id("save"), .expected_revision = 3});
    check(stale.status == Status::refused && stale.revision == 4 && form.saves == saves &&
              has(stale.diagnostics, "stale_revision", "/expected_revision") &&
              has(session.invoke("form.save", {}, 3).diagnostics, "stale_revision", "/expected_revision") &&
              session.invoke("form.save", {}, 4).status == Status::succeeded,
          "A request decided on an earlier revision must be refused");
    check(has(session.changes_since(5).diagnostics, "unknown_revision", "/revision") &&
              has(session.changes_since(0).diagnostics, "unknown_revision", "/revision"),
          "A revision the session never had must be reported");

    // Retention by count and by bytes always keeps the present revision.
    for (const auto options :
         {agent::SessionOptions{.max_revisions = 2}, agent::SessionOptions{.max_revision_bytes = 1}}) {
        agent::Session bounded(form.app, options);
        const auto first = take(bounded.revision());
        (void)bounded.act({id("name"), Action::set_value, "one"});
        const bool kept = bool(bounded.changes_since(first));
        (void)bounded.act({id("name"), Action::set_value, "two"});
        check(kept == (options.max_revisions == 2) &&
                  has(bounded.changes_since(first).diagnostics, "resync_required", "/revision") &&
                  take(bounded.changes_since(first + 2)).diff.empty(),
              "An evicted revision must ask for a new read");
    }
}

void schemas() {
    Form form;
    check(!form.session.schema(), "A schema needs a mounted runtime");
    form.mount();
    const auto schema = take(form.session.schema());
    const auto listed = [&](std::string_view command) {
        return std::any_of(schema.commands.begin(), schema.commands.end(),
                           [&](const CommandInfo& info) { return info.descriptor.id == command; });
    };
    check(schema.revision == 1 && listed("tree.pick") && listed("state.enabled"),
          "Registered and generated commands must be listed");
    const auto names = agent::action_descriptors();
    for (std::size_t i = 0; i < names.size(); ++i)
        check(names[i].action == static_cast<Action>(i), "Descriptors must follow Action order");
    const auto json = agent::save_schema(schema);
    for (const auto* part : {R"("format":"kumihimo-agent-schema")", R"("version":1)", R"("revision":"1")",
                             R"("name":"set_value")", R"("id":"tree.pick")", R"("name":"key")", R"("kind":"Checkbox")"})
        check(json.find(part) != std::string::npos, part);
    check(json.back() == '\n' && json.find('\n') == json.size() - 1, "The schema must be one line");
}

// The same edits by keyboard and by the agent leave the same presentation, and both recordings play back.
void parity() {
    Form person, program;
    person.mount();
    program.mount();
    check(person.app.record().empty() && program.app.record().empty(), "Recording must start");
    std::vector<std::pair<std::string, CommandArguments>> typed, requested;
    std::int64_t tick = 0;
    const auto send = [&](auto data) {
        for (const auto& execution :
             take(person.app.dispatch({std::chrono::microseconds{++tick}, data}, CommandSource::keyboard)).executions)
            typed.emplace_back(execution.invocation.command, execution.invocation.arguments);
    };
    const auto act = [&](const agent::Request& request) {
        const auto outcome = program.session.act(request);
        check(outcome.status == Status::succeeded, "A request a person can make must succeed");
        for (const auto& execution : outcome.executions)
            requested.emplace_back(execution.invocation.command, execution.invocation.arguments);
    };
    const auto same = [&](std::string_view step) {
        check(own_semantic_records(person.app.inspection().semantics) ==
                      own_semantic_records(program.app.inspection().semantics) &&
                  person.app.frame() == program.app.frame() && typed == requested,
              step);
    };
    send(FocusNext{});
    send(Activate{});
    act({id("enabled"), Action::focus});
    act({id("enabled")});
    same("Toggling a Checkbox differs");
    send(FocusNext{});
    send(KeyDown{Key::a, {.control = true}});
    send(kumihimo::TextInput{"Grace"});
    // Control+A only selects, so its request is the one the agent does not make.
    typed.erase(typed.end() - 2);
    act({id("name"), Action::focus});
    act({id("name"), Action::set_value, "Grace"});
    same("Typing a name differs");
    send(FocusNext{});
    send(KeyDown{Key::a, {.control = true}});
    send(kumihimo::TextInput{"0.75"});
    typed.erase(typed.end() - 2);
    send(KeyDown{Key::enter});
    act({id("bias"), Action::focus});
    act({id("bias"), Action::set_value, "0.75"});
    same("Applying a number differs");
    send(FocusNext{});
    send(Navigate{Direction::right});
    send(Navigate{Direction::down});
    send(Activate{});
    act({id("items-item-root"), Action::focus});
    act({id("items-item-root"), Action::expand});
    act({id("items-item-leaf"), Action::focus});
    act({id("items-item-leaf")});
    same("Choosing a tree item differs");
    check(person.bias.read() == program.bias.read() && person.picked.read() == program.picked.read() &&
              person.picked.read() == "leaf",
          "The application state differs");
    for (auto* form : {&person, &program}) {
        const auto played = take(play_replay(take(form->app.recording()), form->text));
        check(played.generations.back().paint == form->app.frame(), "The recording must reach the last presentation");
    }
}
} // namespace

int main() {
    try {
        revisions();
        schemas();
        queries();
        actions();
        refusals();
        parity();
        std::cout << "Agent session tests passed.\n";
    } catch (const std::exception& failure) {
        std::cerr << failure.what() << '\n';
        return 1;
    }
}
