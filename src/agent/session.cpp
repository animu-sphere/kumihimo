#include <kumihimo/agent/session.hpp>
#include <kumihimo/ui/view_schema.hpp>
#include "../inspection/command_json.hpp"
#include "../ui/json_detail.hpp"
#include <algorithm>
#include <array>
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

std::vector<Action> actions(const authoring::Runtime& runtime, const SemanticNode& node) {
    std::vector<Action> result;
    for (const auto action : {Action::activate, Action::focus, Action::set_value, Action::expand, Action::collapse}) {
        const bool accepted = action == Action::focus ? node.focusable
                              : action == Action::set_value
                                  ? node.enabled && runtime.takes_text(node.node)
                                  : std::any_of(node.actions.begin(), node.actions.end(),
                                                [&](const auto& item) { return item.binding == binding(action); });
        if (accepted) result.push_back(action);
    }
    return result;
}

Result<SemanticTree> entries(const authoring::Runtime& runtime) {
    if (!runtime.mounted()) return {std::nullopt, {unmounted()}};
    return build_semantic_tree(runtime.presentation().semantic());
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

Result<SemanticNode> resolve(const authoring::Runtime& runtime, const std::vector<SemanticNode>& nodes,
                             const Target& target) {
    const auto fail = [](std::string code, std::string message) {
        return Result<SemanticNode>{std::nullopt, {error(std::move(code), "/target", std::move(message))}};
    };
    const auto presentation = runtime.presentation();
    std::optional<NodeHandle> node;
    if (const auto* id = std::get_if<AuthorIdTarget>(&target)) {
        node = presentation.tree.find(id->id);
        if (!node) return fail("target_not_found", "No element has this author ID.");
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

std::vector<Diagnostic> Session::observe() {
    if (!runtime_->mounted()) return {unmounted()};
    const auto presentation = runtime_->presentation();
    auto captured = capture_semantics(presentation.semantic(), presentation.commands.generation());
    if (!captured) return std::move(captured.diagnostics);
    auto& snapshot = *captured.value;
    if (!revisions_.empty() && revisions_.back().snapshot.nodes == snapshot.nodes) {
        // The same meaning in a later generation; its identities address the present tree.
        revisions_.back().snapshot.generation = snapshot.generation;
        revisions_.back().snapshot.node_count = snapshot.node_count;
        return {};
    }
    const auto size = bytes(snapshot);
    revisions_.push_back({revisions_.empty() ? 1 : revisions_.back().number + 1, size, std::move(snapshot)});
    bytes_ += size;
    while (revisions_.size() > 1 &&
           (revisions_.size() > options_.max_revisions || bytes_ > options_.max_revision_bytes)) {
        bytes_ -= revisions_.front().bytes;
        revisions_.pop_front();
    }
    return {};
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
template<class Work> Outcome Session::run(Work&& work) {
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
        return outcome;
    }
    outcome.status = Status::succeeded;
    outcome.executions = std::move(update.value->executions);
    for (const auto& execution : outcome.executions)
        if (execution.outcome.status != CommandOutcomeStatus::success) {
            outcome.status = Status::failed;
            outcome.diagnostics.insert(outcome.diagnostics.end(), execution.outcome.diagnostics.begin(),
                                       execution.outcome.diagnostics.end());
        }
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
    return {Schema{revisions_.back().number, commands.discover(), commands.permitted_objects()}, {}};
}

Result<Entries> Session::query(const Query& query) {
    if (auto errors = observe(); !errors.empty()) return {std::nullopt, std::move(errors)};
    const auto tree = entries(*runtime_);
    if (!tree) return {std::nullopt, tree.diagnostics};
    const auto& nodes = tree.value->nodes;
    const auto presentation = runtime_->presentation();
    std::vector<bool> included(nodes.size(), true);
    if (query.within) {
        const auto scope = presentation.tree.find(*query.within);
        if (!scope) return {std::nullopt, {error("target_not_found", "/within", "No element has this author ID.")}};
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
        auto accepted = actions(*runtime_, node);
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
        entry.value = node.value;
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
    const auto tree = entries(*runtime_);
    if (!tree) return refused(tree.diagnostics);
    const auto target = resolve(*runtime_, tree.value->nodes, request.target);
    if (!target) return refused(target.diagnostics);
    if (!target.value->enabled)
        return refused({error("disabled_target", "/target",
                              "The target or an ancestor is disabled, or blocked by an active Modal.")});
    const auto accepted = actions(*runtime_, *target.value);
    if (std::find(accepted.begin(), accepted.end(), request.action) == accepted.end())
        return refused({error("unsupported_action", "/action", "The target does not accept this action now.")});
    if (request.value.has_value() != (request.action == Action::set_value))
        return refused({request.value ? error("unexpected_value", "/value", "Only set_value takes a value.")
                                      : error("missing_value", "/value", "Give set_value the text to set.")});
    const auto node = target.value->node;
    return run([&] {
        if (request.action == Action::focus) return runtime_->focus(node, CommandSource::agent);
        if (request.action == Action::set_value) return runtime_->set_text(node, *request.value, CommandSource::agent);
        return runtime_->act(node, binding(request.action), CommandSource::agent);
    });
}

Outcome Session::invoke(std::string_view command, CommandArguments arguments,
                        std::optional<std::uint64_t> expected_revision) {
    if (auto errors = observe(); !errors.empty()) return refused(std::move(errors));
    if (auto outcome = stale(expected_revision)) return *outcome;
    const auto& commands = runtime_->presentation().commands;
    // The runtime resolves the request again with its own sequence; this only tells a refusal from a failure.
    if (const auto checked =
            commands.resolve({commands.generation(), std::string(command), arguments, CommandSource::agent, 1});
        !checked)
        return refused(checked.diagnostics);
    return run([&] { return runtime_->invoke(command, std::move(arguments), CommandSource::agent); });
}

} // namespace kumihimo::agent
