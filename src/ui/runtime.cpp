#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/layout/layout_transitions.hpp>
#include <kumihimo/layout/scroll_transitions.hpp>
#include <kumihimo/input/scroll.hpp>
#include <kumihimo/text/text_caret.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include <kumihimo/ui/tree.hpp>
#include "../input/axis_adjustment.hpp"
#include "../detail/checked_drag_drop.hpp"
#include "../detail/collection.hpp"
#include "../detail/layout_inputs.hpp"
#include "../detail/layout_pass.hpp"
#include "../detail/layout_snapshot.hpp"
#include "../detail/modal.hpp"
#include "../detail/node_facts.hpp"
#include "../detail/semantic_projection.hpp"
#include "../detail/style_resolution.hpp"
#include "../detail/targeting.hpp"
#include "../detail/trusted_document.hpp"
#include "../detail/paint_pass.hpp"
#include "row_index.hpp"
#include "slider_stops.hpp"
#include <algorithm>
#include <array>
#include <iterator>
#include <charconv>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace kumihimo::authoring {
namespace {
Diagnostic error(std::string code, std::string message) {
    return {std::move(code), Severity::error, {}, std::move(message)};
}
template<class T, class U> Result<T> fail(Result<U>& result) { return {std::nullopt, std::move(result.diagnostics)}; }
template<class T> Result<T> fail(Diagnostic diagnostic) { return {std::nullopt, {std::move(diagnostic)}}; }
// Stages a profiler times and counts, when the host supplied one.
// Lays out styles that passed validation, following the prior layout. A prior tree of the
// same shape gives its whole result when it is this input's too.
Result<LayoutResult> lay_out_profiled(FrameProfiler* profiler, const LayoutInput& input,
                                      kumihimo::detail::LayoutPass& pass,
                                      const std::optional<kumihimo::detail::PriorLayout>& prior,
                                      bool same_shape = false) {
    auto scope = profile_stage(profiler, CpuStage::layout);
    if (prior && same_shape && !prior->pass->stands_for(*input.text))
        if (auto repeated = kumihimo::detail::repeat_layout(*prior, input)) {
            pass = *prior->pass;
            pass.measured_by(*input.text);
            return {std::move(*repeated), {}};
        }
    bool repeated = false;
    auto layout =
        kumihimo::detail::compute_layout(input, pass, prior ? &*prior : nullptr, same_shape ? &repeated : nullptr);
    if (profiler && !repeated) profiler->count(WorkCounter::layout_passes);
    return layout;
}
// Checks everything capture_inspection checks and projects the semantic entries, so a snapshot captured later from the
// same input cannot fail. `input` is held by a ValidatedLayout, which shares the entries with the later readers.
Result<bool> observe(FrameProfiler* profiler, const InspectionInput& input) {
    auto scope = profile_stage(profiler, CpuStage::semantics);
    if (auto errors = validate(input); !errors.empty()) return {std::nullopt, std::move(errors)};
    auto semantics = kumihimo::detail::shared_semantic_tree({input.tree, input.styles, input.layout, input.focused});
    if (!semantics) return {std::nullopt, std::move(semantics.diagnostics)};
    if (profiler) profiler->count(WorkCounter::semantic_nodes, (*semantics.value)->nodes.size());
    return {true, {}};
}
// What an earlier router left that routing continued from, followed by what later routing returned.
Result<RuntimeUpdate> after(RuntimeUpdate earlier, Result<RuntimeUpdate> later) {
    if (!later) return later;
    auto& update = *later.value;
    earlier.executions.insert(earlier.executions.end(), std::make_move_iterator(update.executions.begin()),
                              std::make_move_iterator(update.executions.end()));
    earlier.diagnostics.insert(earlier.diagnostics.end(), std::make_move_iterator(update.diagnostics.begin()),
                               std::make_move_iterator(update.diagnostics.end()));
    earlier.replaced = earlier.replaced || update.replaced;
    earlier.consumed = earlier.consumed || update.consumed;
    return {std::move(earlier), {}};
}
// The host's sheet followed by a view's style rules, or none when the view declares no styles.
std::unique_ptr<const StyleSheet> merged(const StyleSheet& host, const StyleSheet* view) {
    if (!view || view->rules.empty()) return nullptr;
    auto sheet = std::make_unique<StyleSheet>(host);
    sheet->rules.insert(sheet->rules.end(), view->rules.begin(), view->rules.end());
    return sheet;
}
// The sheet a presentation resolves with when views placed in it bring their rules: `base` with the rules it does not
// hold yet, or none when it holds them all, as after Change::sheet(LoadedView::sheet()).
std::shared_ptr<const StyleSheet> with_placed(const StyleSheet& base,
                                              const std::vector<std::shared_ptr<const StyleSheet>>& placed) {
    std::shared_ptr<StyleSheet> sheet;
    for (const auto& view : placed) {
        if (!std::ranges::search(base.rules, view->rules).empty()) continue;
        if (!sheet) sheet = std::make_shared<StyleSheet>(base);
        sheet->rules.insert(sheet->rules.end(), view->rules.begin(), view->rules.end());
    }
    return sheet;
}
// Composes what a loaded view presents against the runtime's names for every replacement; a composition that fails
// rejects the replacement with the view's diagnostics. Mount and reload compose the whole view first, so what a
// collapsed Section or an unselected Tab holds is checked there and again when it shows.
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
            case Key::home:
                return move(TextMove::home);
            case Key::end:
                return move(TextMove::end);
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
                           (key->key >= Key::digit0 && key->key <= Key::digit9) ||
                           (key->key >= Key::minus && key->key <= Key::right_bracket);
    return {character, {}};
}

bool edits_as(const UiNode& node, std::string_view name) {
    const auto* role = effective_property(node, property_names::edit_role);
    return role && std::holds_alternative<std::string>(*role) && std::get<std::string>(*role) == name;
}
bool number_input(const UiNode& node) { return edits_as(node, "number_input"); }
bool search_input(const UiNode& node) { return edits_as(node, "search_input"); }
// What a key requests of a focused NumberInput or VectorInput component: absent when it is not one of its keys, and
// an empty request for an Enter or Escape repeat, which it takes without acting.
std::optional<std::optional<NumberAdjust>> number_key(const InputEvent& event, const UiNode& field) {
    const auto* key = std::get_if<KeyDown>(&event.data);
    if (!key || key->modifiers != Modifiers{} || !number_input(field)) return std::nullopt;
    using Kind = NumberAdjust::Kind;
    switch (key->key) {
        case Key::up:
            return std::optional{NumberAdjust{Kind::step, 1}};
        case Key::down:
            return std::optional{NumberAdjust{Kind::step, -1}};
        case Key::enter:
            return key->repeat ? std::optional<NumberAdjust>{} : NumberAdjust{Kind::apply};
        case Key::escape:
            return key->repeat ? std::optional<NumberAdjust>{} : NumberAdjust{Kind::revert};
        default:
            return std::nullopt;
    }
}

bool pointer_input(const InputEvent& event) {
    return std::holds_alternative<PointerMove>(event.data) || std::holds_alternative<PointerDown>(event.data) ||
           std::holds_alternative<PointerUp>(event.data) || std::holds_alternative<PointerCancel>(event.data);
}
bool escape(const InputEvent& event) {
    const auto* key = std::get_if<KeyDown>(&event.data);
    return std::holds_alternative<Cancel>(event.data) ||
           (key && key->key == Key::escape && key->modifiers == Modifiers{});
}
// Whether a scrollbar presents its target as the candidate laid it out, along its own axis.
bool presents(const ScrollbarControl& control, const ScrollBox& box) {
    const auto& [viewport, geometry] = box;
    if (control.horizontal)
        return control.viewport == viewport.width && control.scroll.extent.width == geometry.extent.width &&
               control.scroll.offset.x == geometry.offset.x;
    return control.viewport == viewport.height && control.scroll.extent.height == geometry.extent.height &&
           control.scroll.offset.y == geometry.offset.y;
}
// The sheet of a runtime given none.
const StyleSheet no_sheet;
// A replacement whose scrollbars still differ from their targets after this many compositions is rejected.
constexpr int composition_limit = 4;
// A replacement whose virtual collections still realize other lines than they show after this many compositions is rejected.
// Each composition realizes twice as many more lines, so the limit is reached only past the lines a grid may realize.
constexpr int virtual_composition_limit = 12;
constexpr std::size_t max_text_histories = 32; // Editing lifetimes that keep undo steps.
constexpr int virtual_load_limit = 16;         // Requests for more rows after one call.
// Stage diagnostics address preorder nodes as /nodes/<index>, and the source map addresses document pointers;
// translating one into the other lets a rejected stage name the expression its node was composed from.
std::vector<Diagnostic> locate(const UiDocument& document, const DocumentSourceMap& sources,
                               std::vector<Diagnostic> errors) {
    constexpr std::string_view prefix = "/nodes/";
    for (auto& error : errors) {
        if (!error.path.starts_with(prefix)) continue;
        const auto end = error.path.find('/', prefix.size());
        const auto digits =
            std::string_view(error.path)
                .substr(prefix.size(), end == std::string::npos ? std::string::npos : end - prefix.size());
        std::size_t index = 0;
        const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), index);
        if (parsed.ec == std::errc{} && parsed.ptr == digits.data() + digits.size() && index < sources.nodes.size())
            error.path = sources.nodes[index].pointer + (end == std::string::npos ? "" : error.path.substr(end));
    }
    // A map that cannot locate them leaves the diagnostics as the stage returned them.
    (void)locate_diagnostics(document, sources, errors);
    return errors;
}

// The hovered and pressed controls of every pointer, and the focused control, that interaction rules match.
InteractionState interaction(const std::vector<PointerState>& pointers, std::optional<NodeHandle> focused) {
    InteractionState state;
    for (const auto& pointer : pointers) {
        if (pointer.hovered) state.hovered.push_back(*pointer.hovered);
        if (pointer.active) state.active.push_back(*pointer.active);
    }
    state.focused = focused;
    return state;
}
// The shortest decimal text that reads back as `value`, such as "0.3" for 0.3f, in format_number's form.
std::string shortest_text(float value) {
    if (value == 0 || !std::isfinite(value)) return format_number(value);
    std::array<char, 64> buffer{};
    const auto written = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value, std::chars_format::fixed);
    return written.ec == std::errc{} ? std::string(buffer.data(), written.ptr) : format_number(value);
}
std::string shortest_text(double value) { return format_number(value); }
// The command of a decimal Slider, which presents stop indices: the request's index, or the next one, maps to the stop's
// value.
template<class T> std::function<void(Change&)> set_stop(Signal<T> state, NumberRange range, int stops) {
    return [=](Change& change) {
        auto stop = change.value();
        if (!stop)
            stop = authoring::detail::stop_above(authoring::detail::stop_position(range, stops, state.read()), stops);
        auto value = step_number(range, range.minimum, *stop);
        if (!value) return change.fail(value.diagnostics.front().code, value.diagnostics.front().message);
        change.set(state, static_cast<T>(*value.value));
    };
}
// The generated command of a bound control. A Checkbox, Switch or Dropdown trigger toggles its state, and closing
// the Dropdown focuses its trigger; a text
// field sets its state to the runtime's edit, and a request without one, such as a press on the field, changes
// nothing. A Slider sets the stop a drag or key requested, or steps up one stop without one; a SplitPane sets the
// size its handle requested. A ColorPicker's area and hue strip set the color they requested. A Dropdown option
// selects its key, closes the choices and focuses the trigger. A selectable Table's row sets the key it requests. A
// table's column handle sets the width it requested, or the one the request's `width` argument gives.
Command bound_work(const std::string& action, const BoundCommand& bound) {
    // `state.<name>`, or `local.<instance>.<name>` for a component instance's.
    const auto first = action.find('.') + 1;
    const auto name = action.substr(action.starts_with("local.") ? action.find('.', first) + 1 : first);
    if (const auto* checked = std::get_if<Signal<bool>>(&bound.state))
        return Command(action, "Toggle " + name).run([state = *checked, focus = bound.focus](Change& change) {
            const bool on = !state.read();
            change.set(state, on);
            if (!on && !focus.empty()) change.focus(focus);
        });
    // A NumberInput bound to its value commits its draft as a host command would: apply and step parse the draft,
    // a scrub its origin, and a revert takes the value; the value and the draft's text follow, and a draft that is
    // not a number in the range fails the change.
    if (const auto* text = std::get_if<Signal<TextEditState>>(&bound.state); text && bound.value && bound.decimal)
        return Command(action, "Edit " + name)
            .run([draft = *text, value = *bound.value, range = *bound.decimal](Change& change) {
                if (const auto* edited = change.edited()) return change.set(draft, *edited);
                const auto* scrub = change.scrub();
                const auto adjust = change.adjust();
                if (!scrub && !adjust) return;
                std::string shown;
                double number = 0;
                if (adjust && adjust->kind == NumberAdjust::Kind::revert) {
                    shown = std::visit([](const auto& held) { return shortest_text(held.read()); }, value);
                } else {
                    const auto parsed = parse_number(range, scrub ? scrub->origin : draft.read().text);
                    if (!parsed)
                        return change.fail(parsed.diagnostics.front().code, parsed.diagnostics.front().message);
                    const auto stepped = step_number(range, *parsed.value, scrub ? scrub->steps : adjust->steps);
                    if (!stepped)
                        return change.fail(stepped.diagnostics.front().code, stepped.diagnostics.front().message);
                    number = *stepped.value;
                    shown = format_number(number);
                    std::visit([&]<class T>(const Signal<T>& held) { change.set(held, static_cast<T>(number)); },
                               value);
                }
                auto next = draft.read();
                next.text = shown;
                next.anchor = next.caret = shown.size();
                next.composition.reset();
                ++next.revision;
                change.set(draft, std::move(next));
            });
    if (const auto* text = std::get_if<Signal<TextEditState>>(&bound.state))
        return Command(action, "Edit " + name).run([state = *text](Change& change) {
            if (const auto* edited = change.edited()) change.set(state, *edited);
        });
    if (const auto* value = std::get_if<Signal<int>>(&bound.state))
        return Command(action, "Set " + name).run([state = *value, range = bound.range](Change& change) {
            if (const auto requested = change.value())
                change.set(state, *requested);
            else if (range)
                change.set(state, static_cast<int>(std::min<std::int64_t>(range->maximum,
                                                                          std::int64_t{state.read()} + range->step)));
        });
    if (const auto* decimal = std::get_if<Signal<float>>(&bound.state); decimal && bound.decimal && bound.range)
        return Command(action, "Set " + name).run(set_stop(*decimal, *bound.decimal, bound.range->maximum));
    if (const auto* decimal = std::get_if<Signal<double>>(&bound.state))
        return Command(action, "Set " + name).run(set_stop(*decimal, *bound.decimal, bound.range->maximum));
    if (const auto* color = std::get_if<Signal<HsvColor>>(&bound.state))
        return Command(action, "Set " + name).run([state = *color](Change& change) {
            if (const auto requested = change.color()) change.set(state, *requested);
        });
    if (const auto* widths = std::get_if<Signal<ColumnWidths>>(&bound.state))
        return Command(action, "Resize a column of " + name)
            .parameter({.name = "key", .type = CommandParameterType::string})
            .parameter({.name = "width", .type = CommandParameterType::number, .required = false, .minimum = 0})
            .run([state = *widths](Change& change) {
                auto width = change.size();
                if (const auto given = change.arguments().find("width"); !width && given != change.arguments().end())
                    width = static_cast<float>(std::get<double>(given->second));
                if (!width) return;
                auto next = state.read();
                next.points[std::get<std::string>(change.arguments().at("key"))] = *width;
                change.set(state, std::move(next));
            });
    if (const auto* size = std::get_if<Signal<float>>(&bound.state))
        return Command(action, "Set " + name).run([state = *size](Change& change) {
            if (const auto requested = change.size()) change.set(state, *requested);
        });
    // A ComboBox whose open list the runtime keeps names itself in the request's argument. Its dispatcher returns focus
    // to the trigger once the list is closed.
    if (bound.toggles)
        return Command(action, "Open or close a list")
            .parameter({.name = "key", .type = CommandParameterType::string})
            .run([state = std::get<Signal<std::string>>(bound.state)](Change& change) {
                auto key = std::get<std::string>(change.arguments().at("key"));
                change.set(state, state.read() == key ? std::string() : std::move(key));
            });
    // A selectable Table's rows name the key they set, which may be any text, in the request's argument.
    if (bound.key.empty())
        return Command(action, "Set " + name)
            .parameter({.name = "key", .type = CommandParameterType::string})
            .run([state = std::get<Signal<std::string>>(bound.state)](Change& change) {
                change.set(state, std::get<std::string>(change.arguments().at("key")));
            });
    const auto owner = name.substr(0, name.find('.'));
    return Command(action, "Set " + owner + " to " + bound.key)
        .run([state = std::get<Signal<std::string>>(bound.state), bound](Change& change) {
            change.set(state, bound.key);
            if (bound.closes) change.set(*bound.closes, false);
            if (!bound.focus.empty()) change.focus(bound.focus);
        });
}
// The generated command of a bound control, which fails when a state it sets left with its component instance, as a
// Dropdown's open state may leave before the state its options select.
std::function<void(Change&)> while_live(std::function<void(Change&)> run) {
    return [run = std::move(run)](Change& change) {
        try {
            run(change);
        } catch (const ReactiveError& error) {
            change.fail("binding_expired",
                        "The control this command belongs to is gone: " + error.diagnostic().message);
        }
    };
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
Command& Command::parameter(CommandParameter parameter) {
    descriptor_.parameters.push_back(std::move(parameter));
    return *this;
}
Command& Command::enabled(Value<bool> value) {
    enabled_ = std::move(value);
    return *this;
}
Command& Command::reason(Value<std::string> value) {
    reason_ = std::move(value);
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

// What eases toward the accepted targets under RuntimeOptions::transitions: fields, boxes that move between layouts,
// scroll offsets, and children that enter or leave.
struct Runtime::Moving {
    StyleTransitions fields;
    LayoutTransitions boxes;
    ScrollTransitions scrolls;
    PresenceTransitions children;
    bool running(double time) const {
        return fields.running(time) || boxes.running(time) || scrolls.running(time) || children.running(time);
    }
};
// The styles shown while fields or boxes ease, and their layout when it is not the targets'.
struct Runtime::Eased {
    SharedStyles styles;
    std::optional<LayoutResult> layout;
    kumihimo::detail::ValidatedLayout validated;
};
struct Runtime::Shown {
    std::unique_ptr<Eased> eased; // None shows the targets.
    UiDrawList paint;
    kumihimo::detail::PaintPass painted;
};

// One complete presentation candidate, with the focus and pointer state recovered against its tree.
struct Runtime::View {
    CommandSnapshot commands;
    Moving moving;
    // What is shown in place of `styles` and `layout`, the targets, while a transition eases them. Input, semantics,
    // inspection and paint read what is shown; restyling, offsets and scrollbars read the targets.
    std::unique_ptr<Eased> eased;
    std::map<std::string, VirtualLayout, std::less<>>
        arranged; // How each virtual collection is laid out, to start from next.
    // The generated commands of bound controls this candidate shows first, and the registry and actions that
    // include them; the runtime takes them when it accepts the candidate. `rebound` are the generated commands
    // of controls an earlier presentation showed, composed again from this one, such as a Slider whose range
    // changed; they replace the registered work on acceptance.
    std::vector<Command> bound, rebound;
    // The generated commands of the component instances' states this candidate drops, which the registry leaves out.
    std::set<std::string, std::less<>> retired;
    std::optional<CommandRegistry> registry;
    ValidationContext actions;
    std::unique_ptr<UiTree> tree;
    // The composition's lowering: its instance styles and widget defaults, to resolve again, its source map, and what
    // the next lowering reuses.
    authoring::detail::Lowered lowered;
    bool same_shape = false; // Whether the tree has the shape of the accepted one this candidate was prepared after.
    SharedStyles styles;
    // The rules of the loaded views placed in this presentation, and the sheet they make with `base`, the runtime's
    // when it was prepared; null when that one stands.
    std::vector<std::shared_ptr<const StyleSheet>> placed;
    const StyleSheet* base = nullptr;
    std::shared_ptr<const StyleSheet> sheet;
    const StyleSheet* resolved_sheet() const { return sheet ? sheet.get() : base; }
    // How `styles` were resolved, which resolves them again for another interaction state.
    kumihimo::detail::StyleResolution resolution;
    Size viewport;
    LayoutResult layout;
    kumihimo::detail::LayoutPass pass; // What `layout` was computed from beside the tree and styles.
    FocusDispatcher focus;
    PointerDispatcher pointer{PointerSnapshotPolicy::compatible_author_ids};
    std::vector<PointerState> pointers; // The pointer state the dispatcher last returned.
    std::optional<NodeHandle> focused;
    InteractionState state; // What `styles` were resolved for.
    // The offsets requested of its scroll boxes by author ID, before layout clamped them.
    std::map<std::string, Point, std::less<>> requested;
    std::map<std::string, TextEditState, std::less<>> edits; // Text fields' presented states by author ID.
    std::map<std::string, SliderControl, std::less<>> sliders;
    std::map<std::string, ColumnControl, std::less<>> columns; // By the author ID of each resize handle.
    std::map<std::string, ScrollbarControl, std::less<>> scrollbar_controls;
    std::map<std::string, VirtualControl, std::less<>> virtuals;
    // What each Button given a CommandHandle with arguments requests its command with, by author ID.
    std::map<std::string, CommandArguments, std::less<>> arguments;
    // The bound number inputs that apply their draft when focus leaves them, by their action.
    std::map<std::string, BoundCommand, std::less<>> applied_on_blur;
    // The arguments an action of this view requests its command with: those its control's element gave for
    // activation, and none otherwise.
    CommandArguments arguments_for(const ActionRequest& action) const {
        if (action.binding != "activate" || arguments.empty()) return {};
        const auto* node = tree->get(action.target);
        if (!node || !node->id) return {};
        const auto found = arguments.find(*node->id);
        return found == arguments.end() ? CommandArguments{} : found->second;
    }
    // Captures by author ID, which keep their drags across replacements as focus and pointer state do.
    std::map<std::string, SplitPaneDispatcher, std::less<>> splits;
    std::map<std::string, ScrollbarDispatcher, std::less<>> scrollbars;
    // ComboBox list routing by trigger author ID, which keeps each list's open state across replacements.
    std::map<std::string, ComboBoxDispatcher, std::less<>> comboboxes;
    // ColorPicker panel routing by trigger author ID, which keeps each panel's open state and drag across
    // replacements, and the color each picker presents.
    std::map<std::string, ColorPickerDispatcher, std::less<>> pickers;
    std::map<std::string, HsvColor, std::less<>> colors;
    // SearchableComboBox list routing by field author ID, which keeps each list's open state across replacements,
    // and the command that makes each list's option active.
    std::map<std::string, SearchableComboBoxDispatcher, std::less<>> searches;
    std::map<std::string, std::string, std::less<>> actives;
    // Menu and ContextMenu routing by author ID, which keeps each menu's open state across replacements, the commands
    // each requests.
    std::map<std::string, MenuDispatcher, std::less<>> menus;
    std::map<std::string, authoring::MenuActions, std::less<>> menu_actions;
    // MenuBar routing by bar author ID, which keeps each bar's open menu, submenus and origin across replacements.
    std::map<std::string, MenuBarDispatcher, std::less<>> bars;
    // Modal routing by author ID, a CommandPalette's included, which keeps the control focused when each opened, with
    // the commands each palette requests and the close command of every other Modal.
    std::map<std::string, ModalDispatcher, std::less<>> modals;
    std::map<std::string, authoring::CommandPaletteActions, std::less<>> palettes;
    std::map<std::string, std::string, std::less<>> dialogs;
    // The close command of each floating panel by author ID, empty without one, and what had focus before it last moved
    // into each: its author ID, empty for nothing or a control without one.
    std::map<std::string, std::string, std::less<>> panels;
    std::map<std::string, std::string, std::less<>> panel_origins;
    bool in_panel(const std::string& id, std::optional<NodeHandle> node) const {
        const auto panel = node ? tree->find(id) : std::nullopt;
        return panel && kumihimo::detail::tree_descendant(*tree, *node, *panel);
    }
    // Notes, for each floating panel that focus moves into, where it comes from. `before` is the view that had it.
    void enter_panels(const View& before, std::optional<NodeHandle> from) {
        for (const auto& [id, close] : panels) {
            if (!in_panel(id, focused) || (before.panels.contains(id) && before.in_panel(id, from))) continue;
            const auto* node = from ? before.tree->get(*from) : nullptr;
            panel_origins[id] = node && node->id ? *node->id : std::string();
        }
    }
    // The menus and Modals whose refresh found them open while their anchor or owner takes no input, with the command
    // that closes each.
    std::vector<std::pair<std::string, std::string>> stranded;
    // The Tooltips the runtime shows and hides, by their anchors' author IDs, the popups that take input, which hide
    // them, and which one shows.
    std::map<std::string, authoring::TooltipControl, std::less<>> tooltips;
    std::vector<NodeHandle> popups;
    Tip tip;
    // The row dragging of each ListView and TreeView that reorders, by author ID.
    std::map<std::string, CollectionReorder, std::less<>> reorders;
    // The tab dragging of each DockSpace that rearranges, by author ID.
    std::map<std::string, DockControl, std::less<>> docks;
    // The close command of each DockSpace tab whose panel can be closed, by the tab's author ID.
    std::map<std::string, std::string, std::less<>> dock_closes;
    // The typed drags of each DragDropRoute, by its command, with the scope this presentation read.
    std::map<std::string, authoring::detail::DropRouting, std::less<>> drops;
    // Captured by the first inspection() after the presentation or its focus changed; see observe.
    mutable InspectionSnapshot captured;
    mutable bool inspected = false;
    UiDrawList paint;
    kumihimo::detail::PaintPass painted; // How `paint` was built from the shown styles and layout.
    // The accepted presentation's node where each of this candidate's nodes stands, until the candidate is painted.
    std::vector<std::uint32_t> counterparts;
    // What each node declares for targeting and semantics, which stands for as long as the tree does.
    std::shared_ptr<const kumihimo::detail::TreeFacts> facts;
    // Holds the tree, styles and layout once they pass validation, so the dispatchers, hit testing, inspection and
    // paint that read them do not check them again. Every replacement of the styles or layout holds them again.
    kumihimo::detail::ValidatedLayout validated;
    // Whether the targets paint differently at another host time.
    bool follows_time() const { return std::ranges::any_of(StyleView(styles), kumihimo::detail::paint_follows_time); }
    void hold_snapshot() { validated.hold_computed(tree.get(), styles, &layout, facts); }
    // This view's layout for `next`, which is this view or a candidate that replaces it, to follow.
    kumihimo::detail::PriorLayout prior_layout(const View& next) const {
        return {tree.get(), styles, &layout, &pass, next.counterparts};
    }
    // This view's paint for `next`, which is this view or a candidate that replaces it, to follow.
    kumihimo::detail::PriorPaint prior_paint(const View& next) const {
        return {tree.get(), shown_styles(), &shown_layout(), &paint, &painted, next.counterparts};
    }
    StyleView shown_styles() const { return eased ? eased->styles : styles; }
    const LayoutResult& shown_layout() const { return eased && eased->layout ? *eased->layout : layout; }
    HitTestInput hit() const { return {tree.get(), shown_styles(), &shown_layout()}; }
    // Scrollbars are composed for the scroll boxes the targets lay out, which a moving box does not match yet.
    HitTestInput targets() const { return {tree.get(), styles, &layout}; }
    SemanticInput semantic() const { return {tree.get(), shown_styles(), &shown_layout(), focused}; }
    // The source map belongs to the document lowering validated, so only the inspection itself reads it.
    InspectionInput inspection_input(const DocumentSourceMap* sources = nullptr) const {
        return {tree.get(), shown_styles(), &shown_layout(), sources, focused};
    }
    const InspectionSnapshot& inspection() const {
        if (!inspected) {
            const auto sources = lowered.source_map(tree->document());
            captured = std::move(capture_inspection(inspection_input(&sources)).value).value();
            inspected = true;
        }
        return captured;
    }
    // The semantic entry of this node, if it has one. It is shared and does not say whether the node is focused.
    std::optional<SemanticNode> entry(NodeHandle node) const {
        const auto semantics = kumihimo::detail::shared_semantic_tree(semantic());
        if (!semantics) return std::nullopt;
        const auto& nodes = (*semantics.value)->nodes;
        const auto found =
            std::find_if(nodes.begin(), nodes.end(), [&](const SemanticNode& item) { return item.node == node; });
        return found == nodes.end() ? std::nullopt : std::optional(*found);
    }
    const LayoutBox* box(NodeHandle node) const { return box(shown_layout(), node); }
    static const LayoutBox* box(const LayoutResult& layout, NodeHandle node) {
        const auto found = std::find_if(layout.boxes.begin(), layout.boxes.end(),
                                        [&](const LayoutBox& box) { return box.node == node; });
        return found == layout.boxes.end() ? nullptr : &*found;
    }
    const LayoutBox* scroll_box(std::string_view id) const {
        const auto node = tree->find(id);
        const auto* found = node ? box(layout, *node) : nullptr;
        return found && found->scroll ? found : nullptr;
    }
    // The accepted offsets of the named scroll boxes whose styles ease them.
    std::map<std::string, Point> easing_offsets() const {
        std::map<std::string, Point> offsets;
        for (const auto& box : layout.boxes)
            if (const auto& id = tree->get(box.node)->id; id && box.scroll)
                if (const auto& transition = styles[box.node.index]->transition;
                    transition && transition->properties.scroll)
                    offsets.emplace(*id, box.scroll->offset);
        return offsets;
    }
    // Whether this scroll box is shown away from its accepted offset.
    bool scrolling(std::string_view id) const {
        const auto node = tree->find(id);
        const auto* target = scroll_box(id);
        const auto* shown = node ? box(*node) : nullptr;
        return target && shown && shown->scroll && shown->scroll->offset != target->scroll->offset;
    }
    // Ends every SplitPane and scrollbar drag but the one that keeps it.
    void end_captures(const void* keep = nullptr) {
        for (auto& [id, split] : splits)
            if (&split != keep) split.reset();
        for (auto& [id, scrollbar] : scrollbars)
            if (&scrollbar != keep) scrollbar.reset();
    }
    // Whether a command this presentation registers is enabled in it.
    bool available(std::string_view command) const {
        const auto info = commands.lookup(command);
        return info && info.value->state.enabled;
    }
    // The trigger's author ID and the key of a routed ComboBox's or SearchableComboBox's option, which has an ID.
    std::optional<std::pair<std::string, std::string>> option(NodeHandle node) const {
        const auto& id = *tree->get(node)->id;
        std::optional<std::pair<std::string, std::string>> found;
        const auto look = [&](const std::string& trigger) {
            const auto prefix = trigger + "-option-";
            if (found || !id.starts_with(prefix)) return;
            const auto list = tree->find(trigger + "-list");
            if (list && std::ranges::count(tree->children(*list), node))
                found.emplace(trigger, id.substr(prefix.size()));
        };
        for (const auto& [trigger, routed] : comboboxes) look(trigger);
        for (const auto& [trigger, command] : actives) look(trigger);
        return found;
    }
    // Whether the semantic entry of this node takes input.
    bool enabled(NodeHandle node) const {
        const auto found = entry(node);
        return found && found->enabled;
    }
    using Offsets = std::map<std::string, Point>;
    // The focused multiple-line field's state, whose caret is revealed with it.
    const TextEditState* focused_lines() const {
        const auto& id = focused ? tree->get(*focused)->id : std::nullopt;
        const auto state = id ? edits.find(*id) : edits.end();
        return state != edits.end() && state->second.lines == TextLines::multiple ? &state->second : nullptr;
    }
    // Offsets that reveal the focused control in the scroll boxes that keep theirs, those with an author ID. An editor
    // taller than such a box stays where it is there, for reveal_caret() to place.
    Result<Offsets> reveal_control() const {
        Offsets offsets;
        if (!focused) return {std::move(offsets), {}};
        auto updates = scroll_into_view(targets(), *focused);
        if (!updates) return {std::nullopt, std::move(updates.diagnostics)};
        const bool lines = focused_lines() != nullptr;
        for (const auto& update : *updates.value) {
            const auto& id = tree->get(update.container)->id;
            if (!id) continue;
            auto offset = update.offset;
            if (const auto* container = box(layout, update.container);
                lines &&
                box(layout, *focused)->visual_bounds().size.height > container->visual_padding_box().size.height) {
                offset.y = container->scroll->offset.y;
                if (offset == container->scroll->offset) continue;
            }
            offsets[*id] = offset;
        }
        return {std::move(offsets), {}};
    }
    // The same for the caret of a focused multiple-line field, with the padding of a field that scrolls.
    Result<Offsets> reveal_caret(TextShaper& text) const {
        Offsets offsets;
        const auto* state = focused_lines();
        const auto value = state ? tree->find(*tree->get(*focused)->id + "-value") : std::nullopt;
        const auto* shown = value ? box(layout, *value) : nullptr;
        if (!shown) return {std::move(offsets), {}};
        const auto display = display_text_edit(*state);
        if (!display) return {std::nullopt, display.diagnostics};
        const auto carets = layout_text_carets(text, display.value->text, styles[value->index]->text,
                                               {shown->content_box().size.width});
        if (!carets) return {std::nullopt, carets.diagnostics};
        auto caret = carets.value->caret(display.value->caret);
        if (const auto& field = layout.boxes[shown->parent]; field.scroll) {
            caret.origin.y -= field.padding.top;
            caret.size.height += field.padding.top + field.padding.bottom;
        }
        auto updates = scroll_into_view(targets(), *value, caret);
        if (!updates) return {std::nullopt, std::move(updates.diagnostics)};
        for (const auto& update : *updates.value)
            if (const auto& id = tree->get(update.container)->id) offsets[*id] = update.offset;
        return {std::move(offsets), {}};
    }
    // Whether focus, with its caret, is where revealing it would leave it.
    Result<bool> revealed(TextShaper& text) const {
        auto offsets = reveal_control();
        if (offsets && offsets.value->empty()) offsets = reveal_caret(text);
        if (!offsets) return {std::nullopt, std::move(offsets.diagnostics)};
        return {offsets.value->empty(), {}};
    }
};

// A stage of this view failed; its diagnostics are located through the view's source map.
template<class T, class U> Result<T> Runtime::located(const View& view, Result<U>& result) {
    return {std::nullopt, locate(view.tree->document(), view.lowered.source_map(view.tree->document()),
                                 std::move(result.diagnostics))};
}

Result<SharedStyles> Runtime::checked(Result<SharedStyles> styles) const {
    if (!styles || !shaders_) return styles;
    if (auto mismatches = check_shaders(*shaders_, *styles.value); !mismatches.empty())
        return {std::nullopt, std::move(mismatches)};
    return styles;
}

// Styles resolved for another interaction state, the stages they reach, and the tree laid out again when layout is one.
struct Runtime::Restyled {
    SharedStyles styles;
    PropertyStages stages = PropertyStages::none;
    std::optional<LayoutResult> layout;
    kumihimo::detail::LayoutPass pass; // Of `layout`.
    // Holds this snapshot, whose layout is `accepted` unless the restyle has its own, over the one `from` holds.
    void hold(kumihimo::detail::ValidatedLayout& into, const View& from) const {
        if (layout)
            into.hold_computed(from.tree.get(), styles, &*layout, from.facts);
        else
            into.hold_repainted(from.validated, from.tree.get(), styles, &from.layout,
                                !affects(stages, PropertyStages::input));
    }
};

// Resolves the view's styles for an interaction state; absent when they are the styles it has. Only the nodes the
// change reaches are resolved, and the stages their fields affect say what else has to follow. Styles that change
// layout inputs lay the same tree out again at the offsets its layout clamped, so feedback never scrolls.
// `candidate` is the view itself when it is one still being prepared: its styles move into the result, and it can take
// the accepted layout.
Result<std::optional<Runtime::Restyled>> Runtime::restyle(const View& view, const InteractionState& state,
                                                          View* candidate) const {
    using R = std::optional<Restyled>;
    const kumihimo::detail::StyleRequest input(view.tree.get(), view.resolved_sheet(), state, view.lowered.looks,
                                               theme_, motion_);
    Restyled restyled;
    {
        auto scope = profile_stage(options_.profiler, CpuStage::style);
        if (view.resolution.keeps(input)) {
            auto changed = view.resolution.restyle(input, view.state, view.styles);
            if (!changed) return fail<R>(changed);
            if (changed.value->empty()) return {R{}, {}};
            restyled.styles = candidate ? std::move(candidate->styles) : view.styles;
            bool shaded = false;
            for (auto& [node, style] : *changed.value) {
                auto& current = restyled.styles[node];
                restyled.stages = restyled.stages | kumihimo::detail::affected_stages(*current, *style);
                shaded = shaded || style->background_procedural || style->background_custom_shape || style->effect;
                current = std::move(style);
            }
            if (shaded && shaders_)
                if (auto mismatches = check_shaders(*shaders_, restyled.styles); !mismatches.empty())
                    return {std::nullopt, std::move(mismatches)};
        } else {
            auto styles = checked(kumihimo::detail::StyleResolution().resolve(input));
            if (!styles) return fail<R>(styles);
            for (std::size_t i = 0; i < view.styles.size(); ++i)
                restyled.stages =
                    restyled.stages | kumihimo::detail::affected_stages(*view.styles[i], *(*styles.value)[i]);
            if (restyled.stages == PropertyStages::none) return {R{}, {}};
            restyled.styles = std::move(*styles.value);
        }
    }
    if (!affects(restyled.stages, PropertyStages::layout)) return {std::move(restyled), {}};
    std::vector<Point> offsets(view.tree->size());
    for (const auto& box : view.layout.boxes)
        if (box.scroll) offsets[box.node.index] = box.scroll->offset;
    auto layout = lay_out_profiled(
        options_.profiler, {view.tree.get(), restyled.styles, view.viewport, options_.text, offsets}, restyled.pass,
        !candidate  ? std::optional(view.prior_layout(view))
        : accepted_ ? std::optional(accepted_->prior_layout(view))
                    : std::nullopt,
        candidate && candidate->same_shape);
    if (!layout) return fail<R>(layout);
    restyled.layout = std::move(*layout.value);
    return {std::move(restyled), {}};
}

void Runtime::hold(const View& view, InteractionState& state) const {
    const auto active = [&](const std::string& id) {
        if (const auto node = view.tree->find(id)) state.active.push_back(*node);
    };
    if (slider_) active(slider_->id);
    if (column_) active(column_->id);
    if (panel_) active(panel_->id + "-header");
    if (const auto scrubbed = scrub_.captured()) active(*scrubbed);
    for (const auto& [id, split] : view.splits)
        if (split.dragging()) active(id + "-handle");
}

Runtime::Tip Runtime::tip(const View& view, InteractionState& state) const {
    Tip next = view.tip;
    const auto& tree = *view.tree;
    // The nearest control at or above the node that a Tooltip explains. Of those, the nearest has the highest index.
    const auto explained = [&](NodeHandle node) {
        std::optional<std::string> nearest;
        std::uint32_t at = 0;
        for (const auto& [id, control] : view.tooltips)
            if (const auto found = tree.find(id);
                found && (!nearest || found->index > at) && kumihimo::detail::tree_descendant(tree, node, *found)) {
                nearest = id;
                at = found->index;
            }
        return nearest;
    };
    std::optional<std::string> hovered, focused;
    if (!view.tooltips.empty()) {
        for (const auto node : state.hovered)
            if (!hovered) hovered = explained(node);
        if (state.focused) focused = explained(*state.focused);
    }
    auto anchor = next.by_focus && state.focused ? focused : hovered ? hovered : focused;
    if (std::exchange(next.suppress, false))
        next.suppressed = anchor;
    else if (next.suppressed && next.suppressed != hovered && next.suppressed != focused)
        next.suppressed.reset();
    const auto held = [](const auto& drags) {
        return std::ranges::any_of(drags, [](const auto& drag) { return drag.second.dispatcher.pressed(); });
    };
    const auto dragged = [](const auto& captures) {
        return std::ranges::any_of(captures, [](const auto& capture) { return capture.second.dragging(); });
    };
    const auto covered = [&] {
        const auto node = *tree.find(*anchor);
        return std::ranges::any_of(view.popups, [&](NodeHandle popup) {
            return view.box(popup) && !kumihimo::detail::tree_descendant(tree, node, popup);
        });
    };
    if (anchor && (anchor == next.suppressed || slider_ || column_ || panel_ || scrub_.pressed() ||
                   text_pointer_.pressed() || held(node_drags_) || held(row_drags_) || held(tab_drags_) ||
                   dragged(view.splits) || dragged(view.scrollbars) || dragged(view.pickers) || covered()))
        anchor.reset();
    if (!anchor) {
        next.anchor.reset();
        next.shown = false;
        return next;
    }
    const auto& control = view.tooltips.find(*anchor)->second;
    if (anchor != next.anchor) {
        next.anchor = anchor;
        // In the whole microseconds the clock keeps, so that advancing to it shows the Tooltip.
        next.due = double(std::llround((time_ + double(control.delay)) * 1e6)) / 1e6;
    }
    // One that shows already moves to the next control without a delay.
    next.shown = next.shown || time_ >= next.due;
    if (next.shown) state.open = NodeHandle{tree.root().tree, control.node};
    return next;
}

Result<RuntimeUpdate> Runtime::explain(Result<RuntimeUpdate> result) {
    if (!accepted_) return result;
    if (!result) {
        accepted_->tip.suppress = false;
        return result;
    }
    auto& view = *accepted_;
    if (view.tooltips.empty() && !view.state.open) {
        view.tip.suppress = false;
        return result;
    }
    auto state = interaction(view.pointers, view.focused);
    if (auto next = tip(view, state); state.open == view.state.open) {
        view.tip = std::move(next);
        return result;
    }
    auto shown = show(view, view.focus, view.focused, view.pointer, view.pointers);
    if (!shown) return fail<RuntimeUpdate>(shown);
    result.value->replaced = result.value->replaced || *shown.value;
    return result;
}

// Pointer or focus state changed within the accepted tree. The view takes it only when its restyled layout,
// inspection and paint succeed; the result says whether the frame changed.
Result<bool> Runtime::show(View& view, FocusDispatcher focus, std::optional<NodeHandle> focused,
                           PointerDispatcher pointer, std::vector<PointerState> pointers) const {
    auto state = interaction(pointers, focused);
    hold(view, state);
    auto tooltip = tip(view, state);
    if (options_.marks) options_.marks(*view.tree, state);
    std::optional<Restyled> restyled;
    if (state != view.state) {
        auto result = restyle(view, state);
        if (!result) return located<bool>(view, result);
        restyled = std::move(*result.value);
    }
    const auto& styles = restyled ? restyled->styles : view.styles;
    const auto& layout = restyled && restyled->layout ? *restyled->layout : view.layout;
    kumihimo::detail::ValidatedLayout shown;
    if (restyled) restyled->hold(shown, view);
    // The inspection observes styles and focus, so it is captured again when either changes. The semantic entries read
    // neither, so they are projected again only for another layout.
    const bool observed = restyled || focused != view.focused;
    if (restyled && restyled->layout) {
        if (auto checked = observe(options_.profiler, {view.tree.get(), styles, &layout, nullptr, focused}); !checked)
            return located<bool>(view, checked);
    } else if (observed) {
        if (auto errors = kumihimo::validate(SemanticInput{view.tree.get(), styles, &layout, focused});
            !errors.empty()) {
            Result<bool> rejected{std::nullopt, std::move(errors)};
            return located<bool>(view, rejected);
        }
    }
    std::optional<UiDrawList> paint;
    kumihimo::detail::PaintPass painted;
    std::optional<Moving> moving;
    std::unique_ptr<Eased> eased;
    if (restyled) {
        moving = view.moving;
        if (auto started = ease(*moving, *view.tree, styles, layout); !started) return located<bool>(view, started);
        const auto& pass = restyled->layout ? restyled->pass : view.pass;
        auto built =
            present(*moving, moving->children, view, {view.tree.get(), styles, &layout, &pass}, shown, &view, time_);
        if (!built) return located<bool>(view, built);
        if (auto prepared = prepared_paint(built.value->paint); !prepared) return fail<bool>(prepared);
        paint = std::move(built.value->paint);
        painted = std::move(built.value->painted);
        eased = std::move(built.value->eased);
    }
    view.focus = std::move(focus);
    const auto from = std::exchange(view.focused, focused);
    if (from != focused) view.enter_panels(view, from);
    view.pointer = std::move(pointer);
    view.pointers = std::move(pointers);
    view.state = std::move(state);
    view.tip = std::move(tooltip);
    const bool inspected = std::exchange(view.inspected, view.inspected && !observed);
    if (!restyled) {
        // A focus move replaces no presentation, so a reference the host holds follows it.
        if (observed && inspected) (void)view.inspection();
        return {false, {}};
    }
    view.moving = std::move(*moving);
    view.eased = std::move(eased);
    view.styles = std::move(restyled->styles);
    if (restyled->layout) {
        view.layout = std::move(*restyled->layout);
        view.pass = std::move(restyled->pass);
    }
    view.validated.take(shown, view.tree.get(), view.styles, &view.layout);
    spare_ = std::exchange(view.paint, std::move(*paint));
    view.painted = std::move(painted);
    unrecorded_ = true;
    return {true, {}};
}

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

Runtime::Runtime(RuntimeOptions options)
    : options_(options), sheet_(options.sheet ? options.sheet : &no_sheet), theme_(options.theme), host_sheet_(sheet_),
      shaders_(options.shaders), motion_(options.motion), viewport_(options.viewport),
      text_pointer_(options.double_click_time),
      caret_blink_(options.text_editing ? options.text_editing->blink : CaretBlinkOptions{}),
      blink_options_(options.text_editing ? options.text_editing->blink : CaretBlinkOptions{}) {
    auto& reactive = session_.runtime_;
    const auto own = reactive.owner(reactive.root(), "runtime");
    session_.open_list_ = reactive.signal(own, "open_list", std::string());
    names_.state(std::string(detail::open_list_name), *session_.open_list_);
    session_.places_ = reactive.signal(own, "panel_places", detail::PanelPlaces());
    names_.data(std::string(detail::panel_places_name), Value<detail::PanelPlaces>(*session_.places_));
    names_.scroll_boxes([this](std::string_view author_id) { return scroll(author_id); });
    names_.virtual_layouts([this](std::string_view author_id) { return virtual_layout(author_id); });
    // A view's shaped fills are checked against the catalog the composition is prepared with, a change's replacement
    // among them.
    names_.shaped_fills([this](std::string_view shape, std::string_view fill) -> std::optional<ShapedFillDeclaration> {
        if (!shaders_) return std::nullopt;
        const auto found = shaders_->shaped_fills.find(std::pair<std::string, std::string>(shape, fill));
        if (found == shaders_->shaped_fills.end()) return std::nullopt;
        return found->second;
    });
}
Runtime::~Runtime() = default;

template<class Work> Result<RuntimeUpdate> Runtime::profiled(Work&& work) {
    auto* profiler = options_.profiler;
    if (!profiler) return with_text_editing(work());
    // A call that throws ends its frame as rejected.
    struct Frame {
        FrameProfiler* profiler;
        bool ended = false;
        ~Frame() {
            if (!ended) profiler->end(FrameOutcome::rejected);
        }
    } frame{profiler};
    profiler->begin();
    auto result = with_text_editing(work());
    frame.ended = true;
    if (!result) {
        profiler->end(FrameOutcome::rejected);
    } else if (!result.value->replaced || !accepted_) {
        profiler->end(FrameOutcome::unchanged);
    } else {
        profiler->set(WorkCounter::nodes, accepted_->tree->size());
        profiler->end(FrameOutcome::accepted, accepted_->tree->root().tree);
    }
    return result;
}

Result<CommandHandle> Runtime::command(Command command) {
    if (registry_)
        return fail<CommandHandle>(error("runtime_mounted", "Register commands before mounting the runtime."));
    CommandHandle handle(command.descriptor_.id, command.descriptor_.parameters);
    names_.command(handle);
    commands_.push_back(std::move(command));
    return {std::move(handle), {}};
}

std::vector<Diagnostic> Runtime::drag_drop(DragDropRoute route) {
    if (registry_) return {error("runtime_mounted", "Route typed drags before mounting the runtime.")};
    if (route.command.empty() || !route.arguments)
        return {error("drag_drop_route", "Name the command a drop requests and how its arguments are made.")};
    for (const auto& other : drop_routes_)
        if (other->command == route.command)
            return {error("drag_drop_route", "Another typed drag route already requests '" + route.command + "'.")};
    drop_routes_.push_back(std::make_unique<DragDropRoute>(std::move(route)));
    return {};
}

std::vector<Diagnostic> Runtime::objects(Value<CommandObjectIds> ids) {
    if (registry_) return {error("runtime_mounted", "Publish object IDs before mounting the runtime.")};
    objects_ = std::move(ids);
    return {};
}

Result<bool> Runtime::prepared_paint(const UiDrawList& paint) const {
    if (!options_.prepare) return {true, {}};
    auto scope = profile_stage(options_.profiler, CpuStage::render_prepare);
    auto diagnostics = options_.prepare(paint);
    if (diagnostics.empty()) return {true, {}};
    return {std::nullopt, std::move(diagnostics)};
}

Result<CommandRegistry> Runtime::registry(const std::vector<Command>& commands, ValidationContext& actions) {
    std::vector<CommandDescriptor> descriptors;
    CommandBindings bindings;
    for (const auto& command : commands) {
        descriptors.push_back(command.descriptor_);
        for (const auto& action : command.actions_) {
            if (!bindings.emplace(action, command.descriptor_.id).second)
                return fail<CommandRegistry>(error("runtime_action", "Action '" + action + "' requests two commands."));
            actions.actions.insert(action);
        }
    }
    return CommandRegistry::create(std::move(descriptors), std::move(bindings));
}

Result<RuntimeUpdate> Runtime::mount(Element element) {
    auto mounted = mount([element = std::move(element)] { return element; });
    if (mounted) reads_only_state_ = true;
    return mounted;
}

Result<RuntimeUpdate> Runtime::mount(std::function<Element(const Scope&)> compose) {
    return mount([this, compose = std::move(compose)] { return compose(locals_.root()); });
}

std::vector<Diagnostic> Runtime::try_view(const LoadedView& view) {
    locals_.begin();
    auto element = view.compose(names_, locals_.root());
    auto errors = locals_.take_errors();
    locals_.reject();
    errors.insert(errors.begin(), element.diagnostics.begin(), element.diagnostics.end());
    return errors;
}

std::function<Element()> Runtime::view_composition(LoadedView view) {
    return [this, view = std::move(view), memo = detail::view_memo()] {
        auto element = detail::compose_presented(view, names_, *memo, locals_.root());
        if (!element) return detail::rejected_element(std::move(element.diagnostics));
        return std::move(*element.value);
    };
}

Result<RuntimeUpdate> Runtime::mount(const LoadedView& view) {
    return profiled([&]() -> Result<RuntimeUpdate> {
        if (registry_) return fail<RuntimeUpdate>(error("runtime_mounted", "Mount the runtime once."));
        if (auto errors = try_view(view); !errors.empty()) return {std::nullopt, std::move(errors)};
        auto styles = view.sheet(names_);
        if (!styles) return fail<RuntimeUpdate>(styles);
        view_sheet_ = std::make_shared<const StyleSheet>(std::move(*styles.value));
        merged_sheet_ = merged(*host_sheet_, view_sheet_.get());
        sheet_ = merged_sheet_ ? merged_sheet_.get() : host_sheet_;
        auto mounted = mount(view_composition(view));
        if (!mounted) {
            view_sheet_.reset();
            merged_sheet_.reset();
            sheet_ = host_sheet_;
        } else {
            reads_only_state_ = view.scope_.elements_.empty() || options_.composes_from_state;
        }
        return mounted;
    });
}

Result<RuntimeUpdate> Runtime::reload(const LoadedView& view) {
    return profiled([&]() -> Result<RuntimeUpdate> {
        if (!accepted_) return unmounted();
        if (auto unseeded = unseeded_text_edits(); !unseeded.empty()) return {std::nullopt, std::move(unseeded)};
        if (auto errors = try_view(view); !errors.empty()) return {std::nullopt, std::move(errors)};
        auto styles = view.sheet(names_);
        if (!styles) return fail<RuntimeUpdate>(styles);
        // Focus in view stays in view, as after a resize; focus the user scrolled away from stays where it is.
        auto revealed = accepted_->revealed(*options_.text);
        if (!revealed) return fail<RuntimeUpdate>(revealed);
        // The candidate composes the reloaded view; the accepted composition returns unless it is accepted, even when
        // a stage throws.
        struct Composing {
            std::function<Element()>& compose;
            std::function<Element()> accepted;
            bool kept = false;
            ~Composing() {
                if (!kept) compose = std::move(accepted);
            }
        } composing{compose_, std::exchange(compose_, view_composition(view))};
        // The candidate resolves the reloaded view's styles; the accepted ones return unless it is accepted.
        struct Styling {
            Runtime& runtime;
            std::shared_ptr<const StyleSheet> view;
            std::unique_ptr<const StyleSheet> merged;
            const StyleSheet* sheet;
            bool kept = false;
            ~Styling() {
                if (kept) return;
                runtime.view_sheet_ = std::move(view);
                runtime.merged_sheet_ = std::move(merged);
                runtime.sheet_ = sheet;
            }
        } styling{*this, std::move(view_sheet_), std::move(merged_sheet_), sheet_};
        view_sheet_ = std::make_shared<const StyleSheet>(std::move(*styles.value));
        merged_sheet_ = merged(*host_sheet_, view_sheet_.get());
        sheet_ = merged_sheet_ ? merged_sheet_.get() : host_sheet_;
        Change change;
        auto staged = stage(change, viewport_, {}, *revealed.value);
        composing.kept = styling.kept = static_cast<bool>(staged);
        if (staged) reads_only_state_ = view.scope_.elements_.empty() || options_.composes_from_state;
        return recorded(settle(std::move(staged), CommandSource::agent));
    });
}

Result<RuntimeUpdate> Runtime::mount(std::function<Element()> compose) {
    return profiled([&]() -> Result<RuntimeUpdate> {
        if (registry_) return fail<RuntimeUpdate>(error("runtime_mounted", "Mount the runtime once."));
        if (!options_.text)
            return fail<RuntimeUpdate>(error("runtime_text", "Supply the text service in RuntimeOptions."));
        if (auto unseeded = unseeded_text_edits(); !unseeded.empty()) return {std::nullopt, std::move(unseeded)};
        auto registry = Runtime::registry(commands_, actions_);
        if (!registry) {
            actions_ = {};
            return fail<RuntimeUpdate>(registry);
        }
        registry_ = std::move(*registry.value);
        compose_ = std::move(compose);
        reads_only_state_ = options_.composes_from_state;
        auto view = prepare(viewport_, offsets_, false, {}, {}, nullptr, {});
        if (!view) {
            registry_.reset();
            actions_ = {};
            locals_.reject();
            return fail<RuntimeUpdate>(view);
        }
        session_.publish();
        presented_writes_ = session_.runtime_.writes();
        accept(std::move(*view.value));
        locals_.collect();
        return load({RuntimeUpdate{{}, true}, {}}, CommandSource::agent);
    });
}

void Runtime::accept(std::unique_ptr<View> view) {
    if (accepted_) spare_ = std::move(accepted_->paint);
    accepted_ = std::move(view);
    unrecorded_ = true;
    locals_.accept();
    // The generated commands of states that left with their component instances.
    std::erase_if(commands_,
                  [&](const Command& command) { return accepted_->retired.contains(command.descriptor_.id); });
    for (const auto& id : accepted_->retired) bound_.erase(id);
    accepted_->retired.clear();
    // Commands of bound controls this presentation shows first stay registered from now on.
    if (accepted_->registry) {
        for (auto& command : accepted_->bound) {
            bound_.insert(command.descriptor_.id);
            commands_.push_back(std::move(command));
        }
        registry_ = std::move(accepted_->registry);
        actions_ = std::move(accepted_->actions);
        accepted_->bound.clear();
        accepted_->registry.reset();
    }
    for (auto& command : accepted_->rebound)
        for (auto& registered : commands_)
            if (registered.descriptor_.id == command.descriptor_.id) registered.run_ = std::move(command.run_);
    accepted_->rebound.clear();
    virtuals_ = std::move(accepted_->arranged);
    // Offsets of scroll boxes absent from this presentation stay, so a branch that returns keeps its own. A box
    // keeps the offset requested of it rather than the one layout clamped, so content that shrinks and grows back
    // returns to where it was.
    for (const auto& box : accepted_->layout.boxes)
        if (const auto& id = accepted_->tree->get(box.node)->id; id && box.scroll) {
            const auto requested = accepted_->requested.find(*id);
            offsets_[*id] = requested == accepted_->requested.end() ? box.scroll->offset : requested->second;
        }
    // A text selection drag ends when its field leaves, changes command or stops taking input.
    if (text_pointer_.pressed())
        if (auto refreshed = text_pointer_.refresh(accepted_->hit()); !refreshed) text_pointer_.reset();
    // A Slider drag ends when its Slider leaves or stops taking input.
    if (slider_) {
        const auto node = accepted_->sliders.contains(slider_->id) ? accepted_->tree->find(slider_->id) : std::nullopt;
        if (!node || !accepted_->tree->find(slider_->id + "-track") || !accepted_->enabled(*node)) slider_.reset();
    }
    // So does the drag of a column's handle.
    if (column_) {
        const auto node = accepted_->columns.contains(column_->id) ? accepted_->tree->find(column_->id) : std::nullopt;
        if (!node || !accepted_->box(*node) || !accepted_->enabled(*node)) column_.reset();
    }
    // And that of a floating panel.
    if (panel_) {
        const auto node = accepted_->panels.contains(panel_->id) ? accepted_->tree->find(panel_->id) : std::nullopt;
        if (!node || !accepted_->box(*node) || !accepted_->enabled(*node)) panel_.reset();
    }
}

// One composition laid out: lowering, eligibility, tree, styles and layout, with focus recovered and revealed.
Result<std::unique_ptr<Runtime::View>> Runtime::lay_out(Size viewport, const Offsets& offsets, bool reveal,
                                                        const std::optional<std::string>& focus_request,
                                                        std::span<const std::string> reveals) {
    using R = std::unique_ptr<View>;
    auto document = profile_stage(options_.profiler, CpuStage::document_update);
    authoring::detail::Lowered lowered;
    locals_.begin();
    auto composed = compose_();
    if (auto errors = locals_.take_errors(); !errors.empty()) return {std::nullopt, std::move(errors)};
    auto authored = session_.lower(composed, actions_, accepted_ ? &accepted_->lowered : nullptr, &lowered);
    if (!authored) return fail<R>(authored);
    std::set<std::string, std::less<>> retired;
    for (const auto& action : locals_.retired())
        for (const auto& id : bound_)
            if (id == action || id.starts_with(action + ".")) retired.insert(id);
    // Bound controls shown for the first time bring their generated commands, registered on acceptance.
    const auto command_of = [](const std::string& action, const BoundCommand& state) {
        auto command = bound_work(action, state);
        command.run_ = while_live(std::move(command.run_));
        return command;
    };
    std::vector<Command> bound, rebound;
    for (const auto& [action, state] : authored.value->bindings) {
        if (bound_.contains(action)) {
            rebound.push_back(command_of(action, state));
            continue;
        }
        if (actions_.actions.contains(action))
            return fail<R>(error("runtime_binding", "Action '" + action +
                                                        "' of a bound control already requests a registered "
                                                        "command; rename the state or the command."));
        bound.push_back(command_of(action, state));
    }
    std::optional<CommandRegistry> grown;
    auto actions = retired.empty() ? actions_ : ValidationContext{};
    if (!bound.empty() || !retired.empty()) {
        auto commands = commands_;
        std::erase_if(commands, [&](const Command& command) { return retired.contains(command.descriptor_.id); });
        commands.insert(commands.end(), bound.begin(), bound.end());
        auto registry = Runtime::registry(commands, actions);
        if (!registry) return fail<R>(registry);
        grown = std::move(*registry.value);
    }
    // States are read after lowering, which settles the graph that the commands' values read.
    CommandStates states;
    for (const auto* list : {&commands_, &bound})
        for (const auto& command : *list) {
            if (retired.contains(command.descriptor_.id)) continue;
            auto& state = states[command.descriptor_.id];
            state = {.enabled = command.enabled_.snapshot(session_.runtime_),
                     .checked = command.checked_.snapshot(session_.runtime_)};
            if (!state.enabled) state.disabled_reason = command.reason_.snapshot(session_.runtime_);
        }
    auto commands = CommandSnapshot::publish(grown ? *grown : *registry_, ++generation_, options_.mode,
                                             std::move(states), objects_.snapshot(session_.runtime_));
    if (!commands) return fail<R>(commands);
    std::unique_ptr<View> view;
    const auto reject = [&](auto& result) {
        // The sources describe the document as it was lowered.
        const auto& made = view ? view->lowered : lowered;
        auto document = made.tree->document();
        kumihimo::detail::TrustedDocument::restore_eligibility(document.root, 0, made.ends, made.ineligible);
        return Result<R>{std::nullopt, locate(document, made.source_map(document), std::move(result.diagnostics))};
    };
    // Lowering validated the document against these actions, and eligibility only disables controls, so the tree
    // takes it without validating it again.
    lowered.ineligible =
        kumihimo::detail::TrustedDocument::apply_eligibility(*commands.value, authored.value->document);
    auto tree = kumihimo::detail::TrustedDocument::tree(std::move(authored.value->document));
    lowered.tree = tree.get();
    document.close();
    kumihimo::detail::StyleResolution resolution;
    // The accepted sheet stands while the same views are placed, so the styles that follow it do too.
    auto placed = std::move(authored.value->sheets);
    const bool same_placed =
        accepted_ && accepted_->base == sheet_ &&
        std::ranges::equal(accepted_->placed, placed, [](const auto& a, const auto& b) { return a == b || *a == *b; });
    auto sheet = same_placed ? accepted_->sheet : with_placed(*sheet_, placed);
    bool same_shape = false;
    std::vector<std::uint32_t> counterparts;
    auto styles = [&] {
        auto scope = profile_stage(options_.profiler, CpuStage::style);
        const kumihimo::detail::StyleRequest input(tree.get(), sheet ? sheet.get() : sheet_, {}, lowered.looks, theme_,
                                                   motion_);
        if (!accepted_) return checked(resolution.resolve(input));
        const auto& prior = *accepted_;
        kumihimo::detail::TreeMatch match(*prior.tree, *tree);
        same_shape = match.same_shape;
        auto followed = checked(
            resolution.follow({&prior.resolution, prior.lowered.looks, &prior.state, prior.styles}, match, input));
        counterparts = std::move(match.from);
        return followed;
    }();
    if (!styles) return reject(styles);
    // Styles decide whether a Slider's caption, its first child, still names it.
    for (const auto& [id, control] : authored.value->sliders) {
        const auto node = tree->find(id);
        const auto children = tree->children(*node);
        if (tree->get(*node)->properties.contains(property_names::labelled_by)) continue;
        const auto displayed = [&](NodeHandle at) { return (*styles.value)[at.index]->display != Display::none; };
        if (displayed(children.front()) && std::ranges::any_of(tree->children(children.front()), displayed)) continue;
        Result<bool> nameless{std::nullopt,
                              {{"accessible_name", Severity::error, "/nodes/" + std::to_string(node->index),
                                "Give '" + id + "', a Slider that displays no caption, an accessible_name."}}};
        return reject(nameless);
    }
    const bool added = grown.has_value();
    view = std::make_unique<View>(View{.commands = std::move(*commands.value),
                                       .bound = std::move(bound),
                                       .rebound = std::move(rebound),
                                       .registry = std::move(grown),
                                       .actions = added ? std::move(actions) : ValidationContext{},
                                       .tree = std::move(tree),
                                       .lowered = std::move(lowered),
                                       .styles = std::move(*styles.value),
                                       .resolution = std::move(resolution),
                                       .viewport = viewport});
    view->retired = std::move(retired);
    view->placed = std::move(placed);
    view->base = sheet_;
    view->sheet = std::move(sheet);
    view->same_shape = same_shape;
    view->counterparts = std::move(counterparts);
    {
        auto scope = profile_stage(options_.profiler, CpuStage::semantics);
        std::optional<kumihimo::detail::PriorFacts> earlier;
        if (accepted_) earlier.emplace(accepted_->tree.get(), accepted_->facts, view->counterparts);
        view->facts = kumihimo::detail::tree_facts(*view->tree, earlier ? &*earlier : nullptr);
    }
    const auto prior = accepted_ ? std::optional(accepted_->prior_layout(*view)) : std::nullopt;
    std::vector<Point> requested(view->tree->size());
    for (const auto& [id, offset] : offsets)
        if (const auto node = view->tree->find(id)) {
            requested[node->index] = offset;
            view->requested[id] = offset;
        }
    // A virtual collection realized its lines for one offset, which stands over the one requested before.
    view->virtuals = std::move(authored.value->virtuals);
    for (const auto& [id, control] : view->virtuals) {
        auto& offset = requested[view->tree->find(id)->index];
        offset.y = control.offset;
        if (control.table) offset.x = control.offset_x;
        for (const auto* load : {&control.loading.before, &control.loading.after})
            if (*load && !view->commands.lookup((*load)->id()))
                return fail<R>(error("runtime_virtual_load",
                                     "Register the command '" + (*load)->id() + "' that loads rows of '" + id + "'."));
        view->requested[id] = offset;
    }
    auto layout =
        lay_out_profiled(options_.profiler, {view->tree.get(), view->styles, viewport, options_.text, requested},
                         view->pass, prior, same_shape);
    if (!layout) return reject(layout);
    view->layout = std::move(*layout.value);
    view->hold_snapshot();
    // Focus and pointer state move to the candidate only on acceptance, so they start from copies.
    if (accepted_) {
        view->focus = accepted_->focus;
        view->pointer = accepted_->pointer;
    }
    // The control the accepted presentation focuses, which a Modal that opens returns to when it closes; focus
    // recovery below would already have moved it into the opened Modal.
    std::optional<NodeHandle> carried;
    if (accepted_ && accepted_->focused)
        if (const auto& id = accepted_->tree->get(*accepted_->focused)->id) carried = view->tree->find(*id);
    auto focus = view->focus.refresh(view->hit());
    if (!focus) return reject(focus);
    // Focus in a floating panel that closed or left returns to where it was before it moved into the panel, or to
    // nothing. Without that control, what recovery chose stands.
    view->panels = std::move(authored.value->floating_panels);
    for (const auto& [id, close] : view->panels)
        if (!close.empty() && !view->commands.lookup(close))
            return fail<R>(error("runtime_floating_panel",
                                 "Register the command '" + close + "' that FloatingPanel '" + id + "' requests."));
    if (accepted_) {
        view->panel_origins = accepted_->panel_origins;
        std::vector<std::pair<std::uint32_t, std::string>> left; // The innermost first.
        if (accepted_->focused)
            for (const auto& [id, close] : accepted_->panels) {
                if (!accepted_->in_panel(id, accepted_->focused)) continue;
                const auto node = view->tree->find(id);
                if (!node || !view->panels.contains(id) || !view->box(*node))
                    left.emplace_back(accepted_->tree->find(id)->index, id);
            }
        std::ranges::sort(left, std::greater<>());
        for (const auto& [index, id] : left) {
            const auto origin = accepted_->panel_origins.find(id);
            if (origin == accepted_->panel_origins.end()) continue;
            if (origin->second.empty()) {
                view->focus.reset();
                focus.value->focused = std::nullopt;
                break;
            }
            const auto node = view->tree->find(origin->second);
            if (!node) continue;
            auto candidate = view->focus;
            auto returned = candidate.focus(view->hit(), *node);
            if (!returned) continue;
            view->focus = std::move(candidate);
            focus = std::move(returned);
            reveal = true;
            break;
        }
    }
    // A ComboBox list that opened focuses its selected option, or its first eligible one, and a list that closed
    // focuses its trigger. The move is revealed, so a list a click opened still scrolls to the selected option.
    for (const auto& id : authored.value->comboboxes) {
        auto combobox = ComboBoxDispatcher(id);
        if (accepted_)
            if (const auto kept = accepted_->comboboxes.find(id); kept != accepted_->comboboxes.end())
                combobox = kept->second;
        auto refreshed = combobox.refresh(view->hit());
        if (!refreshed) return reject(refreshed);
        view->comboboxes.emplace(id, std::move(combobox));
        if (!refreshed.value->focus) continue;
        focus = view->focus.focus(view->hit(), *refreshed.value->focus);
        if (!focus) return reject(focus);
        reveal = true;
    }
    // A ColorPicker panel that opened focuses its area, and one that closed focuses its trigger.
    view->colors = std::move(authored.value->color_pickers);
    for (const auto& [id, color] : view->colors) {
        auto picker = ColorPickerDispatcher(id);
        if (accepted_)
            if (const auto kept = accepted_->pickers.find(id); kept != accepted_->pickers.end()) picker = kept->second;
        auto refreshed = picker.refresh(view->hit());
        if (!refreshed) return reject(refreshed);
        view->pickers.emplace(id, std::move(picker));
        if (!refreshed.value->focus) continue;
        focus = view->focus.focus(view->hit(), *refreshed.value->focus);
        if (!focus) return reject(focus);
        reveal = true;
    }
    for (const auto& [action, command] : authored.value->bindings)
        if (command.apply_on_blur) view->applied_on_blur.emplace(action, command);
    // A SearchableComboBox list keeps focus in its field: refreshing it moves focus only when the field closes it.
    view->actives = std::move(authored.value->searchable_comboboxes);
    for (const auto& [id, command] : view->actives) {
        if (!view->commands.lookup(command))
            return fail<R>(error("runtime_searchable_combobox", "Register the command '" + command +
                                                                    "' that SearchableComboBox '" + id +
                                                                    "' requests to make an option active."));
        auto search = SearchableComboBoxDispatcher(id);
        if (accepted_)
            if (const auto kept = accepted_->searches.find(id); kept != accepted_->searches.end())
                search = kept->second;
        auto refreshed = search.refresh(view->hit());
        if (!refreshed) return reject(refreshed);
        view->searches.emplace(id, std::move(search));
        if (!refreshed.value->focus) continue;
        focus = view->focus.focus(view->hit(), *refreshed.value->focus);
        if (!focus) return reject(focus);
        reveal = true;
    }
    // A MenuBar menu that opened focuses its first eligible item, and one that closed focuses the origin.
    for (const auto& id : authored.value->menu_bars) {
        auto bar = MenuBarDispatcher(id);
        if (accepted_)
            if (const auto kept = accepted_->bars.find(id); kept != accepted_->bars.end()) bar = kept->second;
        auto refreshed = bar.refresh(view->hit());
        if (!refreshed) return reject(refreshed);
        view->bars.emplace(id, std::move(bar));
        if (!refreshed.value->focus) continue;
        focus = view->focus.focus(view->hit(), *refreshed.value->focus);
        if (!focus) return reject(focus);
        reveal = true;
    }
    // A menu that opened focuses its first eligible item, and one that closed focuses its anchor.
    view->menu_actions = std::move(authored.value->menus);
    for (const auto& [id, menu_commands] : view->menu_actions) {
        for (const auto* command : {&menu_commands.close, &menu_commands.open})
            if (!command->empty() && !view->commands.lookup(*command))
                return fail<R>(
                    error("runtime_menu", "Register the command '" + *command + "' that menu '" + id + "' requests."));
        auto menu = MenuDispatcher(id);
        if (accepted_)
            if (const auto kept = accepted_->menus.find(id); kept != accepted_->menus.end()) menu = kept->second;
        auto refreshed = menu.refresh(view->hit());
        if (!refreshed) return reject(refreshed);
        view->menus.emplace(id, std::move(menu));
        if (refreshed.value->dismiss) view->stranded.emplace_back(id, menu_commands.close);
        if (!refreshed.value->focus) continue;
        focus = view->focus.focus(view->hit(), *refreshed.value->focus);
        if (!focus) return reject(focus);
        reveal = true;
    }
    // A Modal that opened focuses its first control, a palette's its search box, and one that closed or is no longer
    // composed the control focused when it opened; opening or closing ends ordinary presses. Modals come last, so
    // their focus wins.
    view->palettes = std::move(authored.value->palettes);
    view->dialogs = std::move(authored.value->modals);
    const auto refresh_modal = [&](const std::string& id, const std::string* close) -> Result<bool> {
        auto modal = ModalDispatcher(id);
        if (accepted_)
            if (const auto kept = accepted_->modals.find(id); kept != accepted_->modals.end()) modal = kept->second;
        // While it stays open, focus recovery keeps focus inside it.
        auto refreshed = modal.refresh(view->hit(), modal.open() ? focus.value->focused : carried);
        if (!refreshed) return fail<bool>(refreshed);
        if (close) {
            view->modals.emplace(id, std::move(modal));
            if (refreshed.value->dismiss) view->stranded.emplace_back(id, *close);
        }
        if (refreshed.value->reset_pointer) view->pointer.reset();
        if (!refreshed.value->focus) return {true, {}};
        focus = view->focus.focus(view->hit(), *refreshed.value->focus);
        if (!focus) return fail<bool>(focus);
        reveal = true;
        return {true, {}};
    };
    if (accepted_)
        for (const auto& [id, modal] : accepted_->modals)
            if (modal.open() && !view->tree->find(id))
                if (auto left = refresh_modal(id, nullptr); !left) return reject(left);
    for (const auto& [id, palette_commands] : view->palettes) {
        for (const auto* command : {&palette_commands.close, &palette_commands.active})
            if (!view->commands.lookup(*command))
                return fail<R>(error("runtime_palette",
                                     "Register the command '" + *command + "' that palette '" + id + "' requests."));
        if (auto routed = refresh_modal(id, &palette_commands.close); !routed) return reject(routed);
    }
    for (const auto& [id, close] : view->dialogs) {
        if (!view->commands.lookup(close))
            return fail<R>(
                error("runtime_modal", "Register the command '" + close + "' that Modal '" + id + "' requests."));
        if (auto routed = refresh_modal(id, &close); !routed) return reject(routed);
    }
    if (focus_request) {
        // A requested control takes focus before reveal, so the replacement scrolls it into view.
        const auto node = view->tree->find(*focus_request);
        if (node) focus = view->focus.focus(view->hit(), *node);
        if (!node || !focus)
            return fail<R>(error("runtime_focus_target",
                                 "'" + *focus_request + "' names no control in the replacement that can take focus."));
    }
    view->focused = focus.value->focused;
    if (accepted_)
        view->enter_panels(*accepted_, accepted_->focused);
    else
        view->enter_panels(*view, std::nullopt);
    // Revealing changes offsets alone, so every text of the candidate's own layout stands.
    const kumihimo::detail::PriorLayout measured{view->tree.get(), view->styles, &view->layout, &view->pass};
    view->edits = std::move(authored.value->edits);
    if (reveal) {
        // Lays the same tree out again with the offsets that bring focus into view, and then its caret.
        for (const bool caret : {false, true}) {
            auto revealed = caret ? view->reveal_caret(*options_.text) : view->reveal_control();
            if (!revealed) return reject(revealed);
            if (revealed.value->empty()) continue;
            for (const auto& [id, offset] : *revealed.value) {
                requested[view->tree->find(id)->index] = offset;
                view->requested[id] = offset;
            }
            layout = lay_out_profiled(options_.profiler,
                                      {view->tree.get(), view->styles, viewport, options_.text, requested}, view->pass,
                                      measured);
            if (!layout) return reject(layout);
            view->layout = std::move(*layout.value);
            view->hold_snapshot();
        }
    }
    // Controls the change asks to see, after focus, each laid out again in the boxes that keep their offsets.
    for (const auto& id : reveals) {
        const auto node = view->tree->find(id);
        if (!node) return fail<R>(error("runtime_reveal_target", "'" + id + "' names no element in the replacement."));
        auto updates = scroll_into_view(view->hit(), *node);
        if (!updates) return reject(updates);
        bool moved = false;
        for (const auto& update : *updates.value)
            if (const auto& container = view->tree->get(update.container)->id) {
                requested[update.container.index] = update.offset;
                view->requested[*container] = update.offset;
                moved = true;
            }
        if (!moved) continue;
        layout =
            lay_out_profiled(options_.profiler, {view->tree.get(), view->styles, viewport, options_.text, requested},
                             view->pass, measured);
        if (!layout) return reject(layout);
        view->layout = std::move(*layout.value);
        view->hold_snapshot();
    }
    view->sliders = std::move(authored.value->sliders);
    view->columns = std::move(authored.value->columns);
    view->tooltips = std::move(authored.value->tooltips);
    if (accepted_) view->tip = accepted_->tip;
    if (!view->tooltips.empty()) {
        const auto generation = view->tree->root().tree;
        for (std::uint32_t i = 0; i < view->tree->size(); ++i) {
            const auto& node = *view->tree->get({generation, i});
            if (kumihimo::detail::popup_anchor(node) && !node.properties.contains(property_names::pointer_events))
                view->popups.push_back({generation, i});
        }
    }
    view->scrollbar_controls = std::move(authored.value->scrollbars);
    view->arguments = std::move(authored.value->arguments);
    for (auto& [id, reorder] : authored.value->reorders) {
        if (auto errors = own(reorder.drag); !errors.empty()) return {std::nullopt, std::move(errors)};
        if (!view->commands.lookup(reorder.command))
            return fail<R>(error("runtime_reorder", "Register the command '" + reorder.command +
                                                        "' that a row drop in '" + id + "' requests."));
    }
    view->reorders = std::move(authored.value->reorders);
    for (auto& [id, dock] : authored.value->docks) {
        if (auto errors = own(dock.rearrange.drag); !errors.empty()) return {std::nullopt, std::move(errors)};
        if (!view->commands.lookup(dock.rearrange.command))
            return fail<R>(error("runtime_rearrange", "Register the command '" + dock.rearrange.command +
                                                          "' that a tab drop in '" + id + "' requests."));
    }
    view->docks = std::move(authored.value->docks);
    for (const auto& [id, close] : authored.value->dock_closes)
        if (!view->commands.lookup(close))
            return fail<R>(error("runtime_dock_close",
                                 "Register the command '" + close + "' that closes the panel of '" + id + "'."));
    view->dock_closes = std::move(authored.value->dock_closes);
    for (const auto& route : drop_routes_) {
        if (auto errors = own(route->drag); !errors.empty()) return {std::nullopt, std::move(errors)};
        if (!view->commands.lookup(route->command))
            return fail<R>(error("runtime_drag_drop",
                                 "Register the command '" + route->command + "' that a typed drop requests."));
        auto scope = route->scope.share_snapshot(session_.runtime_);
        // The scope the accepted presentation holds was checked with it.
        const auto held = accepted_ ? accepted_->drops.find(route->command) : view->drops.end();
        if (!accepted_ || held == accepted_->drops.end() || held->second.scope != scope)
            if (auto errors = kumihimo::validate(*scope); !errors.empty()) return {std::nullopt, std::move(errors)};
        view->drops.emplace(route->command, authoring::detail::DropRouting{route.get(), std::move(scope)});
    }
    for (const auto& id : authored.value->splits) {
        const auto* kept = accepted_ && accepted_->splits.contains(id) ? &accepted_->splits.at(id) : nullptr;
        view->splits.emplace(id, kept ? *kept : SplitPaneDispatcher(id));
    }
    for (const auto& [id, control] : view->scrollbar_controls) {
        if (control.target.empty())
            return fail<R>(error("runtime_scrollbar_target",
                                 "Name the scroll box that scrollbar '" + id + "' moves in ScrollbarProps::target."));
        // A scrollbar keeps its drag while it moves the same box.
        const bool same = accepted_ && accepted_->scrollbars.contains(id) &&
                          accepted_->scrollbar_controls.at(id).target == control.target;
        view->scrollbars.emplace(id, same ? accepted_->scrollbars.at(id) : ScrollbarDispatcher(id, control.target));
    }
    return {std::move(view), {}};
}

// Pins the items and columns of a virtual collection that hold focus or the source of a drag, with the ones beside
// them, in a layout for it.
void Runtime::pin(const View& view, const std::string& id, const VirtualControl& control, VirtualLayout& layout) const {
    layout.pinned.clear();
    layout.pinned_columns.clear();
    const auto collection = *view.tree->find(id);
    std::vector<NodeHandle> held;
    if (view.focused) held.push_back(*view.focused);
    for (const auto& [command, drag] : node_drags_)
        if (drag.staged)
            if (const auto source = view.tree->find(drag.staged->source.id)) held.push_back(*source);
    std::erase_if(held,
                  [&](NodeHandle node) { return !kumihimo::detail::tree_descendant(*view.tree, node, collection); });
    const auto dragged = row_drags_.find(id);
    const auto* source =
        dragged != row_drags_.end() && dragged->second.staged ? &dragged->second.staged->source : nullptr;
    if (held.empty() && !source) return;
    const auto holds = [&](const std::string& author_id) {
        const auto node = view.tree->find(author_id);
        return node && std::ranges::any_of(held, [&](NodeHandle within) {
                   return kumihimo::detail::tree_descendant(*view.tree, within, *node);
               });
    };
    // A column whose handle holds focus, which a drag's does, and the ones whose handles focus goes to from there.
    if (control.table) {
        const auto& keys = control.table->keys;
        for (const std::size_t column : control.realized_columns)
            if (holds(id + "-resize-" + keys[column]))
                for (auto beside = column ? column - 1 : 0; beside < std::min(keys.size(), column + 2); ++beside)
                    layout.pinned_columns.push_back(keys[beside]);
    }
    const auto& rows = *control.rows;
    for (const auto line : control.lines)
        for (auto i = line * control.across; i < std::min(rows.items(), (line + 1) * control.across); ++i) {
            if (!(source && *source == rows.key(i)) && !holds(control.prefix + rows.key(i))) continue;
            layout.pinned.push_back(rows.key(i));
            for (const auto column : control.realized_columns)
                if (const auto& key = control.table->keys[column]; holds(table_cell_id(id, rows.key(i), key)))
                    layout.pinned_columns.push_back(key);
            // Its neighbors take the focus of an item that is gone next time.
            for (const auto neighbor : detail::virtual_neighbors(control, i))
                layout.pinned.push_back(rows.key(neighbor));
        }
}

// Whether a virtual collection realizes less than focus goes to from where it is. Focus that moves within view composes
// nothing, so what lies beyond its new place may be missing.
bool Runtime::falls_short() const {
    if (!accepted_->focused) return false;
    return std::ranges::any_of(accepted_->virtuals, [&](const auto& entry) {
        const auto& [id, control] = entry;
        auto layout = control.layout;
        pin(*accepted_, id, control, layout);
        if (layout.pinned.empty() && layout.pinned_columns.empty()) return false;
        auto wanted = control;
        detail::arrange_virtual(wanted, std::move(layout));
        return !std::ranges::includes(control.lines, wanted.lines) ||
               !std::ranges::includes(control.realized_columns, wanted.realized_columns);
    });
}

// Takes what each virtual collection's realized items measure into `layouts`, with the lines its focus and drags need and the
// anchor where its offset went. Returns a grid that realizes other lines than that shows, to compose again.
std::optional<std::string> Runtime::arrange(View& view, VirtualLayouts& layouts) const {
    std::optional<std::string> unsettled;
    if (view.virtuals.empty()) return unsettled;
    std::vector<const LayoutBox*> boxes(view.tree->size());
    for (const auto& box : view.layout.boxes) boxes[box.node.index] = &box;
    const auto box_of = [&](NodeHandle node) { return boxes[node.index]; };
    for (auto& [id, control] : view.virtuals) {
        const auto grid = *view.tree->find(id);
        const auto* box = box_of(grid);
        auto next = control.layout;
        if (!box || !box->scroll) { // Not displayed: it keeps the layout it had.
            layouts[id] = std::move(next);
            continue;
        }
        next.viewport = box->padding_box().size;
        const auto header = view.tree->find(control.header);
        const auto* above = header ? box_of(*header) : nullptr;
        next.header = above ? above->border_box.size.height + control.row_gap : 0;
        next.covered = 0;
        if (above && above->visible)
            if (const ResolvedStyle& style = *view.styles[header->index];
                style.position == Position::sticky && style.top)
                next.covered = std::max(0.f, *style.top + above->border_box.size.height);
        pin(view, id, control, next);
        std::vector<std::pair<std::size_t, float>> measured;
        const auto& rows = *control.rows;
        for (const auto line : control.lines)
            for (auto i = line * control.across; i < std::min(rows.items(), (line + 1) * control.across); ++i) {
                const auto item = *view.tree->find(control.prefix + rows.key(i));
                if (const auto* realized = box_of(item)) {
                    const float height = realized->border_box.size.height;
                    if (next.heights->height(i) != height) measured.emplace_back(i, height);
                }
            }
        if (!measured.empty()) next.heights = next.heights->with(measured);
        const float shown = box->scroll->offset.y, shown_x = box->scroll->offset.x;
        auto arranged = control;
        if (const auto wanted = view.requested.find(id);
            control.table && wanted != view.requested.end() && wanted->second.x != control.offset_x) {
            next.reveal_column.reset();
            next.offset_x = shown_x;
        }
        // Revealing focus moved the grid from the offset it was realized for.
        if (const auto wanted = view.requested.find(id);
            wanted != view.requested.end() && wanted->second.y != control.offset) {
            next.reveal.reset();
            next.requested.reset();
            next.following = false;
            next.anchor.reset();
            next.offset = shown;
            detail::arrange_virtual(arranged, next);
            next.anchor = detail::virtual_anchor_at(arranged, shown);
        }
        next.slack = 0;
        detail::arrange_virtual(arranged, next);
        // Floats this far from zero are this far apart.
        const float tolerance = std::max(.05f, shown * 1e-6f);
        if (arranged.across != control.across || std::abs(arranged.offset - shown) > tolerance ||
            !std::ranges::includes(control.lines, arranged.lines) ||
            (control.table && (std::abs(arranged.offset_x - shown_x) > std::max(.05f, shown_x * 1e-6f) ||
                               !std::ranges::includes(control.realized_columns, arranged.realized_columns)))) {
            next.slack = control.layout.slack ? 2 * control.layout.slack : 1;
            next.offset = arranged.offset;
            // The next composition recovers focus from the accepted presentation again, by the rows pinned for it.
            for (const auto& key : control.layout.pinned)
                if (std::ranges::find(next.pinned, key) == next.pinned.end()) next.pinned.push_back(key);
            for (const auto& key : control.layout.pinned_columns)
                if (std::ranges::find(next.pinned_columns, key) == next.pinned_columns.end())
                    next.pinned_columns.push_back(key);
            if (!unsettled) unsettled = id;
        } else {
            next.reveal.reset();
            next.requested.reset();
            next.offset = shown;
            // An anchor still in force stays, so columns that change and change back lose nothing.
            if (const auto kept = next.anchor; !kept || std::abs(arranged.offset - shown) > 0 ||
                                               control.layout.reveal || (control.follow_end && next.following))
                next.anchor = detail::virtual_anchor_at(arranged, shown);
            view.requested[id].y = shown;
            if (control.table) {
                next.reveal_column.reset();
                next.offset_x = shown_x;
                view.requested[id].x = shown_x;
                arranged.realized_columns = control.realized_columns;
            }
            arranged.lines = control.lines;
            control = std::move(arranged);
        }
        layouts[id] = std::move(next);
    }
    return unsettled;
}

Result<std::unique_ptr<Runtime::View>> Runtime::prepare(Size viewport, const Offsets& offsets, bool reveal,
                                                        const std::optional<std::string>& focus,
                                                        std::span<const std::string> reveals,
                                                        const std::set<std::string>* direct,
                                                        const VirtualTargets& targets) {
    using R = std::unique_ptr<View>;
    auto requested = offsets;
    // Each virtual collection is composed for how it was last laid out, moved to an offset requested since.
    struct Arranging {
        std::optional<VirtualLayouts>& layouts;
        ~Arranging() { layouts.reset(); }
    } arranging{arranging_};
    auto& layouts = arranging_.emplace(virtuals_);
    if (accepted_)
        for (const auto& [id, control] : accepted_->virtuals) {
            const auto offset = requested.find(id);
            if (targets.scrolls.contains(id)) continue;
            auto& layout = layouts[id];
            if (offset != requested.end() && control.table) layout.offset_x = offset->second.x;
            if (offset == requested.end() || offset->second.y == layout.offset) continue;
            const float clamped = std::clamp(offset->second.y, 0.f, static_cast<float>(detail::virtual_end(control)));
            layout.following = layout.following && clamped >= layout.offset;
            layout.anchor = detail::virtual_anchor_at(control, clamped);
            layout.offset = clamped;
        }
    // An offset the host requests counts in the rows of the replacement, which the accepted ones say nothing about.
    for (const auto& [id, offset] : targets.scrolls) {
        auto& layout = layouts[id];
        layout.anchor.reset();
        layout.requested = offset.y < 0 ? 0 : offset.y;
        layout.offset_x = offset.x;
    }
    for (const auto& [id, key] : targets.items) {
        layouts[id].reveal = key;
        layouts[id].following = !key;
        if (!key) layouts[id].requested.reset();
    }
    for (const auto& [id, key] : targets.columns) layouts[id].reveal_column = key;
    // A scrollbar is composed from a scroll box that the same candidate lays out, so a replacement whose
    // scrollbars differ from their targets is composed again from the boxes it laid out.
    struct Composing {
        decltype(laid_out_)& boxes;
        ~Composing() { boxes.reset(); }
    } composing{laid_out_};
    std::unique_ptr<View> view;
    int arrangements = 0; // Compositions that only settled virtual collections.
    for (int composition = 1;; ++composition) {
        auto candidate = lay_out(viewport, requested, reveal, focus, reveals);
        if (!candidate) return candidate;
        view = std::move(*candidate.value);
        for (const auto& [id, key] : targets.items) {
            const auto grid = view->virtuals.find(id);
            if (grid == view->virtuals.end() || (key && !grid->second.rows->find(*key)))
                return fail<R>(
                    error("runtime_virtual_target",
                          key ? "'" + id + "' is no virtual collection with an item '" + *key + "' in the replacement."
                              : "'" + id + "' names no virtual collection in the replacement."));
        }
        for (const auto& [id, key] : targets.columns) {
            const auto table = view->virtuals.find(id);
            if (table == view->virtuals.end() || !table->second.table || !table->second.table->find(key))
                return fail<R>(error("runtime_virtual_target", "'" + id +
                                                                   "' is no table with virtual columns and a column '" +
                                                                   key + "' in the replacement."));
        }
        const auto unsettled = arrange(*view, layouts);
        std::map<std::string, ScrollBox, std::less<>> boxes;
        for (const auto& box : view->layout.boxes)
            if (const auto& id = view->tree->get(box.node)->id; id && box.scroll) {
                boxes[*id] = {box.padding_box().size, *box.scroll};
                requested[*id] = box.scroll->offset;
            }
        const auto stale =
            std::find_if(view->scrollbar_controls.begin(), view->scrollbar_controls.end(), [&](const auto& entry) {
                const auto box = boxes.find(entry.second.target);
                return box != boxes.end() && !presents(entry.second, box->second);
            });
        if (stale == view->scrollbar_controls.end() && !unsettled) break;
        if (unsettled) {
            if (++arrangements == virtual_composition_limit)
                return fail<R>(error("runtime_virtual_layout",
                                     "Virtual collection '" + *unsettled +
                                         "' does not settle; compose it from Runtime::virtual_layout in a composition "
                                         "function, with items whose heights do not depend on what is realized."));
            --composition;
        } else if (composition == composition_limit)
            return fail<R>(error("runtime_scrollbar", "Scrollbar '" + stale->first +
                                                          "' does not match its scroll box; compose it from "
                                                          "Runtime::scroll in a composition function, or give a view "
                                                          "that LoadedView::compose places ViewScope::scroll_boxes."));
        laid_out_ = std::move(boxes);
    }
    auto pointer = view->pointer.refresh(view->hit());
    if (!pointer) return located<R>(*view, pointer);
    view->pointers = std::move(pointer.value->pointers);
    for (auto& [id, split] : view->splits)
        if (auto refreshed = split.refresh(view->hit()); !refreshed) return located<R>(*view, refreshed);
    for (auto& [id, scrollbar] : view->scrollbars)
        if (auto refreshed = scrollbar.refresh(view->hit()); !refreshed) return located<R>(*view, refreshed);
    // Focus and pointers were recovered against the candidate's layout; their interaction rules apply now.
    auto state = interaction(view->pointers, view->focused);
    hold(*view, state);
    view->tip = tip(*view, state);
    if (options_.marks) options_.marks(*view->tree, state);
    // The candidate's styles were resolved without any interaction, so they stand while there is none.
    if (state != view->state) {
        auto result = restyle(*view, state, view.get());
        if (!result) return located<R>(*view, result);
        if (auto& restyled = *result.value) {
            if (restyled->layout) {
                view->styles = std::move(restyled->styles);
                view->layout = std::move(*restyled->layout);
                view->pass = std::move(restyled->pass);
                view->hold_snapshot();
            } else {
                kumihimo::detail::ValidatedLayout repainted;
                restyled->hold(repainted, *view);
                view->styles = std::move(restyled->styles);
                view->validated.take(repainted, view->tree.get(), view->styles, &view->layout);
            }
        }
        view->state = std::move(state);
    }
    if (auto observed = observe(options_.profiler, view->inspection_input()); !observed)
        return located<R>(*view, observed);
    if (accepted_) view->moving = accepted_->moving;
    std::vector<NodeHandle> direct_boxes;
    // A virtual collection realizes the lines at its offset, so it goes there without showing the ones on the way.
    for (const auto& [id, control] : view->virtuals) direct_boxes.push_back(*view->tree->find(id));
    for (const auto& [id, offset] : targets.scrolls) // Other scroll boxes have no such layout.
        if (!view->virtuals.contains(id) && !virtuals_.contains(id)) layouts.erase(id);
    view->arranged = std::move(layouts);
    if (direct)
        for (const auto& id : *direct)
            if (const auto node = view->tree->find(id)) direct_boxes.push_back(*node);
    if (auto started = ease(view->moving, *view->tree, view->styles, view->layout, direct_boxes); !started)
        return located<R>(*view, started);
    auto shown =
        present(view->moving, view->moving.children, *view,
                {view->tree.get(), view->styles, &view->layout, &view->pass}, view->validated, accepted_.get(), time_);
    if (!shown) return located<R>(*view, shown);
    if (auto prepared = prepared_paint(shown.value->paint); !prepared) return fail<R>(prepared);
    view->paint = std::move(shown.value->paint);
    view->painted = std::move(shown.value->painted);
    view->counterparts = {};
    view->eased = std::move(shown.value->eased);
    return {std::move(view), {}};
}

Result<RuntimeUpdate> Runtime::stage(Change& change, Size viewport, RuntimeUpdate update, bool reveal) {
    locals_.reject(); // What a candidate that threw left.
    // One call can restyle or replace the presentation before this replacement, as a click does for its release before
    // its command runs. What eases or fades from that look does so in playback only when playback shows it too.
    if (replay_ && unrecorded_ && replay_->recording().environment.animation == ReplayAnimation::clock)
        (void)catch_up();
    if (!change.panels_.empty()) {
        auto places = session_.places_->read();
        for (const auto& [id, position] : change.panels_)
            if (position)
                places[id] = *position;
            else
                places.erase(id);
        change.panels_.clear();
        if (places != session_.places_->read()) change.set(*session_.places_, std::move(places));
    }
    session_.update([&] {
        for (const auto& write : change.writes_) write.apply();
    });
    // A replaced sheet, theme or motion preference styles the candidate; the accepted ones return unless it is accepted, even when
    // a stage throws.
    // A sheet or theme equal to the one an earlier change brought replaces nothing, so the candidate keeps the styles that
    // stand. One the host lends is replaced even by its equal, since the host may let it go once the change is accepted.
    if (change.sheet_ && owned_sheet_ && *change.sheet_ == *owned_sheet_) change.sheet_.reset();
    if (change.theme_ && owned_theme_ && *change.theme_ == *owned_theme_) change.theme_.reset();
    auto sheet = change.sheet_ ? std::make_unique<const StyleSheet>(std::move(*change.sheet_)) : nullptr;
    // A mounted view's styles follow the replaced sheet.
    auto merged_sheet = sheet ? merged(*sheet, view_sheet_.get()) : nullptr;
    auto theme = change.theme_ ? std::make_unique<const Theme>(std::move(*change.theme_)) : nullptr;
    auto shaders = change.shaders_ ? std::make_unique<const ShaderCatalog>(std::move(*change.shaders_)) : nullptr;
    struct Styling {
        const StyleSheet*& sheet;
        const Theme*& theme;
        const ShaderCatalog*& shaders;
        Motion& motion;
        const StyleSheet* const accepted_sheet = sheet;
        const Theme* const accepted_theme = theme;
        const ShaderCatalog* const accepted_shaders = shaders;
        const Motion accepted_motion = motion;
        bool kept = false;
        ~Styling() {
            if (kept) return;
            sheet = accepted_sheet;
            theme = accepted_theme;
            shaders = accepted_shaders;
            motion = accepted_motion;
        }
    } styling{sheet_, theme_, shaders_, motion_};
    if (sheet) sheet_ = merged_sheet ? merged_sheet.get() : sheet.get();
    if (theme) theme_ = theme.get();
    if (shaders) shaders_ = shaders.get();
    if (change.motion_) motion_ = *change.motion_;
    auto requested = offsets_;
    for (const auto& [id, offset] : change.scrolls_) requested[id] = offset;
    std::map<std::string, Point> placed;
    for (const auto& id : change.placed_) placed.emplace(id, change.scrolls_.at(id));
    auto view = prepare(viewport, requested, reveal && change.scrolls_.empty(), change.focus_, change.reveal_,
                        &change.direct_, {change.items_, change.columns_, std::move(placed)});
    for (const auto& [id, offset] : change.scrolls_)
        if (view && !(*view.value)->scroll_box(id))
            view = fail<std::unique_ptr<View>>(
                error("runtime_scroll_target", "'" + id + "' names no scroll box in the replacement."));
    if (!view) {
        session_.update([&] {
            for (auto write = change.writes_.rbegin(); write != change.writes_.rend(); ++write) write->restore();
        });
        locals_.reject();
        return fail<RuntimeUpdate>(view);
    }
    session_.publish();
    presented_writes_ = session_.runtime_.writes();
    styling.kept = true;
    if (sheet) {
        host_sheet_ = sheet.get();
        owned_sheet_ = std::move(sheet);
        merged_sheet_ = std::move(merged_sheet);
    }
    if (theme) owned_theme_ = std::move(theme);
    if (shaders) owned_shaders_ = std::move(shaders);
    accept(std::move(*view.value));
    viewport_ = viewport;
    run_accepted(change);
    locals_.collect();
    update.replaced = true;
    return {std::move(update), {}};
}

void Runtime::run_accepted(const Change& change) {
    for (const auto& work : change.accepted_) work();
    for (const auto& path : change.staged_)
        if (const auto rules = rules_.find(path); rules != rules_.end())
            for (const auto& work : rules->second.accepted) work();
}

Result<RuntimeUpdate> Runtime::execute(Result<CommandInvocation> invocation, RuntimeUpdate update, Change change,
                                       bool reveal) {
    if (!invocation) return fail<RuntimeUpdate>(invocation);
    change.rules_ = &rules_;
    change.modifiers_ = modifiers_;
    std::string list; // The trigger's author ID of the ComboBox whose option requests the command.
    if (const auto& owner = invocation.value->record().owner)
        if (const auto* node = accepted_->tree->get(owner->target); node && node->id) {
            change.control_ = *node->id;
            if (auto option = accepted_->option(owner->target)) std::tie(list, change.chosen_) = std::move(*option);
        }
    Host host(commands_, change);
    const auto current = accepted_->semantic();
    auto execution = [&] {
        auto scope = profile_stage(options_.profiler, CpuStage::commands);
        return executor_.execute(accepted_->commands, *invocation.value, host, &current);
    }();
    if (!execution) return fail<RuntimeUpdate>(execution);
    if (options_.profiler) options_.profiler->count(WorkCounter::commands);
    const bool succeeded = execution.value->outcome.status == CommandOutcomeStatus::success;
    update.executions.push_back(std::move(*execution.value));
    if (!succeeded) return {std::move(update), {}};
    // A choice closes the list the runtime keeps open, with what the command changes.
    if (!list.empty() && session_.open_list_->read() == list) change.set(*session_.open_list_, std::string());
    // A command that focuses a control scrolls it into view, even when its input keeps the offsets.
    const bool focuses = change.focus_.has_value();
    return stage(change, viewport_, std::move(update), reveal || focuses);
}

// Requests the activate action of a control, such as a text field or Slider, with what its input proposes.
Result<RuntimeUpdate> Runtime::request(NodeHandle node, RuntimeUpdate update, Change change, CommandSource source,
                                       bool reveal) {
    const auto current = accepted_->semantic();
    auto action = request_semantic_action(current, node, "activate");
    if (!action) return fail<RuntimeUpdate>(action);
    auto invocation = accepted_->commands.resolve_action(current, *action.value, accepted_->commands.generation(),
                                                         accepted_->arguments_for(*action.value), source, ++sequence_);
    return execute(std::move(invocation), std::move(update), std::move(change), reveal);
}

Result<RuntimeUpdate> Runtime::reveal(RuntimeUpdate update) {
    auto revealed = accepted_->revealed(*options_.text);
    if (!revealed) return fail<RuntimeUpdate>(revealed);
    if (*revealed.value) return {std::move(update), {}};
    Change change;
    return stage(change, viewport_, std::move(update), true);
}

namespace {
// A text edit state without the owner and revision that make_text_edit_state gives it. Other malformed observations
// are reported where a control composes them, at its source.
bool unseeded(const TextEditState& state) { return !state.owner || !state.revision; }
} // namespace

void Runtime::watch_text_edit(const std::string& name, const Signal<TextEditState>& state) {
    text_edits_.emplace_back(name, state);
    rules_[state.path()].validate.push_back([name](void* value, Change& change) {
        if (unseeded(*static_cast<const TextEditState*>(value)))
            change.fail("text_edit_state",
                        "State '" + name +
                            "' takes only a text edit state with an owner and revision; make it with "
                            "Runtime::text_edit_state or make_text_edit_state.");
    });
}

std::vector<Diagnostic> Runtime::unseeded_text_edits() const {
    std::vector<Diagnostic> diagnostics;
    for (const auto& [name, state] : text_edits_)
        if (unseeded(state.read()))
            diagnostics.push_back({"text_edit_state", Severity::error, "/states/" + name,
                                   "State '" + name +
                                       "' holds a text edit state without a live owner and revision; seed it with "
                                       "Runtime::text_edit_state or make_text_edit_state."});
    return diagnostics;
}

Result<TextEditState> Runtime::text_edit_state(std::string text, TextLines lines) {
    auto made = make_text_edit_state(next_text_owner_, std::move(text), lines);
    if (made) ++next_text_owner_;
    return made;
}

Result<RuntimeUpdate> Runtime::unmounted() const {
    return fail<RuntimeUpdate>(error("runtime_unmounted", "Mount the runtime first."));
}

// A Slider, SplitPane or scrollbar took the pointer: pointer presses end, and its press focuses the control
// when it can take focus.
Result<bool> Runtime::grab(View& view, std::optional<NodeHandle> control) const {
    auto focus = view.focus;
    auto focused = view.focused;
    if (control) {
        auto candidate = view.focus;
        if (auto moved = candidate.focus(view.hit(), *control)) {
            focus = std::move(candidate);
            focused = moved.value->focused;
        }
    }
    auto pointer = view.pointer;
    pointer.reset();
    return show(view, std::move(focus), focused, std::move(pointer), {});
}

// Scrollbar and SplitPane drags and keys, through the dispatcher kept for each author ID.
std::optional<Result<RuntimeUpdate>> Runtime::capture(const InputEvent& event, CommandSource source) {
    auto& view = *accepted_;
    std::optional<NodeHandle> focus;
    std::optional<ActionRequest> action;
    Change change;
    const void* handled = nullptr;
    for (auto& [id, scrollbar] : view.scrollbars) {
        auto result = scrollbar.dispatch(view.targets(), event, view.focused);
        if (!result) return fail<RuntimeUpdate>(result);
        if (!result.value->handled) continue;
        handled = &scrollbar;
        focus = result.value->focus;
        action = std::move(result.value->action);
        if (action) {
            const auto& target = view.scrollbar_controls.at(id).target;
            change.scrolls_[target] = result.value->update->offset;
            // The box follows a dragged thumb at once; a key's step eases.
            if (pointer_input(event)) change.direct_.insert(target);
        }
        break;
    }
    for (auto split = view.splits.begin(); !handled && split != view.splits.end(); ++split) {
        auto result = split->second.dispatch(view.hit(), event, view.focused);
        if (!result) return fail<RuntimeUpdate>(result);
        if (!result.value->handled) continue;
        handled = &split->second;
        focus = result.value->focus;
        action = std::move(result.value->action);
        change.size_ = result.value->size;
    }
    if (!handled) return std::nullopt;
    RuntimeUpdate update;
    update.consumed = true;
    auto grabbed = grab(view, focus);
    if (!grabbed) return fail<RuntimeUpdate>(grabbed);
    update.replaced = *grabbed.value;
    // One capture at a time: a press on a scrollbar or handle ends the other drags and a pending press, and
    // other input ends a Slider drag as it would without them.
    if (focus) {
        view.end_captures(handled);
        text_pointer_.reset();
    }
    if (focus || !pointer_input(event)) {
        slider_.reset();
        column_.reset();
        panel_.reset();
    }
    if (!action) return Result<RuntimeUpdate>{std::move(update), {}};
    const auto current = view.semantic();
    auto invocation = view.commands.resolve_action(current, *action, view.commands.generation(),
                                                   view.arguments_for(*action), source, ++sequence_);
    // A drag leaves focus where the press put it; a key reveals the focused control as any command does.
    return execute(std::move(invocation), std::move(update), std::move(change), !pointer_input(event));
}

// The handle at the right of a table's header takes a primary press, keeps that pointer until release or cancellation
// and requests the width its column had plus how far the pointer went, so that the width follows the pointer also where
// the columns before it give way. Left, Right and Home, Navigate along the header and Activate move the focused handle
// as they do a SplitPane's. Control+Left and Control+Right move focus to the handle beside it, as one Tab stop holds
// them all.
std::optional<Result<RuntimeUpdate>> Runtime::resize(const InputEvent& event, CommandSource source) {
    auto& view = *accepted_;
    RuntimeUpdate taken;
    taken.consumed = true;
    const auto request_width = [&](const std::string& id, float width, bool pointer) -> Result<RuntimeUpdate> {
        Change change;
        change.size_ = width;
        return request(*view.tree->find(id), std::move(taken), std::move(change), source, !pointer);
    };
    const auto header = [&](const std::string& id) {
        const auto node = view.tree->find(view.columns.at(id).header);
        return node ? view.box(*node) : nullptr;
    };
    if (column_) {
        const auto drag = *column_;
        // Ending the drag restyles the handle without its active feedback.
        const auto release = [&]() -> Result<bool> {
            column_.reset();
            auto shown = show(view, view.focus, view.focused, view.pointer, view.pointers);
            if (shown) taken.replaced = *shown.value;
            return shown;
        };
        const auto width_at = [&](Point position) {
            const auto* box = header(drag.id);
            const float along = box ? box->transform.unmap(position).x : drag.from;
            const float width = drag.width + (along - drag.from);
            // A press that has not moved keeps the width, also one below the least.
            return along == drag.from ? drag.width : std::max(width, view.columns.at(drag.id).min_width);
        };
        if (const auto* cancel = std::get_if<PointerCancel>(&event.data); cancel && cancel->pointer == drag.pointer) {
            // The last accepted width stays.
            if (auto released = release(); !released) return fail<RuntimeUpdate>(released);
            return Result<RuntimeUpdate>{std::move(taken), {}};
        }
        if (const auto* move = std::get_if<PointerMove>(&event.data); move && move->pointer == drag.pointer) {
            const float width = width_at(move->position);
            if (width == drag.requested) return Result<RuntimeUpdate>{std::move(taken), {}};
            column_->requested = width;
            return request_width(drag.id, width, true);
        }
        if (const auto* up = std::get_if<PointerUp>(&event.data);
            up && up->pointer == drag.pointer && up->button == PointerButton::primary) {
            const float width = width_at(up->position);
            if (auto released = release(); !released) return fail<RuntimeUpdate>(released);
            if (width == drag.requested) return Result<RuntimeUpdate>{std::move(taken), {}};
            return request_width(drag.id, width, true);
        }
        if (!pointer_input(event) && !std::holds_alternative<Scroll>(event.data)) {
            if (auto released = release(); !released) return fail<RuntimeUpdate>(released);
            if (escape(event)) return Result<RuntimeUpdate>{std::move(taken), {}};
        }
    }
    if (view.columns.empty()) return std::nullopt;
    if (const auto* down = std::get_if<PointerDown>(&event.data);
        down && !column_ && down->button == PointerButton::primary) {
        // hit_test applies clipping, inherited disabled state and occlusion.
        auto hit = hit_test(view.hit(), down->position);
        if (!hit) return fail<RuntimeUpdate>(hit);
        const auto* node = hit.value->target ? view.tree->get(*hit.value->target) : nullptr;
        if (!node || !node->id || !view.columns.contains(*node->id)) return std::nullopt;
        const auto id = *node->id;
        const auto* box = header(id);
        if (!box) return std::nullopt;
        // The drag holds the handle before it is restyled, so its press already shows it active.
        const float width = box->border_box.size.width;
        column_ = ColumnDrag{id, down->pointer, box->transform.unmap(down->position).x, width, width};
        auto grabbed = grab(view, *hit.value->target);
        if (!grabbed) {
            column_.reset();
            return fail<RuntimeUpdate>(grabbed);
        }
        taken.replaced = *grabbed.value;
        view.end_captures();
        slider_.reset();
        text_pointer_.reset();
        return Result<RuntimeUpdate>{std::move(taken), {}};
    }
    if (!view.focused) return std::nullopt;
    const auto& focused = view.tree->get(*view.focused)->id;
    if (!focused || !view.columns.contains(*focused)) return std::nullopt;
    const auto id = *focused;
    if (const auto* key = std::get_if<KeyDown>(&event.data);
        key && key->modifiers == Modifiers{.control = true} && (key->key == Key::left || key->key == Key::right))
        return beside_column(key->key == Key::right, std::move(taken));
    const auto* box = header(id);
    if (!box) return std::nullopt;
    const float width = box->border_box.size.width, least = view.columns.at(id).min_width;
    // No width is the widest, so End stays where it is.
    const auto wanted = kumihimo::detail::axis_adjustment(event, true, width, least, width, 8);
    if (!wanted) return std::nullopt;
    const float next = std::max(*wanted, least);
    if (next == width) return Result<RuntimeUpdate>{std::move(taken), {}};
    return request_width(id, next, false);
}

// The header of a floating panel takes a primary press beside its close button and keeps that pointer until release or
// cancellation, moving the panel by how far the pointer went and no further than the window. Focus stays where it is.
std::optional<Result<RuntimeUpdate>> Runtime::carry(const InputEvent& event) {
    auto& view = *accepted_;
    RuntimeUpdate taken;
    taken.consumed = true;
    if (panel_) {
        const auto drag = *panel_;
        const auto release = [&]() -> Result<RuntimeUpdate> {
            panel_.reset();
            auto shown = show(view, view.focus, view.focused, view.pointer, view.pointers);
            if (!shown) return fail<RuntimeUpdate>(shown);
            taken.replaced = taken.replaced || *shown.value;
            return {std::move(taken), {}};
        };
        const auto move_to = [&](Point position) -> Result<RuntimeUpdate> {
            const auto& own = view.box(*view.tree->find(drag.id))->border_box;
            const auto boundary = intersect({{}, viewport_}, view.shown_layout().boxes.front().content_box());
            const auto within = [](float at, float start, float room, float size) {
                return std::clamp(at, start, std::max(start, start + room - size));
            };
            const Point corner{within(drag.origin.x + (position.x - drag.from.x), boundary.origin.x,
                                      boundary.size.width, own.size.width),
                               within(drag.origin.y + (position.y - drag.from.y), boundary.origin.y,
                                      boundary.size.height, own.size.height)};
            if (corner == own.origin) return {std::move(taken), {}};
            Change change;
            change.place_panel(drag.id, corner);
            return stage(change, viewport_, std::move(taken), false);
        };
        // The last place stays.
        if (const auto* cancel = std::get_if<PointerCancel>(&event.data); cancel && cancel->pointer == drag.pointer)
            return release();
        if (const auto* move = std::get_if<PointerMove>(&event.data); move && move->pointer == drag.pointer)
            return move_to(move->position);
        if (const auto* up = std::get_if<PointerUp>(&event.data);
            up && up->pointer == drag.pointer && up->button == PointerButton::primary) {
            // Staging the move already shows the header without its active feedback.
            panel_.reset();
            auto moved = move_to(up->position);
            if (!moved || moved.value->replaced) return moved;
            taken = std::move(*moved.value);
            return release();
        }
        if (!pointer_input(event) && !std::holds_alternative<Scroll>(event.data)) {
            auto released = release();
            if (!released || escape(event)) return released;
            taken = {};
        }
    }
    const auto* down = std::get_if<PointerDown>(&event.data);
    if (view.panels.empty() || panel_ || !down || down->button != PointerButton::primary) return std::nullopt;
    // hit_test applies clipping, inherited disabled state and occlusion.
    auto hit = hit_test(view.hit(), down->position);
    if (!hit) return fail<RuntimeUpdate>(hit);
    if (!hit.value->target) return std::nullopt;
    const auto target = *hit.value->target;
    for (const auto& [id, close] : view.panels) {
        const auto header = view.tree->find(id + "-header");
        const auto button = view.tree->find(id + "-close");
        if (!header || !kumihimo::detail::tree_descendant(*view.tree, target, *header) ||
            (button && kumihimo::detail::tree_descendant(*view.tree, target, *button)))
            continue;
        // The drag holds the panel before its header is restyled, so the press already shows it active.
        panel_ = PanelDrag{id, down->pointer, down->position, view.box(*view.tree->find(id))->border_box.origin};
        auto grabbed = grab(view, std::nullopt);
        if (!grabbed) {
            panel_.reset();
            return fail<RuntimeUpdate>(grabbed);
        }
        taken.replaced = *grabbed.value;
        view.end_captures();
        slider_.reset();
        column_.reset();
        text_pointer_.reset();
        return Result<RuntimeUpdate>{std::move(taken), {}};
    }
    return std::nullopt;
}

// Moves focus from the focused column handle to the next or previous one of its header, or leaves it at the last.
Result<RuntimeUpdate> Runtime::beside_column(bool next, RuntimeUpdate update) {
    // A virtual column beside the focused one may not be there yet.
    const bool completed = falls_short();
    if (completed) {
        Change change;
        auto staged = stage(change, viewport_, std::move(update), false);
        if (!staged) return staged;
        update = std::move(*staged.value);
    }
    auto& view = *accepted_;
    if (!view.focused) return {std::move(update), {}};
    const auto row = [&](NodeHandle handle) {
        const auto* box = view.box(handle);
        return view.shown_layout().boxes[box->parent].parent;
    };
    const auto from = *view.focused;
    std::vector<NodeHandle> handles;
    for (const auto& [id, control] : view.columns)
        if (const auto node = view.tree->find(id); node && view.box(*node) && row(*node) == row(from) &&
                                                   (next ? node->index > from.index : node->index < from.index))
            handles.push_back(*node);
    std::ranges::sort(handles, {}, [&](NodeHandle node) { return next ? node.index : from.index - node.index; });
    for (const auto handle : handles) {
        auto focus = view.focus;
        auto moved = focus.focus(view.hit(), handle);
        if (!moved) continue; // A handle that takes no focus is passed over.
        auto shown = show(view, std::move(focus), moved.value->focused, view.pointer, view.pointers);
        if (!shown) return fail<RuntimeUpdate>(shown);
        update.replaced = update.replaced || *shown.value;
        return reveal(std::move(update));
    }
    return {std::move(update), {}};
}

// A Slider takes a primary press on its track, keeps that pointer until release or cancellation and requests
// the stop under it; Left/Down, Right/Up, Home and End step the focused Slider, as does Navigate along the track.
// Up and down navigation stays with focus dispatch.
std::optional<Result<RuntimeUpdate>> Runtime::slide(const InputEvent& event, CommandSource source) {
    auto& view = *accepted_;
    RuntimeUpdate taken;
    taken.consumed = true;
    const auto request_value = [&](const std::string& id, Result<int> value, bool pointer) -> Result<RuntimeUpdate> {
        if (!value) return fail<RuntimeUpdate>(value);
        const auto& control = view.sliders.at(id);
        if (*value.value == control.value && !control.between) return {std::move(taken), {}};
        Change change;
        change.value_ = *value.value;
        return request(*view.tree->find(id), std::move(taken), std::move(change), source, !pointer);
    };
    // The thumb's center travels the track's content box less the thumb's width, as the track's styles size them.
    const auto value_at = [&](const std::string& id, Point position) -> Result<int> {
        const auto track = view.tree->find(id + "-track");
        const auto thumb = view.tree->find(id + "-thumb");
        const auto* box = track ? view.box(*track) : nullptr;
        const auto* knob = thumb ? view.box(*thumb) : nullptr;
        const auto content = box ? box->content_box() : Rect{};
        const double knob_width = knob ? knob->border_box.size.width : 0.;
        if (!box || content.size.width <= knob_width)
            return fail<int>(error("runtime_slider", "Slider '" + id + "' has no track to drag along."));
        const double logical = double(box->transform.unmap(position).x) - content.origin.x;
        const auto along = (logical - knob_width / 2) / (content.size.width - knob_width);
        const auto& control = view.sliders.at(id);
        if (control.length && std::isfinite(along))
            return {authoring::detail::nearest_stop(std::clamp(along, 0., 1.) * *control.length, *control.length,
                                                    control.range.maximum),
                    {}};
        return slider_value_at(control.range, along);
    };
    // Ending the drag restyles the Slider without its active feedback.
    const auto release = [&]() -> Result<bool> {
        slider_.reset();
        auto shown = show(view, view.focus, view.focused, view.pointer, view.pointers);
        if (shown) taken.replaced = *shown.value;
        return shown;
    };
    if (slider_) {
        const auto id = slider_->id;
        if (const auto* cancel = std::get_if<PointerCancel>(&event.data);
            cancel && cancel->pointer == slider_->pointer) {
            // The last accepted value stays.
            if (auto released = release(); !released) return fail<RuntimeUpdate>(released);
            return Result<RuntimeUpdate>{std::move(taken), {}};
        }
        if (const auto* move = std::get_if<PointerMove>(&event.data); move && move->pointer == slider_->pointer)
            return request_value(id, value_at(id, move->position), true);
        if (const auto* up = std::get_if<PointerUp>(&event.data);
            up && up->pointer == slider_->pointer && up->button == PointerButton::primary) {
            if (auto released = release(); !released) return fail<RuntimeUpdate>(released);
            return request_value(id, value_at(id, up->position), true);
        }
        if (!pointer_input(event) && !std::holds_alternative<Scroll>(event.data)) {
            if (auto released = release(); !released) return fail<RuntimeUpdate>(released);
            if (escape(event)) return Result<RuntimeUpdate>{std::move(taken), {}};
        }
    }
    if (const auto* down = std::get_if<PointerDown>(&event.data);
        down && !slider_ && down->button == PointerButton::primary) {
        // hit_test applies clipping, inherited disabled state and occlusion.
        auto hit = hit_test(view.hit(), down->position);
        if (!hit) return fail<RuntimeUpdate>(hit);
        if (!hit.value->target) return std::nullopt;
        for (const auto& [id, control] : view.sliders) {
            // The track or anything it holds: the rail, the fill and the thumb.
            const auto track = view.tree->find(id + "-track");
            if (!track) continue;
            std::vector<NodeHandle> held{*track};
            bool inside = false;
            while (!held.empty() && !inside) {
                const auto node = held.back();
                held.pop_back();
                inside = node == *hit.value->target;
                for (const auto child : view.tree->children(node)) held.push_back(child);
            }
            if (!inside) continue;
            // The drag holds the Slider before it is restyled, so its press already shows it active.
            slider_ = SliderDrag{id, down->pointer};
            auto grabbed = grab(view, view.tree->find(id));
            if (!grabbed) {
                slider_.reset();
                return fail<RuntimeUpdate>(grabbed);
            }
            taken.replaced = *grabbed.value;
            view.end_captures();
            column_.reset();
            panel_.reset();
            text_pointer_.reset();
            return request_value(id, value_at(id, down->position), true);
        }
        return std::nullopt;
    }
    std::optional<Key> key;
    if (const auto* down = std::get_if<KeyDown>(&event.data); down && down->modifiers == Modifiers{}) key = down->key;
    if (const auto* navigate = std::get_if<Navigate>(&event.data)) {
        if (navigate->direction == Direction::left) key = Key::left;
        if (navigate->direction == Direction::right) key = Key::right;
    }
    if (!key || !view.focused) return std::nullopt;
    const auto& focused = view.tree->get(*view.focused)->id;
    const auto control = focused ? view.sliders.find(*focused) : view.sliders.end();
    if (control == view.sliders.end()) return std::nullopt;
    const auto& [minimum, maximum, step] = control->second.range;
    std::int64_t value = control->second.value;
    // Between stops, a key moves to the next stop on its side.
    if (const auto between = control->second.between)
        value = static_cast<std::int64_t>(*key == Key::left || *key == Key::down ? std::ceil(*between)
                                                                                 : std::floor(*between));
    switch (*key) {
        case Key::left:
        case Key::down:
            value -= step;
            break;
        case Key::right:
        case Key::up:
            value += step;
            break;
        case Key::home:
            value = minimum;
            break;
        case Key::end:
            value = maximum;
            break;
        default:
            return std::nullopt;
    }
    return request_value(control->first,
                         Result<int>{static_cast<int>(std::clamp<std::int64_t>(value, minimum, maximum)), {}}, false);
}

Result<RuntimeUpdate> Runtime::dispatch(const InputEvent& input, CommandSource source) {
    return profiled([&]() -> Result<RuntimeUpdate> {
        InputEvent event = input;
        // A gamepad has no Tab to leave a group with. The recording keeps the flag, as it does not keep the source.
        if (auto* navigate = std::get_if<Navigate>(&event.data); navigate && source == CommandSource::gamepad)
            navigate->leave_groups = true;
        if (!accepted_) return unmounted();
        auto& tip = accepted_->tip;
        if (std::holds_alternative<PointerMove>(event.data) || std::holds_alternative<PointerDown>(event.data))
            tip.by_focus = false;
        else if (std::holds_alternative<FocusNext>(event.data) || std::holds_alternative<FocusPrevious>(event.data) ||
                 std::holds_alternative<Navigate>(event.data))
            tip.by_focus = true;
        const auto* key = std::get_if<KeyDown>(&event.data);
        tip.suppress = std::holds_alternative<PointerDown>(event.data) || std::holds_alternative<Cancel>(event.data) ||
                       (key && key->key == Key::escape);
        const bool chosen = chooses_row(event);
        if (chosen) event.data = Activate{key->modifiers};
        const auto claim = claim_before(event);
        auto routed = [&] {
            struct Held {
                Modifiers& modifiers;
                ~Held() { modifiers = {}; }
            } held{modifiers_};
            std::visit(
                [&](const auto& data) {
                    if constexpr (requires { data.modifiers; }) modifiers_ = data.modifiers;
                },
                event.data);
            return route(event, source);
        }();
        if (chosen && routed) routed.value->consumed = true;
        auto result = settle(std::move(routed), source);
        const bool claimed = claim_after(event, claim, result ? &*result.value : nullptr);
        if (result) result.value->claimed = claimed;
        if (replay_ && result && !std::holds_alternative<KeyDown>(event.data) &&
            !std::holds_alternative<KeyUp>(event.data) && !std::holds_alternative<kumihimo::TextInput>(event.data))
            mirror(event);
        return recorded(std::move(result));
    });
}

// Whether the key is Shift or Control+Space on a focused collection row. Hosts translate plain Space to Activate and
// leave these as keys.
bool Runtime::chooses_row(const InputEvent& event) const {
    const auto* key = std::get_if<KeyDown>(&event.data);
    if (!key || key->key != Key::space || key->repeat || key->modifiers.alt || key->modifiers.super ||
        !(key->modifiers.shift || key->modifiers.control) || !accepted_->focused)
        return false;
    const auto role = kumihimo::detail::collection_role(*accepted_->tree->get(*accepted_->focused));
    return role == "list_item" || role == "tree_item";
}

// What the input meets before it is routed, which can close, move or replace it.
Runtime::Claim Runtime::claim_before(const InputEvent& event) const {
    if (!kumihimo::validate(event).empty()) return {}; // Routing rejects it.
    const auto hit = accepted_->hit();
    const kumihimo::detail::Targeting targeting(hit);
    Claim claim{true, targeting.modal(), false, accepted_->focused.has_value(), editing()};
    std::visit(
        [&](const auto& input) {
            if constexpr (requires { input.position; }) claim.covered = targeting.covers(input.position);
        },
        event.data);
    return claim;
}

// Whether the input is the UI's. A press decides for its button's moves and release, also when a command it requested
// failed, so the button is let go of in either case.
bool Runtime::claim_after(const InputEvent& event, const Claim& before, const RuntimeUpdate* update) {
    if (!before.valid) return false;
    const bool taken = before.modal || (update && update->consumed);
    const auto bit = [](PointerButton button) {
        return static_cast<std::uint8_t>(1u << static_cast<unsigned>(button));
    };
    if (const auto* down = std::get_if<PointerDown>(&event.data)) {
        const bool claimed = taken || before.covered;
        auto& held = held_[down->pointer.value];
        (claimed ? held.claimed : held.left) |= bit(down->button);
        (claimed ? held.left : held.claimed) &= static_cast<std::uint8_t>(~bit(down->button));
        return claimed;
    }
    if (const auto* up = std::get_if<PointerUp>(&event.data)) {
        const auto found = held_.find(up->pointer.value);
        if (found == held_.end() || !((found->second.claimed | found->second.left) & bit(up->button)))
            return taken || before.covered;
        auto& held = found->second;
        const bool claimed = held.claimed & bit(up->button);
        const auto rest = static_cast<std::uint8_t>(~bit(up->button));
        held.claimed &= rest;
        held.left &= rest;
        if (!held.claimed && !held.left) held_.erase(found);
        return claimed;
    }
    if (const auto* move = std::get_if<PointerMove>(&event.data)) {
        const auto found = held_.find(move->pointer.value);
        return found == held_.end() ? taken || before.covered : found->second.claimed != 0;
    }
    if (const auto* cancel = std::get_if<PointerCancel>(&event.data)) {
        const auto found = held_.find(cancel->pointer.value);
        if (found == held_.end()) return taken;
        const bool claimed = !found->second.left;
        held_.erase(found);
        return claimed;
    }
    if (std::holds_alternative<KeyUp>(event.data)) return false;
    if (taken) return true;
    if (std::holds_alternative<Scroll>(event.data)) return before.covered;
    if (std::holds_alternative<Cancel>(event.data)) return update && !update->executions.empty();
    if (std::holds_alternative<kumihimo::TextInput>(event.data)) return before.text;
    if (std::holds_alternative<KeyDown>(event.data)) return before.text || (before.focused && collection_key(event));
    return before.focused || accepted_->focused;
}

Result<RuntimeUpdate> Runtime::route(const InputEvent& event, CommandSource source) {
    // A MenuBar comes first, so F10 reaches it from anywhere.
    Popped barred;
    palette(event, source, barred);
    if (barred.done) return std::move(*barred.done);
    bar(event, source, barred);
    if (barred.done) return std::move(*barred.done);
    // An open list takes a press anywhere, even on a scrollbar or SplitPane handle, before a capture can.
    auto popped = pop(event, source);
    if (popped.done) return after(std::move(barred.update), std::move(*popped.done));
    popped.update =
        std::move(*after(std::move(barred.update), Result<RuntimeUpdate>{std::move(popped.update), {}}).value);
    pick(event, source, popped);
    if (popped.done) return std::move(*popped.done);
    search(event, source, popped);
    if (popped.done) return std::move(*popped.done);
    open_menus(event, source, popped);
    if (popped.done) return std::move(*popped.done);
    route_drag(node_drags_, event, source, popped);
    if (popped.done) return std::move(*popped.done);
    scrub(event, source, popped);
    if (popped.done) return std::move(*popped.done);
    route_drag(tab_drags_, event, source, popped);
    if (popped.done) return std::move(*popped.done);
    route_drag(row_drags_, event, source, popped);
    if (popped.done) return std::move(*popped.done);
    if (auto captured = capture(event, source)) return after(std::move(popped.update), std::move(*captured));
    if (auto slid = slide(event, source)) return after(std::move(popped.update), std::move(*slid));
    if (auto resized = resize(event, source)) return after(std::move(popped.update), std::move(*resized));
    if (auto carried = carry(event)) return after(std::move(popped.update), std::move(*carried));
    if (auto dismissed = dismiss(event, source)) return after(std::move(popped.update), std::move(*dismissed));
    if (auto stepped = step(event, source)) return after(std::move(popped.update), std::move(*stepped));
    if (auto placed = place(event, source)) return after(std::move(popped.update), std::move(*placed));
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
            change.direct_.insert(*id);
        }
        return stage(change, viewport_, {}, false);
    }
    std::vector<ActionRequest> actions;
    bool focus_moved = false;
    bool caught_up = false; // Whether virtual collections were completed for focus before it moved.
    Result<bool> shown{false, {}};
    // A command a click requests keeps the scroll offsets, so its control never moves out from under the pointer.
    const bool pointer = pointer_input(event);
    // Pointer and focus state change on copies, which the accepted view takes once they are restyled.
    if (pointer) {
        auto dispatcher = accepted_->pointer;
        auto result = dispatcher.dispatch(accepted_->hit(), event);
        if (!result) return fail<RuntimeUpdate>(result);
        actions = std::move(result.value->actions);
        auto focus = accepted_->focus;
        auto focused = accepted_->focused;
        if (popped.hovered) {
            auto candidate = focus;
            if (auto moved = candidate.focus(accepted_->hit(), *popped.hovered)) {
                focus = std::move(candidate);
                focused = moved.value->focused;
            }
        }
        // A primary press focuses the control it presses, when that control can take focus.
        if (const auto* down = std::get_if<PointerDown>(&event.data); down && down->button == PointerButton::primary)
            for (const auto& state : result.value->pointers)
                if (state.pointer == down->pointer && state.pressed) {
                    const auto take = [&](NodeHandle control) {
                        auto candidate = accepted_->focus;
                        auto moved = candidate.focus(accepted_->hit(), control);
                        if (!moved) return false;
                        focus = std::move(candidate);
                        focused = moved.value->focused;
                        return true;
                    };
                    if (take(*state.pressed)) break;
                    // A branch's disclosure takes no focus of its own: its row takes it, so the arrow keys go on
                    // from there.
                    for (const auto* box = accepted_->box(*state.pressed); box;
                         box = box->parent == no_layout_parent ? nullptr
                                                               : &accepted_->shown_layout().boxes[box->parent])
                        if (kumihimo::detail::collection_role(*accepted_->tree->get(box->node)) == "tree_item") {
                            take(box->node);
                            break;
                        }
                }
        shown = show(*accepted_, std::move(focus), focused, std::move(dispatcher), std::move(result.value->pointers));
    } else if (std::holds_alternative<FocusNext>(event.data) || std::holds_alternative<FocusPrevious>(event.data) ||
               std::holds_alternative<Navigate>(event.data) || std::holds_alternative<Activate>(event.data) ||
               std::holds_alternative<Cancel>(event.data) || collection_key(event)) {
        if (falls_short()) {
            Change change;
            auto completed = stage(change, viewport_, std::move(popped.update), false);
            if (!completed) return completed;
            popped.update = std::move(*completed.value);
            caught_up = true;
        }
        auto focus = accepted_->focus;
        auto result = focus.dispatch(accepted_->hit(), event);
        if (!result) return fail<RuntimeUpdate>(result);
        focus_moved = result.value->focused != accepted_->focused;
        actions = std::move(result.value->actions);
        shown = show(*accepted_, std::move(focus), result.value->focused, accepted_->pointer, accepted_->pointers);
    } else {
        return edit(event, source, std::move(popped.update));
    }
    if (!shown) return fail<RuntimeUpdate>(shown);
    auto update = std::move(popped.update);
    // A replacement makes later owners of the same event stale; they are rejected like any stale request.
    for (const auto& action : actions) {
        const auto current = accepted_->semantic();
        auto invocation = accepted_->commands.resolve_action(current, action, accepted_->commands.generation(),
                                                             accepted_->arguments_for(action), source, ++sequence_);
        auto result = execute(std::move(invocation), std::move(update), {}, !pointer);
        if (!result) return result;
        update = std::move(*result.value);
    }
    // Focus moved without a command replacement, which would have revealed it.
    const bool replaced = update.replaced;
    update.replaced = replaced || *shown.value;
    if (focus_moved && (!replaced || (caught_up && actions.empty()))) return reveal(std::move(update));
    return {std::move(update), {}};
}

bool Runtime::collection_key(const InputEvent& event) const {
    const auto* key = std::get_if<KeyDown>(&event.data);
    if (!key || (key->key != Key::home && key->key != Key::end) || key->modifiers != Modifiers{}) return false;
    const auto& focused = accepted_->focused;
    const auto& id = focused ? accepted_->tree->get(*focused)->id : std::nullopt;
    return !id || !accepted_->edits.contains(*id);
}

// Every ComboBox list sees the input first. Opening or closing one requests its trigger's command, which toggles the
// open state: the runtime owns no open state of its own. A trigger that takes no input, such as a disabled one, is
// left as it is. A list that dismisses without consuming the input, as Tab does, closes before ordinary routing
// forwards it from the trigger.
Runtime::Popped Runtime::pop(const InputEvent& event, CommandSource source) {
    Popped popped;
    std::vector<std::pair<std::string, ComboBoxDispatchResult>> results;
    for (auto& [id, combobox] : accepted_->comboboxes) {
        auto result = combobox.dispatch(accepted_->hit(), event, accepted_->focused);
        if (!result) {
            popped.done = fail<RuntimeUpdate>(result);
            return popped;
        }
        results.emplace_back(id, *result.value);
    }
    bool consumed = false;
    for (const auto& [id, result] : results) {
        consumed = consumed || result.consumed;
        if (!result.open && !result.dismiss) {
            if (result.focus) popped.hovered = result.focus;
            continue;
        }
        // An earlier list's command may have replaced the tree, so the trigger is found again by its ID.
        const auto trigger = accepted_->tree->find(id);
        if (!trigger || !accepted_->enabled(*trigger)) continue;
        auto requested = request(*trigger, std::move(popped.update), {}, source, !pointer_input(event));
        if (!requested) {
            popped.done = std::move(requested);
            return popped;
        }
        popped.update = std::move(*requested.value);
    }
    // A hovered option belongs to the accepted tree only while no command replaced it.
    if (!popped.update.executions.empty()) popped.hovered.reset();
    if (consumed) {
        popped.update.consumed = true;
        popped.done = Result<RuntimeUpdate>{std::move(popped.update), {}};
    }
    return popped;
}

// Every ColorPicker panel sees the input after the ComboBox lists. A control it focuses takes focus in the accepted
// presentation, a color it requests runs the area's or hue strip's command with Change::color(), and opening or
// closing requests the trigger's command, which toggles the open state: the runtime owns no color or open state.
void Runtime::pick(const InputEvent& event, CommandSource source, Popped& popped) {
    std::vector<std::pair<std::string, ColorPickerDispatchResult>> results;
    for (auto& [id, picker] : accepted_->pickers) {
        auto result = picker.dispatch(accepted_->hit(), event, accepted_->focused, accepted_->colors.at(id));
        if (!result) {
            popped.done = fail<RuntimeUpdate>(result);
            return;
        }
        results.emplace_back(id, *result.value);
    }
    bool consumed = false;
    auto update = std::move(popped.update);
    // The results name nodes of the presentation they were dispatched against; once a command replaces it, only the
    // trigger's command, found again by its ID, still runs.
    const auto presented = accepted_->commands.generation();
    for (auto& [id, result] : results) {
        consumed = consumed || result.consumed;
        if (result.focus && accepted_->commands.generation() == presented) {
            auto focus = accepted_->focus;
            auto moved = focus.focus(accepted_->hit(), *result.focus);
            if (!moved) {
                popped.done = fail<RuntimeUpdate>(moved);
                return;
            }
            auto shown =
                show(*accepted_, std::move(focus), moved.value->focused, accepted_->pointer, accepted_->pointers);
            if (!shown) {
                popped.done = fail<RuntimeUpdate>(shown);
                return;
            }
            update.replaced = update.replaced || *shown.value;
        }
        if (result.color && result.action && accepted_->commands.generation() == presented) {
            Change change;
            change.color_ = *result.color;
            const auto current = accepted_->semantic();
            auto invocation =
                accepted_->commands.resolve_action(current, *result.action, accepted_->commands.generation(),
                                                   accepted_->arguments_for(*result.action), source, ++sequence_);
            auto requested =
                execute(std::move(invocation), std::move(update), std::move(change), !pointer_input(event));
            if (!requested) {
                popped.done = std::move(requested);
                return;
            }
            update = std::move(*requested.value);
        }
        if (!result.open && !result.dismiss) continue;
        const auto trigger = accepted_->tree->find(id);
        if (!trigger || !accepted_->enabled(*trigger)) continue;
        auto requested = request(*trigger, std::move(update), {}, source, !pointer_input(event));
        if (!requested) {
            popped.done = std::move(requested);
            return;
        }
        update = std::move(*requested.value);
    }
    if (consumed) {
        update.consumed = true;
        popped.done = Result<RuntimeUpdate>{std::move(update), {}};
        return;
    }
    popped.update = std::move(update);
}

// Every SearchableComboBox list sees the input after the ColorPicker panels. Focus stays in the field, so a focus it
// requests only returns there; an option it makes active runs the field's active command with Change::active(), the
// active option it chooses runs that option's command, and opening or closing requests the field's expand or
// collapse action, whose toggle command flips the open state: the runtime owns no query, active or open state.
void Runtime::search(const InputEvent& event, CommandSource source, Popped& popped) {
    std::vector<std::pair<std::string, SearchableComboBoxDispatchResult>> results;
    for (auto& [id, search] : accepted_->searches) {
        auto result = search.dispatch(accepted_->hit(), event, accepted_->focused);
        if (!result) {
            popped.done = fail<RuntimeUpdate>(result);
            return;
        }
        results.emplace_back(id, std::move(*result.value));
    }
    bool consumed = false;
    auto update = std::move(popped.update);
    const bool reveal = !pointer_input(event);
    const auto failed = [&](Result<RuntimeUpdate> result) {
        if (result) {
            update = std::move(*result.value);
            return false;
        }
        popped.done = std::move(result);
        return true;
    };
    // The results name nodes of the presentation they were dispatched against; once a command replaces it, only the
    // field's commands, found again by its ID, still run.
    const auto presented = accepted_->commands.generation();
    for (auto& [id, result] : results) {
        consumed = consumed || result.consumed;
        if (result.focus && accepted_->commands.generation() == presented) {
            auto focus = accepted_->focus;
            auto moved = focus.focus(accepted_->hit(), *result.focus);
            if (!moved) {
                popped.done = fail<RuntimeUpdate>(moved);
                return;
            }
            auto shown =
                show(*accepted_, std::move(focus), moved.value->focused, accepted_->pointer, accepted_->pointers);
            if (!shown) {
                popped.done = fail<RuntimeUpdate>(shown);
                return;
            }
            update.replaced = update.replaced || *shown.value;
        }
        const auto field = accepted_->tree->find(id);
        if (!field || !accepted_->enabled(*field)) continue;
        if (result.active) {
            Change change;
            change.active_ = *result.active;
            change.control_ = id;
            auto invocation = accepted_->commands.resolve(
                {accepted_->commands.generation(), accepted_->actives.at(id), {}, source, ++sequence_});
            if (failed(execute(std::move(invocation), std::move(update), std::move(change), reveal))) return;
        }
        if (result.action && accepted_->commands.generation() == presented) {
            const auto current = accepted_->semantic();
            auto invocation =
                accepted_->commands.resolve_action(current, *result.action, accepted_->commands.generation(),
                                                   accepted_->arguments_for(*result.action), source, ++sequence_);
            if (failed(execute(std::move(invocation), std::move(update), {}, reveal))) return;
        }
        if (!result.open && !result.dismiss) continue;
        // A command above may have replaced the tree, so the field is found again by its ID.
        const auto current = accepted_->semantic();
        const auto trigger = accepted_->tree->find(id);
        if (!trigger || !accepted_->enabled(*trigger)) continue;
        auto action = request_semantic_action(current, *trigger, result.open ? "expand" : "collapse");
        if (!action) {
            popped.done = fail<RuntimeUpdate>(action);
            return;
        }
        auto invocation =
            accepted_->commands.resolve_action(current, *action.value, accepted_->commands.generation(),
                                               accepted_->arguments_for(*action.value), source, ++sequence_);
        if (failed(execute(std::move(invocation), std::move(update), {}, reveal))) return;
    }
    if (consumed) {
        update.consumed = true;
        popped.done = Result<RuntimeUpdate>{std::move(update), {}};
        return;
    }
    popped.update = std::move(update);
}

// An open CommandPalette sees the input first. Its Modal keeps background controls from input; its keys move and run
// the active row and close it through the palette's own commands: the runtime owns no open state, query or active row.
void Runtime::palette(const InputEvent& event, CommandSource source, Popped& popped) {
    std::vector<std::pair<std::string, ModalDispatchResult>> results;
    for (const auto& [id, commands] : accepted_->palettes) {
        auto result = accepted_->modals.at(id).dispatch(accepted_->hit(), event, accepted_->focused);
        if (!result) {
            popped.done = fail<RuntimeUpdate>(result);
            return;
        }
        results.emplace_back(id, *result.value);
    }
    bool consumed = false;
    auto& update = popped.update;
    const auto* key = std::get_if<KeyDown>(&event.data);
    const auto* navigate = std::get_if<Navigate>(&event.data);
    const bool plain = key && key->modifiers == Modifiers{};
    int step = 0;
    if ((plain && key->key == Key::up) || (navigate && navigate->direction == Direction::up)) step = -1;
    if ((plain && key->key == Key::down) || (navigate && navigate->direction == Direction::down)) step = 1;
    const bool enter = (plain && key->key == Key::enter) || std::holds_alternative<Activate>(event.data);
    for (auto& [id, result] : results) {
        consumed = consumed || result.consumed;
        if (!result.active) continue;
        const auto& commands = accepted_->palettes.at(id);
        if (result.reset_pointer) {
            auto shown = release_presses();
            if (!shown) {
                popped.done = fail<RuntimeUpdate>(shown);
                return;
            }
            update.replaced = update.replaced || *shown.value;
        }
        if (result.dismiss) {
            auto requested = request_palette(id, commands.close, std::nullopt, std::move(update), source);
            if (!requested) {
                popped.done = std::move(requested);
                return;
            }
            update = std::move(*requested.value);
            continue;
        }
        if (!step && !enter) continue;
        consumed = true;
        // The rows in order and the active one, which the list presents as selected.
        const auto prefix = id + "-list-item-";
        std::vector<std::pair<std::string, NodeHandle>> rows;
        std::optional<std::size_t> active;
        if (const auto list = accepted_->tree->find(id + "-list"))
            for (const auto child : accepted_->tree->children(*list)) {
                const auto& node = *accepted_->tree->get(child);
                if (!node.id || !node.id->starts_with(prefix)) continue;
                const auto selected = node.properties.find(property_names::selected);
                if (selected != node.properties.end())
                    if (const auto* on = std::get_if<bool>(&selected->second); on && *on) active = rows.size();
                rows.emplace_back(node.id->substr(prefix.size()), child);
            }
        if (rows.empty() || (enter && key && key->repeat)) continue;
        if (step) {
            const auto count = static_cast<std::ptrdiff_t>(rows.size());
            const auto from = active ? static_cast<std::ptrdiff_t>(*active) : (step > 0 ? -1 : 0);
            const auto next = static_cast<std::size_t>((from + step + count) % count);
            auto requested = request_palette(id, commands.active, rows[next].first, std::move(update), source);
            if (!requested) {
                popped.done = std::move(requested);
                return;
            }
            update = std::move(*requested.value);
            continue;
        }
        // A disabled active row runs nothing.
        if (!active || !accepted_->enabled(rows[*active].second)) continue;
        auto requested = request(rows[*active].second, std::move(update), {}, source, true);
        if (!requested) {
            popped.done = std::move(requested);
            return;
        }
        update = std::move(*requested.value);
    }
    if (consumed) {
        update.consumed = true;
        popped.done = Result<RuntimeUpdate>{std::move(update), {}};
    }
}

// Lists, menus and drags see the input before this, so Escape ends one inside the Modal and leaves the Modal open. The
// Modal's own command closes it: the runtime owns no open state.
std::optional<Result<RuntimeUpdate>> Runtime::dismiss(const InputEvent& event, CommandSource source) {
    // Delete on a DockSpace's tab closes its panel.
    if (const auto* key = std::get_if<KeyDown>(&event.data);
        key && key->key == Key::delete_key && key->modifiers == Modifiers{} && accepted_->focused) {
        const auto& focused = accepted_->tree->get(*accepted_->focused)->id;
        const auto tab = focused ? accepted_->dock_closes.find(*focused) : accepted_->dock_closes.end();
        if (tab == accepted_->dock_closes.end()) return std::nullopt;
        RuntimeUpdate update;
        update.consumed = true;
        // A held key closes one panel, not every one that focus reaches next.
        if (key->repeat || !accepted_->available(tab->second)) return Result<RuntimeUpdate>{std::move(update), {}};
        // The commands may replace the presentation that holds these names.
        const std::string id(tab->first), close(tab->second);
        return request_palette(id, close, std::nullopt, std::move(update), source);
    }
    if (!escape(event)) return std::nullopt;
    // Focus in a floating panel closes the innermost one that can close, unless it is in a Modal inside the panel.
    if (accepted_->focused && !accepted_->panels.empty()) {
        const auto focused = *accepted_->focused;
        for (auto index = focused.index + 1; index-- > 0;) {
            const NodeHandle at{focused.tree, index};
            const auto& node = *accepted_->tree->get(at);
            const bool modal = kumihimo::detail::modal(node);
            const auto panel = node.id ? accepted_->panels.find(*node.id) : accepted_->panels.end();
            if ((!modal && (panel == accepted_->panels.end() || panel->second.empty())) ||
                !kumihimo::detail::tree_descendant(*accepted_->tree, focused, at))
                continue;
            if (modal) break;
            RuntimeUpdate update;
            update.consumed = true;
            if (!accepted_->available(panel->second)) return Result<RuntimeUpdate>{std::move(update), {}};
            // The commands may replace the presentation that holds these names.
            const std::string id(panel->first), close(panel->second);
            return request_palette(id, close, std::nullopt, revert_draft(std::move(update), source), source);
        }
    }
    for (const auto& [id, close] : accepted_->dialogs) {
        auto result = accepted_->modals.at(id).dispatch(accepted_->hit(), event, accepted_->focused);
        if (!result) return fail<RuntimeUpdate>(result);
        if (!result.value->active) continue;
        auto shown = release_presses();
        if (!shown) return fail<RuntimeUpdate>(shown);
        RuntimeUpdate update;
        update.consumed = true;
        update.replaced = *shown.value;
        // A Modal whose close command is disabled, such as one that shows work in progress, stays open.
        if (!accepted_->available(close)) return Result<RuntimeUpdate>{std::move(update), {}};
        // The commands may replace the presentation that holds these names.
        const std::string dialog(id), command(close);
        return request_palette(dialog, command, std::nullopt, revert_draft(std::move(update), source), source);
    }
    return std::nullopt;
}

Result<bool> Runtime::release_presses() {
    auto pointer = accepted_->pointer;
    pointer.reset();
    return show(*accepted_, accepted_->focus, accepted_->focused, std::move(pointer), {});
}

Result<RuntimeUpdate> Runtime::request_palette(const std::string& id, const std::string& command,
                                               std::optional<std::string> active, RuntimeUpdate update,
                                               CommandSource source) {
    Change change;
    change.control_ = id;
    change.active_ = std::move(active);
    auto invocation = accepted_->commands.resolve({accepted_->commands.generation(), command, {}, source, ++sequence_});
    return execute(std::move(invocation), std::move(update), std::move(change), true);
}

// Every MenuBar sees the input first. A trigger or item it focuses takes focus in the accepted presentation, and a
// trigger or submenu item action it returns runs that command. Closing the open menu requests its trigger's command,
// which toggles it: the runtime owns no open menu or submenu path.
void Runtime::bar(const InputEvent& event, CommandSource source, Popped& popped) {
    std::vector<std::pair<std::string, MenuBarDispatchResult>> results;
    for (auto& [id, bar] : accepted_->bars) {
        auto result = bar.dispatch(accepted_->hit(), event, accepted_->focused);
        if (!result) {
            popped.done = fail<RuntimeUpdate>(result);
            return;
        }
        results.emplace_back(id, std::move(*result.value));
    }
    // F10 is for one bar: the one whose menu it closes, else the one it leaves, else the first in document order that
    // it can enter.
    if (const auto* key = std::get_if<KeyDown>(&event.data); key && key->key == Key::f10 && results.size() > 1) {
        const auto& tree = *accepted_->tree;
        const auto rank = [&](const std::pair<std::string, MenuBarDispatchResult>& entry) {
            const auto node = tree.find(entry.first);
            const auto place = node ? node->index : std::numeric_limits<std::uint32_t>::max();
            if (entry.second.dismiss) return std::pair{0, place};
            if (node && accepted_->focused && kumihimo::detail::tree_descendant(tree, *accepted_->focused, *node))
                return std::pair{1, place};
            return std::pair{entry.second.consumed ? 2 : 3, place};
        };
        auto taken = std::move(*std::ranges::min_element(results, {}, rank));
        results.clear();
        results.push_back(std::move(taken));
    }
    bool consumed = false;
    auto& update = popped.update;
    const bool reveal = !pointer_input(event);
    const auto presented = accepted_->commands.generation();
    for (auto& [id, result] : results) {
        consumed = consumed || result.consumed;
        if (result.focus && accepted_->commands.generation() == presented) {
            auto focus = accepted_->focus;
            auto moved = focus.focus(accepted_->hit(), *result.focus);
            if (!moved) {
                popped.done = fail<RuntimeUpdate>(moved);
                return;
            }
            auto shown =
                show(*accepted_, std::move(focus), moved.value->focused, accepted_->pointer, accepted_->pointers);
            if (!shown) {
                popped.done = fail<RuntimeUpdate>(shown);
                return;
            }
            update.replaced = update.replaced || *shown.value;
        }
        if (result.dismiss) {
            // The open trigger is the bar's child that presents its menu as expanded.
            std::optional<NodeHandle> trigger;
            if (const auto node = accepted_->tree->find(id))
                for (const auto child : accepted_->tree->children(*node)) {
                    const auto& properties = accepted_->tree->get(child)->properties;
                    const auto expanded = properties.find(property_names::expanded);
                    if (expanded == properties.end()) continue;
                    if (const auto* open = std::get_if<bool>(&expanded->second); open && *open) trigger = child;
                }
            if (trigger && accepted_->enabled(*trigger)) {
                auto requested = request(*trigger, std::move(update), {}, source, reveal);
                if (!requested) {
                    popped.done = std::move(requested);
                    return;
                }
                update = std::move(*requested.value);
            }
        }
        if (result.action && accepted_->commands.generation() == presented) {
            const auto current = accepted_->semantic();
            auto invocation =
                accepted_->commands.resolve_action(current, *result.action, accepted_->commands.generation(),
                                                   accepted_->arguments_for(*result.action), source, ++sequence_);
            auto requested = execute(std::move(invocation), std::move(update), {}, reveal);
            if (!requested) {
                popped.done = std::move(requested);
                return;
            }
            update = std::move(*requested.value);
        }
    }
    if (consumed) {
        update.consumed = true;
        popped.done = Result<RuntimeUpdate>{std::move(update), {}};
    }
}

// Every Menu and ContextMenu sees the input after the SearchableComboBox lists. An item or anchor it focuses takes
// focus in the accepted presentation, and opening or closing requests the menu's own commands: the runtime owns no
// open state or position.
void Runtime::open_menus(const InputEvent& event, CommandSource source, Popped& popped) {
    std::vector<std::pair<std::string, MenuDispatchResult>> results;
    for (auto& [id, menu] : accepted_->menus) {
        auto result = menu.dispatch(accepted_->hit(), event, accepted_->focused);
        if (!result) {
            popped.done = fail<RuntimeUpdate>(result);
            return;
        }
        // A ContextMenu that the host opens itself leaves the opening press or key to ordinary routing.
        if (result.value->open_at && accepted_->menu_actions.at(id).open.empty()) *result.value = {};
        results.emplace_back(id, *result.value);
    }
    bool consumed = false;
    auto update = std::move(popped.update);
    const bool reveal = !pointer_input(event);
    // The results name nodes of the presentation they were dispatched against; once a command replaces it, only the
    // menus' own commands still run.
    const auto presented = accepted_->commands.generation();
    for (auto& [id, result] : results) {
        consumed = consumed || result.consumed;
        if (result.focus && accepted_->commands.generation() == presented) {
            auto focus = accepted_->focus;
            auto moved = focus.focus(accepted_->hit(), *result.focus);
            if (!moved) {
                popped.done = fail<RuntimeUpdate>(moved);
                return;
            }
            auto shown =
                show(*accepted_, std::move(focus), moved.value->focused, accepted_->pointer, accepted_->pointers);
            if (!shown) {
                popped.done = fail<RuntimeUpdate>(shown);
                return;
            }
            update.replaced = update.replaced || *shown.value;
        }
        if (!result.open_at && !result.dismiss) continue;
        const auto& actions = accepted_->menu_actions.at(id);
        auto requested = request_menu(id, result.open_at ? actions.open : actions.close, result.open_at,
                                      std::move(update), source, reveal);
        if (!requested) {
            popped.done = std::move(requested);
            return;
        }
        update = std::move(*requested.value);
    }
    if (consumed) {
        update.consumed = true;
        popped.done = Result<RuntimeUpdate>{std::move(update), {}};
        return;
    }
    popped.update = std::move(update);
}

Result<RuntimeUpdate> Runtime::request_menu(const std::string& id, const std::string& command,
                                            std::optional<Point> position, RuntimeUpdate update, CommandSource source,
                                            bool reveal) {
    Change change;
    change.control_ = id;
    change.position_ = position;
    auto invocation = accepted_->commands.resolve({accepted_->commands.generation(), command, {}, source, ++sequence_});
    return execute(std::move(invocation), std::move(update), std::move(change), reveal);
}

// A primary press on a NumberInput or VectorInput component holds the pointer and focuses the component, which shows
// active until the scrub ends. Once the press scrubs, each changed step count requests the component's command with
// the draft it presented when the scrub started; a rejected request ends the scrub.
void Runtime::scrub(const InputEvent& event, CommandSource source, Popped& popped) {
    const bool held = scrub_.pressed();
    auto routed = scrub_.dispatch(accepted_->hit(), event);
    if (!routed) {
        popped.done = fail<RuntimeUpdate>(routed);
        return;
    }
    const auto result = std::move(*routed.value);
    if (!result.consumed && !result.ended) return;
    RuntimeUpdate taken;
    taken.consumed = result.consumed;
    if (result.focus) {
        // The press ends the other drags and a pending press, as a Slider's does.
        auto grabbed = grab(*accepted_, result.focus);
        if (!grabbed) {
            scrub_.reset();
            popped.done = fail<RuntimeUpdate>(grabbed);
            return;
        }
        taken.replaced = *grabbed.value;
        accepted_->end_captures();
        text_pointer_.reset();
        slider_.reset();
        column_.reset();
        panel_.reset();
    }
    if (result.started && result.input) {
        const auto& id = accepted_->tree->get(*result.input)->id;
        const auto draft = id ? accepted_->edits.find(*id) : accepted_->edits.end();
        scrub_origin_ = draft == accepted_->edits.end() ? std::string() : draft->second.text;
    }
    Result<RuntimeUpdate> done{std::move(taken), {}};
    if (result.steps && result.action) {
        Change change;
        change.scrub_ = Scrub{scrub_origin_, *result.steps};
        const auto current = accepted_->semantic();
        auto invocation =
            accepted_->commands.resolve_action(current, *result.action, accepted_->commands.generation(),
                                               accepted_->arguments_for(*result.action), source, ++sequence_);
        // A drag leaves focus where the press put it; Escape reveals the focused control as any key does.
        done = execute(std::move(invocation), std::move(*done.value), std::move(change), !pointer_input(event));
        if (done && done.value->executions.back().outcome.status != CommandOutcomeStatus::success) scrub_.reset();
    }
    // Ending the scrub restyles the component without its active feedback.
    if (done && (held || result.focus) && !scrub_.pressed()) {
        auto shown = show(*accepted_, accepted_->focus, accepted_->focused, accepted_->pointer, accepted_->pointers);
        if (!shown)
            done = fail<RuntimeUpdate>(shown);
        else
            done.value->replaced = done.value->replaced || *shown.value;
    }
    if (done && !result.consumed) {
        // Input such as Tab ends the scrub and continues through ordinary routing.
        popped.update = std::move(*after(std::move(popped.update), std::move(done)).value);
        popped.hovered.reset();
        return;
    }
    popped.done = after(std::move(popped.update), std::move(done));
}

const std::map<std::string, CollectionReorder, std::less<>>& Runtime::RowDrag::routes(const View& view) {
    return view.reorders;
}
const std::map<std::string, DockControl, std::less<>>& Runtime::TabDrag::routes(const View& view) { return view.docks; }
const std::map<std::string, authoring::detail::DropRouting, std::less<>>& Runtime::NodeDrag::routes(const View& view) {
    return view.drops;
}

namespace {

// What differs between row and tab drags: the dispatcher each control routes through, the state and command its
// routing names, the drag a dispatch result presents and the arguments a drop requests.
CollectionDragDispatcher dispatcher_for(const std::string& id, const CollectionReorder&) {
    return CollectionDragDispatcher(id);
}
DockDragDispatcher dispatcher_for(const std::string& id, const DockControl& dock) {
    return DockDragDispatcher(id, {.handle_size = dock.handle_size});
}
Result<CollectionDragDispatchResult> dispatched(CollectionDragDispatcher& dispatcher, const HitTestInput& hit,
                                                const CollectionReorder&, const InputEvent& event) {
    return dispatcher.dispatch(hit, event);
}
Result<DockDragDispatchResult> dispatched(DockDragDispatcher& dispatcher, const HitTestInput& hit,
                                          const DockControl& dock, const InputEvent& event) {
    return dispatcher.dispatch(hit, dock.layout, event);
}
DragDropDispatcher dispatcher_for(const std::string&, const authoring::detail::DropRouting&) {
    return DragDropDispatcher();
}
Result<DragDropDispatchResult> dispatched(DragDropDispatcher& dispatcher, const HitTestInput& hit,
                                          const authoring::detail::DropRouting& routing, const InputEvent& event) {
    return kumihimo::detail::CheckedDragDrop::dispatch(dispatcher, hit, *routing.scope, event);
}
Result<DragDropDispatchResult> refreshed(DragDropDispatcher& dispatcher, const HitTestInput& hit,
                                         const authoring::detail::DropRouting& routing) {
    return kumihimo::detail::CheckedDragDrop::refresh(dispatcher, hit, *routing.scope);
}
Result<CollectionDragDispatchResult> refreshed(CollectionDragDispatcher& dispatcher, const HitTestInput& hit,
                                               const CollectionReorder&) {
    return dispatcher.refresh(hit);
}
Result<DockDragDispatchResult> refreshed(DockDragDispatcher& dispatcher, const HitTestInput& hit,
                                         const DockControl& dock) {
    return dispatcher.refresh(hit, dock.layout);
}
const Signal<std::optional<CollectionDrag>>& drag_state(const CollectionReorder& reorder) { return reorder.drag; }
const Signal<std::optional<DockDrag>>& drag_state(const DockControl& dock) { return dock.rearrange.drag; }
const std::string& drop_command(const CollectionReorder& reorder) { return reorder.command; }
const std::string& drop_command(const DockControl& dock) { return dock.rearrange.command; }
const Signal<std::optional<TypedDrag>>& drag_state(const authoring::detail::DropRouting& routing) {
    return routing.route->drag;
}
const std::string& drop_command(const authoring::detail::DropRouting& routing) { return routing.route->command; }
std::optional<TypedDrag> shown(const DragDropDispatchResult& result) {
    if (!result.source || !result.position) return std::nullopt;
    return TypedDrag{*result.source, *result.position, result.target, result.targets};
}
std::optional<CollectionDrag> shown(const CollectionDragDispatchResult& result) {
    if (!result.source || !result.position) return std::nullopt;
    return CollectionDrag{*result.source, *result.position, result.target};
}
std::optional<DockDrag> shown(const DockDragDispatchResult& result) {
    if (!result.panel || !result.position) return std::nullopt;
    return DockDrag{*result.panel, *result.position, result.target};
}
// Only a drag whose target the state's checks left reaches these.
CommandArguments drop_arguments(const CollectionReorder&, const CollectionDrag& drag) {
    return {{"item", CommandObjectId{drag.source}},
            {"target", CommandObjectId{drag.target->key}},
            {"placement", std::string(drag.target->placement == DropPlacement::after ? "after" : "before")}};
}
CommandArguments drop_arguments(const DockControl&, const DockDrag& drag) {
    static constexpr std::array<std::string_view, 5> placements{"center", "left", "right", "top", "bottom"};
    return {{"panel", drag.panel},
            {"target", drag.target->stack},
            {"placement", std::string(placements.at(static_cast<std::size_t>(drag.target->placement)))}};
}
CommandArguments drop_arguments(const authoring::detail::DropRouting& routing, const TypedDrag& drag) {
    return routing.route->arguments(drag);
}

} // namespace

// Row drags in each ListView and TreeView with CollectionProps::reorder, tab drags in each DockSpace with
// DockSpaceProps::rearrange and typed drags of each DragDropRoute. A press stays an ordinary press until it travels the dispatcher's threshold. The drag
// then starts, unless the control's command is disabled or the state's checks refuse it, which leaves the press as
// it was, and ends the ordinary press so its release activates nothing. Each move that changes the drag stages it
// again; a check that refuses it ends the drag.
template<class Drag>
void Runtime::route_drag(std::map<std::string, Drag, std::less<>>& drags, const InputEvent& event, CommandSource source,
                         Popped& popped) {
    for (const auto& [id, routing] : Drag::routes(*accepted_)) {
        const auto [entry, added] = drags.try_emplace(id, Drag{dispatcher_for(id, routing), routing, {}});
        if (added) continue;
        auto& drag = entry->second;
        drag.routing = routing;
        // An idle dispatcher follows what the presentation routes, such as a DockSpace's handle size.
        if (!drag.dispatcher.pressed()) drag.dispatcher = dispatcher_for(id, routing);
    }
    for (auto& [id, drag] : drags) {
        if (!Drag::routes(*accepted_).contains(id)) continue;
        auto routed = dispatched(drag.dispatcher, accepted_->hit(), drag.routing, event);
        if (!routed) {
            popped.done = fail<RuntimeUpdate>(routed);
            return;
        }
        const auto result = std::move(*routed.value);
        if (result.started) {
            const auto info = accepted_->commands.lookup(drop_command(drag.routing));
            auto presented = info && info.value->state.enabled ? present(drag, shown(result), {}) : std::nullopt;
            if (!presented) {
                drag.dispatcher.reset();
                continue;
            }
            if (*presented) {
                auto grabbed = grab(*accepted_, std::nullopt);
                if (!grabbed) {
                    popped.done = fail<RuntimeUpdate>(grabbed);
                    return;
                }
                presented->value->replaced = presented->value->replaced || *grabbed.value;
                presented->value->consumed = true;
            }
            popped.done = after(std::move(popped.update), std::move(*presented));
            return;
        }
        if (result.ended) {
            RuntimeUpdate update;
            update.consumed = result.consumed;
            auto ended = drop(drag, result.drop.has_value(), std::move(update), source);
            if (ended && !result.consumed) {
                // Input such as Tab ends the drag and continues through ordinary routing.
                popped.update = std::move(*after(std::move(popped.update), std::move(ended)).value);
                popped.hovered.reset();
                return;
            }
            popped.done = after(std::move(popped.update), std::move(ended));
            return;
        }
        if (!result.consumed) continue;
        RuntimeUpdate update;
        update.consumed = true;
        auto next = shown(result);
        if (!next || next == drag.staged) {
            popped.done = after(std::move(popped.update), {std::move(update), {}});
            return;
        }
        auto presented = present(drag, std::move(next), update);
        if (!presented) {
            drag.dispatcher.reset();
            presented = drop(drag, false, std::move(update), source);
        }
        popped.done = after(std::move(popped.update), std::move(*presented));
        return;
    }
}

template<class Drag>
std::optional<Result<RuntimeUpdate>> Runtime::present(Drag& drag, std::optional<typename Drag::Shown> value,
                                                      RuntimeUpdate update) {
    Change change;
    change.rules_ = &rules_;
    change.set(drag_state(drag.routing), value);
    if (change.failure_) return std::nullopt;
    drag.staged = std::move(value);
    return stage(change, viewport_, std::move(update), false);
}

template<class Drag>
Result<RuntimeUpdate> Runtime::drop(Drag& drag, bool released, RuntimeUpdate update, CommandSource source) {
    // The drop lands on the target the state's checks left.
    const auto& state = drag_state(drag.routing);
    const auto shown = state.read();
    drag.staged.reset();
    if (shown) {
        Change change;
        change.rules_ = &rules_;
        change.set(state, std::optional<typename Drag::Shown>{});
        if (change.failure_) return fail<RuntimeUpdate>(*change.failure_);
        auto cleared = stage(change, viewport_, std::move(update), false);
        if (!cleared) return cleared;
        update = std::move(*cleared.value);
    }
    if (!released || !shown || !shown->target) return {std::move(update), {}};
    auto invocation = accepted_->commands.resolve({accepted_->commands.generation(), drop_command(drag.routing),
                                                   drop_arguments(drag.routing, *shown), source, ++sequence_});
    return execute(std::move(invocation), std::move(update), {}, false);
}

template<class Drag>
Result<RuntimeUpdate> Runtime::follow(std::map<std::string, Drag, std::less<>>& drags, Result<RuntimeUpdate> result) {
    for (auto entry = drags.begin(); entry != drags.end();) {
        auto& [id, drag] = *entry;
        // Staging replaces the accepted presentation, so whether the control stays is read first.
        const auto& routes = Drag::routes(*accepted_);
        const auto kept = routes.find(id);
        const bool vanished = kept == routes.end();
        bool ended = vanished;
        std::optional<typename Drag::Shown> next;
        if (!vanished) drag.routing = kept->second;
        if (!ended && drag.dispatcher.pressed()) {
            auto refresh = refreshed(drag.dispatcher, accepted_->hit(), drag.routing);
            if (!refresh) return fail<RuntimeUpdate>(refresh);
            ended = refresh.value->ended;
            if (!ended) next = shown(*refresh.value);
        }
        if (ended) {
            drag.dispatcher.reset();
            result = drop(drag, false, std::move(*result.value), CommandSource::pointer);
        } else if (next && next != drag.staged) {
            auto presented = present(drag, std::move(next), *result.value);
            if (!presented) {
                drag.dispatcher.reset();
                presented = drop(drag, false, std::move(*result.value), CommandSource::pointer);
            }
            result = std::move(*presented);
        }
        if (!result) return result;
        entry = vanished ? drags.erase(entry) : std::next(entry);
    }
    return result;
}

Result<RuntimeUpdate> Runtime::follow(Result<RuntimeUpdate> result) {
    if (!result || !accepted_) return result;
    result = follow(node_drags_, std::move(result));
    if (!result) return result;
    // A scrub ends when its component leaves, changes command or stops taking input; the last request stays.
    if (scrub_.pressed()) {
        auto refreshed = scrub_.refresh(accepted_->hit());
        if (!refreshed) return fail<RuntimeUpdate>(refreshed);
        if (refreshed.value->ended) {
            auto shown =
                show(*accepted_, accepted_->focus, accepted_->focused, accepted_->pointer, accepted_->pointers);
            if (!shown) return fail<RuntimeUpdate>(shown);
            result.value->replaced = result.value->replaced || *shown.value;
        }
    }
    result = follow(tab_drags_, std::move(result));
    if (!result) return result;
    result = follow(row_drags_, std::move(result));
    if (!result) return result;
    // The list the runtime keeps open closes while its trigger takes no input, or is gone.
    if (const auto open = session_.open_list_->read(); !open.empty()) {
        const auto trigger = accepted_->tree->find(open);
        if (!trigger || !accepted_->comboboxes.contains(open) || !accepted_->enabled(*trigger)) {
            Change change;
            change.set(*session_.open_list_, std::string());
            result = stage(change, viewport_, std::move(*result.value), false);
            if (!result) return result;
        }
    }
    // A menu or Modal open while its anchor or owner takes no input closes; each is asked once per call.
    const auto stranded = accepted_->stranded;
    for (const auto& [id, close] : stranded) {
        if (!accepted_->tree->find(id) || !accepted_->available(close)) continue;
        result = request_menu(id, close, std::nullopt, std::move(*result.value), CommandSource::agent, false);
        if (!result) return result;
    }
    return result;
}

// Key and text input edit the focused text field through its activate owner, as the field's contract asks.
Result<RuntimeUpdate> Runtime::edit(const InputEvent& event, CommandSource source, RuntimeUpdate update) {
    const auto focused = accepted_->focused;
    const auto& id = focused ? accepted_->tree->get(*focused)->id : std::nullopt;
    const auto state = id ? accepted_->edits.find(*id) : accepted_->edits.end();
    if (state == accepted_->edits.end()) return {std::move(update), {}};
    if (const auto* key = std::get_if<KeyDown>(&event.data);
        key && (key->key == Key::c || key->key == Key::x || key->key == Key::v) &&
        key->modifiers == Modifiers{.control = true} && !key->repeat)
        return clip(*focused, state->second, key->key, std::move(update), source);
    if (const auto adjust = number_key(event, *accepted_->tree->get(*focused))) {
        update.consumed = true;
        if (!*adjust) return {std::move(update), {}};
        Change change;
        change.adjust_ = **adjust;
        return request(*focused, std::move(update), std::move(change), source, true);
    }
    if (state->second.lines == TextLines::multiple)
        if (auto moved = rows(event, *focused, state->second, update, source)) return std::move(*moved);
    if (const auto* key = std::get_if<KeyDown>(&event.data);
        key && key->key == Key::escape && key->modifiers == Modifiers{} && !state->second.text.empty() &&
        !state->second.composition && search_input(*accepted_->tree->get(*focused))) {
        update.consumed = true;
        return clear(*focused, state->second, std::move(update), source, true);
    }
    if (const auto* pressed = std::get_if<KeyDown>(&event.data))
        if (auto retraced = retrace(*pressed, *focused, state->second, update, source)) return std::move(*retraced);
    auto key = text_key(event, state->second);
    update.consumed = key.taken;
    if (!key.operation) return {std::move(update), {}};
    auto change = TextChange::separate;
    if (std::holds_alternative<TextEditInsert>(*key.operation)) change = TextChange::typed;
    if (const auto* erase = std::get_if<TextEditErase>(&*key.operation);
        erase && state->second.anchor == state->second.caret) {
        if (erase->direction == TextErase::backward) change = TextChange::erased_backward;
        if (erase->direction == TextErase::forward) change = TextChange::erased_forward;
    }
    return edit(*focused, state->second, std::move(*key.operation), std::move(update), source, true, {}, change);
}

TextHistory* Runtime::text_history(std::uint64_t owner) {
    const auto found = std::ranges::find(text_histories_, owner, [](const auto& kept) { return kept.first; });
    return found == text_histories_.end() ? nullptr : &found->second;
}

std::optional<Result<RuntimeUpdate>> Runtime::retrace(const KeyDown& key, NodeHandle field, const TextEditState& state,
                                                      RuntimeUpdate& update, CommandSource source) {
    const bool undo = key.key == Key::z && key.modifiers == Modifiers{.control = true};
    const bool redo = (key.key == Key::y && key.modifiers == Modifiers{.control = true}) ||
                      (key.key == Key::z && key.modifiers == Modifiers{.shift = true, .control = true});
    if (!options_.text_undo || (!undo && !redo) || !accepted_->enabled(field)) return std::nullopt;
    const auto* history = text_history(state.owner);
    auto next = !history ? std::nullopt : undo ? history->undo(state) : history->redo(state);
    if (!next) {
        // A held key that ran out of steps, or one during a composition, does not go on in the host's history.
        update.consumed = key.repeat || state.composition.has_value();
        return update.consumed ? std::optional(Result<RuntimeUpdate>{std::move(update), {}}) : std::nullopt;
    }
    update.consumed = true;
    // Copies: the request replaces the view that holds them.
    const auto id = *accepted_->tree->get(field)->id;
    const auto owner = state.owner;
    const auto text = next->text;
    Change change;
    change.edited_ = std::move(*next);
    auto requested = request(field, std::move(update), std::move(change), source, true);
    // The step is taken once the command accepted its text.
    const auto accepted = accepted_->edits.find(id);
    if (auto* kept = text_history(owner); kept && requested && accepted != accepted_->edits.end() &&
                                          accepted->second.owner == owner && accepted->second.text == text)
        undo ? kept->undone() : kept->redone();
    return requested;
}

// Rows follow the caret layout of the field's <id>-value Text, as layout and paint present it. Without a presented
// value, or while the field composes, Home and End keep addressing the buffer ends and Up and Down are not taken.
std::optional<Result<RuntimeUpdate>> Runtime::rows(const InputEvent& event, NodeHandle field,
                                                   const TextEditState& state, RuntimeUpdate& update,
                                                   CommandSource source) {
    const auto* key = std::get_if<KeyDown>(&event.data);
    if (!key) return std::nullopt;
    const auto& modifiers = key->modifiers;
    const bool home = key->key == Key::home, end = key->key == Key::end;
    const bool vertical = key->key == Key::up || key->key == Key::down;
    if (modifiers.control || modifiers.alt || modifiers.super || !(home || end || vertical)) return std::nullopt;
    const auto& view = *accepted_;
    // A copy: the request replaces the view that holds the ID.
    const auto id = *view.tree->get(field)->id;
    if (composing_ && composing_->id == id) return std::nullopt;
    const auto value = view.tree->find(id + "-value");
    const auto* box = value ? view.box(*value) : nullptr;
    if (!box || !box->visible) return std::nullopt;
    const auto content = box->content_box();
    auto carets = layout_text_carets(*options_.text, state.text, view.styles[value->index]->text, {content.size.width});
    if (!carets) return fail<RuntimeUpdate>(carets);
    const auto& layout = *carets.value;
    const auto line = layout.line_of(state.caret);
    std::size_t target = 0;
    std::optional<float> goal;
    if (home)
        target = layout.lines[line].begin;
    else if (end)
        target = layout.line_end(line);
    else {
        goal =
            vertical_ && vertical_->id == id && vertical_->owner == state.owner && vertical_->revision == state.revision
                ? vertical_->x
                : layout.caret(state.caret).origin.x;
        target = layout.offset_at(key->key == Key::up ? (line ? line - 1 : 0) : line + 1, *goal);
    }
    vertical_.reset();
    update.consumed = true;
    auto requested = edit(field, state, TextEditSelection{modifiers.shift ? state.anchor : target, target},
                          std::move(update), source);
    // Successive Up and Down keep the column they started from until another edit.
    if (goal && requested && !requested.value->executions.empty() &&
        requested.value->executions.back().outcome.status == CommandOutcomeStatus::success)
        if (const auto moved = accepted_->edits.find(id); moved != accepted_->edits.end())
            vertical_ = VerticalGoal{id, moved->second.owner, moved->second.revision, *goal};
    return requested;
}

// A rejected edit fails the request before the command's work runs.
Result<RuntimeUpdate> Runtime::edit(NodeHandle field, const TextEditState& state,
                                    decltype(TextEditRequest::operation) operation, RuntimeUpdate update,
                                    CommandSource source, bool reveal) {
    return edit(field, state, std::move(operation), std::move(update), source, reveal, {});
}

Result<RuntimeUpdate> Runtime::edit(NodeHandle field, const TextEditState& state,
                                    decltype(TextEditRequest::operation) operation, RuntimeUpdate update,
                                    CommandSource source, bool reveal, Change change, TextChange kind) {
    const bool changes = std::holds_alternative<TextEditInsert>(operation) ||
                         std::holds_alternative<TextEditErase>(operation) ||
                         std::holds_alternative<TextCompositionCommit>(operation);
    auto edited = edit_text(state, {state.owner, state.revision, std::move(operation)});
    if (edited)
        change.edited_ = std::move(*edited.value);
    else
        change.failure_ = std::move(edited.diagnostics.front());
    const auto* node = accepted_->tree->get(field);
    const auto held = node && node->id ? accepted_->edits.find(*node->id) : accepted_->edits.end();
    if (!options_.text_undo || !changes || !change.edited_ || held == accepted_->edits.end())
        return request(field, std::move(update), std::move(change), source, reveal);
    // Copies: the request replaces the view that holds them. Only what the command accepts makes a step.
    const auto [id, before] = *held;
    auto requested = request(field, std::move(update), std::move(change), source, reveal);
    const auto after = accepted_->edits.find(id);
    if (!requested || after == accepted_->edits.end() || after->second.owner != before.owner ||
        after->second.text == before.text)
        return requested;
    const auto found = std::ranges::find(text_histories_, before.owner, [](const auto& kept) { return kept.first; });
    if (found != text_histories_.end())
        std::rotate(found, found + 1, text_histories_.end());
    else
        text_histories_.emplace_back(before.owner, TextHistory());
    text_histories_.back().second.record(before, after->second, kind);
    if (text_histories_.size() > max_text_histories) text_histories_.erase(text_histories_.begin());
    return requested;
}

Result<RuntimeUpdate> Runtime::clear(NodeHandle field, const TextEditState& state, RuntimeUpdate update,
                                     CommandSource source, bool reveal) {
    auto all = edit_text(state, {state.owner, state.revision, TextEditSelection{0, state.text.size()}});
    if (!all) return fail<RuntimeUpdate>(all);
    return edit(field, *all.value, TextEditErase{}, std::move(update), source, reveal);
}

// Copy and cut write the selection to the host's clipboard; cut and paste edit through the field's command.
// The host's service may run input or commands of its own; the edit then applies only while the same field still
// holds focus with the state the shortcut read.
Result<RuntimeUpdate> Runtime::clip(NodeHandle field, TextEditState state, Key key, RuntimeUpdate update,
                                    CommandSource source) {
    update.consumed = true;
    if (!accepted_->enabled(field)) return {std::move(update), {}};
    const auto id = *accepted_->tree->get(field)->id;
    const auto target = [&]() -> std::optional<NodeHandle> {
        const auto node = accepted_->tree->find(id);
        const auto current = accepted_->edits.find(id);
        if (!node || accepted_->focused != node || current == accepted_->edits.end() || current->second != state ||
            !accepted_->enabled(*node))
            return std::nullopt;
        return node;
    };
    const auto& clipboard = options_.clipboard;
    const auto report = [&](std::vector<Diagnostic> diagnostics) -> Result<RuntimeUpdate> {
        for (auto& diagnostic : diagnostics) update.diagnostics.push_back(std::move(diagnostic));
        return {std::move(update), {}};
    };
    const auto unavailable = [&](const char* message) { return report({error("clipboard_unavailable", message)}); };
    constexpr auto stale = "The text field or its text changed while the clipboard service ran.";
    if (key != Key::v) {
        const auto begin = std::min(state.anchor, state.caret), end = std::max(state.anchor, state.caret);
        if (begin == end) return {std::move(update), {}};
        if (!clipboard.write) return unavailable("Supply RuntimeOptions::clipboard to copy text.");
        if (auto written = clipboard.write(std::string_view(state.text).substr(begin, end - begin)); !written.empty())
            return report(std::move(written));
        if (key == Key::c) return {std::move(update), {}};
        const auto current = target();
        if (!current) return report({error("stale_clipboard_target", stale)});
        return edit(*current, state, TextEditErase{TextErase::forward}, std::move(update), source);
    }
    if (!clipboard.read) return unavailable("Supply RuntimeOptions::clipboard to paste text.");
    auto text = clipboard.read();
    if (!text) return report(std::move(text.diagnostics));
    if (text.value->find('\0') != std::string::npos)
        return report({error("clipboard_nul", "Clipboard text contains an embedded NUL.")});
    if (text.value->empty()) return {std::move(update), {}};
    const auto current = target();
    if (!current) return report({error("stale_clipboard_target", stale)});
    // A multiple-line field takes LF only: platform CRLF and lone CR line breaks become LF.
    if (state.lines == TextLines::multiple) {
        std::string lines;
        const auto& pasted = *text.value;
        for (std::size_t i = 0; i < pasted.size(); ++i) {
            lines += pasted[i] == '\r' ? '\n' : pasted[i];
            if (pasted[i] == '\r' && i + 1 < pasted.size() && pasted[i + 1] == '\n') ++i;
        }
        *text.value = std::move(lines);
    }
    return edit(*current, state, TextEditInsert{std::move(*text.value)}, std::move(update), source);
}

// A primary press on a NumberInput's decrease or increase part focuses the input and requests one step through its
// command. The press ends the other drags and pointer presses, as a Slider's does, so its release activates nothing.
std::optional<Result<RuntimeUpdate>> Runtime::step(const InputEvent& event, CommandSource source) {
    const auto* down = std::get_if<PointerDown>(&event.data);
    if (!down || down->button != PointerButton::primary) return std::nullopt;
    auto& view = *accepted_;
    // hit_test applies clipping, inherited disabled state and occlusion.
    auto hit = hit_test(view.hit(), down->position);
    if (!hit) return fail<RuntimeUpdate>(hit);
    const auto* box = hit.value->target ? view.box(*hit.value->target) : nullptr;
    // Walk toward the root, remembering the input's child that holds the hit.
    const std::optional<std::string>* part = nullptr;
    for (; box; box = box->parent == no_layout_parent ? nullptr : &view.shown_layout().boxes[box->parent]) {
        const auto& node = *view.tree->get(box->node);
        if (!number_input(node) && !search_input(node)) {
            part = &node.id;
            continue;
        }
        if (!part || !*part || !node.id || !node.events.contains("activate") || !view.enabled(box->node))
            return std::nullopt;
        const bool clears = search_input(node) && **part == *node.id + "-clear";
        const int steps = clears ? 0 : **part == *node.id + "-decrease" ? -1 : **part == *node.id + "-increase" ? 1 : 0;
        if (!steps && !clears) return std::nullopt;
        RuntimeUpdate update;
        update.consumed = true;
        auto grabbed = grab(view, box->node);
        if (!grabbed) return fail<RuntimeUpdate>(grabbed);
        update.replaced = *grabbed.value;
        view.end_captures();
        text_pointer_.reset();
        slider_.reset();
        column_.reset();
        panel_.reset();
        if (clears) {
            const auto state = view.edits.find(*node.id);
            // An open composition ends through the platform, not by losing the text around it.
            if (state == view.edits.end() || state->second.composition || state->second.text.empty())
                return Result<RuntimeUpdate>{std::move(update), {}};
            return clear(box->node, state->second, std::move(update), source, false);
        }
        Change change;
        change.adjust_ = NumberAdjust{NumberAdjust::Kind::step, steps};
        return request(box->node, std::move(update), std::move(change), source, false);
    }
    return std::nullopt;
}

struct Runtime::SelectionScroll {
    NodeHandle input, value;
    const LayoutBox& box;
    float beyond; // Negative above it.
};

// A primary press on a text field focuses it and places the caret; moves of that pointer extend the selection.
std::optional<Result<RuntimeUpdate>> Runtime::place(const InputEvent& event, CommandSource source) {
    auto& view = *accepted_;
    auto result = text_pointer_.dispatch(view.hit(), event);
    if (!result) return fail<RuntimeUpdate>(result);
    const auto placed = *result.value;
    if (!text_pointer_.pressed()) selection_drag_.reset();
    if (!placed.consumed) return std::nullopt;
    if (text_pointer_.pressed() && placed.point) {
        // Time counts from the first advance() that finds the pointer beyond the field.
        const auto since = selection_drag_ ? selection_drag_->since : std::nullopt;
        selection_drag_ = SelectionDrag{*placed.point, placed.words, source, since};
        if (placed.focus || !selection_scroll()) selection_drag_->since.reset();
    }
    RuntimeUpdate update;
    update.consumed = true;
    if (placed.focus) {
        auto grabbed = grab(view, placed.focus);
        if (!grabbed) return fail<RuntimeUpdate>(grabbed);
        update.replaced = *grabbed.value;
        view.end_captures();
        slider_.reset();
        column_.reset();
        panel_.reset();
    }
    if (!placed.input || !placed.value || !placed.point) return Result<RuntimeUpdate>{std::move(update), {}};
    return select_to(*placed.input, *placed.value, *placed.point, placed.words, placed.extend, std::move(update),
                     source);
}

Result<RuntimeUpdate> Runtime::select_to(NodeHandle input, NodeHandle value, Point to, bool words, bool extend,
                                         RuntimeUpdate update, CommandSource source, Change change, float scrolled) {
    auto& view = *accepted_;
    const auto& id = view.tree->get(input)->id;
    const auto kept = [&]() -> Result<RuntimeUpdate> {
        if (change.scrolls_.empty()) return {std::move(update), {}};
        return stage(change, viewport_, std::move(update), false);
    };
    // The field's own open composition keeps its selection; another field's is cancelled when focus leaves it.
    if (composing_ && id == composing_->id) return kept();
    const auto state = id ? view.edits.find(*id) : view.edits.end();
    const auto* box = view.box(value);
    if (state == view.edits.end() || !box || !box->visible) return kept();
    // Beyond rows that scroll out of sight, a drag reaches the last one in sight, and scrolling shows more.
    if (extend && state->second.lines == TextLines::multiple)
        for (auto index = box->parent; index != no_layout_parent; index = view.shown_layout().boxes[index].parent) {
            const auto& around = view.shown_layout().boxes[index];
            if (!(around.scroll_limit().y > 0)) continue;
            const auto sight =
                around.clip ? intersect(around.visual_padding_box(), *around.clip) : around.visual_padding_box();
            if (!(sight.size.height > 0)) continue;
            const float bottom = sight.origin.y + sight.size.height;
            to.y = std::clamp(to.y, sight.origin.y, std::nextafter(bottom, sight.origin.y));
        }
    to.y += scrolled; // The rows that this change scrolls there.
    const auto content = box->content_box();
    auto carets =
        layout_text_carets(*options_.text, state->second.text, view.styles[value.index]->text, {content.size.width});
    if (!carets) return fail<RuntimeUpdate>(carets);
    const auto point = box->transform.unmap(to);
    const Point local{point.x - content.origin.x, point.y - content.origin.y};
    TextEditSelection selection;
    if (words) {
        selection = text_word_selection(state->second, carets.value->character_at(local), extend);
    } else {
        selection.caret = carets.value->offset_at(local);
        selection.anchor = extend ? state->second.anchor : selection.caret;
    }
    if (selection.anchor == state->second.anchor && selection.caret == state->second.caret) return kept();
    auto requested = edit(input, state->second, selection, std::move(update), source, false, std::move(change));
    // A rejected selection ends the drag, so later moves request nothing more.
    if (requested && requested.value->executions.back().outcome.status != CommandOutcomeStatus::success)
        text_pointer_.reset();
    return requested;
}

std::optional<Runtime::SelectionScroll> Runtime::selection_scroll() const {
    if (!accepted_ || !selection_drag_ || !text_pointer_.pressed() || composing_) return std::nullopt;
    const auto& view = *accepted_;
    const auto id = *text_pointer_.captured();
    const auto state = view.edits.find(id);
    const auto input = view.tree->find(id), value = view.tree->find(id + "-value");
    const auto* shown = value ? view.box(*value) : nullptr;
    if (!input || state == view.edits.end() || state->second.lines != TextLines::multiple || !shown || !shown->visible)
        return std::nullopt;
    const float y = selection_drag_->point.y;
    // The innermost box first; one that is at its end leaves the rest to the boxes around it.
    for (auto index = shown->parent; index != no_layout_parent; index = view.shown_layout().boxes[index].parent) {
        const auto& box = view.shown_layout().boxes[index];
        const float limit = box.scroll_limit().y;
        if (!(limit > 0) || !view.tree->get(box.node)->id) continue;
        const auto sight = box.clip ? intersect(box.visual_padding_box(), *box.clip) : box.visual_padding_box();
        const float top = sight.origin.y, bottom = top + sight.size.height;
        const float beyond = y < top ? y - top : y > bottom ? y - bottom : 0;
        if (beyond == 0) return std::nullopt;
        if (beyond < 0 ? box.scroll->offset.y > 0 : box.scroll->offset.y < limit)
            return SelectionScroll{*input, *value, box, beyond};
    }
    return std::nullopt;
}

bool Runtime::scrolls_selection() const { return selection_scroll().has_value(); }

std::optional<Result<RuntimeUpdate>> Runtime::scroll_selection(double time) {
    const auto scroll = selection_scroll();
    if (!scroll) {
        if (selection_drag_) selection_drag_->since.reset();
        return std::nullopt;
    }
    auto& drag = *selection_drag_;
    const auto since = std::exchange(drag.since, time);
    if (!since || time <= *since) return std::nullopt;
    // Logical units a second: ten times the distance, and no jump after a pause in the frames.
    const double speed = std::clamp(std::abs(scroll->beyond) * 10., 40., 1200.);
    const double step = std::copysign(speed * std::min(time - *since, .1), scroll->beyond);
    const double scale = scroll->box.transform.d;
    const auto offset = scroll->box.scroll->offset;
    const float y = float(std::clamp(offset.y + step / scale, 0., double(scroll->box.scroll_limit().y)));
    const auto& id = *accepted_->tree->get(scroll->box.node)->id;
    Change change;
    change.scrolls_[id] = {offset.x, y};
    change.direct_.insert(id);
    const auto from = std::exchange(time_, time);
    const auto source = drag.source;
    auto result = select_to(scroll->input, scroll->value, drag.point, drag.words, true, {}, source, std::move(change),
                            float((y - offset.y) * scale));
    if (!result) {
        time_ = from;
        text_pointer_.reset();
        return result;
    }
    if (selection_drag_ && !selection_scroll()) selection_drag_->since.reset();
    return settle(std::move(result), source);
}

Result<RuntimeUpdate> Runtime::ime(ImeStep step, CommandSource source) {
    return profiled([&]() -> Result<RuntimeUpdate> {
        if (!accepted_) return unmounted();
        return recorded(route_ime(std::move(step), source));
    });
}

Result<RuntimeUpdate> Runtime::route_ime(ImeStep step, CommandSource source) {
    RuntimeUpdate update;
    if (step.kind == ImeStep::Kind::cancel) {
        if (!composing_) return {std::move(update), {}};
        return settle(cancel(std::move(update), source), source);
    }
    if (step.kind == ImeStep::Kind::start) {
        // A restarted platform session replaces the open preedit.
        if (composing_) {
            auto cancelled = cancel(std::move(update), source);
            if (!cancelled) return cancelled;
            update = std::move(*cancelled.value);
        }
        const auto focused = accepted_->focused;
        const auto& id = focused ? accepted_->tree->get(*focused)->id : std::nullopt;
        const auto state = id ? accepted_->edits.find(*id) : accepted_->edits.end();
        if (state == accepted_->edits.end() || !accepted_->enabled(*focused))
            return fail<RuntimeUpdate>(
                error("runtime_ime_target", "Focus a text field that takes input before starting a composition."));
        auto action = request_semantic_action(accepted_->semantic(), *focused, "activate");
        if (!action) return fail<RuntimeUpdate>(action);
        composing_ = Composing{*id, action.value->action, state->second};
        return settle(edit(*focused, state->second, TextCompositionStart{}, std::move(update), source), source);
    }
    if (!composing_)
        return fail<RuntimeUpdate>(
            error("runtime_ime_closed", "Start a composition before updating or committing its text."));
    // settle() cancels a composition whose field lost focus, unless the field's command could not run.
    const auto found = accepted_->tree->find(composing_->id);
    if (!found || accepted_->focused != found)
        return fail<RuntimeUpdate>(
            error("runtime_ime_target", "The text field that started the composition no longer has focus."));
    const auto field = *found;
    const auto& state = composing_->state;
    const auto id = state.composition->id;
    const bool commit = step.kind == ImeStep::Kind::commit;
    auto result =
        commit
            ? edit(field, state, TextCompositionCommit{id, std::move(step.text)}, std::move(update), source)
            : edit(field, state, TextCompositionUpdate{id, std::move(step.text), step.caret, std::move(step.clauses)},
                   std::move(update), source);
    // A rejected commit still ends the platform session: drop the preedit and keep the committed text.
    if (commit && result && composing_ &&
        result.value->executions.back().outcome.status != CommandOutcomeStatus::success)
        return settle(cancel(std::move(*result.value), source), source);
    return settle(std::move(result), source);
}

Result<RuntimeUpdate> Runtime::cancel(RuntimeUpdate update, CommandSource source) {
    const auto& state = composing_->state;
    auto info = accepted_->commands.lookup_action(composing_->action);
    if (!info) return fail<RuntimeUpdate>(info);
    auto invocation = accepted_->commands.resolve(
        {accepted_->commands.generation(), info.value->descriptor.id, {}, source, ++sequence_});
    if (!invocation) return fail<RuntimeUpdate>(invocation);
    Change change;
    auto edited = edit_text(state, {state.owner, state.revision, TextCompositionCancel{state.composition->id}});
    if (edited)
        change.edited_ = std::move(*edited.value);
    else
        change.failure_ = std::move(edited.diagnostics.front());
    composing_.reset();
    return execute(std::move(invocation), std::move(update), std::move(change), false);
}

Result<RuntimeUpdate> Runtime::load(Result<RuntimeUpdate> result, CommandSource source) {
    if (!result || !accepted_) return result;
    struct Wanted {
        std::pair<std::string, bool> side;
        std::string end;
        CommandHandle command;
    };
    // The next command to request; forgets the requests that no longer stand.
    const auto next = [&]() -> std::optional<Wanted> {
        std::optional<Wanted> wanted;
        const auto& view = *accepted_;
        std::erase_if(loads_, [&](const auto& entry) { return !view.virtuals.contains(entry.first.first); });
        for (const auto& [id, control] : view.virtuals) {
            const auto& [before, after] = control.loading;
            if (!before) loads_.erase({id, false});
            if (!after) loads_.erase({id, true});
            if (!before && !after) continue;
            const auto node = *view.tree->find(id);
            const auto box = std::ranges::find(view.layout.boxes, node, &LayoutBox::node);
            if (box == view.layout.boxes.end() || !box->scroll) continue; // Not displayed.
            const float viewport = box->padding_box().size.height, offset = box->scroll->offset.y;
            if (viewport <= 0) continue;
            const auto& rows = *control.rows;
            for (const bool trailing : {true, false}) {
                const auto& command = trailing ? after : before;
                if (!command || (rows.empty() && !trailing && after)) continue;
                const auto stands = loads_.find({id, trailing});
                const float left = trailing ? box->scroll->extent.height - viewport - offset : offset;
                if (left >= viewport) {
                    if (stands != loads_.end() && !stands->second.succeeded) loads_.erase(stands);
                    continue;
                }
                // The last logical row, which a collapsed branch may hide.
                const auto end = rows.empty() ? std::string() : *rows.row(trailing ? rows.size() - 1 : 0).key;
                if (!wanted && (stands == loads_.end() || stands->second.end != end))
                    wanted = Wanted{{id, trailing}, end, *command};
            }
        }
        return wanted;
    };
    // Rows that arrive at once are followed by the next ones until the viewport has enough; the rest wait for the next call.
    for (int requests = 0; requests < virtual_load_limit; ++requests) {
        auto wanted = next();
        if (!wanted) break;
        loads_[wanted->side] = {std::move(wanted->end)};
        auto invocation = accepted_->commands.resolve(
            {accepted_->commands.generation(), wanted->command.id(), wanted->command.arguments(), source, ++sequence_});
        auto loaded = execute(std::move(invocation), *result.value, {}, false);
        if (!loaded) { // What led here stands without the rows.
            for (auto& diagnostic : loaded.diagnostics) result.value->diagnostics.push_back(std::move(diagnostic));
            continue;
        }
        result = std::move(loaded);
        loads_[wanted->side].succeeded =
            result.value->executions.back().outcome.status == CommandOutcomeStatus::success;
    }
    return result;
}

Result<RuntimeUpdate> Runtime::settle(Result<RuntimeUpdate> result, CommandSource source) {
    return apply_on_blur(end_composition(explain(follow(load(std::move(result), source))), source), source);
}

// A bound number input of the accepted presentation that applies its draft on blur.
struct Runtime::BlurField {
    std::string action;
    const BoundCommand* command;
    const TextEditState* draft;
    bool enabled, focused;
    // The number the draft holds.
    auto parsed() const { return parse_number(*command->decimal, draft->text); }
    // Whether the draft is the value.
    bool agrees() const {
        const auto number = parsed();
        return std::visit(
            [&]<class T>(const Signal<T>& value) {
                const auto held = value.read();
                return draft->text == shortest_text(held) || (number && static_cast<T>(*number.value) == held);
            },
            *command->value);
    }
};

std::optional<Runtime::BlurField> Runtime::blur_field(const std::string& id) const {
    const auto& view = *accepted_;
    const auto node = view.tree->find(id);
    const auto draft = view.edits.find(id);
    if (!node || draft == view.edits.end()) return std::nullopt;
    const auto& made = *view.tree->get(*node);
    const auto action = made.events.find("activate");
    if (action == made.events.end()) return std::nullopt;
    const auto found = view.applied_on_blur.find(action->second);
    if (found == view.applied_on_blur.end()) return std::nullopt;
    // Its own state: a Modal that took focus blocks the input's input, not its command.
    const auto disabled = made.properties.find(property_names::disabled);
    const bool enabled = disabled == made.properties.end() || disabled->second != Property{true};
    return BlurField{action->second, &found->second, &draft->second, enabled, view.focused == node};
}

Result<RuntimeUpdate> Runtime::adjust_draft(const BlurField& field, NumberAdjust::Kind kind, RuntimeUpdate update,
                                            CommandSource source) {
    Change change;
    change.adjust_ = NumberAdjust{kind};
    auto info = accepted_->commands.lookup_action(field.action);
    if (!info) return fail<RuntimeUpdate>(info);
    auto invocation = accepted_->commands.resolve(
        {accepted_->commands.generation(), info.value->descriptor.id, {}, source, ++sequence_});
    return execute(std::move(invocation), std::move(update), std::move(change), false);
}

RuntimeUpdate Runtime::revert_draft(RuntimeUpdate update, CommandSource source) {
    if (!entered_) return update;
    const auto field = blur_field(entered_->id);
    if (!field || !field->focused || !field->enabled || field->agrees()) return update;
    auto reverted = adjust_draft(*field, NumberAdjust::Kind::revert, update, source);
    if (reverted) {
        // It ended the field's composition, whose cancel would bring back the text around it.
        composing_.reset();
        return std::move(*reverted.value);
    }
    std::ranges::move(reverted.diagnostics, std::back_inserter(update.diagnostics));
    return update;
}

Result<RuntimeUpdate> Runtime::apply_on_blur(Result<RuntimeUpdate> result, CommandSource source) {
    if (!result || !accepted_ || (!entered_ && accepted_->applied_on_blur.empty())) return result;
    if (entered_) {
        const auto field = blur_field(entered_->id);
        if (!field || !field->focused) {
            const auto entered = std::move(*entered_);
            entered_.reset();
            // An untouched draft requests nothing, also when the host changed the value under it.
            if (field && field->enabled && !field->draft->composition && field->draft->owner == entered.owner &&
                field->draft->text != entered.text && !field->agrees()) {
                using Kind = NumberAdjust::Kind;
                auto applied =
                    adjust_draft(*field, field->parsed() ? Kind::apply : Kind::revert, *result.value, source);
                // The call itself stands; the draft stays as typed.
                if (!applied)
                    std::ranges::move(applied.diagnostics, std::back_inserter(result.value->diagnostics));
                else
                    result = std::move(applied);
            }
        }
    }
    if (!accepted_->focused) return result;
    if (const auto& id = accepted_->tree->get(*accepted_->focused)->id)
        if (const auto field = blur_field(*id))
            if (!entered_ || entered_->owner != field->draft->owner || field->agrees())
                entered_ = Entered{*id, field->draft->owner, field->draft->text};
    return result;
}

Result<RuntimeUpdate> Runtime::end_composition(Result<RuntimeUpdate> result, CommandSource source) {
    if (!composing_ || !accepted_) return result;
    const auto state = accepted_->edits.find(composing_->id);
    if (state != accepted_->edits.end()) {
        // The field no longer composes, such as after a commit, or is another field with the same ID.
        if (state->second.owner != composing_->state.owner || !state->second.composition) {
            composing_.reset();
            return result;
        }
        composing_->state = state->second;
        const auto field = accepted_->tree->find(composing_->id);
        if (field && accepted_->focused == field && accepted_->enabled(*field)) return result;
    }
    // A failed call keeps its own diagnostics, and a cancel that cannot run keeps the call's update.
    auto cancelled = cancel(result ? *result.value : RuntimeUpdate{}, source);
    if (!result || !cancelled) return result;
    return cancelled;
}

Result<RuntimeUpdate> Runtime::perform(NodeHandle node, std::string_view binding, CommandSource source) {
    const auto current = accepted_->semantic();
    auto action = request_semantic_action(current, node, binding);
    if (!action) return fail<RuntimeUpdate>(action);
    // A copy: the request replaces the tree that holds the ID.
    const auto id = accepted_->tree->get(node)->id;
    auto invocation = accepted_->commands.resolve_action(current, *action.value, accepted_->commands.generation(),
                                                         accepted_->arguments_for(*action.value), source, ++sequence_);
    auto result = settle(execute(std::move(invocation), {}), source);
    if (replay_ && result && id) mirror(ReplaySemanticAction{AuthorIdTarget{*id}, std::string(binding)});
    return recorded(std::move(result));
}

Result<RuntimeUpdate> Runtime::activate(std::string_view author_id, CommandSource source) {
    return profiled([&]() -> Result<RuntimeUpdate> {
        if (!accepted_) return unmounted();
        auto target = resolve(author_id);
        if (!target) return fail<RuntimeUpdate>(target);
        return perform(*target.value, "activate", source);
    });
}

Result<RuntimeUpdate> Runtime::act(NodeHandle node, std::string_view binding, CommandSource source) {
    return profiled([&]() -> Result<RuntimeUpdate> {
        if (!accepted_) return unmounted();
        return perform(node, binding, source);
    });
}

Result<RuntimeUpdate> Runtime::focus(NodeHandle node, CommandSource source) {
    return profiled([&]() -> Result<RuntimeUpdate> {
        if (!accepted_) return unmounted();
        auto focus = accepted_->focus;
        auto moved = focus.focus(accepted_->hit(), node);
        if (!moved) return fail<RuntimeUpdate>(moved);
        auto shown = show(*accepted_, std::move(focus), moved.value->focused, accepted_->pointer, accepted_->pointers);
        if (!shown) return fail<RuntimeUpdate>(shown);
        RuntimeUpdate update;
        update.replaced = *shown.value;
        return recorded(settle(reveal(std::move(update)), source));
    });
}

Result<RuntimeUpdate> Runtime::set_text(NodeHandle field, std::string text, CommandSource source) {
    return profiled([&]() -> Result<RuntimeUpdate> {
        if (!accepted_) return unmounted();
        return recorded(settle(replace_text(field, std::move(text), source), source));
    });
}

Result<RuntimeUpdate> Runtime::replace_text(NodeHandle field, std::string text, CommandSource source) {
    if (!takes_text(field))
        return fail<RuntimeUpdate>(
            error("runtime_text_target", "Name a text field of the accepted presentation to set its text."));
    // Copies: the request replaces the view that holds them.
    const auto id = *accepted_->tree->get(field)->id;
    auto state = accepted_->edits.find(id)->second;
    const bool number = number_input(*accepted_->tree->get(field));
    // Offsets stay unless the field has focus, which an edit reveals as typing does.
    const bool reveal = accepted_->focused == field;
    state.anchor = 0;
    state.caret = state.text.size();
    auto result = edit(field, state, TextEditInsert{std::move(text)}, {}, source, reveal);
    if (!number || !result || result.value->executions.back().outcome.status != CommandOutcomeStatus::success)
        return result;
    const auto edited = accepted_->tree->find(id);
    if (!edited || !takes_text(*edited)) return result;
    Change change;
    change.adjust_ = NumberAdjust{NumberAdjust::Kind::apply};
    return request(*edited, std::move(*result.value), std::move(change), source, reveal);
}

bool Runtime::takes_text(NodeHandle node) const {
    const auto* found = accepted_ ? accepted_->tree->get(node) : nullptr;
    return found && found->id && accepted_->edits.contains(*found->id);
}

Result<RuntimeUpdate> Runtime::invoke(std::string_view command, CommandArguments arguments, CommandSource source) {
    return profiled([&]() -> Result<RuntimeUpdate> {
        if (!accepted_) return unmounted();
        auto invocation = accepted_->commands.resolve(
            {accepted_->commands.generation(), std::string(command), std::move(arguments), source, ++sequence_});
        return recorded(settle(execute(std::move(invocation), {}), source));
    });
}

Result<RuntimeUpdate> Runtime::update(const std::function<void(Change&)>& work) {
    return profiled([&]() -> Result<RuntimeUpdate> {
        if (!accepted_) return unmounted();
        Change change;
        change.rules_ = &rules_;
        work(change);
        if (change.failure_) return fail<RuntimeUpdate>(*change.failure_);
        if (reads_only_state_ && !options_.marks && change.only_writes()) {
            // stage() writes them again, which changes nothing, or writes the earlier values back.
            session_.update([&] {
                for (const auto& write : change.writes_) write.apply();
            });
            if (session_.runtime_.writes() == presented_writes_) {
                run_accepted(change);
                return {RuntimeUpdate{}, {}};
            }
        }
        const bool focuses = change.focus_.has_value();
        return recorded(settle(stage(change, viewport_, {}, focuses), CommandSource::agent));
    });
}

Result<RuntimeUpdate> Runtime::resize(Size viewport) {
    return profiled([&]() -> Result<RuntimeUpdate> {
        if (!accepted_) return unmounted();
        // Focus in view stays in view; focus the user scrolled away from stays where it is.
        auto revealed = accepted_->revealed(*options_.text);
        if (!revealed) return fail<RuntimeUpdate>(revealed);
        Change change;
        auto result = settle(stage(change, viewport, {}, *revealed.value), CommandSource::agent);
        if (replay_ && result) mirror(ReplayResize{viewport});
        return recorded(std::move(result));
    });
}

Result<RuntimeUpdate> Runtime::advance(double time) {
    return profiled([&]() -> Result<RuntimeUpdate> {
        if (!accepted_) return unmounted();
        if (!std::isfinite(time))
            return fail<RuntimeUpdate>(error("runtime_time", "Supply a finite host time in seconds."));
        // Whole microseconds, as recordings keep the clock, so playback samples the same time.
        if (std::abs(time) < 1e12) time = double(std::llround(time * 1e6)) / 1e6;
        if (time == time_) return {RuntimeUpdate{}, {}};
        if (options_.transitions && time < time_)
            return fail<RuntimeUpdate>(
                error("runtime_time", "Advance to a time no earlier than time() while the runtime eases transitions."));
        // A Tooltip whose delay ends shows; its presentation is the one at this time.
        if (accepted_->tip.pending() && time >= accepted_->tip.due) {
            const auto from = std::exchange(time_, time);
            auto shown =
                show(*accepted_, accepted_->focus, accepted_->focused, accepted_->pointer, accepted_->pointers);
            if (!shown || !*shown.value) time_ = from;
            if (!shown) return fail<RuntimeUpdate>(shown);
            if (*shown.value) {
                mirror_clock();
                RuntimeUpdate update;
                update.replaced = true;
                return recorded({std::move(update), {}});
            }
        }
        if (auto scrolled = scroll_selection(time)) {
            if (*scrolled) mirror_clock();
            return recorded(std::move(*scrolled));
        }
        // A frame that shows the targets already, none of which follows time, stands at any later time.
        if (!accepted_->eased && !accepted_->moving.running(time_) && !accepted_->follows_time()) {
            time_ = time;
            return recorded({RuntimeUpdate{}, {}});
        }
        // The targets, focus and pointer state stay as accepted; time moves what is shown on the way to them.
        auto children = accepted_->moving.children;
        auto shown = present(accepted_->moving, children, *accepted_, accepted_->prior_layout(*accepted_),
                             accepted_->validated, accepted_.get(), time);
        if (!shown) return located<RuntimeUpdate>(*accepted_, shown);
        auto& paint = shown.value->paint;
        if (paint != accepted_->paint)
            if (auto prepared = prepared_paint(paint); !prepared) return fail<RuntimeUpdate>(prepared);
        time_ = time;
        RuntimeUpdate update;
        update.replaced = paint != accepted_->paint;
        if (accepted_->eased || shown.value->eased) accepted_->inspected = false;
        accepted_->eased = std::move(shown.value->eased);
        accepted_->moving.children = std::move(children);
        spare_ = update.replaced ? std::exchange(accepted_->paint, std::move(paint)) : std::move(paint);
        accepted_->painted = std::move(shown.value->painted);
        // Only a changed frame needs a tick; what is recorded later moves playback's clock first.
        if (update.replaced) mirror_clock();
        return recorded({std::move(update), {}});
    });
}

Result<RuntimeUpdate> Runtime::bind_external_textures(std::vector<ExternalTexture> textures) {
    return profiled([&]() -> Result<RuntimeUpdate> {
        std::vector<Diagnostic> diagnostics;
        for (std::size_t i = 0; i < textures.size(); ++i) {
            const auto path = "/external_textures/" + std::to_string(i);
            for (auto diagnostic : kumihimo::validate(textures[i])) {
                diagnostic.path = path + diagnostic.path;
                diagnostics.push_back(std::move(diagnostic));
            }
            for (std::size_t j = 0; j < i; ++j)
                if (textures[j].name == textures[i].name) {
                    diagnostics.push_back({"duplicate_texture", Severity::error, path + "/name",
                                           "Bind each external texture slot at most once."});
                    break;
                }
        }
        if (!diagnostics.empty()) return {std::nullopt, std::move(diagnostics)};
        if (textures == external_textures_) return {RuntimeUpdate{}, {}};
        if (!accepted_) {
            external_textures_ = std::move(textures);
            return {RuntimeUpdate{}, {}};
        }
        // Bindings move paint only, at the accepted time: styles, layout, focus and pointer state stay as accepted.
        auto previous = std::exchange(external_textures_, std::move(textures));
        auto children = accepted_->moving.children;
        const auto prior = accepted_->prior_paint(*accepted_);
        kumihimo::detail::PaintPass painted;
        auto paint = this->paint(*accepted_->tree, accepted_->shown_styles(), accepted_->shown_layout(), &children,
                                 time_, &prior, painted);
        if (!paint) {
            external_textures_ = std::move(previous);
            return located<RuntimeUpdate>(*accepted_, paint);
        }
        if (*paint.value != accepted_->paint)
            if (auto prepared = prepared_paint(*paint.value); !prepared) {
                external_textures_ = std::move(previous);
                return fail<RuntimeUpdate>(prepared);
            }
        RuntimeUpdate update;
        update.replaced = *paint.value != accepted_->paint;
        accepted_->moving.children = std::move(children);
        spare_ = update.replaced ? std::exchange(accepted_->paint, std::move(*paint.value)) : std::move(*paint.value);
        accepted_->painted = std::move(painted);
        return recorded({std::move(update), {}});
    });
}

Result<std::vector<ExternalTextureRequest>> Runtime::external_texture_requests(float device_scale) const {
    if (!accepted_)
        return fail<std::vector<ExternalTextureRequest>>(error("runtime_unmounted", "Mount the runtime first."));
    return kumihimo::external_texture_requests(
        {accepted_->tree.get(), accepted_->shown_styles(), &accepted_->shown_layout(), device_scale});
}

bool Runtime::transitioning() const {
    return accepted_ && (accepted_->tip.pending() || scrolls_selection() ||
                         (options_.transitions && accepted_->moving.running(time_)));
}

std::optional<double> Runtime::transitions_settle() const {
    if (!accepted_) return std::nullopt;
    std::optional<double> end;
    if (accepted_->tip.pending()) end = accepted_->tip.due;
    if (!options_.transitions) return end;
    const auto& moving = accepted_->moving;
    for (const auto& settles : {moving.fields.settles_at(), moving.boxes.settles_at(), moving.scrolls.settles_at(),
                                moving.children.settles_at()})
        if (settles) end = std::max(end.value_or(*settles), *settles);
    return end;
}

// Starts transitions toward these targets at time() when the runtime eases them.
Result<bool> Runtime::ease(Moving& moving, const UiTree& tree, StyleView styles, const LayoutResult& layout,
                           std::span<const NodeHandle> direct) const {
    if (!options_.transitions) return {true, {}};
    const auto names = [&](bool TransitionProperties::* field) {
        return std::ranges::any_of(styles, [&](const ResolvedStyle& style) {
            return style.transition && style.transition->properties.*field;
        });
    };
    auto rejected = moving.fields.update(tree, styles, time_);
    if (rejected.empty()) {
        if (names(&TransitionProperties::layout))
            rejected = moving.boxes.update(tree, styles, layout, time_);
        else
            moving.boxes.clear();
    }
    if (rejected.empty()) {
        if (names(&TransitionProperties::scroll))
            rejected = moving.scrolls.update(tree, styles, layout, time_, direct);
        else
            moving.scrolls.clear();
    }
    if (!rejected.empty()) return {std::nullopt, std::move(rejected)};
    return {true, {}};
}

// What the view shows at `time` on the way to these targets, which `held` holds: its styles and layout where they ease,
// and its paint, which moves `children`.
Result<Runtime::Shown> Runtime::present(const Moving& moving, PresenceTransitions& children, const View& view,
                                        const kumihimo::detail::PriorLayout& targets,
                                        const kumihimo::detail::ValidatedLayout& held, const View* prior,
                                        double time) const {
    const auto styles = targets.styles;
    const auto& layout = *targets.layout;
    Shown shown;
    const bool boxes = moving.boxes.running(time), scrolls = moving.scrolls.running(time);
    if (options_.transitions && (boxes || scrolls || moving.fields.running(time))) {
        shown.eased = std::make_unique<Eased>();
        auto& eased = *shown.eased;
        eased.styles = moving.fields.present_shared(time);
        if (boxes) eased.styles = moving.boxes.present_shared(eased.styles, time);
        if (boxes || scrolls || moving.fields.geometry_running(time)) {
            // The same requested offsets as the targets, so a box that grows into its content does not scroll it.
            std::vector<Point> offsets(view.tree->size());
            for (const auto& box : layout.boxes)
                if (box.scroll) offsets[box.node.index] = box.scroll->offset;
            if (scrolls) offsets = moving.scrolls.present(offsets, time);
            const LayoutInput input{view.tree.get(), eased.styles, view.viewport, options_.text, offsets};
            if (auto errors = kumihimo::validate(input); !errors.empty()) return {std::nullopt, std::move(errors)};
            kumihimo::detail::LayoutPass pass;
            auto laid_out = lay_out_profiled(options_.profiler, input, pass, targets);
            if (!laid_out) return fail<Shown>(laid_out);
            eased.layout = std::move(*laid_out.value);
        }
        if (eased.layout) {
            eased.validated.hold(view.tree.get(), eased.styles, &*eased.layout, view.facts);
            if (auto observed =
                    observe(options_.profiler, {view.tree.get(), eased.styles, &*eased.layout, nullptr, view.focused});
                !observed)
                return fail<Shown>(observed);
        } else {
            // Only paint fields ease, none of them the stacking order, and every value on the way is a valid one.
            eased.validated.hold_repainted(held, view.tree.get(), eased.styles, &layout, true);
        }
    }
    std::optional<kumihimo::detail::PriorPaint> follows;
    if (prior) {
        follows = prior->prior_paint(view);
        follows->spare = &spare_;
    }
    auto painted =
        shown.eased ? paint(*view.tree, shown.eased->styles, shown.eased->layout ? *shown.eased->layout : layout,
                            &children, time, follows ? &*follows : nullptr, shown.painted)
                    : paint(*view.tree, styles, layout, &children, time, follows ? &*follows : nullptr, shown.painted);
    if (!painted) return fail<Shown>(painted);
    shown.paint = std::move(*painted.value);
    return {std::move(shown), {}};
}

Result<UiDrawList> Runtime::paint(const UiTree& tree, StyleView styles, const LayoutResult& layout,
                                  PresenceTransitions* children, double time, const kumihimo::detail::PriorPaint* prior,
                                  kumihimo::detail::PaintPass& pass) const {
    auto scope = profile_stage(options_.profiler, CpuStage::paint);
    const PaintInput input{&tree, styles, &layout, options_.text, time, {}, external_textures_};
    auto built = kumihimo::detail::build_paint_list(input, options_.transitions ? children : nullptr, prior, pass);
    if (options_.profiler && built) options_.profiler->count(WorkCounter::draw_commands, built.value->commands.size());
    return built;
}

std::vector<Diagnostic> Runtime::record(ReplayEnvironment environment) {
    if (!accepted_) return {error("runtime_unmounted", "Mount the runtime first.")};
    if (!environment.host.empty())
        return {error("runtime_replay_host", "Record without host slots; the runtime declares none.")};
    ReplayRecording recording;
    recording.context = actions_;
    // The runtime focuses what a primary press presses, reveals focus it moves and keeps presses by author ID.
    recording.policy = {.press_focus = true, .reveal_focus = true, .compatible_pointer = true};
    recording.environment = std::move(environment);
    recording.viewport = viewport_;
    recording.document = accepted_->tree->document();
    const StyleView targets(accepted_->styles);
    recording.styles.assign(targets.begin(), targets.end());
    recording.arguments = accepted_->arguments;
    auto session = ReplaySession::open(std::move(recording), *options_.text);
    if (!session) return session.diagnostics;
    replay_.emplace(std::move(*session.value));
    replay_error_.reset();
    replayed_arguments_ = accepted_->arguments;
    replayed_styles_ = accepted_->styles;
    if (time_ != 0 && replay_->recording().environment.animation == ReplayAnimation::clock)
        mirror(ReplayTick{std::chrono::microseconds{std::llround(time_ * 1e6)}});
    (void)recorded({RuntimeUpdate{}, {}});
    record_editing();
    if (replay_error_) return {*replay_error_};
    return {};
}

Result<ReplayRecording> Runtime::recording() const {
    if (replay_error_) return fail<ReplayRecording>(*replay_error_);
    if (!replay_)
        return fail<ReplayRecording>(error("runtime_replay_inactive", "Call record() to start recording first."));
    return {replay_->recording(), {}};
}

void Runtime::mirror(ReplayStep step) {
    if (!std::holds_alternative<ReplayTick>(step)) mirror_clock();
    if (replay_) (void)replay_->apply(std::move(step));
}

// Moves playback's clock to time(), so that what follows starts its transitions at the time the runtime did.
void Runtime::mirror_clock() {
    if (!replay_ || replay_->recording().environment.animation != ReplayAnimation::clock) return;
    const std::chrono::microseconds time{std::llround(time_ * 1e6)};
    const auto& generations = replay_->output().generations;
    if (!generations.empty() && generations.back().animation_time == time) return;
    if (auto ticked = replay_->apply(ReplayTick{time}); !ticked) fail_recording(ticked.diagnostics.front());
}

Result<ReplayRecording> Runtime::stop_recording() {
    auto result = recording();
    replay_.reset();
    replay_error_.reset();
    return result;
}

void Runtime::fail_recording(Diagnostic diagnostic) {
    replay_.reset();
    replay_error_ = std::move(diagnostic);
}

std::optional<std::string> Runtime::replayed_focus() const {
    auto captured = replay_->capture();
    if (!captured) return std::nullopt;
    for (const auto& node : captured.value->semantics.nodes)
        if (node.focused) return node.id;
    return std::nullopt;
}

bool Runtime::replayed() const {
    // Paint differs first in most cases, and costs less than capturing the session's inspection.
    if (replay_->output().generations.empty() || replayed_arguments_ != accepted_->arguments) return false;
    // A transition's first frame shows what it starts from, so a clocked playback needs the new targets by then.
    if (replay_->recording().environment.animation == ReplayAnimation::clock) {
        if (StyleView(replayed_styles_) != StyleView(accepted_->styles)) return false;
        // The same for a box that eases to an offset playback was not given.
        for (const auto& [id, offset] : accepted_->easing_offsets()) {
            if (!accepted_->scrolling(id)) continue;
            const auto known = replayed_offsets_.find(id);
            if (known == replayed_offsets_.end() || known->second != offset) return false;
        }
    }
    if (external_textures_.empty()) {
        if (replay_->paint_without_editing() != accepted_->paint) return false;
    } else {
        // Recordings do not carry bindings, so playback paints the slots unbound: compare without what they paint.
        auto unbound = accepted_->paint;
        kumihimo::detail::erase_external_textures(unbound, external_textures_);
        if (replay_->paint_without_editing() != unbound) return false;
    }
    auto captured = replay_->capture();
    if (!captured) return false;
    const auto& mine = accepted_->inspection().elements;
    const auto& theirs = captured.value->elements;
    if (mine.size() != theirs.size()) return false;
    for (std::size_t i = 0; i < mine.size(); ++i) {
        auto a = mine[i], b = theirs[i];
        a.source.reset();
        b.source.reset();
        if (a != b) return false;
    }
    return own_semantic_records(accepted_->inspection().semantics) == own_semantic_records(captured.value->semantics);
}

// These styles, without the scroll transition of each box that is at its offset while playback shows it at another.
std::vector<ResolvedStyle> Runtime::settled_scrolls(std::vector<ResolvedStyle> styles) const {
    if (replay_->recording().environment.animation != ReplayAnimation::clock) return styles;
    const auto offsets = accepted_->easing_offsets();
    if (offsets.empty()) return styles;
    const auto played = replay_->capture();
    if (!played) return styles;
    for (const auto& element : played.value->elements) {
        if (!element.id || !element.geometry || !element.geometry->scroll) continue;
        const auto own = offsets.find(*element.id);
        if (own == offsets.end() || own->second == element.geometry->scroll->offset || accepted_->scrolling(own->first))
            continue;
        auto& transition = styles[accepted_->tree->find(own->first)->index].transition;
        transition->properties.scroll = false;
        transition->timings.scroll.reset();
    }
    return styles;
}

Result<RuntimeUpdate> Runtime::recorded(Result<RuntimeUpdate> result) {
    if (!replay_ || !accepted_) return result;
    struct Remember {
        Runtime& runtime;
        ~Remember() { runtime.replayed_offsets_ = runtime.accepted_->easing_offsets(); }
    } remember{*this};
    if (!catch_up() && replay_)
        fail_recording(
            error("runtime_replay", "Playback cannot reach the accepted presentation, so recording stopped."));
    return result;
}

bool Runtime::catch_up() {
    unrecorded_ = false;
    // Focus playback did not reach is requested where it can be resolved, then the accepted view is reloaded with
    // its offsets, which keeps that focus by author ID; a second round covers focus the reload could not keep.
    const auto focus = focused();
    for (int round = 0; round < 2 && !replayed(); ++round) {
        if (focus && replayed_focus() != focus) {
            mirror(ReplayFocus{AuthorIdTarget{*focus}});
            if (replayed()) return true;
        }
        if (replay_->recording().context != actions_) {
            // A bound control shown later added its action: play the recording again with every action declared.
            auto recording = replay_->recording();
            recording.context = actions_;
            auto session = ReplaySession::open(std::move(recording), *options_.text);
            if (!session) {
                fail_recording(session.diagnostics.front());
                return false;
            }
            replay_.emplace(std::move(*session.value));
        }
        mirror_clock();
        if (!replay_) return false;
        const StyleView targets(accepted_->styles);
        ReplayReload reload{accepted_->tree->document(), {targets.begin(), targets.end()}};
        reload.offsets.emplace(accepted_->requested.begin(), accepted_->requested.end());
        reload.arguments = accepted_->arguments;
        reload.text_editing = replay_editing();
        // Playback recovers focus near a control that left, where the runtime may keep none, as for a floating panel that
        // took it from nothing. A view that shows the same and takes no input first clears it.
        if (!accepted_->focused && replayed_focus()) {
            auto idle = reload;
            idle.document.root.properties[std::string(property_names::disabled)] = true;
            if (auto cleared = replay_->apply(std::move(idle)); !cleared) {
                fail_recording(cleared.diagnostics.front());
                return false;
            }
        }
        // Playback eases to requested offsets. A box that is at its own, such as one whose thumb is dragged, first
        // takes it in a view that does not ease it.
        if (auto still = settled_scrolls(reload.styles); still != reload.styles) {
            auto jump = reload;
            jump.styles = std::move(still);
            if (auto jumped = replay_->apply(std::move(jump)); !jumped) {
                fail_recording(jumped.diagnostics.front());
                return false;
            }
        }
        if (auto reloaded = replay_->apply(std::move(reload)); !reloaded) {
            fail_recording(reloaded.diagnostics.front());
            return false;
        }
        replayed_arguments_ = accepted_->arguments;
        replayed_styles_ = accepted_->styles;
        replayed_offsets_ = accepted_->easing_offsets();
    }
    return replayed();
}

const UiDrawList& Runtime::frame() const { return edited_frame_ ? edited_frame_->paint : accepted_->paint; }

Result<UiDrawList> Runtime::frame_without(std::span<const NodeHandle> nodes) const {
    if (!accepted_) return fail<UiDrawList>(error("runtime_unmounted", "Mount the runtime first."));
    std::vector<bool> left_out(accepted_->tree->size(), false);
    for (const auto node : nodes) {
        if (!accepted_->tree->get(node))
            return fail<UiDrawList>(error("stale_target", "Name nodes of the accepted presentation."));
        left_out[node.index] = true;
    }
    // A hidden box keeps its place and paints nothing itself. Its style must say the same.
    auto layout = accepted_->shown_layout();
    const auto shown = accepted_->shown_styles();
    SharedStyles styles;
    styles.reserve(shown.size());
    for (std::size_t i = 0; i < shown.size(); ++i) styles.push_back(shown.share(i));
    for (auto& box : layout.boxes)
        if (left_out[box.node.index]) {
            box.visible = false;
            auto hidden = std::make_shared<ResolvedStyle>(*styles[box.node.index]);
            hidden->visibility = Visibility::hidden;
            styles[box.node.index] = std::move(hidden);
        }
    // Fades start afresh: a child that left is no node a caller could name, so what it painted is left out too.
    PresenceTransitions settled;
    const auto prior = accepted_->prior_paint(*accepted_);
    kumihimo::detail::PaintPass painted;
    return paint(*accepted_->tree, styles, layout, &settled, time_, &prior, painted);
}
Result<UiDrawList> Runtime::frame_with(std::span<const TextEditingPaint> editing) const {
    if (!accepted_) return fail<UiDrawList>(error("runtime_unmounted", "Mount the runtime first."));
    auto scope = profile_stage(options_.profiler, CpuStage::paint);
    const PaintInput input{
        accepted_->tree.get(), accepted_->shown_styles(), &accepted_->shown_layout(), options_.text, time_, editing,
        external_textures_};
    // The accepted paint already moved the fades to this time; these copies change nothing of it.
    auto children = accepted_->moving.children;
    const auto prior = accepted_->prior_paint(*accepted_);
    kumihimo::detail::PaintPass painted;
    return kumihimo::detail::build_paint_list(input, options_.transitions ? &children : nullptr, &prior, painted);
}
const InspectionSnapshot& Runtime::inspection() const { return accepted_->inspection(); }
RuntimePresentation Runtime::presentation() const {
    return {*accepted_->tree, accepted_->shown_styles(), accepted_->shown_layout(), accepted_->commands,
            accepted_->focused};
}

// Author IDs are unique in a tree, so only a missing one needs the inspection, for its diagnostic.
Result<NodeHandle> Runtime::resolve(std::string_view author_id) const {
    if (const auto node = accepted_->tree->find(author_id)) return {*node, {}};
    return resolve_target(accepted_->inspection(), AuthorIdTarget{std::string(author_id)});
}

Result<SemanticNode> Runtime::semantic(std::string_view author_id) const {
    if (!accepted_) return fail<SemanticNode>(error("runtime_unmounted", "Mount the runtime first."));
    auto target = resolve(author_id);
    if (!target) return fail<SemanticNode>(target);
    auto entry = accepted_->entry(*target.value);
    if (!entry)
        return fail<SemanticNode>(error("runtime_semantic", "'" + std::string(author_id) + "' has no semantic entry."));
    entry->focused = entry->focusable && accepted_->focused == entry->node;
    return {std::move(*entry), {}};
}

std::optional<ScrollBox> Runtime::scroll(std::string_view author_id) const {
    if (laid_out_) {
        const auto found = laid_out_->find(author_id);
        if (found == laid_out_->end()) return std::nullopt;
        return found->second;
    }
    const auto* box = accepted_ ? accepted_->scroll_box(author_id) : nullptr;
    if (!box) return std::nullopt;
    return ScrollBox{box->padding_box().size, *box->scroll};
}

std::optional<Point> Runtime::panel_position(std::string_view author_id) const {
    const auto& places = session_.places_->read();
    const auto found = places.find(author_id);
    return found == places.end() ? std::nullopt : std::optional(found->second);
}

VirtualLayout Runtime::virtual_layout(std::string_view author_id) const {
    const auto& layouts = arranging_ ? *arranging_ : virtuals_;
    const auto found = layouts.find(author_id);
    return found == layouts.end() ? VirtualLayout{} : found->second;
}

std::optional<float> Runtime::split(std::string_view author_id) const {
    if (!accepted_) return std::nullopt;
    auto geometry = split_pane_geometry(accepted_->hit(), author_id);
    if (!geometry || !*geometry.value) return std::nullopt;
    return (*geometry.value)->size;
}

std::optional<std::string> Runtime::focused() const {
    if (!accepted_ || !accepted_->focused) return std::nullopt;
    return accepted_->tree->get(*accepted_->focused)->id;
}

bool Runtime::editing() const {
    if (!accepted_ || !accepted_->focused) return false;
    const auto& id = accepted_->tree->get(*accepted_->focused)->id;
    return id && accepted_->edits.contains(*id) && accepted_->enabled(*accepted_->focused);
}

std::optional<std::string> Runtime::composing() const {
    if (!composing_) return std::nullopt;
    return composing_->id;
}

struct Runtime::EditedText {
    const std::string& id;
    const TextEditState& state;
    NodeHandle value;
    const LayoutBox& box;
    TextEditDisplay shown;
    TextCaretLayout carets;
};

std::optional<Runtime::EditedText> Runtime::edited_text() const {
    if (!accepted_) return std::nullopt;
    const auto& view = *accepted_;
    std::optional<std::string> id;
    if (composing_)
        id = composing_->id;
    else if (editing())
        id = view.tree->get(*view.focused)->id;
    const auto state = id ? view.edits.find(*id) : view.edits.end();
    const auto value = id ? view.tree->find(*id + "-value") : std::nullopt;
    const auto* box = value ? view.box(*value) : nullptr;
    if (state == view.edits.end() || !box || !box->visible) return std::nullopt;
    auto shown = display_text_edit(state->second);
    if (!shown) return std::nullopt;
    auto carets = layout_text_carets(*options_.text, shown.value->text, view.shown_styles()[value->index].text,
                                     {box->content_box().size.width});
    if (!carets) return std::nullopt;
    return EditedText{state->first, state->second, *value, *box, std::move(*shown.value), std::move(*carets.value)};
}

std::optional<Rect> Runtime::caret() const {
    const auto edited = edited_text();
    if (!edited) return std::nullopt;
    const auto content = edited->box.content_box();
    auto caret = edited->carets.caret(edited->shown.caret);
    caret.origin = {content.origin.x + caret.origin.x, content.origin.y + caret.origin.y};
    return edited->box.transform.bounds(caret);
}

std::optional<Rect> Runtime::candidate_anchor() const {
    const auto edited = edited_text();
    if (!edited) return std::nullopt;
    const auto& clauses = edited->shown.clauses;
    const auto target = std::ranges::find(clauses, true, &PreeditClause::target);
    if (target == clauses.end()) return caret();
    const auto rows = edited->carets.range(target->begin, target->end);
    if (rows.empty()) return caret();
    auto row = rows.front();
    const auto content = edited->box.content_box();
    row.origin = {content.origin.x + row.origin.x, content.origin.y + row.origin.y};
    return edited->box.transform.bounds(row);
}

void Runtime::caret_blink(CaretBlinkOptions options) {
    caret_blink_ = CaretBlink(options);
    blink_options_ = options;
    caret_key_.reset(); // The next call starts it again.
}

std::optional<double> Runtime::caret_changes_at() const {
    return edited_frame_ ? caret_blink_.changes_at(time_) : std::nullopt;
}

void Runtime::restart_caret(const EditedText& edited) {
    CaretKey key{edited.id, edited.state.owner, edited.state.revision};
    if (key == caret_key_) return;
    caret_key_ = std::move(key);
    caret_blink_.restart(time_);
    caret_since_ = time_;
}

std::optional<ReplayTextEditing> Runtime::replay_editing() {
    if (!options_.text_editing) return std::nullopt;
    const auto edited = edited_text();
    if (!edited) return std::nullopt;
    restart_caret(*edited);
    const auto& look = *options_.text_editing;
    const auto& shown = edited->shown;
    const auto offset = [](std::size_t value) { return static_cast<std::uint32_t>(value); };
    ReplayTextEditing result{.node = edited->id + "-value", .caret = offset(shown.caret), .caret_color = look.caret};
    result.composing = shown.composing;
    result.begin = offset(shown.composing ? shown.preedit_begin : shown.anchor);
    result.end = offset(shown.composing ? shown.preedit_end : shown.caret);
    for (const auto& clause : shown.clauses)
        result.clauses.push_back({offset(clause.begin), offset(clause.end), clause.target});
    if (!shown.composing) result.range_color = look.selection;
    // Times longer than any session blink as CaretBlink takes them: as endless.
    constexpr double longest = 9e9;
    if (replay_->recording().environment.animation == ReplayAnimation::clock &&
        std::isfinite(blink_options_.interval) && blink_options_.interval > 0 && blink_options_.timeout > 0) {
        const auto time = [](double seconds) { return std::chrono::microseconds{std::llround(seconds * 1e6)}; };
        constexpr std::chrono::microseconds least{1};
        result.blink =
            ReplayCaretBlink{time(caret_since_), std::max(least, time(std::min(blink_options_.interval, longest))), {}};
        if (blink_options_.timeout < longest) result.blink->timeout = std::max(least, time(blink_options_.timeout));
    }
    return result;
}

void Runtime::record_editing() {
    if (!replay_ || !accepted_ || !options_.text_editing) return;
    auto editing = replay_editing();
    if (replay_->text_editing() != editing) {
        mirror(ReplayEditing{editing});
        if (replay_ && replay_->text_editing() != editing)
            fail_recording(
                error("runtime_replay", "Playback cannot show the caret and the selection, so recording stopped."));
    } else if (editing && editing->blink) {
        const auto& generations = replay_->output().generations;
        const double played = std::chrono::duration<double>(generations.back().animation_time).count();
        if (caret_blink_.visible(played) != caret_blink_.visible(time_)) mirror_clock();
    }
}

Result<RuntimeUpdate> Runtime::with_text_editing(Result<RuntimeUpdate> result) {
    result = paint_text_editing(std::move(result));
    record_editing();
    return result;
}

Result<RuntimeUpdate> Runtime::paint_text_editing(Result<RuntimeUpdate> result) {
    if (!options_.text_editing || !accepted_) return result;
    const auto edited = edited_text();
    if (!edited) {
        caret_key_.reset();
        if (std::exchange(edited_frame_, std::nullopt) && result) result.value->replaced = true;
        return result;
    }
    const auto& look = *options_.text_editing;
    restart_caret(*edited);
    TextEditingPaint editing{edited->value};
    editing.caret_color = look.caret.value_or(accepted_->shown_styles()[edited->value.index].color);
    if (edited->shown.composing) {
        editing.selection_color = editing.caret_color;
        editing.selection = preedit_underlines(edited->carets, edited->shown.preedit_begin, edited->shown.preedit_end,
                                               edited->shown.clauses);
    } else {
        editing.selection_color = look.selection;
        editing.selection = edited->carets.range(edited->shown.anchor, edited->shown.caret);
    }
    if (caret_blink_.visible(time_)) editing.caret = edited->carets.caret(edited->shown.caret);
    // A call that failed may have moved part of the presentation, such as focus, before it did.
    if (result && !result.value->replaced && edited_frame_ && edited_frame_->editing == editing) return result;

    auto paint = frame_with(std::array{editing});
    if (!paint) {
        // The presentation stands; only its caret and selection cannot be shown.
        const bool shown = std::exchange(edited_frame_, std::nullopt).has_value();
        if (result) {
            result.value->replaced = result.value->replaced || shown;
            std::ranges::move(paint.diagnostics, std::back_inserter(result.value->diagnostics));
        }
        return result;
    }
    if (result && !(edited_frame_ && edited_frame_->paint == *paint.value)) result.value->replaced = true;
    edited_frame_ = EditedFrame{std::move(editing), std::move(*paint.value)};
    return result;
}

std::optional<std::string> Runtime::pressed(PointerId pointer) const {
    if (!accepted_) return std::nullopt;
    for (const auto& state : accepted_->pointers)
        if (state.pointer == pointer && state.pressed) return accepted_->tree->get(*state.pressed)->id;
    return std::nullopt;
}

std::optional<std::string> Runtime::press_target(Point position) const {
    if (!accepted_) return std::nullopt;
    // A pointer of its own, so the accepted pointers neither take part nor change.
    PointerDispatcher probe{PointerSnapshotPolicy::compatible_author_ids};
    auto pressed = probe.dispatch(accepted_->hit(), {{}, PointerDown{{1}, position}});
    if (!pressed || pressed.value->pointers.empty() || !pressed.value->pointers.front().pressed) return std::nullopt;
    return accepted_->tree->get(*pressed.value->pointers.front().pressed)->id;
}

std::optional<std::string> Runtime::captured() const {
    if (slider_) return slider_->id;
    if (column_) return column_->id;
    if (panel_) return panel_->id;
    if (const auto scrubbed = scrub_.captured()) return scrubbed;
    for (const auto& [command, drag] : node_drags_)
        if (const auto source = drag.dispatcher.source()) return source->id;
    if (!accepted_) return std::nullopt;
    for (const auto& [id, split] : accepted_->splits)
        if (split.dragging()) return id;
    for (const auto& [id, scrollbar] : accepted_->scrollbars)
        if (scrollbar.dragging()) return id;
    for (const auto& [id, drag] : row_drags_)
        if (drag.dispatcher.dragging()) return id;
    for (const auto& [id, drag] : tab_drags_)
        if (drag.dispatcher.dragging()) return id;
    return std::nullopt;
}

} // namespace kumihimo::authoring
