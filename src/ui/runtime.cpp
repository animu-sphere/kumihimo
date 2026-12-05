#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/input/scroll.hpp>
#include <kumihimo/ui/tree.hpp>
#include <algorithm>

namespace kumihimo::authoring {
namespace {
Diagnostic error(std::string code, std::string message) {
    return {std::move(code), Severity::error, {}, std::move(message)};
}
template<class T, class U> Result<T> fail(Result<U>& result) { return {std::nullopt, std::move(result.diagnostics)}; }
template<class T> Result<T> fail(Diagnostic diagnostic) { return {std::nullopt, {std::move(diagnostic)}}; }

using TextEditOperation = decltype(TextEditRequest::operation);
// What a key or committed text does in a focused text field: whether the field takes it, and the edit it
// requests. Character keys without Control, Alt or Super are taken without an edit, because their characters
// arrive as TextInput; Control moves and erases by word, and Enter inserts LF only in a multiple-line field.
struct TextKey {
    bool taken = false;
    std::optional<TextEditOperation> operation;
};
TextKey text_key(const InputEvent& event, const TextEditState& state) {
    if (const auto* text = std::get_if<kumihimo::TextInput>(&event.data)) return {true, TextEditInsert{text->text}};
    const auto* key = std::get_if<KeyDown>(&event.data);
    if (!key) return {};
    const auto& modifiers = key->modifiers;
    if (key->key == Key::a && modifiers == Modifiers{.control = true})
        return key->repeat ? TextKey{true, {}} : TextKey{true, TextEditSelection{0, state.text.size()}};
    if (modifiers.alt || modifiers.super) return {};
    const auto move = [&](TextMove direction) { return TextKey{true, TextEditMove{direction, modifiers.shift}}; };
    const auto erase = [](TextErase direction) { return TextKey{true, TextEditErase{direction}}; };
    if (modifiers.control) {
        switch (key->key) {
            case Key::left:
                return move(TextMove::word_left);
            case Key::right:
                return move(TextMove::word_right);
            case Key::backspace:
                return erase(TextErase::word_backward);
            case Key::delete_key:
                return erase(TextErase::word_forward);
            default:
                return {};
        }
    }
    switch (key->key) {
        case Key::left:
            return move(TextMove::left);
        case Key::right:
            return move(TextMove::right);
        case Key::home:
            return move(TextMove::home);
        case Key::end:
            return move(TextMove::end);
        case Key::backspace:
            return erase(TextErase::backward);
        case Key::delete_key:
            return erase(TextErase::forward);
        case Key::enter:
            if (state.lines == TextLines::multiple) return {true, TextEditInsert{"\n"}};
            return {};
        default:
            break;
    }
    const bool character = key->key == Key::space || (key->key >= Key::a && key->key <= Key::z) ||
                           (key->key >= Key::digit0 && key->key <= Key::digit9);
    return {character, {}};
}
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
    std::map<std::string, TextEditState, std::less<>> edits; // Text fields' presented states by author ID.
    InspectionSnapshot inspection;
    UiDrawList paint;
    HitTestInput hit() const { return {tree.get(), styles, &layout}; }
    SemanticInput semantic() const { return {tree.get(), styles, &layout, focused}; }
    InspectionInput inspection_input() const { return {tree.get(), styles, &layout, &sources, focused}; }
    const LayoutBox* box(NodeHandle node) const {
        const auto found = std::find_if(layout.boxes.begin(), layout.boxes.end(),
                                        [&](const LayoutBox& box) { return box.node == node; });
        return found == layout.boxes.end() ? nullptr : &*found;
    }
    const LayoutBox* scroll_box(std::string_view id) const {
        const auto node = tree->find(id);
        const auto* found = node ? box(*node) : nullptr;
        return found && found->scroll ? found : nullptr;
    }
    // Offsets that reveal focus in the scroll boxes that keep theirs, those with an author ID.
    Result<std::map<std::string, Point>> reveal() const {
        std::map<std::string, Point> offsets;
        if (!focused) return {std::move(offsets), {}};
        auto updates = scroll_into_view(hit(), *focused);
        if (!updates) return {std::nullopt, std::move(updates.diagnostics)};
        for (const auto& update : *updates.value)
            if (const auto& id = tree->get(update.container)->id) offsets[*id] = update.offset;
        return {std::move(offsets), {}};
    }
    // Focus moved within this presentation; the inspection observes it, so it is captured again.
    std::vector<Diagnostic> move_focus(FocusDispatcher next, std::optional<NodeHandle> target) {
        if (target != focused) {
            const auto earlier = focused;
            focused = target;
            auto captured = capture_inspection(inspection_input());
            if (!captured) {
                focused = earlier;
                return std::move(captured.diagnostics);
            }
            inspection = std::move(*captured.value);
        }
        focus = std::move(next);
        return {};
    }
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
        // A rejected text edit fails before the command's work runs.
        if (!change.failure_ && command != commands.end() && command->run_) command->run_(change);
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
    auto view = prepare(viewport_, offsets_, false);
    if (!view) {
        registry_.reset();
        actions_ = {};
        return fail<RuntimeUpdate>(view);
    }
    session_.publish();
    accept(std::move(*view.value));
    return {RuntimeUpdate{{}, true}, {}};
}

void Runtime::accept(std::unique_ptr<View> view) {
    accepted_ = std::move(view);
    // Offsets of scroll boxes absent from this presentation stay, so a branch that returns keeps its own.
    for (const auto& box : accepted_->layout.boxes)
        if (const auto& id = accepted_->tree->get(box.node)->id; id && box.scroll) offsets_[*id] = box.scroll->offset;
}

Result<std::unique_ptr<Runtime::View>> Runtime::prepare(Size viewport, const Offsets& offsets, bool reveal) {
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
    std::vector<Point> requested(view->tree->size());
    for (const auto& [id, offset] : offsets)
        if (const auto node = view->tree->find(id)) requested[node->index] = offset;
    auto layout = compute_layout({view->tree.get(), view->styles, viewport, options_.text, requested});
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
    if (reveal) {
        // Lays the same tree out again with the offsets that bring focus into view.
        auto revealed = view->reveal();
        if (!revealed) return fail<R>(revealed);
        if (!revealed.value->empty()) {
            for (const auto& [id, offset] : *revealed.value) requested[view->tree->find(id)->index] = offset;
            layout = compute_layout({view->tree.get(), view->styles, viewport, options_.text, requested});
            if (!layout) return fail<R>(layout);
            view->layout = std::move(*layout.value);
        }
    }
    auto pointer = view->pointer.refresh(view->hit());
    if (!pointer) return fail<R>(pointer);
    view->sources = std::move(authored.value->sources);
    view->edits = std::move(authored.value->edits);
    auto inspection = capture_inspection(view->inspection_input());
    if (!inspection) return fail<R>(inspection);
    view->inspection = std::move(*inspection.value);
    auto paint = build_paint_list({view->tree.get(), view->styles, &view->layout, options_.text});
    if (!paint) return fail<R>(paint);
    view->paint = std::move(*paint.value);
    return {std::move(view), {}};
}

Result<RuntimeUpdate> Runtime::stage(Change& change, Size viewport, RuntimeUpdate update, bool reveal) {
    session_.update([&] {
        for (const auto& write : change.writes_) write.apply();
    });
    auto requested = offsets_;
    for (const auto& [id, offset] : change.scrolls_) requested[id] = offset;
    auto view = prepare(viewport, requested, reveal && change.scrolls_.empty());
    for (const auto& [id, offset] : change.scrolls_)
        if (view && !(*view.value)->scroll_box(id))
            view = fail<std::unique_ptr<View>>(
                error("runtime_scroll_target", "'" + id + "' names no scroll box in the replacement."));
    if (!view) {
        session_.update([&] {
            for (auto write = change.writes_.rbegin(); write != change.writes_.rend(); ++write) write->restore();
        });
        return fail<RuntimeUpdate>(view);
    }
    session_.publish();
    accept(std::move(*view.value));
    viewport_ = viewport;
    for (const auto& work : change.accepted_) work();
    update.replaced = true;
    return {std::move(update), {}};
}

Result<RuntimeUpdate> Runtime::execute(Result<CommandInvocation> invocation, RuntimeUpdate update, Change change) {
    if (!invocation) return fail<RuntimeUpdate>(invocation);
    Host host(commands_, change);
    const auto current = accepted_->semantic();
    auto execution = executor_.execute(accepted_->commands, *invocation.value, host, &current);
    if (!execution) return fail<RuntimeUpdate>(execution);
    const bool succeeded = execution.value->outcome.status == CommandOutcomeStatus::success;
    update.executions.push_back(std::move(*execution.value));
    if (!succeeded) return {std::move(update), {}};
    return stage(change, viewport_, std::move(update), true);
}

Result<RuntimeUpdate> Runtime::reveal(RuntimeUpdate update) {
    auto offsets = accepted_->reveal();
    if (!offsets) return fail<RuntimeUpdate>(offsets);
    if (offsets.value->empty()) return {std::move(update), {}};
    Change change;
    return stage(change, viewport_, std::move(update), true);
}

Result<RuntimeUpdate> Runtime::unmounted() const {
    return fail<RuntimeUpdate>(error("runtime_unmounted", "Mount the runtime first."));
}

Result<RuntimeUpdate> Runtime::dispatch(const InputEvent& event, CommandSource source) {
    if (!accepted_) return unmounted();
    if (const auto* wheel = std::get_if<Scroll>(&event.data)) {
        auto routed = route_scroll(accepted_->hit(), *wheel);
        if (!routed) return fail<RuntimeUpdate>(routed);
        if (routed.value->updates.empty()) return {RuntimeUpdate{}, {}};
        Change change;
        for (const auto& update : routed.value->updates) {
            const auto& id = accepted_->tree->get(update.container)->id;
            if (!id)
                return fail<RuntimeUpdate>(
                    error("runtime_scroll_id", "Give the scroll box at node " + std::to_string(update.container.index) +
                                                   " an author ID so its offset survives replacement."));
            change.scrolls_[*id] = update.offset;
        }
        return stage(change, viewport_, {}, false);
    }
    std::vector<ActionRequest> actions;
    bool focus_moved = false;
    if (std::holds_alternative<PointerMove>(event.data) || std::holds_alternative<PointerDown>(event.data) ||
        std::holds_alternative<PointerUp>(event.data) || std::holds_alternative<PointerCancel>(event.data)) {
        auto result = accepted_->pointer.dispatch(accepted_->hit(), event);
        if (!result) return fail<RuntimeUpdate>(result);
        actions = std::move(result.value->actions);
        // A primary press focuses the control it presses, when that control can take focus.
        if (const auto* down = std::get_if<PointerDown>(&event.data); down && down->button == PointerButton::primary)
            for (const auto& state : result.value->pointers)
                if (state.pointer == down->pointer && state.pressed) {
                    auto focus = accepted_->focus;
                    if (auto moved = focus.focus(accepted_->hit(), *state.pressed)) {
                        auto errors = accepted_->move_focus(std::move(focus), moved.value->focused);
                        if (!errors.empty()) return {std::nullopt, std::move(errors)};
                    }
                }
    } else if (std::holds_alternative<FocusNext>(event.data) || std::holds_alternative<FocusPrevious>(event.data) ||
               std::holds_alternative<Navigate>(event.data) || std::holds_alternative<Activate>(event.data) ||
               std::holds_alternative<Cancel>(event.data)) {
        auto focus = accepted_->focus;
        auto result = focus.dispatch(accepted_->hit(), event);
        if (!result) return fail<RuntimeUpdate>(result);
        focus_moved = result.value->focused != accepted_->focused;
        auto errors = accepted_->move_focus(std::move(focus), result.value->focused);
        if (!errors.empty()) return {std::nullopt, std::move(errors)};
        actions = std::move(result.value->actions);
    } else {
        return edit(event, source);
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
    // Focus moved without a command replacement, which would have revealed it.
    if (focus_moved && !update.replaced) return reveal(std::move(update));
    return {std::move(update), {}};
}

// Key and text input edit the focused text field through its activate owner, as the field's contract asks.
Result<RuntimeUpdate> Runtime::edit(const InputEvent& event, CommandSource source) {
    RuntimeUpdate update;
    const auto focused = accepted_->focused;
    const auto& id = focused ? accepted_->tree->get(*focused)->id : std::nullopt;
    const auto state = id ? accepted_->edits.find(*id) : accepted_->edits.end();
    if (state == accepted_->edits.end()) return {std::move(update), {}};
    auto key = text_key(event, state->second);
    update.consumed = key.taken;
    if (!key.operation) return {std::move(update), {}};
    Change change;
    auto edited = edit_text(state->second, {state->second.owner, state->second.revision, std::move(*key.operation)});
    if (edited)
        change.edited_ = std::move(*edited.value);
    else
        change.failure_ = std::move(edited.diagnostics.front());
    const auto current = accepted_->semantic();
    auto action = request_semantic_action(current, *focused, "activate");
    if (!action) return fail<RuntimeUpdate>(action);
    auto invocation = accepted_->commands.resolve_action(current, *action.value, accepted_->commands.generation(), {},
                                                         source, ++sequence_);
    return execute(std::move(invocation), std::move(update), std::move(change));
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
    return stage(change, viewport_, {}, false);
}

Result<RuntimeUpdate> Runtime::resize(Size viewport) {
    if (!accepted_) return unmounted();
    // Focus in view stays in view; focus the user scrolled away from stays where it is.
    auto offsets = accepted_->reveal();
    if (!offsets) return fail<RuntimeUpdate>(offsets);
    Change change;
    return stage(change, viewport, {}, offsets.value->empty());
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

std::optional<ScrollGeometry> Runtime::scroll(std::string_view author_id) const {
    const auto* box = accepted_ ? accepted_->scroll_box(author_id) : nullptr;
    if (!box) return std::nullopt;
    return box->scroll;
}

std::optional<std::string> Runtime::focused() const {
    if (!accepted_ || !accepted_->focused) return std::nullopt;
    return accepted_->inspection.elements[accepted_->focused->index].id;
}

} // namespace kumihimo::authoring
