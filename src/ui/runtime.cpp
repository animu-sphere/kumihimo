#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/layout/layout_box.hpp>
#include <kumihimo/ui/tree.hpp>
#include <algorithm>

namespace kumihimo::authoring {
namespace {
Diagnostic error(std::string code, std::string message) {
    return {std::move(code), Severity::error, {}, std::move(message)};
}
template<class T, class U> Result<T> fail(Result<U>& result) { return {std::nullopt, std::move(result.diagnostics)}; }
template<class T> Result<T> fail(Diagnostic diagnostic) { return {std::nullopt, {std::move(diagnostic)}}; }
} // namespace

Command::Command(std::string id, std::string label) : actions_{id} {
    descriptor_.id = std::move(id);
    descriptor_.label = std::move(label);
}
Command& Command::description(std::string text) {
    descriptor_.description = std::move(text);
    return *this;
}
Command& Command::category(std::string text) {
    descriptor_.category = std::move(text);
    return *this;
}
Command& Command::action(std::string name) {
    if (std::find(actions_.begin(), actions_.end(), name) == actions_.end()) actions_.push_back(std::move(name));
    return *this;
}
Command& Command::enabled(Value<bool> value) {
    enabled_ = std::move(value);
    return *this;
}
Command& Command::checked(Value<bool> value) {
    checked_ = std::move(value);
    return *this;
}
Command& Command::run(std::function<void(Change&)> work) {
    run_ = std::move(work);
    return *this;
}

// One complete presentation candidate, with the focus and pointer state recovered against its tree.
struct Runtime::View {
    CommandSnapshot commands;
    std::unique_ptr<UiTree> tree;
    std::vector<ResolvedStyle> styles;
    LayoutResult layout;
    FocusDispatcher focus;
    PointerDispatcher pointer{PointerSnapshotPolicy::compatible_author_ids};
    std::optional<NodeHandle> focused;
    DocumentSourceMap sources;
    InspectionSnapshot inspection;
    UiDrawList paint;
    HitTestInput hit() const { return {tree.get(), styles, &layout}; }
    SemanticInput semantic() const { return {tree.get(), styles, &layout, focused}; }
    InspectionInput inspection_input() const { return {tree.get(), styles, &layout, &sources, focused}; }
};

// Runs the registered command's work into a change; the executor calls it only after dispatch returns.
struct Runtime::Host final : CommandHost {
    const std::vector<Command>& commands;
    Change& change;
    Host(const std::vector<Command>& commands, Change& change) : commands(commands), change(change) {}
    CommandOutcome execute(const CommandInvocationRecord& invocation) override {
        change.arguments_ = invocation.arguments;
        change.source_ = invocation.source;
        const auto command = std::find_if(commands.begin(), commands.end(), [&](const Command& candidate) {
            return candidate.descriptor_.id == invocation.command;
        });
        if (command != commands.end() && command->run_) command->run_(change);
        if (change.failure_) return {CommandOutcomeStatus::error, {}, {*change.failure_}};
        return {};
    }
};

Runtime::Runtime(RuntimeOptions options) : options_(options), viewport_(options.viewport) {}
Runtime::~Runtime() = default;

std::vector<Diagnostic> Runtime::command(Command command) {
    if (registry_) return {error("runtime_mounted", "Register commands before mounting the runtime.")};
    commands_.push_back(std::move(command));
    return {};
}

Result<RuntimeUpdate> Runtime::mount(Element element) {
    return mount([element = std::move(element)] { return element; });
}

Result<RuntimeUpdate> Runtime::mount(std::function<Element()> compose) {
    if (registry_) return fail<RuntimeUpdate>(error("runtime_mounted", "Mount the runtime once."));
    if (!options_.text) return fail<RuntimeUpdate>(error("runtime_text", "Supply the text service in RuntimeOptions."));
    std::vector<CommandDescriptor> descriptors;
    CommandBindings bindings;
    for (const auto& command : commands_) {
        descriptors.push_back(command.descriptor_);
        for (const auto& action : command.actions_) {
            if (!bindings.emplace(action, command.descriptor_.id).second)
                return fail<RuntimeUpdate>(error("runtime_action", "Action '" + action + "' requests two commands."));
            actions_.actions.insert(action);
        }
    }
    auto registry = CommandRegistry::create(std::move(descriptors), std::move(bindings));
    if (!registry) return fail<RuntimeUpdate>(registry);
    registry_ = std::move(*registry.value);
    compose_ = std::move(compose);
    auto view = prepare(viewport_);
    if (!view) {
        registry_.reset();
        actions_ = {};
        return fail<RuntimeUpdate>(view);
    }
    session_.publish();
    accepted_ = std::move(*view.value);
    return {RuntimeUpdate{{}, true}, {}};
}

Result<std::unique_ptr<Runtime::View>> Runtime::prepare(Size viewport) {
    using R = std::unique_ptr<View>;
    auto authored = session_.lower(compose_(), actions_);
    if (!authored) return fail<R>(authored);
    // States are read after lowering, which settles the graph that the commands' values read.
    CommandStates states;
    for (const auto& command : commands_)
        states[command.descriptor_.id] = {.enabled = command.enabled_.snapshot(session_.runtime_),
                                          .checked = command.checked_.snapshot(session_.runtime_)};
    auto commands = CommandSnapshot::publish(*registry_, ++generation_, options_.mode, std::move(states));
    if (!commands) return fail<R>(commands);
    auto document = commands.value->apply_eligibility(authored.value->document, actions_);
    if (!document) return fail<R>(document);
    auto tree = UiTree::create(*document.value, actions_);
    if (!tree) return fail<R>(tree);
    const StyleSheet empty;
    auto styles = resolve_styles(
        {tree.value->get(), options_.sheet ? options_.sheet : &empty, {}, authored.value->styles, options_.theme});
    if (!styles) return fail<R>(styles);
    auto view = std::make_unique<View>(View{
        .commands = std::move(*commands.value), .tree = std::move(*tree.value), .styles = std::move(*styles.value)});
    auto layout = compute_layout({view->tree.get(), view->styles, viewport, options_.text});
    if (!layout) return fail<R>(layout);
    view->layout = std::move(*layout.value);
    // Focus and pointer state move to the candidate only on acceptance, so they start from copies.
    if (accepted_) {
        view->focus = accepted_->focus;
        view->pointer = accepted_->pointer;
    }
    auto focus = view->focus.refresh(view->hit());
    if (!focus) return fail<R>(focus);
    view->focused = focus.value->focused;
    auto pointer = view->pointer.refresh(view->hit());
    if (!pointer) return fail<R>(pointer);
    view->sources = std::move(authored.value->sources);
    auto inspection = capture_inspection(view->inspection_input());
    if (!inspection) return fail<R>(inspection);
    view->inspection = std::move(*inspection.value);
    auto paint = build_paint_list({view->tree.get(), view->styles, &view->layout, options_.text});
    if (!paint) return fail<R>(paint);
    view->paint = std::move(*paint.value);
    return {std::move(view), {}};
}

Result<RuntimeUpdate> Runtime::stage(Change& change, Size viewport, RuntimeUpdate update) {
    session_.update([&] {
        for (const auto& write : change.writes_) write.apply();
    });
    auto view = prepare(viewport);
    if (!view) {
        session_.update([&] {
            for (auto write = change.writes_.rbegin(); write != change.writes_.rend(); ++write) write->restore();
        });
        return fail<RuntimeUpdate>(view);
    }
    session_.publish();
    accepted_ = std::move(*view.value);
    viewport_ = viewport;
    for (const auto& work : change.accepted_) work();
    update.replaced = true;
    return {std::move(update), {}};
}

Result<RuntimeUpdate> Runtime::execute(Result<CommandInvocation> invocation, RuntimeUpdate update) {
    if (!invocation) return fail<RuntimeUpdate>(invocation);
    Change change;
    Host host(commands_, change);
    const auto current = accepted_->semantic();
    auto execution = executor_.execute(accepted_->commands, *invocation.value, host, &current);
    if (!execution) return fail<RuntimeUpdate>(execution);
    const bool succeeded = execution.value->outcome.status == CommandOutcomeStatus::success;
    update.executions.push_back(std::move(*execution.value));
    if (!succeeded) return {std::move(update), {}};
    return stage(change, viewport_, std::move(update));
}

Result<RuntimeUpdate> Runtime::unmounted() const {
    return fail<RuntimeUpdate>(error("runtime_unmounted", "Mount the runtime first."));
}

Result<RuntimeUpdate> Runtime::dispatch(const InputEvent& event, CommandSource source) {
    if (!accepted_) return unmounted();
    std::vector<ActionRequest> actions;
    if (std::holds_alternative<PointerMove>(event.data) || std::holds_alternative<PointerDown>(event.data) ||
        std::holds_alternative<PointerUp>(event.data) || std::holds_alternative<PointerCancel>(event.data)) {
        auto result = accepted_->pointer.dispatch(accepted_->hit(), event);
        if (!result) return fail<RuntimeUpdate>(result);
        actions = std::move(result.value->actions);
    } else if (std::holds_alternative<FocusNext>(event.data) || std::holds_alternative<FocusPrevious>(event.data) ||
               std::holds_alternative<Navigate>(event.data) || std::holds_alternative<Activate>(event.data) ||
               std::holds_alternative<Cancel>(event.data)) {
        auto focus = accepted_->focus;
        auto result = focus.dispatch(accepted_->hit(), event);
        if (!result) return fail<RuntimeUpdate>(result);
        if (result.value->focused != accepted_->focused) {
            // The accepted inspection observes focus, so moving it captures that observation again.
            const auto earlier = accepted_->focused;
            accepted_->focused = result.value->focused;
            auto inspection = capture_inspection(accepted_->inspection_input());
            if (!inspection) {
                accepted_->focused = earlier;
                return fail<RuntimeUpdate>(inspection);
            }
            accepted_->inspection = std::move(*inspection.value);
        }
        accepted_->focus = std::move(focus);
        actions = std::move(result.value->actions);
    } else {
        return fail<RuntimeUpdate>(
            error("runtime_input", "Dispatch logical focus or pointer input; route other input yourself."));
    }
    RuntimeUpdate update;
    // A replacement makes later owners of the same event stale; they are rejected like any stale request.
    for (const auto& action : actions) {
        const auto current = accepted_->semantic();
        auto invocation = accepted_->commands.resolve_action(current, action, accepted_->commands.generation(), {},
                                                             source, ++sequence_);
        auto result = execute(std::move(invocation), std::move(update));
        if (!result) return result;
        update = std::move(*result.value);
    }
    return {std::move(update), {}};
}

Result<RuntimeUpdate> Runtime::activate(std::string_view author_id, CommandSource source) {
    if (!accepted_) return unmounted();
    auto target = resolve_target(accepted_->inspection, AuthorIdTarget{std::string(author_id)});
    if (!target) return fail<RuntimeUpdate>(target);
    const auto current = accepted_->semantic();
    auto action = request_semantic_action(current, *target.value, "activate");
    if (!action) return fail<RuntimeUpdate>(action);
    auto invocation = accepted_->commands.resolve_action(current, *action.value, accepted_->commands.generation(), {},
                                                         source, ++sequence_);
    return execute(std::move(invocation), {});
}

Result<RuntimeUpdate> Runtime::invoke(std::string_view command, CommandArguments arguments, CommandSource source) {
    if (!accepted_) return unmounted();
    auto invocation = accepted_->commands.resolve(
        {accepted_->commands.generation(), std::string(command), std::move(arguments), source, ++sequence_});
    return execute(std::move(invocation), {});
}

Result<RuntimeUpdate> Runtime::update(const std::function<void(Change&)>& work) {
    if (!accepted_) return unmounted();
    Change change;
    work(change);
    if (change.failure_) return fail<RuntimeUpdate>(*change.failure_);
    return stage(change, viewport_, {});
}

Result<RuntimeUpdate> Runtime::resize(Size viewport) {
    if (!accepted_) return unmounted();
    Change change;
    return stage(change, viewport, {});
}

const UiDrawList& Runtime::frame() const { return accepted_->paint; }
const InspectionSnapshot& Runtime::inspection() const { return accepted_->inspection; }

Result<SemanticNode> Runtime::semantic(std::string_view author_id) const {
    if (!accepted_) return fail<SemanticNode>(error("runtime_unmounted", "Mount the runtime first."));
    auto target = resolve_target(accepted_->inspection, AuthorIdTarget{std::string(author_id)});
    if (!target) return fail<SemanticNode>(target);
    const auto& element = accepted_->inspection.elements[target.value->index];
    if (!element.semantic)
        return fail<SemanticNode>(error("runtime_semantic", "'" + std::string(author_id) + "' has no semantic entry."));
    return {accepted_->inspection.semantics.nodes[*element.semantic], {}};
}

std::optional<std::string> Runtime::focused() const {
    if (!accepted_ || !accepted_->focused) return std::nullopt;
    return accepted_->inspection.elements[accepted_->focused->index].id;
}

} // namespace kumihimo::authoring
