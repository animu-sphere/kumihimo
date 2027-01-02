#pragma once

#include <kumihimo/ui/authoring.hpp>
#include <kumihimo/ui/scope.hpp>
#include <kumihimo/ui/view_source.hpp>
#include <kumihimo/commands/execution.hpp>
#include <kumihimo/input/collection_drag.hpp>
#include <kumihimo/input/dock_drag.hpp>
#include <kumihimo/input/drag_drop.hpp>
#include <kumihimo/input/focus.hpp>
#include <kumihimo/input/modal.hpp>
#include <kumihimo/input/number_drag.hpp>
#include <kumihimo/input/pointer.hpp>
#include <kumihimo/input/popup.hpp>
#include <kumihimo/input/scrollbar.hpp>
#include <kumihimo/input/split_pane.hpp>
#include <kumihimo/input/caret_blink.hpp>
#include <kumihimo/input/text_history.hpp>
#include <kumihimo/input/text_pointer.hpp>
#include <kumihimo/inspection/inspection.hpp>
#include <kumihimo/inspection/profiling.hpp>
#include <kumihimo/layout/layout_box.hpp>
#include <kumihimo/render/paint.hpp>
#include <kumihimo/replay/replay.hpp>
#include <kumihimo/style/shader_parameters.hpp>
#include <kumihimo/style/style_transitions.hpp>
#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <span>
#include <memory>
#include <type_traits>

namespace kumihimo::detail {
class ValidatedLayout;
struct PaintPass;
struct PriorPaint;
struct PriorLayout;
} // namespace kumihimo::detail

namespace kumihimo::authoring {

class Change;
// What a pointer scrub over a NumberInput or VectorInput component requests: the field's draft text when the scrub
// started and the whole steps from it. Escape or Cancel during the scrub requests 0 steps, the start again.
struct Scrub {
    std::string origin;
    int steps = 0;
    bool operator==(const Scrub&) const = default;
};
// What a key or step part of a NumberInput or VectorInput component requests of the field's draft: Enter applies
// it, Escape reverts it to the accepted value, and Up, Down and a press on the decrease or increase part step it by
// `steps`, one down or up.
struct NumberAdjust {
    enum class Kind { apply, revert, step };
    Kind kind = Kind::step;
    int steps = 0;
    bool operator==(const NumberAdjust&) const = default;
};
// A typed drag between nodes in progress, as the runtime stages it on DragDropRoute::drag: the dragged source, the
// pointer for a DragPreview, the accepting target under it and every target a drop could reach, as
// DragDropDispatcher reports them.
struct TypedDrag {
    DragSource source;
    Point position;
    std::optional<DragOver> target;
    std::vector<DragOver> targets;
    bool operator==(const TypedDrag&) const = default;
};
// Typed drag and drop between the nodes of a scope, which Runtime::drag_drop routes. The scope names the sources and
// targets each presentation offers, read for every presentation like a command's state; the runtime stages the drag
// in progress on `drag`, a state it made, and a drop over the target that state holds requests `command` with the
// arguments `arguments` makes from the drag.
struct DragDropRoute {
    Value<DragDropScope> scope;
    Signal<std::optional<TypedDrag>> drag;
    std::string command;
    std::function<CommandArguments(const TypedDrag&)> arguments;
};
namespace detail {
// The rules Runtime::validate and Runtime::on_accept registered for one state, under its reactive path.
struct StateRules {
    std::vector<std::function<void(void* value, Change&)>> validate; // Each takes a T* to the staged value.
    std::vector<std::function<void()>> accepted;                     // Each reads the accepted state itself.
};
using StateRuleMap = std::map<std::string, StateRules, std::less<>>;
// A DragDropRoute with the scope one presentation read from it, which passed validation. Presentations share it until
// its value changes.
struct DropRouting {
    const DragDropRoute* route = nullptr;
    std::shared_ptr<const DragDropScope> scope;
};
} // namespace detail

// What one command or host update proposes. set() stages a UI observation: the runtime writes every staged
// value in one batch, prepares the replacement presentation and writes the earlier values back if that
// fails. Work given to on_accept runs in order only after the replacement is accepted, so application data
// changes together with the presented UI. Nothing here runs during a core traversal.
class Change final {
public:
    const CommandArguments& arguments() const noexcept { return arguments_; } // Empty for host updates.
    CommandSource source() const noexcept { return source_; }
    // The modifiers held with the pointer, wheel, key or Activate event whose dispatch requested this command, such as
    // the release over a list's row; selection_gesture() turns them into what the row does to a multiple selection.
    // None for other requests, such as an agent's or the host's activate() and invoke().
    Modifiers modifiers() const noexcept { return modifiers_; }
    // The edited state of the text field whose key or text input requested this command, which the runtime made
    // with edit_text from the field's presented state; null for other requests, such as a press on the field.
    // Set it on the field's state to accept the edit.
    const TextEditState* edited() const noexcept { return edited_ ? &*edited_ : nullptr; }
    // The stop a Slider drag or key requested, within the Slider's range; absent for other requests, such as
    // Activate on the Slider. Set it on the Slider's value to accept it.
    std::optional<int> value() const noexcept { return value_; }
    // The first-pane size a SplitPane drag or key requested, within the pane minima, or the width a table's column
    // handle did; absent for other requests. Set it on the size the SplitPane is composed from to accept it.
    std::optional<float> size() const noexcept { return size_; }
    // The color a ColorPicker's area or hue strip requested by pointer or key, within the picker's ranges; absent for
    // other requests, such as Activate on the area. Set it on the picker's color to accept it.
    std::optional<HsvColor> color() const noexcept { return color_; }
    // The option key a SearchableComboBox's Up/Down or hover requested to make active, one of its shown enabled
    // options; absent for other requests. Set it as the field's active option to accept it.
    const std::string* active() const noexcept { return active_ ? &*active_ : nullptr; }
    // The key of the ComboBox option whose choice requested this command, by input or semantic activation; absent for
    // other requests. Set it as the ComboBox's selected key to accept it.
    const std::string* chosen() const noexcept { return chosen_ ? &*chosen_ : nullptr; }
    // The root-logical position a ContextMenu was asked to open at, by a secondary press on its target or Shift+F10
    // on a focused control within it; absent for other requests. Set it as the menu's position to accept it.
    std::optional<Point> position() const noexcept { return position_; }
    // The scrub a pointer drag over a NumberInput or VectorInput component requested; absent for other requests.
    // Parse the origin with the field's range and step from it, then set the value and its text to accept it;
    // failing the change, such as for an origin that is not a number, ends the scrub.
    const Scrub* scrub() const noexcept { return scrub_ ? &*scrub_ : nullptr; }
    // What a key or step part of a NumberInput or VectorInput component requested; absent for other requests, such
    // as its edits. Parse the draft with the field's range, step or revert it, then set the value and its text to
    // accept it; failing the change, such as for a draft that is not a number, keeps the draft as typed.
    std::optional<NumberAdjust> adjust() const noexcept { return adjust_; }
    // The author ID of the control whose input or semantic activation requested this command, such as the
    // SplitPane handle of several that share one action; empty for node-free requests, host updates and controls
    // without an author ID.
    const std::string& control() const noexcept { return control_; }
    // A state with rules from Runtime::validate has them check the value first, in registration order: they can
    // change it or fail the change. A set of the same state inside its own check stages without checking again.
    template<class T> void set(const Signal<T>& signal, T value) {
        if (rules_ && !rules_->empty()) {
            auto path = signal.path();
            if (const auto found = rules_->find(path); found != rules_->end()) {
                if (std::find(checking_.begin(), checking_.end(), path) == checking_.end()) {
                    checking_.push_back(path);
                    for (const auto& check : found->second.validate) check(&value, *this);
                    checking_.pop_back();
                }
                if (std::find(staged_.begin(), staged_.end(), path) == staged_.end()) staged_.push_back(path);
            }
        }
        writes_.push_back({[signal, value] { (void)signal.write(value); },
                           [signal, earlier = signal.read()] { (void)signal.write(earlier); }});
    }
    void on_accept(std::function<void()> work) { accepted_.push_back(std::move(work)); }
    // Requests the offset of the scroll box with this author ID. Layout clamps it; the change fails with
    // runtime_scroll_target when the replacement has no scroll box with that ID. A change that requests an
    // offset does not reveal focus. A virtual collection goes to that offset in the rows the change leaves it with,
    // whichever of them it showed before. A scrollbar drag or key requests its target's offset before its command
    // runs, so the command accepts it by doing nothing.
    void scroll(std::string author_id, Point offset) {
        placed_.insert(author_id);
        scrolls_[std::move(author_id)] = offset;
    }
    // Moves the FloatingPanel with this author ID so that its top-left corner is there in the window, as a person
    // dragging it does; nullopt returns it to where its offsets put it. The panel need not be open or composed, so a
    // host can bring back a place it saved. Layout keeps the panel inside the window without forgetting the place.
    void place_panel(std::string author_id, std::optional<Point> position) {
        if (position && !(std::isfinite(position->x) && std::isfinite(position->y)))
            return fail("runtime_panel_position", "Supply a finite position for panel '" + author_id + "'.");
        panels_[std::move(author_id)] = position;
    }
    // Focuses the control with this author ID in the replacement, for example a Dropdown's trigger when its
    // choices close; a command replacement then scrolls it into view unless the change also requests an offset.
    // The change fails with runtime_focus_target
    // when the replacement has no control with that ID that can take focus.
    void focus(std::string author_id) { focus_ = std::move(author_id); }
    // Scrolls the control with this author ID into view in the replacement without focusing it, such as the
    // active row of a list whose search box keeps focus; it is revealed after focus is. The change fails with
    // runtime_reveal_target when the replacement has no element with that ID.
    void reveal(std::string author_id) { reveal_.push_back(std::move(author_id)); }
    // Brings an item of the virtual collection with this author ID into view in the replacement, whether or not it is realized
    // now, so the same change can focus a control in it. The change fails with runtime_virtual_target when the
    // replacement has no such grid or item.
    void reveal_item(std::string grid, std::string key) { items_[std::move(grid)] = std::move(key); }
    // Brings a column of the table with this author ID and virtual columns into view in the replacement, whether or not it is
    // realized now; with reveal_item, one of its cells. The change fails with runtime_virtual_target when the
    // replacement has no such table or column.
    void reveal_column(std::string table, std::string key) { columns_[std::move(table)] = std::move(key); }
    // Resumes following the end of the virtual collection with this author ID, which `follow_end` does until
    // the user scrolls away.
    void follow_end(std::string grid) { items_[std::move(grid)] = std::nullopt; }
    // Resolves the replacement and every later presentation with this sheet or theme, for example when an
    // Appearance command switches the application's look. The runtime keeps its own copy once the replacement
    // is accepted; if a stage rejects it, the runtime keeps the sheet and theme it had.
    void sheet(StyleSheet sheet) { sheet_ = std::move(sheet); }
    void theme(Theme theme) { theme_ = std::move(theme); }
    // Checks the replacement and every later presentation against these shader declarations, for example after
    // the host reloaded shader artifacts. As with a sheet, a rejected replacement keeps the declarations it had.
    void shaders(ShaderCatalog shaders) { shaders_ = std::move(shaders); }
    // Resolves the replacement and every later presentation with this motion preference, for example when the
    // platform's setting changes while the application runs. A rejected replacement keeps the preference it had.
    void motion(Motion motion) { motion_ = motion; }
    // Rejects the whole change: nothing staged is written and no accepted work runs. A command reports an
    // error outcome with this diagnostic.
    void fail(std::string code, std::string message) {
        failure_ = Diagnostic{std::move(code), Severity::error, {}, std::move(message)};
    }

private:
    struct Write {
        std::function<void()> apply, restore;
    };
    // Whether it sets states and asks for nothing else of the replacement.
    bool only_writes() const {
        return !writes_.empty() && scrolls_.empty() && !focus_ && reveal_.empty() && items_.empty() &&
               columns_.empty() && panels_.empty() && !sheet_ && !theme_ && !shaders_ && !motion_;
    }
    CommandArguments arguments_;
    CommandSource source_ = CommandSource::agent;
    Modifiers modifiers_;
    std::vector<Write> writes_;
    std::vector<std::function<void()>> accepted_;
    std::map<std::string, Point> scrolls_;
    std::set<std::string> placed_; // Those scroll() moves; input moves the others from what they show.
    std::set<std::string> direct_; // Scroll boxes a wheel or a dragged thumb moves, which do not ease.
    std::optional<std::string> focus_;
    std::vector<std::string> reveal_;
    std::map<std::string, std::optional<std::string>> items_; // By virtual collection: the item to reveal, or its end.
    std::map<std::string, std::string> columns_;              // By table with virtual columns: the column to reveal.
    std::map<std::string, std::optional<Point>> panels_;      // By FloatingPanel: where it goes.
    std::string control_;
    std::optional<StyleSheet> sheet_;
    std::optional<Theme> theme_;
    std::optional<ShaderCatalog> shaders_;
    std::optional<Motion> motion_;
    std::optional<TextEditState> edited_;
    std::optional<int> value_;
    std::optional<float> size_;
    std::optional<Scrub> scrub_;
    std::optional<NumberAdjust> adjust_;
    std::optional<HsvColor> color_;
    std::optional<std::string> active_;
    std::optional<std::string> chosen_;
    std::optional<Point> position_;
    std::optional<Diagnostic> failure_;
    const detail::StateRuleMap* rules_ = nullptr; // The runtime's state rules while its work runs.
    std::vector<std::string> staged_;   // Paths of states with rules this change staged, in first-staged order.
    std::vector<std::string> checking_; // Paths of states whose checks are running.
    friend class Runtime;
};

// One application command: its descriptor, the action names that request it, its state and what it does.
// The command's ID is always one of its action names.
class Command final {
public:
    Command(std::string id, std::string label);
    Command& description(std::string);
    Command& category(std::string);
    Command& action(std::string); // Another action name that requests this command.
    // A typed parameter, in order. Requests are validated against the parameters before the command runs, and
    // Change::arguments() holds the validated values with their defaults; an object_id parameter accepts only the
    // IDs Runtime::objects publishes.
    Command& parameter(CommandParameter);
    // Read after each composition settles; a disabled command disables the controls that request it.
    Command& enabled(Value<bool>);
    Command& checked(Value<bool>);
    // Why the command is disabled, which discovery reports with it, such as a palette's detail line; read with
    // enabled().
    Command& reason(Value<std::string>);
    Command& run(std::function<void(Change&)>);

private:
    CommandDescriptor descriptor_;
    std::vector<std::string> actions_;
    Value<bool> enabled_ = true, checked_ = false;
    Value<std::string> reason_ = std::string();
    std::function<void(Change&)> run_;
    friend class Runtime;
};

// Borrowed services and the first viewport. The text service outlives the runtime; the sheet and theme outlive
// it or the accepted change that replaces them, and stay unchanged until then.
// The platform clipboard's plain text, as the host supplies it in UTF-8. A read returns the text or why it could
// not; a write returns why it could not, or nothing. Either may run host work that calls the runtime, such as input
// of its own; the shortcut then edits only while the same field keeps focus with the state it read, and otherwise
// reports stale_clipboard_target.
struct RuntimeClipboard {
    std::function<Result<std::string>()> read;
    std::function<std::vector<Diagnostic>(std::string_view)> write;
};

// How the runtime paints the caret and the selection of the focused text field. While a composition is open, its
// preedit is underlined in the caret's color instead of a selection, its clauses one by one (preedit_underlines).
struct TextEditingLook {
    std::optional<Color> caret; // The color of the field's text when absent, so it follows the theme.
    Color selection{.2f, .4f, .85f, .3f};
    CaretBlinkOptions blink; // On the clock advance() supplies; without it the caret stays shown.
};

struct RuntimeOptions {
    Size viewport;
    TextShaper* text = nullptr;        // Required.
    const StyleSheet* sheet = nullptr; // Optional; none is an empty sheet.
    const Theme* theme = nullptr;      // Optional.
    // Optional. The declarations of the shaders the host's renderer registers. Every presentation's resolved shader
    // requests are checked against them as a backend binds them, so an unknown name, a missing value or a value of
    // the wrong kind rejects the presentation at the element that requests it, before the renderer sees its paint.
    // Requests for shaders it does not declare are not checked: a backend without them paints the fallback.
    const ShaderCatalog* shaders = nullptr;
    CommandMode mode = CommandMode::production;
    RuntimeClipboard clipboard; // Optional; without it Control+C, X and V in a text field report clipboard_unavailable.
    // Optional. Adds what the host's own input routing shows to the interaction state that styles resolve for, such
    // as the rows a drag the host routes could drop on, or a control its capture holds active. It runs for every
    // presentation the runtime prepares or restyles, with that presentation's tree, after the runtime's own hover,
    // press and focus; it must not call back into the runtime. A host whose marks change asks for a replacement,
    // such as with update().
    std::function<void(const UiTree&, InteractionState&)> marks;
    // Optional. Prepares the host's resources for a paint list before the runtime accepts it, such as a glyph atlas,
    // and returns why it cannot; any diagnostic rejects that replacement, restyle or repaint as a failed stage would.
    // It must not call back into the runtime.
    std::function<std::vector<Diagnostic>(const UiDrawList&)> prepare;
    // Eases what styles declare on the clock advance() supplies: the fields a `transition` names, geometry and
    // transform among them, boxes whose transition names `layout`, and the enter and exit fades of `child_presence`.
    // Scroll boxes whose transition names `scroll` ease to the offsets a Change, a focus reveal or a scrollbar key
    // requests, and follow a wheel or a dragged thumb at once.
    // A presentation whose target changes starts from what was shown at the last advanced time. Frame, input,
    // inspection and presentation() follow what is shown; scroll() and focus reveal use the targets. A child that
    // left takes no input while it fades. Off by default, for hosts that ease the presented styles themselves.
    bool transitions = false;
    // The motion preference styles resolve with, as the host reads it from the platform. It limits the transitions
    // and enter and exit fades of the presented styles, so the runtime's own easing, a host that eases
    // presentation()'s styles and recordings all follow it. Procedural fills, custom shapes and shader parameter
    // animation follow the time advance() supplies as before. Change::motion replaces it.
    Motion motion = Motion::full;
    // Optional and host-owned. Records each call that can change the presentation (mount, reload, dispatch, ime,
    // activate, invoke, update, resize, advance and bind_external_textures) as one frame: accepted when it accepted a presentation, with
    // that presentation's generation and node count, unchanged, or rejected. The frame times the document update,
    // command handlers, style, layout, semantics, paint and render preparation stages and counts commands, layout
    // passes, semantic entries and paint commands. A host that opens a frame around runtime calls, such as to
    // declare its frame or time its own stages, records them in that frame. It must outlive the runtime.
    FrameProfiler* profiler = nullptr;
    // Declares that a mounted composition function reads nothing that can change but this runtime: its states and
    // computed values, and what it reports, such as scroll() and virtual_layout(). update() then leaves the presentation alone when every
    // state it sets has that value already, as it always does for a mounted Element or a LoadedView without host elements. A function that
    // also reads the host's own data, as a LoadedView::element function may, must leave this off, or such an update would not show that data's change.
    bool composes_from_state = false;
    // How soon after a press a second one in a text field is a double click, which selects a word, by the timestamps
    // of the events. A host passes the platform's setting, such as GetDoubleClickTime; zero turns double clicks off.
    std::chrono::microseconds double_click_time = TextPointerDispatcher::default_double_click_time;
    // Paints the focused text field's caret and selection in frame(), for a host that does not paint them itself. They
    // are no part of the presentation: recordings, snapshots, inspection, frame_without() and the paint that `prepare`
    // is given leave them out. Off by default.
    std::optional<TextEditingLook> text_editing;
    // Keeps undo and redo steps of each text field's accepted edits. Control+Z, and Control+Y or Control+Shift+Z, in a
    // focused field then request the earlier or later text through its command, as Change::edited(). Without such a
    // step the key is not consumed, so a host's own history takes it next. Off for a host that records text in its own.
    bool text_undo = true;
};

// The accepted presentation's stages, for a host that routes some input with dispatchers of its own, which the
// runtime does not route yet, or that paints its own frames from them, such as with eased styles. Valid until the
// next call that changes the presentation.
struct RuntimePresentation {
    const UiTree& tree;
    StyleView styles;
    const LayoutResult& layout;
    const CommandSnapshot& commands;
    std::optional<NodeHandle> focused;
    HitTestInput hit() const { return {&tree, styles, &layout}; }
    SemanticInput semantic() const { return {&tree, styles, &layout, focused}; }
};

struct RuntimeUpdate {
    // Commands that ran, in request order, including failed ones and those that load rows of a virtual collection.
    std::vector<CommandExecution> executions;
    // Whether a new presentation was accepted: a replacement, or the same tree restyled because hover, a press
    // or focus changed which interaction rules match.
    bool replaced = false;
    // Whether a control took the input: a focused text field, Slider, SplitPane handle or scrollbar thumb, or
    // a captured drag. Route a key nothing took, such as Tab, Enter in a single-line field or a shortcut, as
    // logical or command input.
    bool consumed = false;
    // From dispatch(): whether the input belongs to this UI, so a host that shares its input with a game world or a 3D
    // viewport offers it here first and gives them only what is unclaimed. Everything consumed is claimed, and:
    // - everything while a Modal is open;
    // - a press or wheel over anything that takes pointer hits, disabled controls included, and a pointer moving over
    //   it. Props::pointer_through leaves a box that only places others out;
    // - the moves and the release of a claimed press, wherever they are. Those of an unclaimed press stay unclaimed,
    //   whatever they cross or opens meanwhile, so a drag that began in the world ends there;
    // - focus movement and Activate while a control has focus or takes it, Cancel that requested a command, and keys
    //   and text while a text field has focus.
    // `consumed` still decides whether to translate a key to logical input: a key may be claimed without being
    // consumed, and one that is neither may be claimed as the logical input it translates to. A KeyUp is never
    // claimed; it goes where the host gave the press.
    bool claimed = false;
    // Problems a host service reported while the input was handled, such as a clipboard that could not be read.
    // They fail nothing: the presentation is what the input left.
    std::vector<Diagnostic> diagnostics;
};

// One step of a platform IME session as the host normalizes it: start, a whole replacement preedit with its caret and
// clauses, the result text to commit, or cancel. The host converts platform strings to UTF-8 and UTF-16 offsets to UTF-8 byte
// offsets first, and delivers each result once: as a commit, never also as TextInput.
struct ImeStep {
    enum class Kind : std::uint8_t { start, update, commit, cancel };
    Kind kind = Kind::start;
    std::string text;      // An update's preedit or a commit's result.
    std::size_t caret = 0; // An update's caret: a UTF-8 byte offset at a scalar boundary within its preedit.
    std::vector<PreeditClause> clauses; // How an update's preedit divides, in offsets within it; empty when unknown.
};

// Joins one session, its commands and the full-tree presentation stages for an ordinary application on its
// creating UI thread. Each replacement lowers the composition, applies command eligibility, resolves
// styles, computes layout, projects semantics and builds paint, then accepts all of them together or
// keeps the accepted presentation and observations. Styles follow the interaction state: the sheet's and
// theme's hover, active and focus rules match the hovered and pressed controls and the focused one, and
// disabled rules match controls that do not take input. A change can replace the sheet and theme. The host
// still owns its window, device, clock, frame scheduling and application data; the runtime creates none of
// them and only borrows the services above.
class Runtime final {
public:
    explicit Runtime(RuntimeOptions);
    ~Runtime();
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    // Named UI observations. Handles are weak and expire with the runtime. A loaded view reaches a state a control
    // can bind, a string computed value and a list of strings or records, state or computed, by its name, and any
    // other state or computed value as host data a widget property reads, such as a LinePlot's series.
    // A TextEditState state, such as a NumberInput's draft, must be seeded with an owner and revision: mount and
    // reload reject one whose value has neither (text_edit_state, at /states/<name>), and a change that stages such a
    // value fails, so an unseeded draft is reported before its control is first shown. Other malformed observations
    // are reported where a control composes them. Seed and reset drafts with text_edit_state().
    template<class T> Signal<T> state(std::string name, T initial) {
        auto state = session_.state(name, std::move(initial));
        if constexpr (std::is_same_v<T, TextEditState>) watch_text_edit(name, state);
        if constexpr (BindableState<T>)
            names_.state(std::move(name), state);
        else if constexpr (std::is_same_v<T, std::vector<std::string>> || std::is_same_v<T, std::vector<ViewRecord>>)
            names_.list(std::move(name), Value<T>(state));
        else if constexpr (std::copy_constructible<T>)
            names_.data(std::move(name), Value<T>(state));
        return state;
    }
    template<class Calculate> auto computed(std::string name, Calculate calculate) {
        auto value = session_.computed(name, std::move(calculate));
        if constexpr (std::is_same_v<decltype(value), Computed<std::string>>)
            names_.value(std::move(name), value);
        else if constexpr (std::is_same_v<decltype(value), Computed<std::vector<std::string>>> ||
                           std::is_same_v<decltype(value), Computed<std::vector<ViewRecord>>>)
            names_.list(std::move(name), Value(value));
        else if constexpr (std::copy_constructible<std::decay_t<decltype(value.read())>>)
            names_.data(std::move(name), Value(value));
        return value;
    }
    // A text edit state holding `text`, with an owner no other call returns and revision one, to seed or reset a
    // TextEditState state such as a draft: `app.state("bias_draft", *app.text_edit_state("0.5").value)`. Owners
    // count up from 2^63, apart from the small owners a host numbers itself. Fails as make_text_edit_state does.
    Result<TextEditState> text_edit_state(std::string text, TextLines lines = TextLines::single);
    // Names a font for the views this runtime mounts, which `font: <name>` selects; see ViewScope::font.
    void font(std::string name, FontId font) { names_.font(std::move(name), font); }
    // Resolves the `import shader` lines of the views this runtime mounts; see ViewScope::shaders. Every composition
    // asks again, so after the host reloads a shader the next replacement is checked against its new declaration
    // and, if that rejects the view's values, is rejected while the accepted presentation stays. A `shape` and a
    // shader `background` given together are checked against the pair in ShaderCatalog::shaped_fills of the catalog
    // the replacement is prepared with.
    void view_shaders(ViewShaders shaders) { names_.shaders(std::move(shaders)); }
    // Resolves the `import image` lines of the views this runtime mounts; see ViewScope::images. Every composition
    // asks again, so a handle the host rebinds an image under takes effect at the next replacement.
    void view_images(ViewImages images) { names_.images(std::move(images)); }
    // Resolves the `import font` lines of the views this runtime mounts; see ViewScope::fonts.
    void view_fonts(ViewFonts fonts) { names_.fonts(std::move(fonts)); }
    // Checks every value a change stages for this state, whoever proposes it: a bound control's generated command,
    // a registered command or a host update. The check can normalize the value in place, such as clamping or
    // trimming it, or reject the whole change with Change::fail, so a bound control validates its value without a
    // hand-written command. A rejected change writes nothing and runs no accepted work; a control's request
    // reports it as a failed execution and update() returns its diagnostic. Several checks run in registration
    // order. The initial value is not checked.
    template<class T>
    std::vector<Diagnostic> validate(const Signal<T>& state,
                                     std::type_identity_t<std::function<void(T&, Change&)>> check) {
        if (auto errors = own(state); !errors.empty()) return errors;
        rules_[state.path()].validate.push_back(
            [check = std::move(check)](void* value, Change& change) { check(*static_cast<T*>(value), change); });
        return {};
    }
    // Runs host work with the accepted value once a change that staged this state is accepted, such as applying a
    // bound volume to the host's audio output; it never runs for a rejected change. It runs after the change's own
    // Change::on_accept work, and states run in the order the change first staged them, each state's work in
    // registration order. Like checks, it follows every change that stages the state.
    template<class T>
    std::vector<Diagnostic> on_accept(const Signal<T>& state,
                                      std::type_identity_t<std::function<void(const T&)>> work) {
        if (auto errors = own(state); !errors.empty()) return errors;
        rules_[state.path()].accepted.push_back([state, work = std::move(work)] { work(state.read()); });
        return {};
    }

    // Registers a command before mount and returns its handle, which a Button or scrollbar requests in place of
    // the command's ID. Registration after mount changes nothing and reports runtime_mounted; duplicate IDs and
    // invalid descriptors are reported by mount. A control bound with bind() needs no
    // registration: the presentation that first shows it registers its generated command state.<name> with it,
    // labelled "Toggle <name>", "Edit <name>" or "Set <name>", which stays registered afterwards; a Dropdown's
    // options and a Tabs' tabs register state.<name>.<key>, labelled "Set <name> to <key>". The command toggles a
    // Checkbox's, Switch's or Dropdown trigger's state, focusing <id>-trigger when the Dropdown closes, sets a text
    // field's state to Change::edited() when the request carries an edit, sets a Slider's state to the stop
    // Change::value() requests, a decimal Slider's to that stop's decimal value, or steps it up one stop without
    // one, sets a SplitPane's state to Change::size() when the request carries one, selects a tab's key, and has
    // a Dropdown option select its key, close the choices and focus <id>-trigger. Each accepted presentation's controls decide what the command
    // does from then on, such as a Slider's range. A registered command or action with that ID rejects the
    // presentation with runtime_binding.
    Result<CommandHandle> command(Command);
    // Routes typed drag and drop between the nodes of the route's scope, as the next paragraph of dispatch()
    // describes. Register before mount: later calls report runtime_mounted, and a route without a command or
    // arguments, or with the command of another route, reports drag_drop_route. The runtime rejects a presentation
    // whose scope fails validate(const DragDropScope&), whose command is not registered (runtime_drag_drop) or whose
    // state another runtime made.
    std::vector<Diagnostic> drag_drop(DragDropRoute);
    // The host object IDs that commands' object_id parameters accept, read for every presentation like a command's
    // state; none are accepted without them. Set before mount: later calls report runtime_mounted.
    std::vector<Diagnostic> objects(Value<CommandObjectIds>);
    // Parses a `.kumihimo` view, as LoadedView::parse does, for mount(const LoadedView&). The view's names are bound
    // when it is mounted, so states and commands created after loading still resolve.
    static Result<LoadedView> load_view(std::string_view source, std::string file, const ViewSources& sources = {}) {
        return LoadedView::parse(source, std::move(file), sources);
    }
    // Composes once, or composes again for every replacement so a C++ branch can change the structure.
    // Validates the commands and accepts the first presentation; mounting twice reports runtime_mounted.
    Result<RuntimeUpdate> mount(Element);
    Result<RuntimeUpdate> mount(std::function<Element()> compose);
    // Composes with the root Scope, whose children keep component instances' IDs and local state apart; see Scope.
    Result<RuntimeUpdate> mount(std::function<Element(const Scope&)> compose);
    // Mounts a loaded view, composed again for every replacement so its `if` and `for` follow the states they read.
    // A name the view does not bind itself resolves to this runtime's state, string computed value or list of that
    // name, or to its registered command with that ID, checked with its type; a scrollbar reads its target's
    // geometry from scroll(). The view's styles, LoadedView::sheet, resolve after the host's sheet, whichever sheet
    // a change gives later. Problems composing the first presentation or the styles are reported as
    // LoadedView::compose and LoadedView::sheet report them, and nothing is mounted; a later composition that fails
    // rejects that replacement with its diagnostics.
    Result<RuntimeUpdate> mount(const LoadedView&);
    // Replaces what the mounted runtime composes with this view, such as one the host loaded again after its source
    // was edited, binding its names as mount does. The candidate is prepared like any replacement: states, focus,
    // pointer presses, captures and requested scroll offsets carry over by author ID, focus that was in view stays in
    // view, and bound controls it shows first bring their generated commands. Once it is accepted every later
    // replacement composes this view and resolves its styles in place of the earlier view's. A view whose
    // composition, styles or presentation fails is rejected with its
    // diagnostics, and the runtime keeps composing the view it accepted, with its states, focus and offsets as they
    // were. Reports runtime_unmounted before mount.
    Result<RuntimeUpdate> reload(const LoadedView&);

    // Logical focus input (FocusNext, FocusPrevious, Navigate, Activate, Cancel), pointer input (move, down,
    // up, cancel), a wheel Scroll, or key and text input against the accepted presentation. Every requested
    // action runs its command after dispatch, then the change replaces the presentation. A primary press
    // focuses the control it presses. A focus move scrolls its control into view; a wheel moves the scroll
    // boxes under the pointer and leaves focus where it is. A command that pointer input requests keeps the
    // offsets, so a click never moves its control out from under the pointer, unless the change focuses a control.
    // Control+Z, Control+Y and Control+Shift+Z follow RuntimeOptions::text_undo in the focused text field.
    // Shift or Control+Space on a focused ListView or TreeView row, or a table's selectable one, activates it, so that
    // its command reads Change::modifiers(). Otherwise KeyDown and TextInput edit the focused text field
    // (TextInput, TextEditor, NumberInput, SearchBox): its command runs with Change::edited(), and a rejected
    // edit is a failed execution. Control+C copies the focused text field's selection to RuntimeOptions::clipboard,
    // Control+X copies it and erases it through the field's command, and Control+V inserts the clipboard's text
    // through that command, with CRLF and CR turned into LF in a multiple-line field; a collapsed selection copies
    // nothing, and a disabled field takes the keys without acting. A clipboard that is missing or fails, or text
    // with NUL, is reported in RuntimeUpdate::diagnostics (clipboard_unavailable, the service's own diagnostics or
    // clipboard_nul), and a rejected insertion is a failed execution. A primary press on a text field's value,
    // anywhere but its label, a SearchBox's clear button or a SearchableComboBox's arrow, focuses it and places the
    // caret at the pressed offset; Shift extends the selection from its anchor, and moving the pressed pointer
    // extends it to the offset under the pointer until release or cancellation, clamped to the field's rows. A
    // second press within RuntimeOptions::double_click_time selects the word there, and its moves whole words. The
    // selection is requested through the field's command like a key's, without scrolling, and not while the
    // field has an open composition. A primary press on a Slider track, SplitPane handle or scrollbar thumb
    // captures that pointer until its release or cancellation, and moves request a new value, size or offset
    // through the control's command; keys on the focused control adjust it the same way. Home and End outside a
    // text field move focus to the first or last item of a collection or control of a toolbar, as focus input
    // does. In a TextEditor, Home and End address the presented row's start and end and Up and Down the row above or
    // below, at the x where successive Up and Down began, each requested as a selection that Shift extends from the
    // anchor; Control+Home and Control+End address the buffer ends in every text field. Up and Down, Enter and Escape
    // without modifiers on a focused NumberInput or VectorInput component, and a
    // primary press on a NumberInput's decrease or increase part, request the field's command with
    // Change::adjust() instead of an edit; the press focuses the field, and its release activates nothing. Enter and
    // Escape repeats are taken without a request. A NumberInput bound to its draft alone ignores the request, as it
    // ignores a scrub; one also bound to its value commits it. Other keys, and keys without such a focused control, change nothing. When pointer or focus input changes which interaction
    // rules match, the accepted tree is restyled before any command runs; if that fails, the input is rejected
    // and the pointer and focus state stay as they were.
    // Each open CommandPalette with actions sees the input first, as ModalDispatcher routes its Modal: background
    // controls take no input, opening focuses the search box and closing returns focus to the control focused when
    // it opened. Escape and Cancel request its close command, node-free. Up and Down, and Navigate up and down,
    // request its active command with Change::active(), the next or previous row, wrapping, and Enter and Activate
    // request the active row's command while it is enabled; each goes no further. Typing stays ordinary text input in
    // the search box, and a click on a row runs its command. A presentation whose palette commands are not registered
    // is rejected with runtime_palette.
    // A Modal or Dialog with a close command is routed by ModalDispatcher too: background controls take no input,
    // opening ends ordinary presses and focuses its first control unless the change focuses another, and closing,
    // or no longer composing it, returns focus to the control focused when it opened. Escape and Cancel request the
    // close command, node-free, and go no further, unless a menu, list or drag inside it takes them first; while that
    // command is disabled the Modal takes them and stays open. A Modal left open after its owner stopped taking input
    // is closed through that command before the call returns. A presentation whose close command is not registered is
    // rejected with runtime_modal.
    // Each MenuBar comes next, as MenuBarDispatcher routes it. F10 enters and leaves the bar,
    // with several the first in document order that has an enabled trigger; arrows,
    // Home, End and Tab move between its triggers; Left and Right switch the open menu and open or close submenus;
    // hovering or pressing another trigger switches to its menu. Opening or switching to a menu, or opening or
    // closing a submenu, requests the trigger's or submenu item's command, which must toggle that state; closing the
    // menu, by Escape, Cancel, F10, a press on its trigger or outside the bar and its menus, requests the open
    // trigger's command and goes no further, and Tab, Shift-Tab, FocusNext and FocusPrevious request it and are routed
    // on from the trigger. A menu that opens focuses its first eligible item, and one that closes focuses the control
    // focused before the bar was entered, or the trigger after Escape. Items stay on the ordinary command path.
    // Each ComboBox with an ID comes next, as ComboBoxDispatcher routes it. Opening or closing its list
    // requests the trigger's command, so that command toggles the open state. A list that opens focuses and reveals
    // its selected option, else the first eligible one, and a list that closes focuses the trigger. Escape, Cancel,
    // Alt+Up, a press on the open trigger and a press outside the list close it and go no further; Tab,
    // Shift-Tab, FocusNext and FocusPrevious close it and are then routed from the trigger, so a Tab key stays
    // unconsumed. Alt+Down on the focused trigger opens it, and hovering an option focuses it. Choosing an option
    // stays on the ordinary command path: the option's command closes the list. A list whose trigger takes no
    // input stays as the composition presents it.
    // Each ColorPicker with an ID comes next, as ColorPickerDispatcher routes it. Opening or closing its panel
    // requests the trigger's command, so that command toggles the open state; a panel that opens focuses its area,
    // and one that closes focuses the trigger. A primary press on the area or hue strip focuses it and holds the
    // pointer, and the press, moves and release request the control's command with Change::color(), the color
    // under the pointer; arrow keys on the focused control, and Home and End on the strip, step it the same way. Tab moves between
    // the area and strip and past either end closes the panel and is routed on from the trigger; Enter, Activate,
    // Escape, Cancel, Alt+Up and a press outside close it, and Alt+Down on the focused trigger opens it. A picker
    // whose trigger takes no input stays as the composition presents it.
    // Each SearchableComboBox with an ID and an active command comes next, as SearchableComboBoxDispatcher routes
    // it. Opening or closing its list requests the field's expand or collapse action, so the toggle command flips
    // the open state; focus stays in the field. While the list is closed, Down or Alt+Down on the focused field and
    // a press on its arrow open it. While it is open, Up and Down, Navigate up and down and hovering an enabled
    // option request the active command with Change::active(), the option to make active, and Enter and Activate
    // request the active option's command; Escape, Cancel, Alt+Up, a press on the arrow and a press outside the field
    // and list close it and go no further, and Tab, Shift-Tab, FocusNext and FocusPrevious close it and are routed
    // on. Typing, a press elsewhere on the field and the field's other keys stay ordinary text input. A field that
    // takes no input stays as the composition presents it, and a presentation whose active command is not
    // registered is rejected with runtime_searchable_combobox.
    // Each Menu and ContextMenu with an ID and a close action comes next, as MenuDispatcher routes it. A menu that
    // opens focuses its first eligible item, and one that closes focuses its anchor; hovering an item focuses it.
    // Escape, Cancel and a press outside an open menu request its close command, node-free, and go no further; Tab,
    // Shift-Tab, FocusNext and FocusPrevious request it and are routed on from the anchor. A secondary press on a
    // ContextMenu's target, or Shift+F10 on a focused control within it, requests its open command with
    // Change::position() and goes no further. Activating an item stays on the ordinary command path, so the item's
    // command closes the menu. A menu left open after its anchor stopped taking input is closed through its close
    // command before the call returns. A presentation whose menu commands are not registered is rejected with
    // runtime_menu.
    // Typed drags of each DragDropRoute come next, in registration order, as DragDropDispatcher routes them. A
    // primary press on a source stays an ordinary press until it travels the threshold; the drag then starts, ending
    // the ordinary press, unless the route's command is disabled or a check on its state refuses it. The runtime
    // stages the drag on the route's state after every call that changes it, including a scroll or replacement that
    // moves the target under a still pointer, and a source that leaves the scope or the presentation ends it. A
    // release over the target the state holds clears the state and requests the command with the route's arguments;
    // a release over nothing that accepts, Escape, Cancel and PointerCancel clear it, consumed, and other keys clear
    // it and are routed on.
    // Pointer scrubs over NumberInput and VectorInput components come next, as NumberDragDispatcher routes them. A
    // primary press on a component, its label or its value focuses it and holds the pointer, so the press activates
    // nothing and places no caret, and the component shows active until the scrub ends. Once the pointer has
    // travelled 3 units horizontally, each move or release that changes the whole steps, one per 4 units from the
    // press, requests the component's command with Change::scrub(), from the draft text it presented when the scrub
    // started; a failed request ends the scrub. Escape and Cancel request 0 steps and end it, PointerCancel ends it
    // keeping the last request, and other keys end it and are routed on. A replacement without the component, or
    // with it unable to take input, ends it. A NumberInput bound to its draft alone ignores a scrub: its binding
    // has no range to step in; one also bound to its value steps it.
    // Row drags in each ListView and TreeView with CollectionProps::reorder come next, as CollectionDragDispatcher
    // routes them. A press on a row stays an ordinary press until it travels the threshold; the drag then starts,
    // ending the ordinary press, unless the reorder's command is disabled or a check on its state refuses it. The
    // runtime stages the drag in progress on that state, as a host update does, after every call that changes it,
    // including a wheel scroll or replacement that moves the insertion point under a still pointer. A release clears
    // the state and, over the target it holds, requests the command with `item`, `target` and `placement`; Escape,
    // Cancel and PointerCancel clear it and are consumed, and other keys clear it and are routed on.
    // Tab drags in each DockSpace with DockSpaceProps::rearrange are routed the same way, as DockDragDispatcher
    // routes them, before the row drags: a press on a tab stays an ordinary press, and a release over the target its
    // state holds requests the command with `panel`, `target` and `placement`. A replacement that still shows the
    // dragged panel's tab, in any stack, keeps the drag.
    Result<RuntimeUpdate> dispatch(const InputEvent&, CommandSource);
    // Routes one IME step to the text field it composes in, through the field's activate command with
    // Change::edited() as key and text input do, so a bound field needs nothing more and the preedit presents
    // through the field's value Text. Start opens a composition in the focused text field that takes input,
    // cancelling an open one first, and reports runtime_ime_target without such a field. Update and commit address
    // the field that started it and report runtime_ime_closed when no composition is open; cancel without one
    // changes nothing. A rejected step, such as a preedit past the byte limit, is a failed execution, and a
    // rejected commit also cancels, so the platform session ends with the field's committed text kept.
    // Before any call returns, the runtime cancels an open composition whose text field it left unfocused, unable
    // to take input or absent, by requesting the field's command without a control: focus moving away, a disabled
    // field and a replacement without it all end the composition. While that command cannot run, such as when it
    // is disabled, the preedit stays in the state and a later call cancels it.
    Result<RuntimeUpdate> ime(ImeStep, CommandSource = CommandSource::keyboard);
    // Activates the control with this author ID through its semantic entry, as assistive technology would.
    Result<RuntimeUpdate> activate(std::string_view author_id, CommandSource = CommandSource::accessibility);
    // The same for a control of the accepted presentation, with or without an author ID, and for the other actions its
    // semantic entry exposes, `expand` and `collapse`. A node of an earlier presentation is a stale_target.
    Result<RuntimeUpdate> act(NodeHandle, std::string_view binding, CommandSource = CommandSource::accessibility);
    // Moves focus to this control and scrolls it into view, as Tab does; fails when it cannot take focus.
    Result<RuntimeUpdate> focus(NodeHandle, CommandSource = CommandSource::accessibility);
    // Replaces the whole text of this text field through its command with Change::edited(), as typing over a full
    // selection does, whether or not it has focus. A NumberInput or VectorInput component then applies the text as
    // Enter does; text that is not a number fails that command and stays as the draft. Fails with
    // runtime_text_target for a node that is no text field; an open composition in the field fails the edit.
    Result<RuntimeUpdate> set_text(NodeHandle, std::string text, CommandSource = CommandSource::accessibility);
    // Requests a command by ID without a control, such as from a menu shortcut or an agent.
    Result<RuntimeUpdate> invoke(std::string_view command, CommandArguments = {}, CommandSource = CommandSource::agent);
    Result<RuntimeUpdate> invoke(const CommandHandle& command, CommandArguments arguments = {},
                                 CommandSource source = CommandSource::agent) {
        return invoke(command.id(), std::move(arguments), source);
    }
    // Stages a change the host makes outside any command, such as data arriving from elsewhere. A change that
    // focuses a control reveals it unless it also requests an offset. A change that only sets states, all to the
    // values they have, replaces nothing (RuntimeUpdate::replaced is false) once its accepted work ran, when the
    // runtime knows all that the composition reads: a mounted Element, a LoadedView without host elements, or either's function under
    // RuntimeOptions::composes_from_state, without RuntimeOptions::marks. So a host can give the UI its data every
    // frame and draws again only what is replaced. A change that sets nothing always composes again.
    Result<RuntimeUpdate> update(const std::function<void(Change&)>&);
    Result<RuntimeUpdate> resize(Size viewport);
    // Paints the accepted presentation, and every later one, at this finite host time in seconds, for the
    // procedural fills, custom shapes and shader parameter animation that follow time and the transitions
    // RuntimeOptions::transitions eases. Nothing is composed again and focus and pointer state stay as they are;
    // `replaced` says whether the frame changed. The time is kept in whole microseconds, as recordings keep it. The
    // host owns the clock, its origin and pausing; the time starts at 0, and while the runtime eases transitions it
    // does not go back (runtime_time). If a stage fails, the time stays.
    Result<RuntimeUpdate> advance(double time);
    // Whether RuntimeOptions::transitions has a transition that the paint at time() has not finished, a Tooltip
    // waits for its delay or scrolls_selection(), so the host should keep advancing; the host time at which the last
    // transition or delay ends, if any.
    bool transitioning() const;
    // Whether a pointer that drags a selection in a multiple-line field is held above or below a scroll box around its
    // text that can still scroll there. advance() then scrolls it, faster the farther the pointer is, and selects on.
    bool scrolls_selection() const;
    // The host time after time() at which the caret of RuntimeOptions::text_editing appears or disappears by itself, if
    // it will. The host advances to it once; the time between needs no frames. It is no transition.
    std::optional<double> caret_changes_at() const;
    std::optional<double> transitions_settle() const;
    // The motion preference the accepted presentation resolved with, or the next one will before mount.
    Motion motion() const noexcept { return motion_; }
    // Binds host images to `external_texture` slots, such as an ExternalTextureView's, for the accepted presentation
    // and every later one, replacing the previous bindings; an empty list unbinds every slot. The runtime's own paint
    // places each image as PaintInput::external_textures does: above its Box's background, below its border and
    // children. Only paint is built again, as advance() builds it, and `replaced` says whether the frame changed; a
    // host that produces a new image each frame binds it before painting frame(). Bindings are checked as
    // PaintInput's are, at /external_textures/<index>, and a rejected list or failed paint keeps the previous
    // bindings. Binding before mount is allowed, so the first presentation shows the images. Recordings do not carry
    // bindings: playback paints the slots unbound.
    Result<RuntimeUpdate> bind_external_textures(std::vector<ExternalTexture>);
    std::span<const ExternalTexture> external_textures() const noexcept { return external_textures_; }
    // What each displayed slot of the accepted presentation needs from its producer at this device scale, as the
    // free external_texture_requests() computes it; fails before mount with runtime_unmounted.
    Result<std::vector<ExternalTextureRequest>> external_texture_requests(float device_scale = 1) const;

    // Records the session from the accepted presentation on as a Replay recording that plays back to every
    // presentation the runtime accepts, for example to save with save_replay and compare a later build against.
    // Call it after mount; the environment declares what playback injects, such as the text service matching
    // RuntimeOptions::text, and needs no host slots. Pointer, wheel and logical input and activate() are recorded
    // as the steps they are, for playback's action observations. Every presentation playback does not reach by
    // itself, such as a command's replacement, an edit, a hover restyle or a focus request, is recorded as a focus
    // step and a reload of the accepted document and resolved styles with its requested scroll offsets. Under
    // ReplayAnimation::clock, advance() records a tick when the frame changes. With RuntimeOptions::text_editing the
    // caret and the selection are recorded too, so playback shows frame(), and the caret blinks under clock. Recording stops with runtime_replay
    // when playback cannot reach an accepted presentation, such as a property transition that the runtime does not
    // ease, a focused control without an author ID, or the step limit.
    std::vector<Diagnostic> record(ReplayEnvironment = {});
    // The recording so far. Fails with runtime_replay_inactive before record() and with the diagnostic that
    // stopped it.
    Result<ReplayRecording> recording() const;
    // Ends the recording and returns it, as recording() would, so later calls no longer keep its session; a later
    // record() starts a new one. recording() then fails with runtime_replay_inactive.
    Result<ReplayRecording> stop_recording();

    bool mounted() const noexcept { return accepted_ != nullptr; }
    // The accepted presentation. Valid after a successful mount, until the next accepted replacement.
    const UiDrawList& frame() const;
    // The accepted frame painted again without what these nodes of the accepted presentation paint themselves, for a
    // picture that leaves them out. Their descendants still paint unless named too, and everything keeps its place.
    // Children that left the presentation and still fade are left out, and entering ones paint without their fade.
    // Fails before mount with runtime_unmounted and for a node of another tree with stale_target.
    Result<UiDrawList> frame_without(std::span<const NodeHandle>) const;
    // The accepted frame painted again with this editing state of its Text nodes, for a host that places the caret and
    // the selection itself instead of setting RuntimeOptions::text_editing, whose own it leaves out. The other commands
    // and every glyph run come from the accepted frame, so a shaper with a shaping revision is not asked again. Fails
    // before mount with runtime_unmounted and as PaintInput::text_editing does.
    Result<UiDrawList> frame_with(std::span<const TextEditingPaint>) const;
    // Captured by the first call after the presentation changes, so a host that does not inspect does not pay for it;
    // semantic() and focused() do not capture it for an author ID the presentation has.
    const InspectionSnapshot& inspection() const;
    RuntimePresentation presentation() const;
    // The accepted semantic entry of the element with this author ID; fails if it has none.
    Result<SemanticNode> semantic(std::string_view author_id) const;
    std::optional<std::string> focused() const; // Author ID of the focused control, when it has one.
    // Whether the focused control is a text field that takes input, so a host attaches its IME to it.
    bool editing() const;
    // Whether this node of the accepted presentation is a text field, which set_text() edits while it takes input.
    bool takes_text(NodeHandle) const;
    // Author ID of the text field holding the open composition; absent when none is open.
    std::optional<std::string> composing() const;
    // The caret rectangle in root coordinates in the composing text field, else the focused one, as its value Text
    // presents it with any preedit, for the host to place the platform's composition window; absent without
    // such a field or when its value Text is not laid out.
    std::optional<Rect> caret() const;
    // What the platform's candidate window belongs beside, in root coordinates: the first row of the clause being
    // converted, or the caret() while there is none.
    std::optional<Rect> candidate_anchor() const;
    // For a host whose platform reports another caret setting while it runs, as RuntimeOptions::text_editing gave it.
    void caret_blink(CaretBlinkOptions);
    // Author ID of the Slider, SplitPane, scrollbar, reordering collection or DockSpace whose drag holds a pointer, of
    // the column handle a drag holds, <table>-resize-<key>, of
    // the source of a typed drag, or of the NumberInput or VectorInput component a scrub holds from its press, for example to keep a resize cursor
    // while the pointer leaves the handle; absent when no drag is in progress.
    std::optional<std::string> captured() const;
    // Author ID of the control this pointer's press holds until its release or cancellation, whether or not the
    // pointer is still over it; absent when it holds none.
    std::optional<std::string> pressed(PointerId) const;
    // Author ID of the control a primary press at this point would press, as pointer dispatch chooses it: the
    // first control on the hit's ancestry with an activate binding that takes input; absent when there is none.
    // Nothing is dispatched.
    std::optional<std::string> press_target(Point) const;
    // The scroll box with this author ID; absent when there is none. While the runtime composes a
    // replacement again because a scrollbar did not match its target, this is the box the replacement laid
    // out, so compose scrollbars from it.
    std::optional<ScrollBox> scroll(std::string_view author_id) const;
    // Where the FloatingPanel with this author ID was dragged or placed, for the host to save, also while it is closed;
    // nullopt while it is where its offsets put it.
    std::optional<Point> panel_position(std::string_view author_id) const;
    // How the virtual collection with this author ID was laid out, for VirtualGridProps::layout and VirtualRows::layout; empty for one not laid out
    // yet. While the runtime composes a replacement again because the grid realized other lines than it shows, this is
    // what the replacement measured, so pass it in a composition function.
    VirtualLayout virtual_layout(std::string_view author_id) const;
    // The accepted first-pane size of the SplitPane with this author ID, after layout clamps it to the pane
    // minima; absent when there is none.
    std::optional<float> split(std::string_view author_id) const;
    Size viewport() const noexcept { return viewport_; }
    double time() const noexcept { return time_; }

private:
    struct View;
    struct Host;
    struct Restyled;
    struct RowDrag;
    struct TabDrag;
    struct NodeDrag;
    struct Moving;
    struct Eased;
    struct Shown;
    using Offsets = std::map<std::string, Point, std::less<>>;
    using VirtualLayouts = std::map<std::string, VirtualLayout, std::less<>>;
    struct VirtualTargets {
        std::map<std::string, std::optional<std::string>> items; // Change::items_.
        std::map<std::string, std::string> columns;              // Change::columns_.
        std::map<std::string, Point> scrolls;                    // Those of Change::scrolls_ in Change::placed_.
    };
    template<class T, class U> static Result<T> located(const View&, Result<U>&);
    Result<NodeHandle> resolve(std::string_view author_id) const;
    // The text field whose caret is shown, with the caret stops of its value Text as it is presented.
    struct EditedText;
    std::optional<EditedText> edited_text() const;
    // Paints the caret and selection over the accepted paint when they or it changed, after each public call.
    Result<RuntimeUpdate> with_text_editing(Result<RuntimeUpdate>);
    Result<RuntimeUpdate> paint_text_editing(Result<RuntimeUpdate>);
    // Runs one public call as a profiled frame when RuntimeOptions::profiler is set.
    template<class Work> Result<RuntimeUpdate> profiled(Work&&);
    Result<std::optional<Restyled>> restyle(const View&, const InteractionState&, View* candidate = nullptr) const;
    // Resolved styles whose shader requests the declarations accept; the mismatches otherwise.
    Result<SharedStyles> checked(Result<SharedStyles>) const;
    // Marks the dragged Slider and SplitPane handle active, so a drag shows its feedback while it holds still.
    void hold(const View&, InteractionState&) const;
    // Which Tooltip the view shows for this interaction at time(), marked open in it, and what decided so.
    struct Tip {
        std::optional<std::string> anchor;     // The hovered or focused control's, by author ID,
        double due = 0;                        // which shows its Tooltip from this time on,
        bool shown = false;                    // or already does.
        std::optional<std::string> suppressed; // Stays hidden until it is neither hovered nor focused.
        bool suppress = false;                 // A press or Cancel is being routed.
        bool by_focus = false;                 // The last input moved focus rather than a pointer.
        bool pending() const { return anchor && !shown; }
        bool operator==(const Tip&) const = default;
    };
    Tip tip(const View&, InteractionState&) const;
    // Shows the Tooltip that what the call routed asks for.
    Result<RuntimeUpdate> explain(Result<RuntimeUpdate>);
    Result<bool> show(View&, FocusDispatcher, std::optional<NodeHandle> focused, PointerDispatcher,
                      std::vector<PointerState>) const;
    Result<bool> grab(View&, std::optional<NodeHandle> control) const;
    Result<std::unique_ptr<View>> prepare(Size viewport, const Offsets&, bool reveal,
                                          const std::optional<std::string>& focus, std::span<const std::string> reveals,
                                          const std::set<std::string>* direct, const VirtualTargets& targets);
    std::optional<std::string> arrange(View&, VirtualLayouts&) const;
    void pin(const View&, const std::string& id, const VirtualControl&, VirtualLayout&) const;
    bool falls_short() const;
    Result<std::unique_ptr<View>> lay_out(Size viewport, const Offsets&, bool reveal,
                                          const std::optional<std::string>& focus,
                                          std::span<const std::string> reveals);
    Result<bool> ease(Moving&, const UiTree&, StyleView styles, const LayoutResult&,
                      std::span<const NodeHandle> direct = {}) const;
    // `prior` is the accepted presentation this one follows, whose paint stands where nothing it reads changed.
    Result<Shown> present(const Moving&, PresenceTransitions& children, const View&,
                          const kumihimo::detail::PriorLayout& targets, const kumihimo::detail::ValidatedLayout& held,
                          const View* prior, double time) const;
    // The paint of these styles at `time`, with children fading when the runtime eases transitions.
    Result<UiDrawList> paint(const UiTree&, StyleView styles, const LayoutResult&, PresenceTransitions* children,
                             double time, const kumihimo::detail::PriorPaint* prior,
                             kumihimo::detail::PaintPass&) const;
    // Nothing, or why RuntimeOptions::prepare cannot prepare this paint.
    Result<bool> prepared_paint(const UiDrawList&) const;
    Result<RuntimeUpdate> stage(Change&, Size viewport, RuntimeUpdate, bool reveal);
    Result<RuntimeUpdate> execute(Result<CommandInvocation>, RuntimeUpdate, Change = {}, bool reveal = true);
    Result<RuntimeUpdate> request(NodeHandle, RuntimeUpdate, Change, CommandSource, bool reveal = true);
    std::optional<Result<RuntimeUpdate>> capture(const InputEvent&, CommandSource);
    std::optional<Result<RuntimeUpdate>> slide(const InputEvent&, CommandSource);
    std::optional<Result<RuntimeUpdate>> resize(const InputEvent&, CommandSource);
    std::optional<Result<RuntimeUpdate>> carry(const InputEvent&);
    Result<RuntimeUpdate> beside_column(bool next, RuntimeUpdate);
    // What ComboBox lists made of an input: the commands they requested so far, an option the pointer hovers, which
    // ordinary routing focuses, and the finished update when a list took the input.
    struct Popped {
        RuntimeUpdate update;
        std::optional<NodeHandle> hovered;
        std::optional<Result<RuntimeUpdate>> done;
    };
    Popped pop(const InputEvent&, CommandSource);
    // A NumberInput or VectorInput component's pointer scrub; a scrub that ends without taking the input, as Tab
    // ends it, leaves its update in `popped` for ordinary routing to continue.
    void scrub(const InputEvent&, CommandSource, Popped&);
    // Each ColorPicker's panel, which may request colors, focus its controls or open and close.
    void pick(const InputEvent&, CommandSource, Popped&);
    // Each SearchableComboBox's list, which may request the active option, choose it or open and close.
    void search(const InputEvent&, CommandSource, Popped&);
    // Each Menu's and ContextMenu's input, which may focus its items, open it or close it.
    void open_menus(const InputEvent&, CommandSource, Popped&);
    // Each MenuBar's triggers and menus, which may focus them, open, switch or close menus and submenus.
    void bar(const InputEvent&, CommandSource, Popped&);
    // Each open CommandPalette's Modal and rows, which may move the active row, run it or close the palette.
    void palette(const InputEvent&, CommandSource, Popped&);
    // Escape and Cancel in the open Modal or Dialog that names a close command, and Delete on a DockSpace's tab, which
    // request it.
    std::optional<Result<RuntimeUpdate>> dismiss(const InputEvent&, CommandSource);
    // Ends ordinary presses, so a later release activates nothing; whether that restyled the presentation.
    Result<bool> release_presses();
    // Requests a menu's close or open command node-free, naming the menu as the control.
    Result<RuntimeUpdate> request_menu(const std::string& id, const std::string& command, std::optional<Point>,
                                       RuntimeUpdate, CommandSource, bool reveal);
    // Requests a palette's close or active command node-free, naming the palette as the control.
    Result<RuntimeUpdate> request_palette(const std::string& id, const std::string& command,
                                          std::optional<std::string> active, RuntimeUpdate, CommandSource);
    // Typed drags, tab drags in the DockSpaces or row drags in the collections that the accepted presentation routes,
    // each a NodeDrag, TabDrag or RowDrag; a drag that ends without taking the input, as Tab ends it, leaves its update in `popped`
    // for ordinary routing to continue.
    template<class Drag>
    void route_drag(std::map<std::string, Drag, std::less<>>&, const InputEvent&, CommandSource, Popped&);
    // Stages the drag a control presents through its state's checks; absent when a check refuses it.
    template<class Drag>
    std::optional<Result<RuntimeUpdate>> present(Drag&, std::optional<typename Drag::Shown>, RuntimeUpdate);
    // Ends a drag: clears what it presents and, for a release over the target its state holds, requests the
    // control's command.
    template<class Drag> Result<RuntimeUpdate> drop(Drag&, bool released, RuntimeUpdate, CommandSource);
    // Recomputes each drag against the accepted presentation, after the call that produced this result, so a scroll
    // or replacement moves the target under a still pointer and a vanished control ends it.
    template<class Drag> Result<RuntimeUpdate> follow(std::map<std::string, Drag, std::less<>>&, Result<RuntimeUpdate>);
    Result<RuntimeUpdate> follow(Result<RuntimeUpdate>);
    Result<RuntimeUpdate> edit(const InputEvent&, CommandSource, RuntimeUpdate);
    // Requests a text field's command with this operation applied to its presented state.
    Result<RuntimeUpdate> edit(NodeHandle, const TextEditState&, decltype(TextEditRequest::operation), RuntimeUpdate,
                               CommandSource, bool reveal = true);
    // The same with more that the command's replacement changes.
    Result<RuntimeUpdate> edit(NodeHandle, const TextEditState&, decltype(TextEditRequest::operation), RuntimeUpdate,
                               CommandSource, bool reveal, Change, TextChange = TextChange::separate);
    // Control+Z, Control+Y or Control+Shift+Z in the focused text field while it has such a step.
    std::optional<Result<RuntimeUpdate>> retrace(const KeyDown&, NodeHandle, const TextEditState&, RuntimeUpdate&,
                                                 CommandSource);
    TextHistory* text_history(std::uint64_t owner);
    // Control+C, X or V in the focused text field.
    Result<RuntimeUpdate> clip(NodeHandle, TextEditState, Key, RuntimeUpdate, CommandSource);
    // Home, End, Up and Down in a focused multiple-line field, which address its presented rows.
    std::optional<Result<RuntimeUpdate>> rows(const InputEvent&, NodeHandle, const TextEditState&, RuntimeUpdate&,
                                              CommandSource);
    // A primary press on a NumberInput's decrease or increase part.
    std::optional<Result<RuntimeUpdate>> step(const InputEvent&, CommandSource);
    // Empties a SearchBox's query through its command.
    Result<RuntimeUpdate> clear(NodeHandle field, const TextEditState&, RuntimeUpdate, CommandSource, bool reveal);
    // A text field's caret placement and drag selection by pointer.
    std::optional<Result<RuntimeUpdate>> place(const InputEvent&, CommandSource);
    // Selects to this point, with what else the change holds, which is staged even when the selection stays.
    Result<RuntimeUpdate> select_to(NodeHandle input, NodeHandle value, Point, bool words, bool extend, RuntimeUpdate,
                                    CommandSource, Change = {}, float scrolled = 0);
    // The scroll box that a drag selection held above or below it scrolls, and how far beyond it the pointer is.
    struct SelectionScroll;
    std::optional<SelectionScroll> selection_scroll() const;
    // Scrolls it by the time since the last call and selects on, if a drag is held there.
    std::optional<Result<RuntimeUpdate>> scroll_selection(double time);
    Result<RuntimeUpdate> route(const InputEvent&, CommandSource);
    // Home or End without modifiers while focus is outside a text field, which moves focus to the first or last
    // item of a collection or control of a toolbar as FocusDispatcher does.
    bool collection_key(const InputEvent&) const;
    bool chooses_row(const InputEvent&) const;
    // RuntimeUpdate::claimed of one dispatch, from what the accepted presentation says before and after routing it.
    struct Claim {
        bool valid = false;
        bool modal = false;   // A Modal is open.
        bool covered = false; // Something that takes pointer hits stands at the event's position.
        bool focused = false;
        bool text = false; // A text field has focus.
    };
    Claim claim_before(const InputEvent&) const;
    bool claim_after(const InputEvent&, const Claim&, const RuntimeUpdate*);
    // The buttons each pointer holds, one bit each: those whose press the UI claimed and those it left to the host.
    struct Held {
        std::uint8_t claimed = 0;
        std::uint8_t left = 0;
    };
    Result<RuntimeUpdate> route_ime(ImeStep, CommandSource);
    // Brings the recording's session to the accepted presentation, adding focus and reload steps; returns the
    // result it is given.
    Result<RuntimeUpdate> recorded(Result<RuntimeUpdate>);
    // Brings playback to the accepted presentation and returns whether it shows it; it may end the recording.
    bool catch_up();
    // Applies a step that mirrors input the runtime took; playback that rejects it leaves the session as it was.
    void mirror(ReplayStep);
    void mirror_clock();
    // Starts the caret's blink again when it shows another field or revision.
    void restart_caret(const EditedText&);
    // What playback is to show of text_editing now; nothing when the option is off or no field is edited.
    std::optional<ReplayTextEditing> replay_editing();
    // Brings playback's caret and selection, and its clock while the caret blinks, to frame().
    void record_editing();
    std::vector<ResolvedStyle> settled_scrolls(std::vector<ResolvedStyle>) const;
    bool replayed() const;                             // Whether the session presents what the runtime accepted.
    std::optional<std::string> replayed_focus() const; // Author ID of the session's focus.
    void fail_recording(Diagnostic);
    // Cancels the open composition through its field's command, requested without a control.
    Result<RuntimeUpdate> cancel(RuntimeUpdate, CommandSource);
    // Cancels the open composition when the call that produced this result left its field unfocused, unable to
    // take input or absent; keeps the composition when its command cannot run, to try again later.
    Result<RuntimeUpdate> settle(Result<RuntimeUpdate>, CommandSource);
    Result<RuntimeUpdate> end_composition(Result<RuntimeUpdate>, CommandSource);
    // Applies or reverts the changed draft of a bound number input that the call took focus from, when it asks for it.
    Result<RuntimeUpdate> apply_on_blur(Result<RuntimeUpdate>, CommandSource);
    struct BlurField;
    std::optional<BlurField> blur_field(const std::string& id) const;
    Result<RuntimeUpdate> adjust_draft(const BlurField&, NumberAdjust::Kind, RuntimeUpdate, CommandSource);
    // Returns the focused one's draft to the value, before Escape closes the panel or Modal around it.
    RuntimeUpdate revert_draft(RuntimeUpdate, CommandSource);
    Result<RuntimeUpdate> reveal(RuntimeUpdate);
    // Requests the VirtualLoading commands of the virtual collections shown near an end that has more rows.
    Result<RuntimeUpdate> load(Result<RuntimeUpdate>, CommandSource);
    Result<RuntimeUpdate> perform(NodeHandle, std::string_view binding, CommandSource);
    Result<RuntimeUpdate> replace_text(NodeHandle, std::string, CommandSource);
    void accept(std::unique_ptr<View>);
    Result<RuntimeUpdate> unmounted() const;
    // What a full composition of the view reports, with the local states it would add left out again.
    std::vector<Diagnostic> try_view(const LoadedView&);
    // The function that composes a mounted view for each candidate.
    std::function<Element()> view_composition(LoadedView);
    // Registers a TextEditState state's live-observation check for changes, and for mount and reload.
    void watch_text_edit(const std::string& name, const Signal<TextEditState>&);
    // The text_edit_state diagnostics of named TextEditState states without an owner or revision.
    std::vector<Diagnostic> unseeded_text_edits() const;
    // Nothing when this runtime owns the state; otherwise why it cannot take rules, such as foreign_reactive_runtime.
    template<class T> std::vector<Diagnostic> own(const Signal<T>& state) const {
        try {
            (void)session_.runtime_.snapshot(state);
            return {};
        } catch (const ReactiveError& error) {
            return {error.diagnostic()};
        }
    }
    // The registry of these commands, adding each of their actions to the context.
    static Result<CommandRegistry> registry(const std::vector<Command>&, ValidationContext&);

    RuntimeOptions options_;
    // The sheet and theme styles resolve with: the borrowed ones, an empty sheet when none was supplied, or the
    // copies of the last accepted change that replaced them. With a mounted view's styles, the sheet is merged_sheet_:
    // the host's sheet, host_sheet_, followed by the view's rules.
    const StyleSheet* sheet_;
    const Theme* theme_;
    std::unique_ptr<const StyleSheet> owned_sheet_;
    const StyleSheet* host_sheet_;
    std::shared_ptr<const StyleSheet> view_sheet_; // The mounted view's styles; none or empty merges nothing.
    std::unique_ptr<const StyleSheet> merged_sheet_;
    std::unique_ptr<const Theme> owned_theme_;
    // The shader declarations styles are checked against: the borrowed ones, or the copy of the last accepted
    // change that replaced them; none checks nothing.
    const ShaderCatalog* shaders_;
    std::unique_ptr<const ShaderCatalog> owned_shaders_;
    Motion motion_;
    Size viewport_;
    double time_ = 0;
    std::vector<ExternalTexture> external_textures_;
    std::vector<std::pair<std::string, Signal<TextEditState>>> text_edits_;
    std::uint64_t next_text_owner_ = std::uint64_t{1} << 63;
    Session session_;
    detail::LocalStates locals_{session_.runtime_, [this](std::string text, TextLines lines) {
                                    return text_edit_state(std::move(text), lines);
                                }};
    std::vector<Command> commands_;
    Value<CommandObjectIds> objects_ = CommandObjectIds{};
    // What a loaded view reaches by name: the bindable states, string computed values and registered commands.
    ViewScope names_;
    detail::StateRuleMap rules_;
    std::optional<CommandRegistry> registry_;
    ValidationContext actions_;
    // The generated actions of bound controls, whose commands commands_ holds once a presentation shows them.
    std::set<std::string, std::less<>> bound_;
    std::function<Element()> compose_;
    std::unique_ptr<View> accepted_;
    // The paint before the accepted one, whose storage the next paint takes over.
    mutable UiDrawList spare_;
    // Requested offsets under the scroll boxes' author IDs. Layout clamps them; an acceptance keeps what was
    // requested of each box it lays out, and stores the clamped offset of a box nothing requested.
    Offsets offsets_;
    // The scroll boxes of the candidate laid out last, which scroll() returns while a replacement is composed
    // again so its scrollbars match it.
    std::optional<std::map<std::string, ScrollBox, std::less<>>> laid_out_;
    // How each virtual collection was laid out, and what the candidate being composed uses in its place.
    VirtualLayouts virtuals_;
    std::optional<VirtualLayouts> arranging_;
    // The row that ended a virtual collection when more were requested on that side, so that they are requested once.
    struct LoadRequest {
        std::string end;        // Empty for a collection without rows.
        bool succeeded = false; // A command that did not is requested again after that end was scrolled away.
    };
    std::map<std::pair<std::string, bool>, LoadRequest> loads_; // By author ID and whether it is the trailing end.
    // The Slider holding a pointer, by author ID and pointer identity, never by tree handle.
    struct SliderDrag {
        std::string id;
        PointerId pointer;
    };
    std::optional<SliderDrag> slider_;
    // The table column a pointer resizes, by its handle's author ID: where the press was along the header, the width the
    // column had then and the one requested last.
    struct ColumnDrag {
        std::string id;
        PointerId pointer;
        float from = 0, width = 0, requested = 0;
    };
    std::optional<ColumnDrag> column_;
    // The floating panel a pointer moves, by author ID: where the press was and the panel's corner then.
    struct PanelDrag {
        std::string id;
        PointerId pointer;
        Point from, origin;
    };
    std::optional<PanelDrag> panel_;
    // The number field a pointer scrubs, and its draft text when the scrub started.
    NumberDragDispatcher scrub_;
    std::map<std::uint32_t, Held> held_; // By pointer.
    Modifiers modifiers_;                // Those of the event being routed, for the commands it requests.
    std::string scrub_origin_;
    // The x where Up or Down began in a multiple-line field, valid while the field keeps the owner and revision that
    // movement produced, so a short row does not lose the column.
    struct VerticalGoal {
        std::string id;
        std::uint64_t owner = 0, revision = 0;
        float x = 0;
    };
    std::optional<VerticalGoal> vertical_;
    // The text field a pointer drags a selection in, by author ID and pointer identity.
    TextPointerDispatcher text_pointer_;
    // The steps of the editing lifetimes edited last, by owner, the latest at the end.
    std::vector<std::pair<std::uint64_t, TextHistory>> text_histories_;
    // Where that pointer was last, and the host time its field last scrolled for it.
    struct SelectionDrag {
        Point point;
        bool words = false;
        CommandSource source = CommandSource::pointer;
        std::optional<double> since;
    };
    std::optional<SelectionDrag> selection_drag_;
    // What frame() shows while RuntimeOptions::text_editing has something to show: the accepted paint with it.
    struct EditedFrame {
        TextEditingPaint editing;
        UiDrawList paint;
    };
    std::optional<EditedFrame> edited_frame_;
    CaretBlink caret_blink_;
    // The field and the revision of its text that the caret blinks for.
    struct CaretKey {
        std::string id;
        std::uint64_t owner = 0, revision = 0;
        bool operator==(const CaretKey&) const = default;
    };
    std::optional<CaretKey> caret_key_;
    double caret_since_ = 0;          // When caret_blink_ last started,
    CaretBlinkOptions blink_options_; // and how it blinks.
    // Row dragging in each ListView and TreeView that reorders, and tab dragging in each DockSpace that rearranges,
    // by author ID: its dispatcher, what the accepted presentation routes, which names the state and command it
    // requests, and the drag it last staged, before the state's checks.
    struct RowDrag final {
        using Shown = CollectionDrag;
        using Routing = CollectionReorder;
        static const std::map<std::string, Routing, std::less<>>& routes(const View&);
        CollectionDragDispatcher dispatcher;
        Routing routing;
        std::optional<Shown> staged;
    };
    struct TabDrag final {
        using Shown = DockDrag;
        using Routing = DockControl;
        static const std::map<std::string, Routing, std::less<>>& routes(const View&);
        DockDragDispatcher dispatcher;
        Routing routing;
        std::optional<Shown> staged;
    };
    // Typed drags between nodes, by the command of their route: the route, the scope the accepted presentation read
    // and the drag it last staged.
    struct NodeDrag final {
        using Shown = TypedDrag;
        using Routing = detail::DropRouting;
        static const std::map<std::string, Routing, std::less<>>& routes(const View&);
        DragDropDispatcher dispatcher;
        Routing routing;
        std::optional<Shown> staged;
    };
    std::vector<std::unique_ptr<DragDropRoute>> drop_routes_;
    std::uint64_t presented_writes_ = 0; // The graph's writes() when the accepted presentation was published.
    bool reads_only_state_ = false;      // Whether compose_ reads nothing that can change but this runtime.
    // Runs the work of a change whose states and presentation stand.
    void run_accepted(const Change&);
    std::map<std::string, NodeDrag, std::less<>> node_drags_;
    std::map<std::string, RowDrag, std::less<>> row_drags_;
    std::map<std::string, TabDrag, std::less<>> tab_drags_;
    // The text field holding an open composition: its author ID, the action its command answers and the state it
    // last presented, which a cancel edits even after the field leaves the presentation.
    struct Composing {
        std::string id, action;
        TextEditState state;
    };
    std::optional<Composing> composing_;
    // The focused number input that applies its draft when focus leaves it, with the draft it had when it took focus or
    // last agreed with its value.
    struct Entered {
        std::string id;
        std::uint64_t owner = 0;
        std::string text;
    };
    std::optional<Entered> entered_;
    // The session the recording plays back to while recording, and the diagnostic that stopped it.
    std::optional<ReplaySession> replay_;
    std::optional<Diagnostic> replay_error_;
    ReplayArguments replayed_arguments_; // The control arguments the recording's current view declares.
    // The target styles playback was last given, which can differ from the accepted ones while both show the same.
    SharedStyles replayed_styles_;
    mutable bool unrecorded_ = false; // Whether the presentation changed since playback was last brought to it.
    std::map<std::string, Point> replayed_offsets_; // Of the scroll boxes that ease, as last recorded.
    CommandExecutor executor_;
    std::uint64_t generation_ = 0, sequence_ = 0;
};

} // namespace kumihimo::authoring
