#include <kumihimo/agent/session.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include "../check.hpp"
#include <iostream>
#include <source_location>

using namespace kumihimo;
using namespace kumihimo::authoring;
using kumihimo::agent::Action;
using kumihimo::agent::Entry;
using kumihimo::agent::Outcome;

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
    agent::Session session{app, {.exposure = {.access = agent::Access::operate}}};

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
              outcome.commands.size() == 1 && outcome.commands[0].command == "state.enabled" &&
              outcome.diagnostics.empty(),
          "Activation by role and name differs");
    outcome = session.act({id("save")});
    check(outcome.status == Status::succeeded && !outcome.changed && form.saves == 1,
          "A command that changes no meaning must succeed unchanged");

    outcome = session.act({id("name"), Action::focus});
    check(outcome.status == Status::succeeded && outcome.changed && outcome.commands.empty() &&
              form.app.focused() == "name" && form.only({.focused = true}).id == "name",
          "Focus differs");
    check(!session.act({id("name"), Action::focus}).changed, "Focusing the focused control must change nothing");

    // Setting a value leaves focus where it is.
    outcome = session.act({id("bias"), Action::set_value, "0.25"});
    check(outcome.status == Status::succeeded && outcome.changed && form.bias.read() == 0.25f &&
              form.bias_draft.read().text == "0.25" && outcome.commands.size() == 2 && form.app.focused() == "name",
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
        return outcome.status == Status::refused && !outcome.changed && outcome.commands.empty() &&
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
    check(failed.status == Status::failed && !failed.changed && failed.commands.size() == 1 &&
              failed.diagnostics.front().code == "form_failed",
          "A command that fails must report its diagnostic");
    const auto rejected = invoked("form.break");
    check(rejected.status == Status::failed && !rejected.changed && rejected.commands.empty() &&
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
         {agent::SessionOptions{.exposure = {.access = agent::Access::operate}, .max_revisions = 2},
          agent::SessionOptions{.exposure = {.access = agent::Access::operate}, .max_revision_bytes = 1}}) {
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

bool lists(const agent::Schema& schema, std::string_view command) {
    return std::any_of(schema.commands.begin(), schema.commands.end(),
                       [&](const CommandInfo& info) { return info.descriptor.id == command; });
}

void exposure() {
    using agent::Access;
    Form form;
    form.mount();
    const auto refused = [](const Outcome& outcome, std::string_view code, std::string_view path) {
        return outcome.status == Status::refused && !outcome.changed && has(outcome.diagnostics, code, path);
    };
    // A host that says nothing lets a session read only.
    agent::Session reader(form.app);
    check(!take(reader.query()).entries.empty() && take(reader.query({.action = Action::activate})).entries.empty() &&
              refused(reader.act({id("save")}), "not_permitted", "/target") &&
              refused(reader.act({id("name"), Action::focus}), "not_permitted", "/target") &&
              refused(reader.invoke("form.save"), "not_permitted", "/command") &&
              lists(take(reader.schema()), "form.save") && form.saves == 0 && !form.app.focused(),
          "A session must read only unless its host says more");

    // The nearest named element decides, and a hidden one is answered as a missing one.
    agent::Session some(
        form.app,
        {.exposure = {.access = Access::none,
                      .elements = {{"fields", Access::operate}, {"bias", Access::read}, {"save", Access::read}},
                      .commands = {{"state.enabled", Access::operate}, {"tree.pick", Access::read}}}});
    const auto entries = take(some.query()).entries;
    std::vector<std::string> ids;
    for (const auto& entry : entries) ids.push_back(entry.id.value_or(""));
    check(std::find(ids.begin(), ids.end(), "enabled") != ids.end() &&
              std::find(ids.begin(), ids.end(), "save") != ids.end() &&
              std::find(ids.begin(), ids.end(), "locked") == ids.end() &&
              std::find(ids.begin(), ids.end(), "items-item-root") == ids.end() && !entries.front().parent,
          "Only exposed entries must be listed, under exposed parents");
    const auto hidden = some.act({id("locked")}), missing = some.act({id("nothing")});
    check(hidden.status == Status::refused && hidden.diagnostics == missing.diagnostics &&
              has(some.query({.within = "buttons"}).diagnostics, "target_not_found", "/within") &&
              refused(some.act({SemanticTarget{SemanticRole::button, "Locked"}}), "target_not_found", "/target") &&
              some.invoke("form.locked").diagnostics == some.invoke("form.nothing").diagnostics,
          "A hidden element or command must read as an unknown one");
    for (std::uint32_t i = 0; i < form.app.presentation().tree.size(); ++i) {
        const auto generation = form.app.presentation().commands.generation();
        const bool listed =
            std::any_of(entries.begin(), entries.end(), [&](const Entry& entry) { return entry.identity.node == i; });
        const auto probe = some.act({.target = SemanticIdentity{generation, i}, .action = Action::expand});
        check(listed || probe.diagnostics.front().code == "target_not_found" ||
                  probe.diagnostics.front().code == "unsupported_target",
              "An identity must not reach a hidden entry");
    }
    check(take(some.query({.action = Action::activate})).entries.size() == 1 &&
              some.act({id("enabled")}).status == Status::succeeded && form.enabled.read() &&
              refused(some.act({id("name"), Action::set_value, "x"}), "not_permitted", "/action") &&
              refused(some.act({id("bias"), Action::focus}), "not_permitted", "/target") &&
              some.act({id("name"), Action::focus}).status == Status::succeeded,
          "An action must need both its element and its command");
    const auto schema = take(some.schema());
    check(schema.commands.size() == 2 && lists(schema, "tree.pick") && lists(schema, "state.enabled") &&
              refused(some.invoke("tree.pick", {{"key", true}}), "not_permitted", "/command"),
          "The schema must list only exposed commands");

    // A hidden change is no change, and new rules apply at once without leaking earlier revisions.
    const auto before = take(some.revision());
    take(form.app.update([&](Change& change) { change.set(form.picked, std::string("leaf")); }));
    check(take(some.revision()) == before, "A hidden change must not advance the revision");
    some.expose({});
    check(take(some.query()).revision == before + 1 &&
              has(some.changes_since(before).diagnostics, "resync_required", "/revision") &&
              refused(some.act({id("enabled")}), "not_permitted", "/target"),
          "Replaced rules must apply to the next request");
}

// A sensitive text appears in nothing a session returns.
void sensitive_values() {
    using agent::Access;
    const std::string secret = "hunter2";
    Form form;
    form.mount();
    agent::Session session(form.app, {.exposure = {.access = Access::operate, .sensitive = {"fields", "items"}}});
    const auto leaks = [&](const std::string& text) { return text.find(secret) != std::string::npos; };
    const auto clean = [&](const Outcome& outcome) {
        for (const auto& diagnostic : outcome.diagnostics)
            if (leaks(diagnostic.message) || leaks(diagnostic.path) || leaks(diagnostic.code)) return false;
        for (const auto& command : outcome.commands)
            if (leaks(command.command) || !command.results.empty()) return false;
        return true;
    };
    const auto first = take(session.revision());
    auto outcome = session.act({id("name"), Action::set_value, secret});
    check(outcome.status == Status::succeeded && !outcome.changed && clean(outcome) && form.name.read().text == secret,
          "A sensitive field must take a value without reporting it");
    outcome = session.act({id("bias"), Action::set_value, secret});
    check(outcome.status == Status::failed && clean(outcome) && !outcome.diagnostics.empty() &&
              !outcome.diagnostics.front().code.empty(),
          "A failed sensitive edit must keep its code and not its message");
    take(form.app.update([&](Change& change) { change.set(form.enabled, true); }));
    const auto entries = take(session.query()).entries;
    for (const auto& entry : entries)
        check(!leaks(entry.name) && !(entry.value && leaks(*entry.value)), "An entry leaks a sensitive value");
    const auto name = take(session.query({.id = "name"})).entries.front();
    check(name.withheld && !name.value && name.name == "Name", "A sensitive field must keep its label only");
    const auto changes = save_semantic_diff(take(session.changes_since(first)).diff);
    check(changes && !leaks(*changes.value) && take(session.query({.name = secret})).entries.empty() &&
              !leaks(agent::save_schema(take(session.schema()))),
          "Changes and the schema must not hold a sensitive value");
}

// Glyphs as solid blocks, so any text shows in a picture.
struct Blocks final : GlyphRasterizer {
    std::uint64_t face_revision(FontId) const override { return 1; }
    Result<GlyphBitmap> rasterize(const GlyphRasterRequest&) override {
        return {GlyphBitmap{5, 7, 0, 7, std::vector<std::uint8_t>(35, 255)}, {}};
    }
};
// Gives what it is told to instead of a frame.
struct Broken final : FrameCapture {
    CaptureBackend backend() const override { return {"broken", "none"}; }
    Result<CapturedImage> capture(const CaptureRequest&) override { return answer; }
    Result<CapturedImage> answer;
};

void pictures() {
    using agent::Access;
    Form form;
    Blocks blocks;
    GlyphCache cache(blocks);
    CpuFrameCapture frames(&cache);
    check(has(form.session.capture().diagnostics, "capture_unavailable", "") && !form.session.captures(),
          "A session takes no pictures unless its host lets it");
    agent::Session session(form.app, {.exposure = {.access = Access::read}, .frames = &frames});
    check(has(session.capture().diagnostics, "runtime_unmounted", ""), "A picture before mount must be refused");
    form.mount();

    const auto plain = take(session.capture());
    const auto extent = take(capture_extent(form.app.viewport(), 1));
    const auto direct = take(frames.capture({0, form.app.viewport(), 1, extent, &form.app.frame()}));
    check(plain.image == direct && plain.revision == take(session.revision()) &&
              plain.viewport == form.app.viewport() &&
              plain.generation == form.app.presentation().commands.generation(),
          "With nothing withheld a picture is the accepted frame");

    // The part of a picture inside an element's box.
    const auto part = [&](const CapturedImage& image, std::string_view name) {
        const auto node = take(resolve_target(form.app.inspection(), AuthorIdTarget{std::string(name)}));
        const auto box = form.app.inspection().elements[node.index].geometry->border_box;
        std::vector<std::uint8_t> pixels;
        for (auto y = std::uint32_t(box.origin.y); y < std::uint32_t(box.origin.y + box.size.height); ++y)
            for (auto x = std::uint32_t(box.origin.x); x < std::uint32_t(box.origin.x + box.size.width); ++x)
                for (std::size_t k = 0; k < 4; ++k)
                    pixels.push_back(image.pixels[(std::size_t(y) * image.extent.width + x) * 4 + k]);
        return pixels;
    };
    // A sensitive value and a hidden element leave no trace, so what they hold makes no difference.
    session.expose({.access = Access::read, .elements = {{"save", Access::none}}, .sensitive = {"name"}});
    const auto withheld = take(session.capture());
    check(withheld.image.extent == plain.image.extent &&
              part(withheld.image, "enabled") == part(plain.image, "enabled") &&
              part(withheld.image, "locked") == part(plain.image, "locked"),
          "Exposed elements must keep their place and look");
    check(part(withheld.image, "name") != part(plain.image, "name") &&
              part(withheld.image, "save") != part(plain.image, "save"),
          "A picture shows what the host withholds");
    take(form.app.update([&](Change& change) { change.set(form.name, take(make_text_edit_state(3, "Xy"))); }));
    check(take(session.capture()).image == withheld.image, "A picture differs with a sensitive value");

    // An exposed element inside a hidden one still shows.
    session.expose({.access = Access::none, .elements = {{"enabled", Access::read}}});
    const auto nested = take(session.capture());
    check(part(nested.image, "enabled") == part(plain.image, "enabled") &&
              part(nested.image, "buttons") != part(plain.image, "buttons"),
          "An exposed element inside a hidden one must show");

    check(has(form.app.frame_without(std::vector{NodeHandle{0, 0}}).diagnostics, "stale_target", ""),
          "A node of another tree must be refused");
    Broken broken;
    agent::Session failing(form.app, {.frames = &broken});
    check(has(failing.capture().diagnostics, "capture_failed", ""), "A renderer without a frame must be reported");
    broken.answer.value = CapturedImage{{1, 1}, CaptureFormat::rgba8_srgb, {0, 0, 0, 0}};
    check(has(failing.capture().diagnostics, "capture_mismatch", ""), "A frame of another size must be refused");
}

// A withheld element that left the UI and still fades leaves no trace in a picture either.
void fading_pictures() {
    PlaceholderTextShaper text;
    Runtime app({.viewport = {64, 64}, .text = &text, .transitions = true});
    const auto shown = app.state("shown", true);
    if (const auto errors = app.mount([=] {
            std::vector<Element> rows;
            if (shown.read()) rows.push_back(Stack({}).id("secret").width(40.f).height(40.f).fill(Solid({1, 0, 0, 1})));
            return Column(std::move(rows)).id("root").style({.child_presence = ChildPresence{{}, {1, Easing::linear}}});
        });
        !errors)
        throw std::runtime_error(errors.diagnostics.front().message);
    CpuFrameCapture frames;
    agent::Session session(app,
                           {.exposure = {.access = agent::Access::read, .sensitive = {"secret"}}, .frames = &frames});
    (void)take(app.update([&](Change& change) { change.set(shown, false); }));
    (void)take(app.advance(.5));
    const auto fading = take(session.capture());
    const auto extent = take(capture_extent(app.viewport(), 1));
    check(app.transitioning() && take(frames.capture({0, app.viewport(), 1, extent, &app.frame()})) != fading.image,
          "The element must still fade in the application's frame");
    (void)take(app.advance(1));
    check(take(session.capture()).image == fading.image, "A picture shows a withheld element while it fades out");
}

// What a session did plays back to the frame it saw, and nothing withheld leaves in a recording.
void recordings() {
    using agent::Access;
    Form form;
    check(has(form.session.record(), "recording_unavailable", "") && !form.session.records() &&
              has(form.session.replay({}).diagnostics, "recording_unavailable", ""),
          "A session records nothing unless its host lets it");
    Blocks blocks;
    GlyphCache cache(blocks);
    CpuFrameCapture frames(&cache);
    const agent::SessionOptions options{.exposure = {.access = Access::operate},
                                        .frames = &frames,
                                        .recording = agent::RecordingOptions{{}, &form.text}};
    agent::Session session(form.app, options);
    check(has(session.record(), "runtime_unmounted", ""), "A recording before mount must be refused");
    form.mount();
    check(has(session.stop_recording().diagnostics, "recording_inactive", ""), "No recording was begun");

    check(session.record().empty() && has(session.record(), "recording_active", ""), "One recording at a time");
    check(session.act({id("name"), Action::set_value, "Grace"}).status == Status::succeeded &&
              session.act({id("enabled")}).status == Status::succeeded,
          "Acting while recording differs");
    take(form.app.dispatch(InputEvent{.data = FocusNext{}},
                           CommandSource::keyboard)); // A person's input is recorded too.
    const auto recording = take(session.stop_recording());
    const auto seen = take(session.capture());
    const auto played = take(session.replay(recording));
    check(played.steps == recording.steps.size() && played.steps >= 3 && played.generations > 1 &&
              played.viewport == seen.viewport && played.image == seen.image,
          "Playback must end at the picture the session took");
    (void)session.act({id("name"), Action::set_value, "Later"});
    check(take(session.replay(recording)).image == seen.image && form.name.read().text == "Later",
          "Playback must neither read nor change the running UI");

    auto other = recording;
    other.environment.text = {ReplayText::Kind::font_profile, "other", std::string(64, 'a')};
    check(has(session.replay(other).diagnostics, "text_service_unavailable", "/environment/text"),
          "A recording of another text service must be refused");

    // Whatever the rules withhold, even an element the UI does not have now, refuses or ends a recording.
    const std::vector<agent::Exposure> rules{{.access = Access::none},
                                             {.access = Access::operate, .elements = {{"later", Access::none}}},
                                             {.access = Access::operate, .commands = {{"form.save", Access::none}}},
                                             {.access = Access::operate, .sensitive = {"later"}}};
    for (const auto& rule : rules) {
        session.expose(options.exposure);
        check(session.record().empty(), "Recording must begin again");
        session.expose(rule);
        check(has(session.record(), "recording_withheld", ""), "A recording under these rules must be refused");
        session.expose(options.exposure);
        check(has(session.stop_recording().diagnostics, "recording_inactive", "") && !form.app.recording(),
              "Rules that withhold something must drop the recording");
    }
    // The host's own recording is left alone, and a session that ends takes its own with it.
    check(form.app.record().empty() && has(session.record(), "recording_active", "") &&
              has(session.stop_recording().diagnostics, "recording_inactive", "") && form.app.stop_recording(),
          "A session must not take the host's recording");
    {
        agent::Session brief(form.app, options);
        check(brief.record().empty(), "Another session must record");
    }
    check(!form.app.recording(), "A session that ends must end its recording");
}

// Invariants are checked on what the session may see.
void verification() {
    using agent::Access;
    Form form;
    const std::vector<UiInvariant> declared{
        {"save is shown", VisibleInvariant{id("save")}, {}},
        {"save is named", SemanticNameInvariant{SemanticTarget{SemanticRole::button, "Save"}, "Save"}, {}},
        {"locked is off", EnabledInvariant{id("locked"), false}, {}},
        {"locked is on", EnabledInvariant{id("locked")}, {}},
        {"save fits", InsideViewportInvariant{id("save")}, {}},
        {"buttons are apart", NoOverlapInvariant{id("save"), id("locked")}, {}},
    };
    check(has(form.session.verify(declared).diagnostics, "runtime_unmounted", ""), "Unmounted must be refused");
    form.mount();
    const auto statuses = [&](agent::Session& session, std::span<const UiInvariant> invariants) {
        std::string result;
        for (const auto& item : take(session.verify(invariants)).report.results)
            result += item.status == InvariantStatus::passed ? 'p' : item.status == InvariantStatus::failed ? 'f' : 'e';
        return result;
    };
    const auto verified = take(form.session.verify(declared));
    const auto save = form.only({.id = "save"}).identity;
    check(statuses(form.session, declared) == "pppfpp" && !verified.report.passed() &&
              verified.revision == take(form.session.revision()) && verified.report.viewport == Size{320, 480} &&
              SemanticIdentity{verified.generation, verified.report.results[0].observations[0].target.index} == save,
          "A report differs: " + statuses(form.session, declared));

    // Meaning can stay while layout breaks, and the present one is what counts.
    take(form.app.resize({40, 60}));
    check(take(form.session.revision()) == verified.revision && statuses(form.session, declared)[4] == 'f',
          "A report must be of the present layout");
    take(form.app.resize({320, 480}));

    // A hidden element cannot be checked, nor told from a missing one.
    agent::Session some(form.app, {.exposure = {.elements = {{"locked", Access::none}}}});
    const auto probe = [&](agent::Session& session, InvariantPredicate predicate) {
        const std::vector<UiInvariant> one{{"probe", std::move(predicate), {}}};
        auto result = take(session.verify(one)).report.results.front();
        check(result.status == InvariantStatus::error, "A probe must not be answered");
        return std::pair{result.observations.size(), result.diagnostics};
    };
    check(statuses(some, declared) == "ppeepe" &&
              probe(some, VisibleInvariant{id("locked")}) == probe(some, VisibleInvariant{id("nothing")}) &&
              probe(some, VisibleInvariant{SemanticTarget{SemanticRole::button, "Locked"}}) ==
                  probe(some, VisibleInvariant{SemanticTarget{SemanticRole::button, "Nothing"}}),
          "A hidden element differs: " + statuses(some, declared));
    agent::Session none(form.app, {.exposure = {.access = Access::none}});
    check(statuses(none, declared) == "eeeeee", "A session that sees nothing must check nothing");
    for (const auto& invariant : {UiInvariant{"path", VisibleInvariant{PathTarget{{0}}}, {}},
                                  UiInvariant{"point", VisibleInvariant{PointTarget{{1, 1}}}, {}}})
        check(has(form.session.verify({&invariant, 1}).diagnostics, "unsupported_target", "/invariants/0/target"),
              "Only names may address a target");
    const UiInvariant scoped{"scope", VisibleInvariant{id("save")}, form.app.presentation().tree.root()};
    check(has(form.session.verify({&scoped, 1}).diagnostics, "unsupported_scope", "/invariants/0/scope"),
          "A scope must be refused");

    // A withheld name is neither confirmed nor denied, also when it is guessed or expected empty.
    agent::Session sensitive(form.app, {.exposure = {.sensitive = {"save", "name"}}});
    for (const auto expected : {"Save", "Other", ""}) {
        const std::vector<UiInvariant> named{{"named", SemanticNameInvariant{id("save"), expected}, {}},
                                             {"label", SemanticNameInvariant{id("name"), "Name"}, {}}};
        const auto report = take(sensitive.verify(named)).report;
        check(report.results[0].status == InvariantStatus::error && !report.results[0].observations[0].semantic_name &&
                  has(report.results[0].diagnostics, "invariant_withheld", "/invariants/0/target") &&
                  report.results[1].status == InvariantStatus::passed,
              "A withheld name must not be answered");
    }
}

// The same edits by keyboard and by the agent leave the same presentation, and both recordings play back.
void parity() {
    Form person, program;
    person.mount();
    program.mount();
    check(person.app.record().empty() && program.app.record().empty(), "Recording must start");
    std::vector<std::string> typed, requested;
    std::int64_t tick = 0;
    const auto send = [&](auto data) {
        for (const auto& execution :
             take(person.app.dispatch({std::chrono::microseconds{++tick}, data}, CommandSource::keyboard)).executions)
            typed.push_back(execution.invocation.command);
    };
    const auto act = [&](const agent::Request& request) {
        const auto outcome = program.session.act(request);
        check(outcome.status == Status::succeeded, "A request a person can make must succeed");
        for (const auto& command : outcome.commands) requested.push_back(command.command);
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

void operations() {
    Form form;
    const auto run = [](const JsonValue::Object& arguments) { return Result<JsonValue::Object>{arguments, {}}; };
    const agent::Operation describe{.name = "scene.describe", .description = "Describes an object.", .run = run};
    auto& session = form.session;
    // They need no UI, since the host answers them itself.
    check(session.offer(describe).empty() && session.operations().size() == 1 &&
              session.operation("scene.describe") == session.operation("scene_describe") &&
              session.operation("scene.describe")->name == "scene.describe" && !session.operation("scene"),
          "An operation must be found by both spellings of its name");
    const auto refuses = [&](auto&& change, const char* code, const char* path) {
        auto operation = describe;
        operation.name = "other";
        change(operation);
        return has(session.offer(operation), code, path) && session.operations().size() == 1;
    };
    for (const std::string name :
         {"", "1st", ".a", "a b", "a/b", "caf\xc3\xa9", "ui.query", "ui_act", "agent.x", "rpc.x"})
        check(refuses([&](auto& operation) { operation.name = name; }, "invalid_operation", "/name"),
              "This name must be refused: " + name);
    check(refuses([](auto& operation) { operation.name = std::string(65, 'a'); }, "invalid_operation", "/name") &&
              refuses([](auto& operation) { operation.name = "scene_describe"; }, "duplicate_operation", "/name") &&
              refuses([](auto& operation) { operation.title = "\xff"; }, "invalid_operation", "/title") &&
              refuses([](auto& operation) { operation.description = ""; }, "invalid_operation", "/description") &&
              refuses([](auto& operation) { operation.run = nullptr; }, "invalid_operation", "/run"),
          "Incomplete operations must be refused");
    for (const auto schema : {"", "{", "[]", "{}", R"({"type":"array"})", R"({"type":["object"]})"})
        check(refuses([&](auto& operation) { operation.input_schema = schema; }, "invalid_operation", "/input_schema"),
              std::string("This schema must be refused: ") + schema);
    for (const std::string name : std::vector<std::string>{"uikit", "agents.list", std::string(64, 'b')}) {
        auto more = describe;
        more.name = name;
        check(session.offer(more).empty() && session.withdraw(name), "This name must be taken: " + name);
    }
    auto early = describe;
    early.name = "a";
    check(session.offer(early).empty() && session.operations().front()->name == "a", "Operations are ordered by name");
    const auto kept = session.operation("scene.describe");
    check(session.withdraw("scene.describe") && !session.withdraw("scene.describe") &&
              !session.operation("scene.describe") && kept->run({}),
          "A withdrawn operation is gone, except for who holds it");
    // What it returns tells a success, a refusal and a failure apart.
    const auto failure = agent::OperationResult::failure({{"revision", JsonValue{12.}}});
    const agent::OperationResult refusal(std::nullopt, {{"no_such_object", Severity::error, "/path", "No.", {}}});
    check(!kept->run({}).failed && failure && failure.failed && failure.value->contains("revision") && !refusal &&
              !refusal.failed && refusal.diagnostics.size() == 1,
          "The outcomes of an operation differ");
}
} // namespace

int main() {
    try {
        revisions();
        schemas();
        exposure();
        sensitive_values();
        pictures();
        fading_pictures();
        recordings();
        verification();
        queries();
        actions();
        refusals();
        parity();
        operations();
        std::cout << "Agent session tests passed.\n";
    } catch (const std::exception& failure) {
        std::cerr << failure.what() << '\n';
        return 1;
    }
}
