#include <kumihimo/replay/replay.hpp>
#include <kumihimo/input/caret_blink.hpp>
#include <kumihimo/input/scroll.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/layout/layout_transitions.hpp>
#include <kumihimo/layout/scroll_transitions.hpp>
#include <kumihimo/style/style_transitions.hpp>
#include <kumihimo/text/text_caret.hpp>
#include <kumihimo/ui/property_metadata.hpp>
#include "replay_detail.hpp"
#include "../detail/checks.hpp"
#include "../ui/json_detail.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <iomanip>
#include <limits>
#include <span>
#include <sstream>
#include <string_view>
#include <utility>

namespace kumihimo {
namespace {

void relocate(std::vector<Diagnostic>& out, std::vector<Diagnostic> diagnostics, const std::string& prefix) {
    for (auto& diagnostic : diagnostics) {
        diagnostic.path = prefix + diagnostic.path;
        out.push_back(std::move(diagnostic));
    }
}

bool is_command(const InputEvent& event) {
    return std::holds_alternative<FocusNext>(event.data) || std::holds_alternative<FocusPrevious>(event.data) ||
           std::holds_alternative<Navigate>(event.data) || std::holds_alternative<Activate>(event.data) ||
           std::holds_alternative<Cancel>(event.data);
}

// Child-index path from the root to a node of the tree.
std::vector<std::uint32_t> path_to(const UiTree& tree, NodeHandle target) {
    std::vector<std::uint32_t> path;
    auto current = tree.root();
    while (current != target) {
        const auto children = tree.children(current);
        // Preorder indices: the target lies under the last child that starts at or before it.
        std::uint32_t child = 0;
        while (child + 1 < children.size() && children[child + 1].index <= target.index) ++child;
        path.push_back(child);
        current = children[child];
    }
    return path;
}

} // namespace

namespace detail {

// Plays steps against one current coherent snapshot. A step rejected before its commit point leaves every
// member as it was; a failure after it closes the player.
class ReplayPlayer {
public:
    ReplayPlayer(ReplayRecording recording, TextShaper& text, ReplayOptions options = {})
        : recording_(std::move(recording)), text_(text), options_(options),
          state_{.viewport = recording_.viewport,
                 .scale = recording_.environment.scale,
                 .host = recording_.environment.host},
          input_(recording_.policy.compatible_pointer ? PointerSnapshotPolicy::compatible_author_ids
                                                      : PointerSnapshotPolicy::tree_identity) {}

    // Settles the initial snapshot and then applies every recorded step.
    bool run() {
        auto steps = std::move(recording_.steps);
        recording_.steps.clear();
        auto tree = create_tree(recording_.document, "");
        if (!tree) return false;
        for (std::size_t i = 0; i < state_.host.size(); ++i) {
            if (!tree->find(state_.host[i].owner)) {
                errors_.push_back({"target_not_found",
                                   Severity::error,
                                   "/environment/host/" + std::to_string(i) + "/owner",
                                   "Declare an owner in the initial document.",
                                   {}});
                return false;
            }
        }
        if (!install_view(std::move(tree), recording_.styles, std::nullopt, recording_.arguments, {}, {}, ""))
            return false;
        for (auto& step : steps) {
            if (!apply(std::move(step))) return false;
        }
        return true;
    }

    // Applies one step as /steps/<n>, where n counts the steps accepted so far.
    bool apply(ReplayStep next) {
        errors_.clear();
        const auto i = recording_.steps.size();
        const auto at = "/steps/" + std::to_string(i);
        if (!open(at)) return false;
        if (i >= max_replay_steps) {
            errors_.push_back({"out_of_range",
                               Severity::error,
                               "/steps",
                               "Use at most " + std::to_string(max_replay_steps) + " replay steps.",
                               {}});
            return false;
        }
        recording_.steps.push_back(std::move(next));
        const auto& step = recording_.steps.back();
        auto previous = state_;
        committed_ = false;
        bool ok = true;
        if (const auto* event = std::get_if<InputEvent>(&step)) {
            if (std::holds_alternative<Scroll>(event->data))
                ok = scroll(*event, i, at);
            else if (is_command(*event))
                ok = command(*event, i, at);
            else
                ok = dispatch(*event, i, at);
        } else if (const auto* resize = std::get_if<ReplayResize>(&step)) {
            ok = resize_to(resize->viewport, i, at);
        } else if (const auto* reload = std::get_if<ReplayReload>(&step)) {
            cancel_pending();
            auto tree = create_tree(reload->document, at);
            ok = tree && install_view(std::move(tree), reload->styles, reload->offsets, reload->arguments,
                                      reload->text_editing, i, at);
        } else if (const auto* update = std::get_if<ReplayHostUpdate>(&step)) {
            ok = host_update(*update, i, at);
        } else if (const auto* editing = std::get_if<ReplayEditing>(&step)) {
            state_.editing = editing->text_editing;
            ok = settle(i, at);
        } else if (const auto* focus = std::get_if<ReplayFocus>(&step)) {
            ok = focus_on(*focus, i, at);
        } else if (const auto* scale_step = std::get_if<ReplayScale>(&step)) {
            detail::Checker check(errors_);
            check.positive(scale_step->scale, at + "/scale");
            ok = errors_.empty();
            if (ok) {
                state_.scale = scale_step->scale;
                ok = settle(i, at);
            }
        } else if (const auto* tick = std::get_if<ReplayTick>(&step)) {
            if (tick->time < state_.animation_time) {
                errors_.push_back({"event_order",
                                   Severity::error,
                                   at + "/time",
                                   "Use nonnegative, non-decreasing animation-clock microseconds.",
                                   {}});
                ok = false;
            } else {
                state_.animation_time = tick->time;
                ok = settle(i, at);
            }
        } else {
            ok = invoke(std::get<ReplaySemanticAction>(step), i, at);
        }
        if (ok) return true;
        recording_.steps.pop_back();
        if (committed_) {
            closed_ = true;
        } else {
            state_ = std::move(previous);
        }
        return false;
    }

    // Records a handle from the current tree as an author-ID target, else as a child-index path.
    std::optional<InspectionTarget> target(NodeHandle handle) {
        errors_.clear();
        const auto at = "/steps/" + std::to_string(recording_.steps.size());
        if (!open(at)) return std::nullopt;
        const auto* node = current_.tree->get(handle);
        if (!node) {
            errors_.push_back({"stale_target",
                               Severity::error,
                               at + "/target",
                               "Capture the current generation and resolve the target again; this handle belongs to "
                               "another tree.",
                               {}});
            return std::nullopt;
        }
        if (node->id) return AuthorIdTarget{*node->id};
        return PathTarget{path_to(*current_.tree, handle)};
    }

    Result<InspectionSnapshot> capture(const DocumentSourceMap* sources) {
        errors_.clear();
        if (!open("")) return {std::nullopt, std::move(errors_)};
        return capture_inspection({current_.tree.get(), current_.styles, &current_.layout, sources, focused_});
    }

    bool closed() const noexcept { return closed_; }
    const ReplayRecording& recording() const noexcept { return recording_; }
    const ReplayOutput& output() const noexcept { return output_; }
    const std::optional<ReplayTextEditing>& text_editing() const noexcept { return state_.editing; }
    const UiDrawList& paint_without_editing() const noexcept {
        return current_.unedited ? *current_.unedited : output_.generations.back().paint;
    }
    ReplayOutput take_output() { return std::move(output_); }
    std::vector<Diagnostic> take_errors() { return std::move(errors_); }
    const std::vector<Diagnostic>& warnings() const noexcept { return warnings_; }
    std::vector<Diagnostic> take_warnings() { return std::move(warnings_); }

private:
    void cancel_pending() {
        for (auto& slot : state_.host)
            if (slot.readiness == ReplayReadiness::loading) slot.readiness = ReplayReadiness::cancelled;
    }

    bool host_update(const ReplayHostUpdate& update, std::size_t step, const std::string& at) {
        if (recording_.version != replay_host_version) {
            errors_.push_back({"unsupported_event",
                               Severity::error,
                               at,
                               "Host updates require an explicit Replay version 2 recording.",
                               {}});
            return false;
        }
        relocate(errors_, check_host_slot(update.slot, "/slot"), at);
        if (!errors_.empty()) return false;
        auto& slots = state_.host;
        auto found =
            std::find_if(slots.begin(), slots.end(), [&](const auto& slot) { return slot.id == update.slot.id; });
        const auto reject = [&](const char* code, const char* field, const char* message) {
            errors_.push_back({code, Severity::error, at + "/slot" + field, message, {}});
            return false;
        };
        if (found == slots.end()) return reject("undeclared_state", "/id", "Use a declared host slot.");
        if (found->owner != update.slot.owner)
            return reject("stale_owner", "/owner", "A slot cannot change its declared owner.");
        if (update.slot.readiness == ReplayReadiness::loading) {
            if (update.slot.request <= found->request)
                return reject("stale_request", "/request",
                              "Start with a strictly newer request number; never reuse it.");
        } else if (update.slot.readiness == ReplayReadiness::idle) {
            return reject("invalid_transition", "/readiness", "Idle is an initial declaration, not an update.");
        } else if (found->readiness != ReplayReadiness::loading || update.slot.request != found->request) {
            return reject("stale_request", "/request", "Complete only the current loading request.");
        }
        if (!current_.tree->find(found->owner))
            return reject("stale_owner", "/owner", "The declared owner has been removed; resolve a live owner.");
        if (update.slot.readiness != ReplayReadiness::ready && update.slot.value != found->value)
            return reject("invalid_transition", "/value", "Only a ready completion may publish a new host value.");
        // Validate the candidate before changing slot state or the live tree. Host updates replace the
        // entire immutable view; conservative cancellation prevents author-ID reuse from reviving requests.
        const auto view_at = at + "/view";
        auto tree = create_tree(update.view.document, view_at);
        if (!tree) return false;
        if (update.slot.readiness == ReplayReadiness::loading && !tree->find(found->owner))
            return reject("stale_owner", "/owner", "A new request requires its owner in the replacement view.");
        const auto index = static_cast<std::size_t>(found - slots.begin());
        cancel_pending();
        slots[index] = update.slot;
        return install_view(std::move(tree), update.view.styles, update.view.offsets, update.view.arguments,
                            update.view.text_editing, step, view_at);
    }

    // Tree, styles and layout travel together when a view is installed.
    struct Snapshot {
        std::unique_ptr<UiTree> tree;
        std::vector<ResolvedStyle> targets;
        std::vector<ResolvedStyle> styles;
        LayoutResult layout;
        ReplayArguments arguments;
        std::optional<LayoutResult> target; // The targets' layout, where a transition can show another.
        std::optional<UiDrawList> unedited; // Its paint without the editing state, where one is shown.
        HitTestInput input() const { return {tree.get(), styles, &layout}; }
        // Focus is revealed where the targets put it, not where a transition shows it on the way.
        HitTestInput accepted() const { return target ? HitTestInput{tree.get(), targets, &*target} : input(); }
    };

    bool open(const std::string& at) {
        if (!closed_) return true;
        errors_.push_back({"closed_session",
                           Severity::error,
                           at,
                           "An earlier step failed after changing the session; open a new session from recording().",
                           {}});
        return false;
    }

    std::unique_ptr<UiTree> create_tree(const UiDocument& document, const std::string& at) {
        auto created = UiTree::create(document, recording_.context);
        if (!created) {
            relocate(errors_, std::move(created.diagnostics), at + "/document");
            return nullptr;
        }
        return std::move(*created.value);
    }

    // Prepare the view with zero scroll offsets, or the requested ones, before installing it. A replacement without
    // requested offsets can then reveal recovered focus.
    bool install_view(std::unique_ptr<UiTree> tree, const std::vector<ResolvedStyle>& styles,
                      const std::optional<std::map<std::string, Point, std::less<>>>& requested,
                      const ReplayArguments& arguments, const std::optional<ReplayTextEditing>& editing,
                      std::optional<std::size_t> step, const std::string& at) {
        std::vector<Point> offsets(tree->size(), Point{});
        if (requested) {
            std::size_t index = 0;
            for (const auto& [id, offset] : *requested) {
                const auto node = tree->find(id);
                if (!node) {
                    errors_.push_back({"target_not_found",
                                       Severity::error,
                                       at + "/offsets/" + std::to_string(index) + "/id",
                                       "Name a node of the replacement document.",
                                       {}});
                    return false;
                }
                offsets[node->index] = offset;
                ++index;
            }
        }
        Snapshot next{std::move(tree), styles, {}, {}, arguments, {}, {}};
        state_.editing = editing;
        auto paint = layout_and_paint(next, offsets, at);
        if (!paint) return false;
        state_.offsets = std::move(offsets);
        current_ = std::move(next);
        return finish_update(std::move(*paint), step, at,
                             step.has_value() && recording_.policy.reveal_focus && !requested);
    }

    // Lays out the new viewport. Under the host reveal policy, focus that was in view, so that revealing it
    // would move nothing, is revealed again before the resize's generation is recorded; focus the user
    // scrolled away from stays where it is.
    bool resize_to(Size viewport, std::size_t step, const std::string& at) {
        bool keep = false;
        if (recording_.policy.reveal_focus && focused_) {
            auto revealed = scroll_into_view(current_.accepted(), *focused_);
            if (!revealed) {
                relocate(errors_, std::move(revealed.diagnostics), at);
                return false;
            }
            keep = revealed.value->empty();
        }
        state_.viewport = viewport;
        return settle(step, at, keep);
    }

    // `direct` names the scroll boxes a wheel moved, which do not ease to their offsets.
    bool settle(std::optional<std::size_t> step, const std::string& at, bool reveal = false,
                std::span<const NodeHandle> direct = {}) {
        auto paint = layout_and_paint(current_, state_.offsets, at, direct);
        return paint && finish_update(std::move(*paint), step, at, reveal);
    }

    std::optional<UiDrawList> layout_and_paint(Snapshot& view, std::span<const Point> offsets, const std::string& at,
                                               std::span<const NodeHandle> direct = {}) {
        const bool clock = recording_.environment.animation == ReplayAnimation::clock;
        const double now = clock ? std::chrono::duration<double>(state_.animation_time).count() : 0;
        auto styles = view.targets;
        if (clock) {
            auto rejected = state_.transitions.update(*view.tree, view.targets, now);
            if (!rejected.empty()) {
                relocate(errors_, std::move(rejected), at);
                return std::nullopt;
            }
            styles = state_.transitions.present(now);
        }
        // The targets' layout validates a replacement that initially shows the old geometry, is what boxes and
        // scroll offsets that transition move toward, and is where focus is revealed meanwhile.
        const auto names = [&](bool TransitionProperties::* field) {
            return clock && std::ranges::any_of(view.targets, [&](const ResolvedStyle& style) {
                       return style.transition && style.transition->properties.*field;
                   });
        };
        const bool moves = names(&TransitionProperties::layout), scrolls = names(&TransitionProperties::scroll);
        std::optional<LayoutResult> accepted;
        if (moves || scrolls || (clock && state_.transitions.geometry_running(now))) {
            auto target = compute_layout({view.tree.get(), view.targets, state_.viewport, &text_, offsets});
            if (!target) {
                relocate(errors_, std::move(target.diagnostics), at);
                return std::nullopt;
            }
            accepted = std::move(*target.value);
        }
        if (!moves) state_.moves.clear();
        if (!scrolls) state_.scrolls.clear();
        std::vector<Diagnostic> rejected;
        if (moves) rejected = state_.moves.update(*view.tree, view.targets, *accepted, now);
        if (scrolls && rejected.empty())
            rejected = state_.scrolls.update(*view.tree, view.targets, *accepted, now, direct);
        if (!rejected.empty()) {
            relocate(errors_, std::move(rejected), at);
            return std::nullopt;
        }
        if (moves) styles = state_.moves.present(styles, now);
        std::vector<Point> shown;
        if (scrolls) {
            shown = state_.scrolls.present(offsets, now);
            offsets = shown;
        }
        auto layout =
            compute_layout({view.tree.get(), styles, state_.viewport, &text_, offsets, options_.explain_layout});
        if (!layout) {
            relocate(errors_, std::move(layout.diagnostics), at);
            return std::nullopt;
        }
        PaintInput input{view.tree.get(), styles, &*layout.value, &text_, now};
        auto paint = clock ? build_paint_list(input, state_.presence) : build_paint_list(input);
        if (!paint) {
            relocate(errors_, std::move(paint.diagnostics), at);
            return std::nullopt;
        }
        std::optional<UiDrawList> unedited;
        if (state_.editing) {
            auto editing = place_editing(*view.tree, styles, *layout.value, now, clock, at);
            if (!editing) return std::nullopt;
            if (!editing->empty()) {
                input.text_editing = *editing;
                auto presence = state_.presence; // The paint above moved the fades to this time already.
                auto edited = clock ? build_paint_list(input, presence) : build_paint_list(input);
                if (!edited) {
                    relocate(errors_, std::move(edited.diagnostics), at);
                    return std::nullopt;
                }
                unedited = std::exchange(*paint.value, std::move(*edited.value));
            }
        }
        view.unedited = std::move(unedited);
        view.layout = std::move(*layout.value);
        view.target = std::move(accepted);
        view.styles = std::move(styles);
        return std::move(paint.value);
    }

    // The declared editing state where this layout puts it; empty where its node is not displayed or is hidden.
    std::optional<std::vector<TextEditingPaint>> place_editing(const UiTree& tree, StyleView styles,
                                                               const LayoutResult& layout, double now, bool clock,
                                                               const std::string& at) {
        const auto& editing = *state_.editing;
        const auto path = at + "/text_editing";
        relocate(errors_, check_text_editing(editing, path), "");
        if (!errors_.empty()) return std::nullopt;
        const auto reject = [&](const char* code, const char* field, const char* message) {
            errors_.push_back({code, Severity::error, path + field, message, {}});
            return std::nullopt;
        };
        const auto handle = tree.find(editing.node);
        if (!handle) return reject("target_not_found", "/node", "Name a node of the current document.");
        const auto& node = *tree.get(*handle);
        if (node.kind != NodeKind::text) return reject("text_editing_node", "/node", "Name a Text node.");
        const auto property = node.properties.find(property_names::text);
        const auto* text = property == node.properties.end() ? nullptr : std::get_if<std::string>(&property->second);
        const std::string_view shown = text ? std::string_view(*text) : std::string_view();
        for (const auto& [field, offset] :
             {std::pair("/caret", editing.caret), std::pair("/begin", editing.begin), std::pair("/end", editing.end)})
            if (offset > shown.size()) return reject("out_of_range", field, "Use a byte offset in the node's text.");
        const auto box = std::ranges::find(layout.boxes, *handle, &LayoutBox::node);
        if (box == layout.boxes.end() || !box->visible) return std::vector<TextEditingPaint>{};
        const auto& style = styles[handle->index];
        auto carets = layout_text_carets(text_, shown, style.text, {box->content_box().size.width});
        if (!carets) {
            relocate(errors_, std::move(carets.diagnostics), path);
            return std::nullopt;
        }
        TextEditingPaint paint{*handle};
        paint.caret_color = editing.caret_color.value_or(style.color);
        paint.selection_color = editing.range_color.value_or(paint.caret_color);
        paint.selection = carets.value->range(editing.begin, editing.end);
        if (editing.composing)
            paint.selection = preedit_underlines(*carets.value, std::min(editing.begin, editing.end),
                                                 std::max(editing.begin, editing.end), editing.clauses);
        bool visible = true;
        if (clock && editing.blink) {
            const auto seconds = [](std::chrono::microseconds time) {
                return std::chrono::duration<double>(time).count();
            };
            const auto& blink = *editing.blink;
            CaretBlink caret(
                {.interval = seconds(blink.interval),
                 .timeout = blink.timeout ? seconds(*blink.timeout) : std::numeric_limits<double>::infinity()});
            caret.restart(seconds(blink.from));
            visible = caret.visible(now);
        }
        if (visible) paint.caret = carets.value->caret(editing.caret);
        return std::vector{std::move(paint)};
    }

    // The installed layout commits the update. Recover focus and retarget stationary pointers before recording it.
    // Revealing recovered focus can require a second layout before publishing the single generation.
    bool finish_update(UiDrawList paint, std::optional<std::size_t> step, const std::string& at, bool reveal) {
        committed_ = true;
        if (!recover_focus(at)) return false;
        if (reveal) {
            const auto scrolled = scroll_to_focus(at);
            if (!scrolled) return false;
            if (*scrolled) {
                auto revealed_paint = layout_and_paint(current_, state_.offsets, at);
                if (!revealed_paint || !recover_focus(at)) return false;
                paint = std::move(*revealed_paint);
            }
        }
        auto refreshed = input_.refresh(current_.input());
        if (!refreshed) {
            relocate(errors_, std::move(refreshed.diagnostics), at);
            return false;
        }
        ReplayGeneration generation{step, {}, std::move(paint)};
        generation.viewport = state_.viewport;
        generation.device_scale = state_.scale;
        generation.animation_time = state_.animation_time;
        generation.host = state_.host;
        generation.boxes.reserve(current_.layout.boxes.size());
        const auto& boxes = current_.layout.boxes;
        const auto& explanations = current_.layout.explanations;
        for (std::size_t i = 0; i < boxes.size(); ++i) {
            const auto& box = boxes[i];
            generation.boxes.push_back({box.node.index, box.parent, box.visual_bounds(), box.border, box.padding,
                                        box.visible, box.clip, box.scroll,
                                        i < explanations.size() ? std::optional(explanations[i]) : std::nullopt});
        }
        return publish_observation(step, at, std::move(generation));
    }

    bool recover_focus(const std::string& at) {
        auto recovered = focus_.refresh(current_.input());
        if (!recovered) {
            relocate(errors_, std::move(recovered.diagnostics), at);
            return false;
        }
        focused_ = recovered.value->focused;
        return true;
    }

    // A new generation is published with its first semantic observation. Focus-only observations
    // refer to the most recently published generation.
    bool publish_observation(std::optional<std::size_t> step, const std::string& at,
                             std::optional<ReplayGeneration> generation = std::nullopt) {
        auto projected = build_semantic_tree({current_.tree.get(), current_.styles, &current_.layout, focused_});
        if (!projected) {
            relocate(errors_, std::move(projected.diagnostics), at);
            return false;
        }
        const auto index = generation ? output_.generations.size() : output_.generations.size() - 1;
        ReplaySemantics semantics{step, index, {}, own_semantic_records(*projected.value)};
        if (focused_) semantics.focused = focused_->index;
        relocate(warnings_, std::move(projected.diagnostics), at);
        if (generation) output_.generations.push_back(std::move(*generation));
        output_.semantics.push_back(std::move(semantics));
        return true;
    }

    // Rejects time running backwards across pointer, scroll, and command steps, which share one stream.
    bool in_order(const InputEvent& event, const std::string& at) {
        if (!state_.input_time || event.timestamp >= *state_.input_time) return true;
        errors_.push_back({"event_order",
                           Severity::error,
                           at + "/timestamp",
                           "Send non-decreasing timestamps across pointer, scroll, and command steps.",
                           {}});
        return false;
    }

    // Routes the scroll against the current snapshot, stores the new offsets, and settles a new generation.
    bool scroll(const InputEvent& event, std::size_t step, const std::string& at) {
        auto invalid = validate(event);
        if (!invalid.empty()) {
            relocate(errors_, std::move(invalid), at);
            return false;
        }
        if (!in_order(event, at)) return false;
        auto routed = route_scroll(current_.input(), std::get<Scroll>(event.data));
        if (!routed) {
            relocate(errors_, std::move(routed.diagnostics), at);
            return false;
        }
        state_.input_time = event.timestamp;
        std::vector<NodeHandle> direct;
        for (const auto& update : routed.value->updates) {
            state_.offsets[update.container.index] = update.offset;
            direct.push_back(update.container);
        }
        return settle(step, at, false, direct);
    }

    bool dispatch(const InputEvent& event, std::size_t step, const std::string& at) {
        if (!in_order(event, at)) return false;
        auto result = input_.dispatch(current_.input(), event);
        if (!result) {
            relocate(errors_, std::move(result.diagnostics), at);
            return false;
        }
        committed_ = true;
        state_.input_time = event.timestamp;
        record(step, result.value->actions);
        // Host press policy: a primary press also focuses its press owner when that owner is focusable.
        // Pointer dispatch itself never moves focus, and a press never reveals.
        const auto* down = std::get_if<PointerDown>(&event.data);
        if (!recording_.policy.press_focus || !down || down->button != PointerButton::primary) return true;
        for (const auto& state : result.value->pointers) {
            if (state.pointer != down->pointer || !state.pressed || state.pressed == focused_) continue;
            auto moved = focus_.focus(current_.input(), *state.pressed);
            if (!moved) {
                if (moved.diagnostics.size() == 1 && moved.diagnostics[0].code == "not_focusable") return true;
                relocate(errors_, std::move(moved.diagnostics), at);
                return false;
            }
            focused_ = moved.value->focused;
            return publish_observation(step, at);
        }
        return true;
    }

    // Moves focus or requests an action through focus dispatch, then observes semantics with the new focus.
    bool command(const InputEvent& event, std::size_t step, const std::string& at) {
        if (!in_order(event, at)) return false;
        auto result = focus_.dispatch(current_.input(), event);
        if (!result) {
            relocate(errors_, std::move(result.diagnostics), at);
            return false;
        }
        committed_ = true;
        state_.input_time = event.timestamp;
        const auto previous = focused_;
        focused_ = result.value->focused;
        record(step, result.value->actions);
        return reveal(previous, step, at);
    }

    // Resolves a fixture-identity target in the current generation; failures are located under the step.
    std::optional<NodeHandle> resolve(const InspectionTarget& target, const std::string& at) {
        auto captured = capture_inspection({current_.tree.get(), current_.styles, &current_.layout, nullptr, focused_});
        if (!captured) {
            relocate(errors_, std::move(captured.diagnostics), at);
            return std::nullopt;
        }
        auto resolved = resolve_target(*captured.value, target);
        if (!resolved) {
            relocate(errors_, std::move(resolved.diagnostics), at);
            return std::nullopt;
        }
        return *resolved.value;
    }

    // Host programmatic focus on a resolved target, observed (and revealed) like a command.
    bool focus_on(const ReplayFocus& step_focus, std::size_t step, const std::string& at) {
        const auto target = resolve(step_focus.target, at);
        if (!target) return false;
        auto result = focus_.focus(current_.input(), *target);
        if (!result) {
            relocate(errors_, std::move(result.diagnostics), at);
            return false;
        }
        committed_ = true;
        const auto previous = focused_;
        focused_ = result.value->focused;
        return reveal(previous, step, at);
    }

    // Semantic invocation on a resolved target; it requests what a pointer activation requests.
    bool invoke(const ReplaySemanticAction& action, std::size_t step, const std::string& at) {
        const auto target = resolve(action.target, at);
        if (!target) return false;
        auto request = request_semantic_action({current_.tree.get(), current_.styles, &current_.layout, focused_},
                                               *target, action.binding);
        if (!request) {
            relocate(errors_, std::move(request.diagnostics), at);
            return false;
        }
        committed_ = true;
        std::vector<ActionRequest> requests{std::move(*request.value)};
        record(step, requests);
        return true;
    }

    // Host reveal policy: focus moved to another node scrolls it into view. Changed offsets settle a new
    // generation, which observes semantics; otherwise the current generation is observed.
    bool reveal(std::optional<NodeHandle> previous, std::size_t step, const std::string& at) {
        if (!recording_.policy.reveal_focus || focused_ == previous) return publish_observation(step, at);
        const auto scrolled = scroll_to_focus(at);
        if (!scrolled) return false;
        return *scrolled ? settle(step, at) : publish_observation(step, at);
    }

    // Returns whether focus required a scroll offset change, or nullopt on rejection.
    std::optional<bool> scroll_to_focus(const std::string& at) {
        if (!focused_) return false;
        auto revealed = scroll_into_view(current_.accepted(), *focused_);
        if (!revealed) {
            relocate(errors_, std::move(revealed.diagnostics), at);
            return std::nullopt;
        }
        for (const auto& update : *revealed.value) state_.offsets[update.container.index] = update.offset;
        return !revealed.value->empty();
    }

    void record(std::size_t step, std::vector<ActionRequest>& requests) {
        for (auto& request : requests) {
            const auto& id = current_.tree->get(request.target)->id;
            CommandArguments arguments;
            if (request.binding == "activate" && id)
                if (const auto found = current_.arguments.find(*id); found != current_.arguments.end())
                    arguments = found->second;
            output_.actions.push_back({step, output_.generations.size() - 1, std::move(request.binding),
                                       std::move(request.action), request.target.index, id, std::move(arguments)});
        }
    }

    ReplayRecording recording_; // Accepted steps only.
    TextShaper& text_;
    ReplayOptions options_;
    // Requested inputs that can change before a step commits.
    struct StepState {
        Size viewport;
        float scale;
        std::chrono::microseconds animation_time{};
        std::vector<ReplayHostSlot> host;
        std::optional<ReplayTextEditing> editing;
        std::vector<Point> offsets; // By node index; reset by reload.
        std::optional<std::chrono::microseconds> input_time;
        StyleTransitions transitions; // Used only under ReplayAnimation::clock.
        LayoutTransitions moves;      // Used only under ReplayAnimation::clock.
        ScrollTransitions scrolls;    // Used only under ReplayAnimation::clock.
        PresenceTransitions presence;
    } state_;
    Snapshot current_;
    PointerDispatcher input_;
    FocusDispatcher focus_;
    std::optional<NodeHandle> focused_; // Current focus in the current tree.
    ReplayOutput output_;
    std::vector<Diagnostic> errors_;   // From the latest call.
    std::vector<Diagnostic> warnings_; // From every accepted step.
    bool committed_ = false;           // The current step has changed the session.
    bool closed_ = false;
};

} // namespace detail

namespace {

std::string format(float value) {
    std::ostringstream out;
    out << value;
    return out.str();
}
std::string format(const Rect& rect) {
    return "(x " + format(rect.origin.x) + ", y " + format(rect.origin.y) + ", w " + format(rect.size.width) + ", h " +
           format(rect.size.height) + ")";
}
std::string format(const Edges& edges) {
    return "(top " + format(edges.top) + ", right " + format(edges.right) + ", bottom " + format(edges.bottom) +
           ", left " + format(edges.left) + ")";
}
std::string format(const ScrollGeometry& scroll) {
    return "(extent " + format(scroll.extent.width) + "x" + format(scroll.extent.height) + ", offset " +
           format(scroll.offset.x) + ", " + format(scroll.offset.y) + ")";
}
std::string format(const CommandValue& value) {
    return std::visit(
        [](const auto& v) -> std::string {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, bool>)
                return v ? "true" : "false";
            else if constexpr (std::is_same_v<T, double>)
                return (std::ostringstream{} << std::setprecision(17) << v).str();
            else if constexpr (std::is_same_v<T, std::string>)
                return "'" + v + "'";
            else if constexpr (std::is_same_v<T, CommandObjectId>)
                return "object '" + v.value + "'";
            else if constexpr (std::is_same_v<T, CommandList>) {
                std::string items;
                for (const auto& item : v.items) items += (items.empty() ? "" : ", ") + format(item);
                return "[" + items + "]";
            } else {
                std::string fields;
                for (const auto& [name, field] : v.fields)
                    fields += (fields.empty() ? "" : ", ") + name + ": " + format(field);
                return "{" + fields + "}";
            }
        },
        value.base());
}
std::string format(const ReplayAction& action) {
    std::string arguments;
    for (const auto& [name, value] : action.arguments)
        arguments += (arguments.empty() ? " with " : ", ") + name + ": " + format(value);
    return action.binding + " '" + action.action + "'" + arguments + " from " +
           (action.id ? "'" + *action.id + "'" : "node") + " #" + std::to_string(action.node) + " at step " +
           std::to_string(action.step) + " (generation " + std::to_string(action.generation) + ")";
}

std::string format(const ReplaySemanticNode& entry) {
    static constexpr const char* roles[] = {
        "root",           "button",      "text",         "separator",     "dialog",
        "list",           "tree",        "list_item",    "tree_item",     "menu",
        "menu_item",      "scrollbar",   "radio_group",  "radio",         "checkbox",
        "switch",         "text_input",  "number_input", "tab_list",      "tab",
        "toolbar",        "combobox",    "listbox",      "option",        "group",
        "color_picker",   "text_editor", "search_input", "image",         "progress_bar",
        "menu_bar",       "status",      "alert",        "status_bar",    "breadcrumb",
        "table",          "data_grid",   "table_row",    "column_header", "cell",
        "grid_cell",      "tree_table",  "paragraph",    "link",          "menu_item_checkbox",
        "menu_item_radio"};
    static_assert(std::size(roles) == std::size_t(SemanticRole::menu_item_radio) + 1, "Every role needs a spelling");
    std::string result = std::string(roles[static_cast<int>(entry.role)]) + " '" + entry.name + "' " +
                         (entry.id ? "'" + *entry.id + "' " : "") + "#" + std::to_string(entry.node);
    if (entry.value) result += ", value '" + *entry.value + "'";
    if (!entry.enabled) result += ", disabled";
    if (entry.focusable) result += ", focusable";
    if (entry.focused) result += ", focused";
    return result + ", " + std::to_string(entry.actions.size()) + " actions";
}
std::string format(std::optional<std::uint32_t> focused) {
    return focused ? "focus on #" + std::to_string(*focused) : "no focus";
}

class Comparison {
public:
    Comparison(std::vector<Diagnostic>& out, float tolerance) : out_(out), tolerance_(tolerance) {}

    void mismatch(std::string path, std::string message) {
        out_.push_back({"replay_mismatch", Severity::error, std::move(path), std::move(message), {}});
    }
    bool count(std::size_t expected, std::size_t actual, const std::string& path, std::string_view noun) {
        if (expected == actual) return true;
        mismatch(path, "Expected " + std::to_string(expected) + " " + std::string(noun) + ", got " +
                           std::to_string(actual) + ".");
        return false;
    }
    bool near(float expected, float actual) const {
        return expected == actual || std::fabs(static_cast<double>(expected) - actual) <= tolerance_;
    }
    bool near(const Rect& expected, const Rect& actual) const {
        return near(expected.origin.x, actual.origin.x) && near(expected.origin.y, actual.origin.y) &&
               near(expected.size.width, actual.size.width) && near(expected.size.height, actual.size.height);
    }
    bool near(const ScrollGeometry& expected, const ScrollGeometry& actual) const {
        return near(expected.extent.width, actual.extent.width) && near(expected.extent.height, actual.extent.height) &&
               near(expected.offset.x, actual.offset.x) && near(expected.offset.y, actual.offset.y);
    }
    bool near(const Edges& expected, const Edges& actual) const {
        return near(expected.top, actual.top) && near(expected.right, actual.right) &&
               near(expected.bottom, actual.bottom) && near(expected.left, actual.left);
    }

    void box(const ReplayBox& expected, const ReplayBox& actual, const std::string& path) {
        if (expected.node != actual.node)
            mismatch(path + "/node",
                     "Expected node #" + std::to_string(expected.node) + ", got #" + std::to_string(actual.node) + ".");
        if (expected.parent != actual.parent) mismatch(path + "/parent", "Box parent index differs.");
        if (!near(expected.border_box, actual.border_box))
            mismatch(path + "/border_box",
                     "Expected " + format(expected.border_box) + ", got " + format(actual.border_box) + ".");
        if (!near(expected.border, actual.border))
            mismatch(path + "/border", "Expected " + format(expected.border) + ", got " + format(actual.border) + ".");
        if (!near(expected.padding, actual.padding))
            mismatch(path + "/padding",
                     "Expected " + format(expected.padding) + ", got " + format(actual.padding) + ".");
        if (expected.visible != actual.visible)
            mismatch(path + "/visible", expected.visible ? "Expected a visible box." : "Expected a hidden box.");
        if (expected.clip.has_value() != actual.clip.has_value())
            mismatch(path + "/clip", expected.clip ? "Expected a clipped box." : "Expected an unclipped box.");
        else if (expected.clip && !near(*expected.clip, *actual.clip))
            mismatch(path + "/clip", "Expected " + format(*expected.clip) + ", got " + format(*actual.clip) + ".");
        if (expected.scroll.has_value() != actual.scroll.has_value())
            mismatch(path + "/scroll",
                     expected.scroll ? "Expected a scroll box." : "Expected a box without scrolling.");
        else if (expected.scroll && !near(*expected.scroll, *actual.scroll))
            mismatch(path + "/scroll",
                     "Expected " + format(*expected.scroll) + ", got " + format(*actual.scroll) + ".");
    }

    void generation(const ReplayGeneration& expected, const ReplayGeneration& actual, const std::string& path) {
        if (expected.step != actual.step) mismatch(path + "/step", "Generation was produced by a different step.");
        if (expected.viewport != actual.viewport) mismatch(path + "/viewport", "Logical viewport differs.");
        if (expected.device_scale != actual.device_scale) mismatch(path + "/device_scale", "Device scale differs.");
        if (expected.animation_time != actual.animation_time)
            mismatch(path + "/animation_time", "Animation-clock observation differs.");
        if (expected.host != actual.host) mismatch(path + "/host", "Declared host state/readiness differs.");
        const auto boxes = path + "/boxes";
        count(expected.boxes.size(), actual.boxes.size(), boxes, "boxes");
        for (std::size_t i = 0; i < std::min(expected.boxes.size(), actual.boxes.size()); ++i)
            box(expected.boxes[i], actual.boxes[i], boxes + "/" + std::to_string(i));
        const auto commands = path + "/paint/commands";
        const auto& want = expected.paint.commands;
        const auto& got = actual.paint.commands;
        count(want.size(), got.size(), commands, "paint commands");
        for (std::size_t i = 0; i < std::min(want.size(), got.size()); ++i) {
            if (want[i] != got[i])
                mismatch(commands + "/" + std::to_string(i), "Paint command differs from the expected owned value.");
        }
    }

    void semantics(const ReplaySemantics& expected, const ReplaySemantics& actual, const std::string& path) {
        if (expected.step != actual.step) mismatch(path + "/step", "Semantics were observed at a different step.");
        if (expected.generation != actual.generation)
            mismatch(path + "/generation", "Semantics were observed in a different generation.");
        if (expected.focused != actual.focused)
            mismatch(path + "/focused",
                     "Expected " + format(expected.focused) + ", got " + format(actual.focused) + ".");
        const auto nodes = path + "/nodes";
        count(expected.nodes.size(), actual.nodes.size(), nodes, "semantic entries");
        for (std::size_t i = 0; i < std::min(expected.nodes.size(), actual.nodes.size()); ++i) {
            if (expected.nodes[i] != actual.nodes[i])
                mismatch(nodes + "/" + std::to_string(i),
                         "Expected " + format(expected.nodes[i]) + ", got " + format(actual.nodes[i]) + ".");
        }
    }

private:
    std::vector<Diagnostic>& out_;
    float tolerance_;
};

} // namespace

namespace {

bool ascii_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool ascii_alnum(char c) { return ascii_alpha(c) || (c >= '0' && c <= '9'); }

// Hyphen-separated subtags of 1-8 ASCII letters/digits; the first has 2-8 letters. No canonicalization.
bool locale_syntax(std::string_view locale) {
    if (locale.empty() || locale.size() > 64) return false;
    bool first = true;
    for (std::size_t begin = 0; begin <= locale.size();) {
        auto end = locale.find('-', begin);
        if (end == std::string_view::npos) end = locale.size();
        const auto subtag = locale.substr(begin, end - begin);
        if (subtag.empty() || subtag.size() > 8) return false;
        for (const auto c : subtag)
            if (first ? !ascii_alpha(c) : !ascii_alnum(c)) return false;
        if (first && subtag.size() < 2) return false;
        first = false;
        begin = end + 1;
    }
    return true;
}

void check_text(const ReplayText& text, detail::Checker& check) {
    check.enumeration(text.kind, ReplayText::Kind::font_profile, "/environment/text/kind");
    if (text.kind == ReplayText::Kind::placeholder) {
        if (!text.id.empty() || !text.sha256.empty())
            check.error("invalid_text_service", "/environment/text",
                        "Placeholder text declares no font profile; clear id and sha256.");
        return;
    }
    if (text.kind != ReplayText::Kind::font_profile) return;
    if (!detail::valid_utf8(text.id))
        check.error("invalid_utf8", "/environment/text/id", "Use valid UTF-8.");
    else if (text.id.empty() || text.id.size() > 256 ||
             std::any_of(text.id.begin(), text.id.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
        check.error("invalid_identifier", "/environment/text/id",
                    "Use 1-256 UTF-8 bytes without ASCII controls for the font profile identity.");
    if (text.sha256.size() != 64 || !std::all_of(text.sha256.begin(), text.sha256.end(), [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        }))
        check.error("invalid_digest", "/environment/text/sha256",
                    "Use the 64 lowercase hexadecimal digits of the profile's SHA-256.");
}

} // namespace

namespace detail {

std::vector<Diagnostic> check_recording(const ReplayRecording& recording) {
    std::vector<Diagnostic> errors;
    Checker check(errors);
    if (recording.version != replay_version && recording.version != replay_host_version)
        check.error("unsupported_version", "/version", "Use replay version 1 or 2; re-record explicitly.");
    if (recording.steps.size() > max_replay_steps)
        check.error("out_of_range", "/steps", "Use at most " + std::to_string(max_replay_steps) + " replay steps.");
    check.positive(recording.environment.scale, "/environment/scale");
    if (!locale_syntax(recording.environment.locale))
        check.error("invalid_locale", "/environment/locale",
                    "Use hyphen-separated subtags of 1-8 ASCII letters or digits, starting with 2-8 letters, "
                    "e.g. 'und' or 'ja-JP'.");
    check_text(recording.environment.text, check);
    check.enumeration(recording.environment.animation, ReplayAnimation::clock, "/environment/animation");
    if (recording.version == replay_version && !recording.environment.host.empty())
        check.error("unsupported_event", "/environment/host", "Host slots require Replay version 2.");
    if (recording.environment.host.size() > max_replay_host_slots)
        check.error("out_of_range", "/environment/host", "Declare at most 64 host slots.");
    std::vector<std::string> names;
    for (std::size_t i = 0; i < recording.environment.host.size(); ++i) {
        const auto& slot = recording.environment.host[i];
        const auto at = "/environment/host/" + std::to_string(i);
        relocate(errors, check_host_slot(slot, at), "");
        if (slot.request != 0 || slot.readiness != ReplayReadiness::idle)
            check.error("invalid_transition", at, "Initial slots must be idle with request zero.");
        if (std::find(names.begin(), names.end(), slot.id) != names.end())
            check.error("duplicate_state", at + "/id", "Declare each host slot once.");
        names.push_back(slot.id);
    }
    return errors;
}

std::vector<Diagnostic> check_host_slot(const ReplayHostSlot& slot, const std::string& path) {
    std::vector<Diagnostic> errors;
    Checker check(errors);
    const auto identifier = [&](const std::string& value, const char* field) {
        if (!valid_utf8(value))
            check.error("invalid_utf8", path + field, "Use valid UTF-8.");
        else if (value.empty() || value.size() > 256 ||
                 std::any_of(value.begin(), value.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
            check.error("invalid_identifier", path + field, "Use 1-256 UTF-8 bytes without ASCII controls.");
    };
    identifier(slot.id, "/id");
    identifier(slot.owner, "/owner");
    check.enumeration(slot.readiness, ReplayReadiness::cancelled, path + "/readiness");
    return errors;
}

std::vector<Diagnostic> check_text_editing(const ReplayTextEditing& editing, const std::string& path) {
    std::vector<Diagnostic> errors;
    Checker check(errors);
    if (!valid_utf8(editing.node))
        check.error("invalid_utf8", path + "/node", "Use valid UTF-8.");
    else if (editing.node.empty() ||
             std::ranges::any_of(editing.node, [](unsigned char c) { return c < 0x20 || c == 0x7f; }))
        check.error("invalid_identifier", path + "/node", "Use a nonempty author ID without ASCII controls.");
    if (!editing.clauses.empty() &&
        (!editing.composing ||
         !divides_preedit(editing.clauses, std::min(editing.begin, editing.end), std::max(editing.begin, editing.end))))
        check.error("invalid_clauses", path + "/clauses",
                    "Divide the whole range of a preedit, in order and without gaps, with at most one target.");
    if (editing.caret_color) check.color(*editing.caret_color, path + "/caret_color");
    if (editing.range_color) check.color(*editing.range_color, path + "/range_color");
    if (editing.blink) {
        const auto time = [&](std::chrono::microseconds value, std::int64_t least, const char* field) {
            if (value.count() < least || value.count() > 9007199254740991LL)
                check.error("out_of_range", path + "/blink" + field,
                            "Use microseconds up to 2^53 - 1: nonnegative `from`, positive `interval` and `timeout`.");
        };
        time(editing.blink->from, 0, "/from");
        time(editing.blink->interval, 1, "/interval");
        if (editing.blink->timeout) time(*editing.blink->timeout, 1, "/timeout");
    }
    return errors;
}

} // namespace detail

using detail::check_recording;

Result<ReplayOutput> play_replay(const ReplayRecording& recording, TextShaper& text, ReplayOptions options) {
    auto errors = check_recording(recording);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    detail::ReplayPlayer player(recording, text, options);
    if (!player.run()) return {std::nullopt, player.take_errors()};
    return {player.take_output(), player.take_warnings()};
}

Result<ReplaySession> ReplaySession::open(ReplayRecording recording, TextShaper& text) {
    auto errors = check_recording(recording);
    if (!errors.empty()) return {std::nullopt, std::move(errors)};
    auto player = std::make_unique<detail::ReplayPlayer>(std::move(recording), text);
    if (!player->run()) return {std::nullopt, player->take_errors()};
    auto warnings = player->warnings();
    return {ReplaySession(std::move(player)), std::move(warnings)};
}

ReplaySession::ReplaySession(std::unique_ptr<detail::ReplayPlayer> player) : player_(std::move(player)) {}
ReplaySession::ReplaySession(ReplaySession&&) noexcept = default;
ReplaySession& ReplaySession::operator=(ReplaySession&&) noexcept = default;
ReplaySession::~ReplaySession() = default;

Result<std::size_t> ReplaySession::apply(ReplayStep step) {
    const auto warnings = player_->warnings().size();
    if (!player_->apply(std::move(step))) return {std::nullopt, player_->take_errors()};
    const auto& all = player_->warnings();
    return {player_->recording().steps.size() - 1,
            std::vector<Diagnostic>(all.begin() + static_cast<std::ptrdiff_t>(warnings), all.end())};
}

Result<std::size_t> ReplaySession::focus(NodeHandle target) {
    auto resolved = player_->target(target);
    if (!resolved) return {std::nullopt, player_->take_errors()};
    return apply(ReplayFocus{std::move(*resolved)});
}

Result<std::size_t> ReplaySession::invoke(NodeHandle target, std::string binding) {
    auto resolved = player_->target(target);
    if (!resolved) return {std::nullopt, player_->take_errors()};
    return apply(ReplaySemanticAction{std::move(*resolved), std::move(binding)});
}

Result<InspectionSnapshot> ReplaySession::capture(const DocumentSourceMap* sources) const {
    return player_->capture(sources);
}

bool ReplaySession::closed() const noexcept { return player_->closed(); }
const ReplayRecording& ReplaySession::recording() const noexcept { return player_->recording(); }
const ReplayOutput& ReplaySession::output() const noexcept { return player_->output(); }
const std::optional<ReplayTextEditing>& ReplaySession::text_editing() const noexcept { return player_->text_editing(); }
const UiDrawList& ReplaySession::paint_without_editing() const noexcept { return player_->paint_without_editing(); }

std::vector<Diagnostic> compare_replay(const ReplayOutput& expected, const ReplayOutput& actual,
                                       float geometry_tolerance) {
    std::vector<Diagnostic> errors;
    detail::Checker(errors).non_negative(geometry_tolerance, "/geometry_tolerance");
    if (!errors.empty()) return errors;
    Comparison compare(errors, geometry_tolerance);
    compare.count(expected.generations.size(), actual.generations.size(), "/generations", "generations");
    for (std::size_t i = 0; i < std::min(expected.generations.size(), actual.generations.size()); ++i)
        compare.generation(expected.generations[i], actual.generations[i], "/generations/" + std::to_string(i));
    compare.count(expected.semantics.size(), actual.semantics.size(), "/semantics", "semantic observations");
    for (std::size_t i = 0; i < std::min(expected.semantics.size(), actual.semantics.size()); ++i)
        compare.semantics(expected.semantics[i], actual.semantics[i], "/semantics/" + std::to_string(i));
    compare.count(expected.actions.size(), actual.actions.size(), "/actions", "action requests");
    for (std::size_t i = 0; i < std::min(expected.actions.size(), actual.actions.size()); ++i) {
        if (expected.actions[i] != actual.actions[i])
            compare.mismatch("/actions/" + std::to_string(i),
                             "Expected " + format(expected.actions[i]) + ", got " + format(actual.actions[i]) + ".");
    }
    return errors;
}

} // namespace kumihimo
