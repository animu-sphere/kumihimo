#include <kumihimo/agent/session.hpp>
#include <kumihimo/inspection/offscreen_runner.hpp>
#include <kumihimo/ui/view_schema.hpp>
#include "../inspection/command_json.hpp"
#include "../ui/json_detail.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <utility>

namespace kumihimo::agent {
namespace {
Diagnostic error(std::string code, std::string path, std::string message) {
    return {std::move(code), Severity::error, std::move(path), std::move(message), {}};
}
Diagnostic unmounted() { return error("runtime_unmounted", {}, "Mount the runtime first."); }

// The binding of an action that requests one; focus and set_value have none.
std::string_view binding(Action action) {
    switch (action) {
        case Action::activate:
            return "activate";
        case Action::expand:
            return "expand";
        case Action::collapse:
            return "collapse";
        case Action::focus:
        case Action::set_value:
            break;
    }
    return {};
}

// The accepted presentation as one session may see it.
struct Seen {
    SemanticTree tree;           // Without hidden entries and withheld texts; children of a hidden entry move up.
    std::vector<Access> access;  // By document preorder index.
    std::vector<bool> sensitive; // Likewise.
    bool visible(NodeHandle node) const { return access[node.index] != Access::none; }
};

Result<Seen> see(const authoring::Runtime& runtime, const Exposure& exposure) {
    if (!runtime.mounted()) return {std::nullopt, {unmounted()}};
    const auto presentation = runtime.presentation();
    auto projected = build_semantic_tree(presentation.semantic());
    if (!projected) return {std::nullopt, std::move(projected.diagnostics)};
    const auto& tree = presentation.tree;
    Seen seen;
    seen.access.assign(tree.size(), exposure.access);
    seen.sensitive.assign(tree.size(), false);
    for (std::uint32_t i = 0; i < tree.size(); ++i) {
        const NodeHandle node{tree.root().tree, i};
        if (const auto& id = tree.get(node)->id) {
            if (const auto named = exposure.elements.find(*id); named != exposure.elements.end())
                seen.access[i] = named->second;
            if (exposure.sensitive.contains(*id)) seen.sensitive[i] = true;
        }
        for (const auto child : tree.children(node)) {
            seen.access[child.index] = seen.access[i];
            seen.sensitive[child.index] = seen.sensitive[i];
        }
    }
    auto& nodes = projected.value->nodes;
    // Where each entry, or the nearest visible one above a hidden entry, went.
    std::vector<std::uint32_t> kept(nodes.size(), no_semantic_parent);
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        auto& node = nodes[i];
        const auto parent = node.parent == no_semantic_parent ? no_semantic_parent : kept[node.parent];
        kept[i] = parent;
        if (!seen.visible(node.node)) continue;
        kept[i] = static_cast<std::uint32_t>(seen.tree.nodes.size());
        node.parent = parent;
        if (seen.sensitive[node.node.index]) {
            // Text roles must carry a value in a semantic snapshot, so it is emptied rather than removed.
            if (node.value) node.value->clear();
            if (node.name_source == NameSource::content) {
                node.name.clear();
                node.name_source = NameSource::none;
            }
        }
        seen.tree.nodes.push_back(std::move(node));
    }
    return {std::move(seen), {}};
}

// The host action that an action of this entry requests, if any.
const SemanticAction* requested(const SemanticNode& node, Action action) {
    const auto wanted = action == Action::set_value ? binding(Action::activate) : binding(action);
    const auto found = std::find_if(node.actions.begin(), node.actions.end(),
                                    [&](const auto& item) { return item.binding == wanted; });
    return found == node.actions.end() ? nullptr : &*found;
}

bool offers(const authoring::Runtime& runtime, const SemanticNode& node, Action action) {
    if (action == Action::focus) return node.focusable;
    if (action == Action::set_value && !(node.enabled && runtime.takes_text(node.node))) return false;
    return requested(node, action) != nullptr;
}

// The entries below the element, following document parents and, for rows a tree nests only logically, semantic ones.
std::vector<bool> below(const UiTree& tree, const std::vector<SemanticNode>& nodes, NodeHandle scope) {
    std::vector<bool> inside(tree.size(), false), result(nodes.size(), false);
    inside[scope.index] = true;
    for (std::uint32_t i = scope.index; i < tree.size(); ++i)
        if (inside[i])
            for (const auto child : tree.children(NodeHandle{scope.tree, i})) inside[child.index] = true;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto parent = nodes[i].parent;
        result[i] = nodes[i].node != scope &&
                    (inside[nodes[i].node.index] ||
                     (parent != no_semantic_parent && (nodes[parent].node == scope || result[parent])));
    }
    return result;
}

Result<SemanticNode> resolve(const authoring::Runtime& runtime, const Seen& seen, const Target& target) {
    const auto& nodes = seen.tree.nodes;
    const auto fail = [](std::string code, std::string message) {
        return Result<SemanticNode>{std::nullopt, {error(std::move(code), "/target", std::move(message))}};
    };
    const auto presentation = runtime.presentation();
    std::optional<NodeHandle> node;
    if (const auto* id = std::get_if<AuthorIdTarget>(&target)) {
        node = presentation.tree.find(id->id);
        if (!node || !seen.visible(*node)) return fail("target_not_found", "No element has this author ID.");
    } else if (const auto* semantic = std::get_if<SemanticTarget>(&target)) {
        std::size_t matches = 0;
        for (const auto& item : nodes)
            if (item.role == semantic->role && item.name == semantic->name && !matches++) node = item.node;
        if (!matches) return fail("target_not_found", "No entry has this role and name.");
        if (matches > 1)
            return fail("ambiguous_target",
                        std::to_string(matches) + " entries have this role and name; use an author ID or an identity.");
    } else {
        const auto& identity = std::get<SemanticIdentity>(target);
        if (identity.generation != presentation.commands.generation() || identity.node >= presentation.tree.size())
            return fail("stale_target", "The entry was read before a replacement; query it again.");
        node = NodeHandle{presentation.tree.root().tree, identity.node};
        if (!seen.visible(*node)) return fail("target_not_found", "No entry has this identity.");
    }
    const auto entry =
        std::find_if(nodes.begin(), nodes.end(), [&](const SemanticNode& item) { return item.node == *node; });
    if (entry != nodes.end()) return {*entry, {}};
    const auto& boxes = presentation.layout.boxes;
    const auto box =
        std::find_if(boxes.begin(), boxes.end(), [&](const LayoutBox& item) { return item.node == *node; });
    if (box == boxes.end() || !box->visible) return fail("hidden_target", "The target is hidden.");
    return fail("unsupported_target",
                "The target has no semantic entry; name the control, not its label or container.");
}

constexpr std::array<ActionDescriptor, 5> descriptors{{
    {Action::activate, "activate", "Do what pressing the control does; select an item, tab or option.", false},
    {Action::focus, "focus", "Give the control keyboard focus and scroll it into view.", false},
    {Action::set_value, "set_value", "Replace a text field's whole text; a number input also applies it.", true},
    {Action::expand, "expand", "Open a collapsed branch or list.", false},
    {Action::collapse, "collapse", "Close an expanded branch or list.", false},
}};

bool takes_object(const std::vector<CommandParameter>& parameters) {
    return std::any_of(parameters.begin(), parameters.end(), [](const CommandParameter& parameter) {
        return parameter.type == CommandParameterType::object_id || takes_object(parameter.fields);
    });
}

// Whether these rules keep anything from the caller, in the present UI or a later one.
bool withholds(const Exposure& exposure) {
    const auto hides = [](const auto& named) {
        return std::any_of(named.begin(), named.end(), [](const auto& item) { return item.second == Access::none; });
    };
    return exposure.access == Access::none || !exposure.sensitive.empty() || hides(exposure.elements) ||
           hides(exposure.commands);
}

std::size_t bytes(const SemanticSnapshot& snapshot) {
    auto result = sizeof(SemanticSnapshot);
    for (const auto& record : snapshot.nodes) {
        result += sizeof(SemanticRecord) + record.name.size() + (record.id ? record.id->size() : 0) +
                  (record.value ? record.value->size() : 0);
        for (const auto& action : record.actions)
            result += sizeof(SemanticAction) + action.binding.size() + action.action.size();
    }
    return result;
}
} // namespace

std::span<const ActionDescriptor> action_descriptors() noexcept { return descriptors; }

std::string save_schema(const Schema& schema) {
    using Array = JsonValue::Array;
    using Object = JsonValue::Object;
    const auto text = [](std::string_view value) { return JsonValue{std::string(value)}; };
    Array actions, commands, objects;
    for (const auto& action : descriptors)
        actions.push_back(JsonValue{Object{{"name", text(action.name)},
                                           {"description", text(action.description)},
                                           {"takes_value", JsonValue{action.takes_value}}}});
    for (const auto& command : schema.commands) commands.push_back(kumihimo::detail::write_command_json(command));
    for (const auto& id : schema.objects) objects.push_back(text(id));
    auto view = kumihimo::detail::parse_json(authoring::save_view_schema(), max_serialized_semantic_bytes, 300000);
    return kumihimo::detail::write_json_value(JsonValue{Object{{"format", text("kumihimo-agent-schema")},
                                                               {"version", JsonValue{1.}},
                                                               {"revision", text(std::to_string(schema.revision))},
                                                               {"actions", JsonValue{std::move(actions)}},
                                                               {"commands", JsonValue{std::move(commands)}},
                                                               {"objects", JsonValue{std::move(objects)}},
                                                               {"view", std::move(view.value.value().root)}}}) +
           '\n';
}

void Session::expose(Exposure exposure) {
    options_.exposure = std::move(exposure);
    revisions_.clear();
    bytes_ = 0;
    // What the UI showed under these rules must not leave with a recording begun before them.
    if (recording_ && withholds(options_.exposure)) (void)stop_recording();
}

namespace {
std::string operation_key(std::string_view name) {
    std::string key(name);
    std::replace(key.begin(), key.end(), '.', '_');
    return key;
}
} // namespace

std::vector<Diagnostic> Session::offer(Operation operation) {
    const auto invalid = [](const char* path, std::string message) {
        return std::vector{error("invalid_operation", path, std::move(message))};
    };
    const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    const auto& name = operation.name;
    if (name.empty() || name.size() > 64 || !letter(name.front()) ||
        !std::all_of(name.begin(), name.end(),
                     [&](char c) { return letter(c) || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'; }))
        return invalid("/name", "Use 1 to 64 letters, digits, '.', '_' and '-', beginning with a letter.");
    auto key = operation_key(name);
    for (const auto prefix : {"agent_", "ui_", "rpc_"})
        if (key.starts_with(prefix)) return invalid("/name", "Names that begin with agent, ui or rpc are reserved.");
    if (!detail::valid_utf8(operation.title)) return invalid("/title", "Use UTF-8.");
    if (operation.description.empty() || !detail::valid_utf8(operation.description))
        return invalid("/description", "Describe the operation in UTF-8.");
    const auto& written = operation.input_schema;
    const auto schema = detail::parse_json(written, written.size(), written.size());
    const auto* object = schema ? std::get_if<JsonValue::Object>(&schema.value->root.value) : nullptr;
    const auto type = object ? object->find("type") : JsonValue::Object::const_iterator{};
    if (!object || type == object->end() || type->second != JsonValue{std::string("object")})
        return invalid("/input_schema", "Give a JSON Schema object with \"type\": \"object\".");
    if (!operation.run) return invalid("/run", "Give the function that runs the operation.");
    if (operations_.contains(key))
        return {error("duplicate_operation", "/name", "An operation has this name already.")};
    operations_.emplace(std::move(key), std::make_shared<const Operation>(std::move(operation)));
    return {};
}
bool Session::withdraw(std::string_view name) { return operations_.erase(operation_key(name)) != 0; }
std::shared_ptr<const Operation> Session::operation(std::string_view name) const {
    const auto found = operations_.find(operation_key(name));
    return found == operations_.end() ? nullptr : found->second;
}
std::vector<std::shared_ptr<const Operation>> Session::operations() const {
    std::vector<std::shared_ptr<const Operation>> result;
    for (const auto& [key, operation] : operations_) result.push_back(operation);
    return result;
}

std::vector<Diagnostic> Session::observe() {
    auto seen = see(*runtime_, options_.exposure);
    if (!seen) return std::move(seen.diagnostics);
    const auto presentation = runtime_->presentation();
    SemanticSnapshot snapshot;
    snapshot.generation = presentation.commands.generation();
    snapshot.node_count = static_cast<std::uint32_t>(presentation.tree.size());
    snapshot.nodes = own_semantic_records(seen.value->tree);
    if (!revisions_.empty() && revisions_.back().snapshot.nodes == snapshot.nodes) {
        // The same meaning in a later generation; its identities address the present tree.
        revisions_.back().snapshot.generation = snapshot.generation;
        revisions_.back().snapshot.node_count = snapshot.node_count;
        return {};
    }
    const auto size = bytes(snapshot);
    revisions_.push_back({++last_, size, std::move(snapshot)});
    bytes_ += size;
    while (revisions_.size() > 1 &&
           (revisions_.size() > options_.max_revisions || bytes_ > options_.max_revision_bytes)) {
        bytes_ -= revisions_.front().bytes;
        revisions_.pop_front();
    }
    return {};
}

Access Session::access(std::string_view command) const {
    const auto found = options_.exposure.commands.find(command);
    return found == options_.exposure.commands.end() ? options_.exposure.access : found->second;
}

Outcome Session::refused(std::vector<Diagnostic> diagnostics) const {
    Outcome outcome;
    outcome.revision = revisions_.empty() ? 0 : revisions_.back().number;
    outcome.diagnostics = std::move(diagnostics);
    return outcome;
}

std::optional<Outcome> Session::stale(std::optional<std::uint64_t> expected) const {
    if (!expected || *expected == revisions_.back().number) return std::nullopt;
    return refused({error("stale_revision", "/expected_revision",
                          "The UI is at revision " + std::to_string(revisions_.back().number) +
                              "; read it again before acting.")});
}

// Runs a request that passed every check, and compares what the UI means before and after it.
template<class Work> Outcome Session::run(bool sensitive, Work&& work) {
    const auto before = revisions_.back().number;
    auto update = work();
    Outcome outcome;
    // The accepted presentation was projected when it was accepted, so reading it again cannot fail.
    (void)observe();
    outcome.revision = revisions_.back().number;
    outcome.changed = outcome.revision != before;
    if (!update) {
        outcome.status = Status::failed;
        outcome.diagnostics = std::move(update.diagnostics);
    } else {
        outcome.status = Status::succeeded;
        for (auto& execution : update.value->executions) {
            auto& result = execution.outcome;
            if (result.status != CommandOutcomeStatus::success) {
                outcome.status = Status::failed;
                outcome.diagnostics.insert(outcome.diagnostics.end(), result.diagnostics.begin(),
                                           result.diagnostics.end());
            }
            if (access(execution.invocation.command) != Access::none)
                outcome.commands.push_back(
                    {std::move(execution.invocation.command), result.status, std::move(result.values)});
        }
    }
    if (sensitive)
        for (auto& diagnostic : outcome.diagnostics)
            diagnostic.message = "The message is withheld because the target is sensitive.";
    return outcome;
}

Result<std::uint64_t> Session::revision() {
    if (auto errors = observe(); !errors.empty()) return {std::nullopt, std::move(errors)};
    return {revisions_.back().number, {}};
}

Result<Changes> Session::changes_since(std::uint64_t revision, const SemanticDiffOptions& options) {
    if (auto errors = observe(); !errors.empty()) return {std::nullopt, std::move(errors)};
    const auto& present = revisions_.back();
    if (!revision || revision > present.number)
        return {std::nullopt, {error("unknown_revision", "/revision", "This session has not had this revision.")}};
    if (revision < revisions_.front().number)
        return {std::nullopt,
                {error("resync_required", "/revision",
                       "This revision is no longer kept; query the UI again and continue from its revision.")}};
    const auto& from = revisions_[static_cast<std::size_t>(revision - revisions_.front().number)];
    auto diff = diff_semantics(from.snapshot, present.snapshot, options);
    if (!diff) return {std::nullopt, std::move(diff.diagnostics)};
    return {Changes{revision, present.number, std::move(*diff.value)}, {}};
}

Result<Schema> Session::schema() {
    if (auto errors = observe(); !errors.empty()) return {std::nullopt, std::move(errors)};
    const auto& commands = runtime_->presentation().commands;
    Schema schema{revisions_.back().number, commands.discover(), {}};
    std::erase_if(schema.commands,
                  [&](const CommandInfo& command) { return access(command.descriptor.id) == Access::none; });
    // Object IDs name application data, so they are listed only for a command that takes one.
    if (std::any_of(schema.commands.begin(), schema.commands.end(), [&](const CommandInfo& command) {
            return access(command.descriptor.id) == Access::operate && takes_object(command.descriptor.parameters);
        }))
        schema.objects = commands.permitted_objects();
    return {std::move(schema), {}};
}

Result<Verification> Session::verify(std::span<const UiInvariant> invariants) {
    if (auto errors = observe(); !errors.empty()) return {std::nullopt, std::move(errors)};
    std::vector<Diagnostic> errors;
    for (std::size_t i = 0; i < invariants.size(); ++i) {
        const auto path = "/invariants/" + std::to_string(i);
        // Paths, points and handles would tell where hidden elements are.
        const auto named = [&](const InspectionTarget& target, const char* field) {
            if (!std::holds_alternative<AuthorIdTarget>(target) && !std::holds_alternative<SemanticTarget>(target))
                errors.push_back(
                    error("unsupported_target", path + field, "Name the target by author ID, or by role and name."));
        };
        if (invariants[i].scope)
            errors.push_back(error("unsupported_scope", path + "/scope", "A session takes no scope."));
        std::visit(
            [&](const auto& predicate) {
                named(predicate.target, "/target");
                if constexpr (requires { predicate.other; }) named(predicate.other, "/other");
            },
            invariants[i].predicate);
    }
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    auto seen = see(*runtime_, options_.exposure);
    if (!seen) return {std::nullopt, std::move(seen.diagnostics)};

    // The inspection as this session may see it: hidden elements keep their place, but nothing names them.
    auto snapshot = runtime_->inspection();
    for (std::size_t i = 0; i < snapshot.elements.size(); ++i) {
        snapshot.elements[i].semantic.reset();
        if (seen.value->access[i] == Access::none) snapshot.elements[i].id.reset();
    }
    snapshot.semantics = std::move(seen.value->tree);
    const auto& nodes = snapshot.semantics.nodes;
    for (std::size_t i = 0; i < nodes.size(); ++i)
        snapshot.elements[nodes[i].node.index].semantic = static_cast<std::uint32_t>(i);
    auto report = evaluate_invariants({&snapshot, invariants, runtime_->viewport()});
    if (!report) return {std::nullopt, std::move(report.diagnostics)};
    for (std::size_t i = 0; i < report.value->results.size(); ++i) {
        auto& result = report.value->results[i];
        if (!std::holds_alternative<SemanticNameInvariant>(result.declaration.predicate) ||
            result.observations.empty() || !result.observations[0].semantic_name)
            continue;
        const auto node = result.observations[0].target.index;
        if (!seen.value->sensitive[node] || !nodes[*snapshot.elements[node].semantic].name.empty()) continue;
        // The emptied name must neither pass nor fail as if it were the presented one.
        result.status = InvariantStatus::error;
        result.observations[0].semantic_name.reset();
        result.diagnostics = {error("invariant_withheld", "/invariants/" + std::to_string(i) + "/target",
                                    "The host withholds the name of this target.")};
    }
    return {Verification{revisions_.back().number, runtime_->presentation().commands.generation(),
                         std::move(*report.value)},
            {}};
}

Result<Picture> Session::capture() {
    const auto fail = [](std::vector<Diagnostic> diagnostics) {
        return Result<Picture>{std::nullopt, std::move(diagnostics)};
    };
    if (!options_.frames)
        return fail({error("capture_unavailable", {}, "The host lets this session take no pictures.")});
    if (auto errors = observe(); !errors.empty()) return fail(std::move(errors));
    const auto seen = see(*runtime_, options_.exposure);
    if (!seen) return fail(seen.diagnostics);
    const auto presentation = runtime_->presentation();
    std::vector<NodeHandle> withheld;
    for (std::uint32_t i = 0; i < presentation.tree.size(); ++i)
        if (seen.value->access[i] == Access::none || seen.value->sensitive[i])
            withheld.push_back({presentation.tree.root().tree, i});
    std::optional<UiDrawList> partial;
    // Rules that withhold anything also cover an element that left and still fades, which has no node to name.
    if (!withheld.empty() || withholds(options_.exposure)) {
        auto painted = runtime_->frame_without(withheld);
        if (!painted) return fail(std::move(painted.diagnostics));
        partial = std::move(*painted.value);
    }
    const auto generation = presentation.commands.generation();
    const auto viewport = runtime_->viewport();
    const auto time = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::duration<double>(std::max(0., runtime_->time())));
    auto image = render(partial ? *partial : runtime_->frame(), generation, viewport, 1, time);
    if (!image) return fail(std::move(image.diagnostics));
    return {Picture{revisions_.back().number, generation, viewport, std::move(*image.value)}, {}};
}

Result<CapturedImage> Session::render(const UiDrawList& paint, std::uint64_t generation, Size viewport, float scale,
                                      std::chrono::microseconds time) {
    const auto fail = [](std::string code, std::string path, std::string message) {
        return Result<CapturedImage>{std::nullopt, {error(std::move(code), std::move(path), std::move(message))}};
    };
    const auto extent = capture_extent(viewport, scale);
    if (!extent) return {std::nullopt, extent.diagnostics};
    if (std::uint64_t(extent.value->width) * extent.value->height > max_capture_bytes / 4)
        return fail("out_of_range", "/viewport", "The frame has more pixels than one capture may hold.");
    auto image =
        options_.frames->capture({static_cast<std::size_t>(generation), viewport, scale, *extent.value, &paint, time});
    if (!image) {
        if (!image.diagnostics.empty()) return {std::nullopt, std::move(image.diagnostics)};
        return fail("capture_failed", {}, "The host's renderer gave no frame.");
    }
    if (image.value->extent != *extent.value || image.value->format != CaptureFormat::rgba8_srgb ||
        image.value->pixels.size() != std::size_t(extent.value->width) * extent.value->height * 4)
        return fail("capture_mismatch", {}, "The host's renderer gave a frame of another size or format.");
    return image;
}

std::vector<Diagnostic> Session::record() {
    if (!records()) return {error("recording_unavailable", {}, "The host lets this session record nothing.")};
    if (withholds(options_.exposure))
        return {error("recording_withheld", {},
                      "A recording holds the whole UI, and the host keeps some of it from this session.")};
    if (!runtime_->mounted()) return {unmounted()};
    const auto present = runtime_->recording();
    if (present || present.diagnostics.front().code != "runtime_replay_inactive") {
        // A recording of this session that failed is replaced; any other is the host's to end.
        if (present || !recording_) return {error("recording_active", {}, "The UI is being recorded already.")};
    }
    auto errors = runtime_->record(options_.recording->environment);
    recording_ = errors.empty();
    return errors;
}

Result<ReplayRecording> Session::stop_recording() {
    if (!recording_)
        return {std::nullopt, {error("recording_inactive", {}, "Begin a recording with this session first.")}};
    recording_ = false;
    return runtime_->stop_recording();
}

Session::~Session() {
    if (recording_) (void)runtime_->stop_recording();
}

Result<Playback> Session::replay(const ReplayRecording& recording) {
    if (!records())
        return {std::nullopt, {error("recording_unavailable", {}, "The host lets this session play nothing back.")}};
    if (recording.environment.text != options_.recording->environment.text)
        return {std::nullopt,
                {error("text_service_unavailable", "/environment/text",
                       "The recording was made with another text service than this host's.")}};
    const auto output = play_replay(recording, *options_.recording->text);
    if (!output) return {std::nullopt, output.diagnostics};
    const auto& last = output.value->generations.back();
    Playback result{recording.steps.size(), output.value->generations.size(), last.viewport, {}};
    if (options_.frames) {
        auto image = render(last.paint, output.value->generations.size() - 1, last.viewport, last.device_scale,
                            last.animation_time);
        if (!image) return {std::nullopt, std::move(image.diagnostics)};
        result.image = std::move(*image.value);
    }
    return {std::move(result), {}};
}

// Whether the host lets this session make the entry do this; the runtime decides whether it can now.
bool Session::permits(Access element, const SemanticNode& node, Action action) const {
    if (element != Access::operate) return false;
    if (action == Action::focus) return true;
    const auto* request = requested(node, action);
    if (!request) return true;
    const auto command = runtime_->presentation().commands.lookup_action(request->action);
    return !command || access(command.value->descriptor.id) == Access::operate;
}

Result<Entries> Session::query(const Query& query) {
    if (auto errors = observe(); !errors.empty()) return {std::nullopt, std::move(errors)};
    const auto seen = see(*runtime_, options_.exposure);
    if (!seen) return {std::nullopt, seen.diagnostics};
    const auto& nodes = seen.value->tree.nodes;
    const auto presentation = runtime_->presentation();
    std::vector<bool> included(nodes.size(), true);
    if (query.within) {
        const auto scope = presentation.tree.find(*query.within);
        if (!scope || !seen.value->visible(*scope))
            return {std::nullopt, {error("target_not_found", "/within", "No element has this author ID.")}};
        included = below(presentation.tree, nodes, *scope);
    }
    const auto generation = presentation.commands.generation();
    Entries result{revisions_.back().number, {}};
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        if (!included[i] || (query.id && node.id != query.id) || (query.role && node.role != *query.role) ||
            (query.name && node.name != *query.name) || (query.enabled && node.enabled != *query.enabled) ||
            (query.focused && node.focused != *query.focused) || (query.selected && node.selected != query.selected) ||
            (query.expanded && node.expanded != query.expanded))
            continue;
        std::vector<Action> accepted;
        for (const auto& [action, name, description, takes_value] : descriptors)
            if (offers(*runtime_, node, action) && permits(seen.value->access[node.node.index], node, action))
                accepted.push_back(action);
        if (query.action && std::find(accepted.begin(), accepted.end(), *query.action) == accepted.end()) continue;
        Entry entry;
        entry.identity = {generation, node.node.index};
        if (node.parent != no_semantic_parent)
            entry.parent = SemanticIdentity{generation, nodes[node.parent].node.index};
        entry.id = node.id;
        entry.role = node.role;
        entry.name = node.name;
        entry.enabled = node.enabled;
        entry.focused = node.focused;
        entry.selected = node.selected;
        entry.expanded = node.expanded;
        entry.withheld = seen.value->sensitive[node.node.index];
        if (!entry.withheld) entry.value = node.value;
        entry.item_count = node.item_count;
        entry.item_position = node.item_position;
        entry.multiselectable = node.multiselectable;
        entry.actions = std::move(accepted);
        result.entries.push_back(std::move(entry));
    }
    return {std::move(result), {}};
}

Outcome Session::act(const Request& request) {
    if (auto errors = observe(); !errors.empty()) return refused(std::move(errors));
    if (auto outcome = stale(request.expected_revision)) return *outcome;
    const auto seen = see(*runtime_, options_.exposure);
    if (!seen) return refused(seen.diagnostics);
    const auto target = resolve(*runtime_, *seen.value, request.target);
    if (!target) return refused(target.diagnostics);
    const auto& entry = *target.value;
    const auto access = seen.value->access[entry.node.index];
    if (access != Access::operate)
        return refused({error("not_permitted", "/target", "The host lets this session read the target only.")});
    if (!entry.enabled)
        return refused({error("disabled_target", "/target",
                              "The target or an ancestor is disabled, or blocked by an active Modal.")});
    if (!offers(*runtime_, entry, request.action))
        return refused({error("unsupported_action", "/action", "The target does not accept this action now.")});
    if (!permits(access, entry, request.action))
        return refused({error("not_permitted", "/action",
                              "The host does not let this session run the command this action requests.")});
    if (request.value.has_value() != (request.action == Action::set_value))
        return refused({request.value ? error("unexpected_value", "/value", "Only set_value takes a value.")
                                      : error("missing_value", "/value", "Give set_value the text to set.")});
    return run(seen.value->sensitive[entry.node.index], [&] {
        if (request.action == Action::focus) return runtime_->focus(entry.node, CommandSource::agent);
        if (request.action == Action::set_value)
            return runtime_->set_text(entry.node, *request.value, CommandSource::agent);
        return runtime_->act(entry.node, binding(request.action), CommandSource::agent);
    });
}

Outcome Session::invoke(std::string_view command, CommandArguments arguments,
                        std::optional<std::uint64_t> expected_revision) {
    if (auto errors = observe(); !errors.empty()) return refused(std::move(errors));
    if (auto outcome = stale(expected_revision)) return *outcome;
    const auto& commands = runtime_->presentation().commands;
    // A hidden command is answered as an unknown one, and before its state or arguments are looked at.
    const auto known = commands.lookup(command);
    if (!known || access(command) == Access::none)
        return refused({error("unknown_command", "/command", "Use a command ID the schema lists.")});
    if (access(command) != Access::operate)
        return refused({error("not_permitted", "/command", "The host does not let this session run this command.")});
    // The runtime resolves the request again with its own sequence; this only tells a refusal from a failure.
    if (const auto checked =
            commands.resolve({commands.generation(), std::string(command), arguments, CommandSource::agent, 1});
        !checked)
        return refused(checked.diagnostics);
    return run(false, [&] { return runtime_->invoke(command, std::move(arguments), CommandSource::agent); });
}

} // namespace kumihimo::agent
