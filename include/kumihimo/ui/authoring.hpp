#pragma once

#include <kumihimo/reactive/runtime.hpp>
#include <kumihimo/commands/arguments.hpp>
#include <kumihimo/input/collection_drop_target.hpp>
#include <kumihimo/input/dock_drop_target.hpp>
#include <kumihimo/input/text_edit.hpp>
#include <kumihimo/style/font_roles.hpp>
#include <kumihimo/style/style_sheet.hpp>
#include <kumihimo/ui/serialization.hpp>
#include <kumihimo/layout/layout_box.hpp>
#include <kumihimo/render/external_texture.hpp>
#include <kumihimo/ui/dock_layout.hpp>
#include <kumihimo/ui/shape_fill.hpp>
#include <kumihimo/ui/typed_shader.hpp>
#include <kumihimo/style/vector_path.hpp>
#include <concepts>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <span>

namespace kumihimo::authoring {
namespace detail {
struct ElementData;
struct Lowerer;
struct Lowered;
class RowIndex;
struct TableColumns;
class RowEditor;
template<class Item> struct RowEdit;
template<class Item> struct RowStore;
class RowHeights;
struct ViewLoader;
} // namespace detail
class Element;
class Runtime;
class ViewScope;

// Owned literals or weak references to the ordinary reactive graph.
template<class T> class Value final {
public:
    Value(T value) : value_(std::move(value)) {}
    Value(Signal<T> value) : value_(std::move(value)) {}
    Value(Computed<T> value) : value_(std::move(value)) {}
    Value(const char* value)
        requires std::is_same_v<T, std::string>
        : value_(std::string(value)) {}
    // The value now: the literal, or the state or computed value as C++ code reads it.
    T read() const {
        return std::visit(
            [](const auto& value) -> T {
                if constexpr (std::is_same_v<std::decay_t<decltype(value)>, T>)
                    return value;
                else
                    return value.read();
            },
            value_);
    }

private:
    T snapshot(const ReactiveRuntime& runtime) const {
        return std::visit(
            [&](const auto& value) -> T {
                if constexpr (std::is_same_v<std::decay_t<decltype(value)>, T>)
                    return value;
                else
                    return runtime.snapshot(value);
            },
            value_);
    }
    // The value as snapshot() gives it, not copied, and the same object until it changes. A literal is this Value's own
    // and lasts only as long as it does.
    std::shared_ptr<const T> share_snapshot(const ReactiveRuntime& runtime) const {
        return std::visit(
            [&](const auto& value) -> std::shared_ptr<const T> {
                if constexpr (std::is_same_v<std::decay_t<decltype(value)>, T>)
                    return {std::shared_ptr<const void>(), &value};
                else
                    return runtime.share_snapshot<T>(value);
            },
            value_);
    }
    // The value as read() gives it, not copied. A literal is this Value's own and lasts only as long as it does.
    std::shared_ptr<const T> share() const {
        return std::visit(
            [](const auto& value) -> std::shared_ptr<const T> {
                if constexpr (std::is_same_v<std::decay_t<decltype(value)>, T>)
                    return {std::shared_ptr<const void>(), &value};
                else
                    return kumihimo::detail::ReactiveIdentity::share<T>(value);
            },
            value_);
    }
    // Changes whenever the value does; 0 for a literal.
    std::uint64_t revision() const {
        return std::visit(
            [](const auto& value) -> std::uint64_t {
                if constexpr (std::is_same_v<std::decay_t<decltype(value)>, T>)
                    return 0;
                else
                    return value.revision();
            },
            value_);
    }
    std::variant<T, Signal<T>, Computed<T>> value_;
    friend struct detail::Lowerer;
    friend class Runtime;
    friend class ViewScope;
    friend struct detail::ViewLoader;
};

// The widths a person gave a table's columns, in logical units by column key. A column without one has the width its
// TableColumn declares, and a key no column has is kept for when the column returns.
struct ColumnWidths {
    std::map<std::string, float, std::less<>> points;
    bool operator==(const ColumnWidths&) const = default;
};

// The states a control can be bound to: a Checkbox's or Switch's checked value or a Dropdown's open state, a text
// field's editing state, an integer or decimal Slider's value, a NumberInput's accepted number, a SplitPane's first-pane size, a Dropdown's or
// Tabs' selected key, a ColorPicker's color and the widths of a table's columns.
template<class T>
concept BindableState = std::is_same_v<T, bool> || std::is_same_v<T, TextEditState> || std::is_same_v<T, int> ||
                        std::is_same_v<T, float> || std::is_same_v<T, double> || std::is_same_v<T, std::string> ||
                        std::is_same_v<T, HsvColor> || std::is_same_v<T, ColumnWidths>;
namespace detail {
// The generated action of the state at this reactive path, or the diagnostic that rejects binding it.
Result<std::string> state_action(const std::string& path);
}
// A control's two-way binding to named state, made by bind(). The control presents the state and requests the
// generated command state.<name>, which the runtime facade registers when a presentation first shows the control
// and which stages the control's new value as a Change. A binding never writes state directly.
template<BindableState T> class Binding final {
public:
    const Signal<T>& state() const noexcept { return state_; }
    // The generated action and command ID, state.<name>; empty when the state cannot be bound.
    const std::string& action() const noexcept { return action_; }

private:
    explicit Binding(Signal<T> state) : state_(std::move(state)) {
        try {
            auto action = detail::state_action(state_.path());
            if (action)
                action_ = std::move(*action.value);
            else
                error_ = std::move(action.diagnostics.front());
        } catch (const ReactiveError& error) {
            error_ = error.diagnostic();
        }
    }
    Signal<T> state_;
    std::string action_;
    std::optional<Diagnostic> error_; // Reported when the bound control is lowered.
    template<BindableState U> friend Binding<U> bind(Signal<U>);
    friend struct detail::Lowerer;
};
// Binds a control to state that the runtime created with Runtime::state or Scope::state and a name of a lower-case
// letter followed by lower-case letters, digits or underscores, at most 122 bytes, or 100 in a Scope. The command of
// a Scope's state is local.<instance>.<name>. Other state, including expired
// handles, is reported when the control is lowered.
template<BindableState T> Binding<T> bind(Signal<T> state) { return Binding<T>(std::move(state)); }

// A command that Runtime::command registered. Only the runtime makes one, so a control given a handle in place of
// an action name requests a command the application registered rather than a name spelled again by hand. Copies
// name the same command; the handle owns nothing and stays a plain value after the runtime is destroyed.
class CommandHandle final {
public:
    // The command's ID, which is also the action name the controls given this handle request.
    const std::string& id() const noexcept { return id_; }
    // The arguments a control given this handle requests the command with; empty for none.
    const CommandArguments& arguments() const noexcept { return arguments_; }
    // The command's typed parameters, in order, as it was registered with them.
    const std::vector<CommandParameter>& parameters() const noexcept {
        static const std::vector<CommandParameter> none;
        return parameters_ ? *parameters_ : none;
    }
    // The same command, requested with these arguments in place of any earlier ones, such as one row's ID, so
    // several controls request one registered command each with its own. The runtime validates them against the
    // command's parameters, with their defaults, whenever a control requests it, as Runtime::invoke does.
    CommandHandle with(CommandArguments arguments) const {
        auto made = *this;
        made.arguments_ = std::move(arguments);
        return made;
    }
    // Handles are equal when they name one command with the same arguments.
    bool operator==(const CommandHandle& other) const { return id_ == other.id_ && arguments_ == other.arguments_; }

private:
    CommandHandle(std::string id, std::vector<CommandParameter> parameters)
        : id_(std::move(id)),
          parameters_(std::make_shared<const std::vector<CommandParameter>>(std::move(parameters))) {}
    std::string id_;
    CommandArguments arguments_;
    std::shared_ptr<const std::vector<CommandParameter>> parameters_;
    friend class Runtime;
};

struct Props {
    std::optional<std::string> id;
    std::vector<std::string> classes;
    StyleDeclarations style;
    // Optional caller-declared UTF-8 expression range, never a C++ line number.
    std::optional<SourceLocation> source;
    // The theme font role of this element's text, lowered as its font_role_class after `classes`. Instance style
    // values, such as a font size, still replace what the role's theme rule sets.
    std::optional<FontRole> font_role;
    // Leaves the element itself out of pointer hits while its children keep theirs, for a box that only places others
    // over something else, such as the full-screen layout of a HUD or of tools over a viewport. A widget that only
    // shows something, namely Card, Notice, ProgressBar, Spinner, LinePlot and StackedBarPlot, leaves its generated
    // parts out as well, not a Card's children or a Notice's buttons. A SplitPane leaves the boxes of its panes out,
    // not its handle.
    bool pointer_through = false;
};
struct ButtonProps {
    Props node;
    Value<bool> disabled = false;
    // Optional SVG markup in the vector_image subset, shown before the label; empty shows none.
    std::string icon;
    // What the control is called in semantics, for assistive technology and programs, in place of its label: a control
    // that shows only an icon, or one of many with the same label. Keep the visible words in it. The control needs a
    // stable node ID; the generated <id>-name Text that holds the name is not displayed.
    std::optional<Value<std::string>> accessible_name;
};
struct IconProps {
    Props node;
    // What the icon says in semantics, as an `image`, when it carries meaning by itself. Without it the icon is
    // decorative and has no entry. It needs a stable node ID, as ButtonProps::accessible_name does.
    std::optional<Value<std::string>> accessible_name;
};
struct CheckboxProps {
    Props node;
    Value<bool> disabled = false;
    std::optional<Value<std::string>> accessible_name; // As ButtonProps::accessible_name.
};
using SwitchProps = CheckboxProps;
struct TextInputProps {
    Props node;
    Value<bool> disabled = false;
    // TextInput and TextEditor can omit the textual selection and composition details.
    bool show_selection_details = true;
};
struct NumberInputProps {
    Props node;
    Value<bool> disabled = false;
    // Whether an input bound to its value applies a changed draft when focus leaves it, as Enter does; a draft that is
    // not a number in the range then returns to the value. The runtime facade routes it, so an input whose command the
    // host writes takes no such option.
    bool apply_on_blur = false;
};
struct TextEditorProps {
    Props node;
    Value<bool> disabled = false;
    bool show_selection_details = true; // As TextInputProps::show_selection_details.
    // The most logical units the <id>-field part grows to with its rows, including its border and padding; longer text
    // scrolls inside it. Without it the field shows every row.
    std::optional<float> max_field_height;
};
struct SearchBoxProps {
    Props node; // Required stable ID; generated parts use it as a prefix.
    Value<bool> disabled = false;
    // Muted <id>-placeholder Text shown while the presented query is empty; empty composes none.
    std::string placeholder;
};
// The chooser a FilePathInput's browse command asks the host to open. Kumihimo opens no dialog and
// reads no file system; the host maps the mode to its platform's file or folder chooser.
enum class FileDialogMode : std::uint8_t {
    open_file,     // Choose one existing file.
    save_file,     // Name a file to write, which may not exist yet.
    choose_folder, // Choose one folder.
};
// One entry of a chooser's file type list: a label such as "Images" and extensions without the leading
// dot, such as "png". Extensions compare ASCII case-insensitively. An empty extension list matches every file.
struct FileTypeFilter {
    std::string label;
    std::vector<std::string> extensions;
    bool operator==(const FileTypeFilter&) const = default;
};
// What a host's chooser is configured with. Folder choosers use no filters.
struct FileDialogOptions {
    FileDialogMode mode = FileDialogMode::open_file;
    std::string title; // Chooser title; empty lets the host choose one.
    std::vector<FileTypeFilter> filters;
    bool operator==(const FileDialogOptions&) const = default;
};
// One browse request: the options, the committed path the chooser starts from, and the path state it was
// made against. The host opens its chooser from it, possibly asynchronously, and applies the outcome with
// apply_file_dialog_choice.
struct FileDialogRequest {
    FileDialogOptions options;
    std::string initial_path; // The committed path text, never a preedit; the host interprets it.
    std::uint64_t owner = 0, revision = 0;
    bool operator==(const FileDialogRequest&) const = default;
};
// Commands requested by a FilePathInput.
struct FilePathInputActions {
    std::string edit;   // The path field's edit command: the host applies TextEditRequests to the path.
    std::string browse; // The browse button: the host opens its chooser from a FileDialogRequest.
};
struct FilePathInputProps {
    Props node;                   // Required stable ID; generated parts use it as a prefix.
    Value<bool> disabled = false; // Disables the path field and the browse button.
    // Muted <id>-placeholder Text shown while the presented path is empty; empty composes none.
    std::string placeholder;
    std::string browse_label = "Browse\xe2\x80\xa6"; // U+2026 HORIZONTAL ELLIPSIS
    // The host's observation of the path, such as "File not found", composed as the <id>-status Text below
    // the field while nonempty. Kumihimo does not check paths; the host does, for example with its file system.
    std::string status;
    // Appended to the <id>-path field and the <id>-browse button, such as a shared control class.
    std::vector<std::string> part_classes;
};
// One VectorInput component: a compact number_input named by its own label, with its own
// host-owned draft and command. The key is unique within the vector and forms generated IDs.
struct VectorComponent {
    std::string key;
    Value<std::string> label;
    Value<TextEditState> draft;
    std::string action;
};
using VectorInputProps = NumberInputProps; // For every component.
// Inclusive decimal bounds and a positive adjustment step for NumberInput drafts.
// Direct entry need not land on a step.
struct NumberRange {
    double minimum = 0;
    double maximum = 100;
    double step = 1;
    bool operator==(const NumberRange&) const = default;
};
// Whole-string, locale-independent ASCII -?(0|[1-9][0-9]*)(\.[0-9]+)? within the bounds;
// rejects whitespace, '+', exponents, NaN/infinity and empty text. Negative zero is zero.
Result<double> parse_number(NumberRange, std::string_view text);
// Shortest fixed decimal that round-trips the value; zero is "0", nonfinite values are "".
std::string format_number(double);
// Moves `steps` steps from a finite value, clamps to the bounds and keeps the decimal places of
// the value and step, so 0.2 + 0.1 yields 0.3.
Result<double> step_number(NumberRange, double value, int steps);
struct DropdownOption {
    std::string key;
    std::string label;
    std::string action;
    bool disabled = false;
};
struct DropdownProps {
    Props node;
    bool expanded = false;
    bool disabled = false;
};
// Integer stops include both endpoints; step must divide the range exactly.
struct SliderRange {
    int minimum = 0;
    int maximum = 100;
    int step = 1;
    bool operator==(const SliderRange&) const = default;
};
struct SliderProps {
    Props node;
    bool disabled = false;
    // A decimal Slider presents a value between its stops where it is, while input still requests stops. Its range
    // may end between steps, the maximum then being the last stop, and may hold up to 1000000 stops. An integer
    // Slider rejects it with slider_continuous.
    bool continuous = false;
    // As ButtonProps::accessible_name. Semantics then report the presented value apart from the name, so a Slider
    // whose `caption` part a style does not display keeps both. The runtime facade rejects one that displays no caption
    // and has no name.
    std::optional<Value<std::string>> accessible_name;
};
struct ProgressBarProps {
    Props node;             // Required stable ID; generated parts use it as a prefix.
    bool show_value = true; // Show the <id>-value percentage beside the label while determinate.
};
struct SpinnerProps {
    Props node; // Required stable ID; generated parts use it as a prefix.
};
// One line of a LinePlot: a value per sample position, oldest first. A missing or non-finite value breaks the
// line, so an unmeasured sample shows as a gap, never as zero.
struct PlotSeries {
    std::string key;   // Unique in the plot; forms the <id>-series-<key> IDs, so letters, digits, '-' and '_'.
    std::string label; // Legend and summary name, such as "CPU update".
    std::vector<std::optional<double>> values;
    Color color{0.25f, 0.5f, 0.85f, 1};
    bool operator==(const PlotSeries&) const = default;
};
// A horizontal line across a LinePlot at a value of reference, such as a frame budget.
struct PlotReference {
    std::string label;
    double value = 0;
    Color color{0.8f, 0.3f, 0.25f, 1};
    bool operator==(const PlotReference&) const = default;
};
// The values at the bottom and top of a plot.
struct PlotRange {
    double minimum = 0;
    double maximum = 1;
    bool operator==(const PlotRange&) const = default;
};
inline constexpr std::size_t max_line_plot_samples = 16384;
inline constexpr std::size_t max_line_plot_series = 8;
inline constexpr std::size_t max_stacked_bar_plot_series = 16;
struct LinePlotProps {
    Props node;        // Required stable ID; generated parts use it as a prefix.
    std::string unit;  // Follows every presented value after a space, such as "ms"; empty shows none.
    float width = 320; // The plot area in logical units, at least 1 each.
    float height = 96;
    // The values at the area's bottom and top; automatic when absent: from the smaller of 0 and the lowest value
    // to a rounded step above the highest value or reference. Values outside the range are drawn at its edge.
    std::optional<PlotRange> range;
    // Sample positions across the width, the newest at the right edge, so a filling history does not stretch.
    // 0 means the number of samples.
    std::size_t capacity = 0;
    // The identity of each sample position, oldest first, such as the frame it measured; empty numbers them
    // from 1.
    std::vector<std::uint64_t> keys;
    std::optional<std::uint64_t> selected; // A key to mark and report.
    std::vector<PlotReference> references;
};
// Where a LinePlot draws, in plot-area coordinates: the origin at the top left, y downward.
struct LinePlotGeometry {
    PlotRange range;                              // The resolved range.
    std::vector<VectorPath> series;               // One path per series; one subpath per unbroken run of samples.
    std::vector<std::optional<float>> references; // Each reference's y; absent outside the range.
    std::optional<float> selected;                // The selected position's x.
    bool operator==(const LinePlotGeometry&) const = default;
};
// The plot's geometry, independent of any backend. Several samples in one logical-unit column of an unbroken
// run collapse to their lowest and highest values in sample order, so a spike survives while the path stays
// bounded by the area's width. An isolated sample is a zero-length subpath, drawn as a dot by a round cap.
// Reports the diagnostics LinePlot reports for its series and props.
Result<LinePlotGeometry> line_plot_geometry(std::span<const PlotSeries>, const LinePlotProps&);
// A StackedBarPlot's geometry: each path in `series` holds that series' segments, one rectangle per bar, to be
// filled. A position's bar is centered in its share of the width across `capacity` positions, and stacks the series
// in order from 0. A missing value adds no segment and values outside the range are cut at its edge. Where bars would
// be narrower than a logical unit, each unit column shows the bar with the highest total, so a spike survives.
// Reports the diagnostics StackedBarPlot reports for its series and props.
Result<LinePlotGeometry> stacked_bar_plot_geometry(std::span<const PlotSeries>, const LinePlotProps&);
// A value as plots present it: at most two decimals and no trailing zeros, such as 16.67 or 4.
std::string format_plot_value(double);
// A Spinner's ring holds spinner_dots dots; its head moves one dot clockwise every spinner_step_seconds,
// so one turn takes 0.8 seconds.
inline constexpr std::uint32_t spinner_dots = 8;
inline constexpr double spinner_step_seconds = .1;
// The step a Spinner shows `elapsed` host seconds after its work started, in [0, spinner_dots): the
// dot its head is on. Negative or non-finite times show step 0. Kumihimo reads no clock.
std::uint32_t spinner_step(double elapsed);
// How urgent a toast is. Info and success toasts project the polite `status` role; warning and error toasts
// project the assertive `alert` role. Each severity has its own mark color.
enum class ToastSeverity : std::uint8_t { info, success, warning, error };
// One notification of a ToastStack: an operation's result or an error the person should notice.
struct Toast {
    std::string key;     // Unique and nonempty within the stack; forms <stack>-<key>.
    std::string message; // Nonempty; names the toast. Say what happened, not only that something did.
    ToastSeverity severity = ToastSeverity::info;
    std::string action_label;   // Optional button text, such as "Undo"; requires `action`.
    std::string action;         // The command the action button requests; requires `action_label`.
    std::string dismiss_action; // The command the Dismiss button requests; empty leaves the button out.
    // What each button requests its command with, such as CommandHandle::arguments(); empty for none.
    CommandArguments action_arguments;
    CommandArguments dismiss_arguments;
};
// A notification on its own, which its container places; the fields are a Toast's.
struct NoticeProps {
    Props node; // Required stable ID; generated parts use it as a prefix.
    ToastSeverity severity = ToastSeverity::info;
    std::string action_label;
    std::string action;
    std::string dismiss_action;
    CommandArguments action_arguments;
    CommandArguments dismiss_arguments;
    Props button; // Classes, styles and source for the action and Dismiss buttons; IDs are generated.
};
struct ToastStackProps {
    Props node;        // Required stable ID; generated parts use it as a prefix.
    float width = 320; // Logical width of every toast.
    float inset = 16;  // Distance from the parent's padding box at the right and bottom.
    Props button;      // Classes, styles and source for every action and Dismiss button; IDs are generated.
};
// Seconds a toast of this severity stays without being dismissed: toast_seconds for info and success, and
// none for warning and error, which stay until the host dismisses or replaces them. Kumihimo reads no clock.
inline constexpr double toast_seconds = 5;
std::optional<double> toast_duration(ToastSeverity);
// Which end of a StatusBar an item sits at: leading items follow one another from the left edge and give way
// first when the bar is too narrow; trailing items keep the right edge.
enum class StatusPlacement : std::uint8_t { leading, trailing };
// One piece of application state a StatusBar shows, such as "3 items selected".
struct StatusItem {
    std::string key;  // Unique and nonempty within the bar, other than title, leading and trailing; forms <bar>-<key>.
    std::string text; // Nonempty; say what it reports, such as "17 items", not only a bare number.
    StatusPlacement placement = StatusPlacement::leading;
};
struct StatusBarProps {
    Props node; // Required stable ID; generated parts use it as a prefix.
    Props item; // Classes, styles and source for every item Text; IDs are generated.
};
// One step of a Breadcrumb path, from the root to the current location, such as Scene in Scene > Cube.
struct BreadcrumbItem {
    std::string key;    // Unique and nonempty within the path, other than title, overflow and overflow-label.
    std::string text;   // Nonempty; the step's own name, which names its button or text entry.
    std::string action; // The command that goes to this step; required for every item but the last, which has none.
};
struct BreadcrumbProps {
    Props node;                // Required stable ID; generated parts use it as a prefix.
    Props item;                // Classes, styles and source for every step; IDs are generated.
    std::string separator;     // Text between steps; empty uses U+203A, a single right-pointing angle quotation mark.
    std::size_t max_items = 0; // Most steps shown; 0 shows every step, otherwise at least 2.
    // The command the <id>-overflow button requests when steps are hidden, such as opening a menu of them.
    // Required with max_items.
    std::string overflow_action;
};
// Clamp a finite normalized position to [0,1], then round to the nearest stop
// (ties toward maximum). Invalid ranges/positions return actionable diagnostics.
Result<int> slider_value_at(SliderRange, double position);

struct SplitPaneLimits {
    float minimum_first = 80;
    float minimum_second = 80;
    float handle_size = 8;
};
struct SplitPaneProps {
    Props node; // A stable ID is required; generated parts use this ID as a prefix.
    SplitPaneLimits limits;
    std::string label = "Resize panes";
    bool disabled = false;
};
// A scroll box as a scrollbar beside it presents it: the padding-box size its content scrolls in, and its
// scroll geometry. Compose a Vertical or HorizontalScrollbar from viewport.height or viewport.width and
// geometry.
struct ScrollBox {
    Size viewport;
    ScrollGeometry geometry;
    bool operator==(const ScrollBox&) const = default;
};
struct ScrollbarProps {
    Props node; // Required stable ID; reserve <id>-before, <id>-thumb and <id>-label.
    // Author ID of the scroll box this scrollbar moves. The runtime facade captures the thumb of a scrollbar
    // only through it and rejects a scrollbar without one; a host that routes its own ScrollbarDispatcher
    // names the box there instead.
    std::string target;
    float minimum_thumb = 18;
    bool disabled = false;
    bool hovered = false;
    bool focused = false;
};
enum class PopupSide { bottom, top, left, right };
struct PopupProps {
    Props node;
    bool open = false;
    PopupSide side = PopupSide::bottom;
    float gap = 4;
};
struct TooltipProps {
    Props node;
    // Whether it shows, for a host that decides. Without it the runtime facade shows the Tooltip while its anchor or a
    // node in it is hovered or focused; a presentation without the facade keeps it hidden.
    std::optional<bool> open;
    PopupSide side = PopupSide::bottom;
    float gap = 4;
    // Seconds of Runtime::time() the anchor is hovered or focused before the facade shows it. Moving to another
    // anchor while a Tooltip shows takes no delay.
    float delay = 0;
};
// Commands the runtime facade requests for a Menu or ContextMenu; it routes the menu when `close` is set.
struct MenuActions {
    // Closes the open menu, for Escape, Cancel, Tab, a press outside it or its anchor leaving; the host clears its
    // open state.
    std::string close;
    // ContextMenu only: opens it at Change::position(), for a secondary press on its target or Shift+F10 on a focused
    // control within it; the host sets its open state and position. Needs `close`.
    std::string open;
};
struct DragPreviewProps {
    Props node;
    float offset = 14; // Logical units right of and below the pointer, or left of and above it once flipped.
};
struct ModalProps {
    Props node; // Required stable ID; compose it anywhere below the root.
    bool open = false;
    // The command the runtime facade requests to close it, for Escape, Cancel or its owner leaving; the host clears
    // its open state. Empty when the host routes the Modal itself.
    std::string close;
};
struct DialogProps {
    Props node;
    Props panel; // Defaults to centered, width-bounded, scrollable content.
    bool open = false;
    std::string close; // As ModalProps::close.
};
struct FloatingPanelProps {
    Props node; // Required stable ID; compose it anywhere below the root. Its offsets say where it first opens.
    bool open = false;
    // The command the close button requests, as do Escape and Cancel while focus is inside; the host clears its open
    // state. Empty for a panel without a close button.
    std::string close;
};
struct CardProps {
    Props node;
    // Shown above the children as the card's `title` part, `<id>-title` when the card has an ID; none when absent.
    std::optional<Value<std::string>> title;
};
struct ListItem {
    std::string key;
    std::string label;
    std::string action;
    bool disabled = false;
    // Optional SVG markup in the vector_image subset, shown before the label; empty shows none.
    std::string icon;
    // What the row requests its command with, such as CommandHandle::arguments(); empty for none.
    CommandArguments arguments;
};
// One CommandPalette row. The key is unique within the palette and forms generated IDs; the action is
// the command the row requests, mapped to its descriptor like any other action.
struct CommandPaletteItem {
    std::string key;
    std::string label;
    std::string category; // Muted text before the label; empty composes none.
    std::string shortcut; // Muted text at the row's end; empty composes none.
    std::string action;
    bool disabled = false;
    CommandArguments arguments; // What the row requests its command with; empty for none.
};
// Commands the runtime facade requests for a CommandPalette; it routes the palette when both are set.
struct CommandPaletteActions {
    std::string close;  // Closes the palette, for Escape and Cancel; the host clears its open state.
    std::string active; // Requested with Change::active(), the row Up/Down or Navigate makes active, wrapping.
};
struct CommandPaletteProps {
    Props node;   // Required stable ID of the Modal layer; generated parts use it as a prefix.
    Props panel;  // Classes, styles and source for the <id>-panel Column; its ID is generated.
    Props search; // Classes, styles and source for the <id>-search SearchBox; its ID is generated.
    bool open = false;
    std::string list_label = "Commands";
    std::string placeholder = "Type a command";
    std::string empty = "No matching commands."; // <id>-empty Text while there are no items.
    float list_height = 220;                     // The list's maximum height in logical units; it scrolls beyond it.
    // <id>-detail Text below the list, such as the active command's description or disabled reason;
    // empty composes none.
    std::string detail;
    // Instance style of the active row, after its generated layout. Empty by default, so the row's look fills it
    // with the `selection` token.
    StyleDeclarations active;
    // The runtime facade's commands; leave both empty when the host routes the palette itself. Setting one without
    // the other is rejected with palette_actions.
    CommandPaletteActions actions;
};
// One entry of a Menu or ContextMenu: a command, or a separator between commands.
struct MenuItem {
    std::string key;
    std::string label;
    std::string action;
    bool disabled = false;
    // Optional SVG markup in the vector_image subset, shown before the label; empty shows none.
    std::string icon;
    CommandArguments arguments; // What the item requests its command with; empty for none.
    // Muted text at the row's end, such as the keys that run the command. It is no part of the item's accessible name,
    // and the host handles the keys. Empty composes none.
    std::string shortcut;
    // Makes the entry a line that groups the commands around it and takes no input; the other fields say nothing. One
    // shows only between two commands, however many separators are there.
    bool separator = false;
    // Whether the item is checked, such as a panel the command shows and hides; nullopt for a command without a state.
    // The host owns it: requesting the command changes nothing. A menu with such an item keeps room for its mark on
    // every row.
    std::optional<bool> checked;
    // The item is one of several of which one is chosen: its mark is a dot instead of a check. Needs `checked`.
    bool radio = false;
};
// One command of a MenuBar menu, with `items` a submenu item that opens a nested menu beside it, or a separator.
struct MenuBarItem {
    std::string key;       // Unique and nonempty within its menu; forms <menu>-item-<key>.
    std::string label;     // The row's text, which also names its submenu.
    std::string action;    // The command; for a submenu item, the host opens its submenu, or closes it while open.
    bool disabled = false; // Disables the row and, for a submenu item, every nested item.
    std::vector<MenuBarItem> items; // Nonempty makes a submenu item; its submenu is <menu>-item-<key>-menu.
    CommandArguments arguments;     // What a command row requests its command with; empty for none.
    // Optional SVG markup in the vector_image subset, shown before the label; empty shows none.
    std::string icon;
    std::string shortcut;        // As MenuItem::shortcut; a submenu item, whose row ends in its arrow, shows none.
    bool separator = false;      // As MenuItem::separator.
    std::optional<bool> checked; // As MenuItem::checked; a submenu item has none.
    bool radio = false;          // As MenuItem::radio.
};
// One menu of a MenuBar: its trigger and its commands and submenu items.
struct MenuBarMenu {
    std::string key;    // Unique and nonempty within the bar; forms <id>-<key> and <id>-<key>-menu.
    std::string label;  // The trigger's text, which also names the menu.
    std::string action; // The trigger's activate command: the host opens this menu, or closes it while open.
    std::vector<MenuBarItem> items;
    bool disabled = false; // Disables the trigger and every item.
};
struct MenuBarProps {
    Props node;                      // Required stable bar ID; generated parts use it as a prefix.
    Props trigger;                   // Classes, styles and source for every trigger; their IDs are generated.
    Props menu;                      // Classes, styles and source for every menu and submenu popup.
    std::optional<std::string> open; // The key of the open menu, or nullopt while every menu is closed.
    // Keys of the open submenu items, outermost first: the first names an item of the open menu and each
    // later one an item of the submenu before it. Empty while no submenu is open.
    std::vector<std::string> submenus;
    // Instance style of the open menu's trigger, after its generated layout. Empty by default, so the trigger's look
    // fills it with the `control_hover` token.
    StyleDeclarations open_style;
};
using RadioOption = ListItem;
using TabOption = ListItem;
struct TreeItem {
    std::string key;
    std::string label;
    std::string action;
    // Required for branches, which have children, unless CollectionProps::toggle is given; both expand and collapse
    // request this command.
    std::string toggle_action;
    bool expanded = false;
    bool disabled = false;
    std::vector<TreeItem> children;
    // Optional SVG markup in the vector_image subset, shown before the label; empty shows none.
    std::string icon;
    // What activating the row requests `action` with; the toggle action takes none. Empty for none.
    CommandArguments arguments;
    // The item has children that `children` does not hold, such as ones the host reads when it is expanded. It is then
    // a branch, with a disclosure and `toggle_action`, open or closed. Ignored once `children` holds any.
    bool unloaded_children = false;
};
// A row drag in progress in a ListView or TreeView that the runtime facade routes: the dragged item's key, the
// pointer for a drag preview and the insertion point a release would drop on, if any.
struct CollectionDrag {
    std::string source;
    Point position;
    std::optional<CollectionDropTarget> target;
    bool operator==(const CollectionDrag&) const = default;
};
// Row dragging that the runtime facade routes for a ListView or TreeView. The runtime presents the drag in progress
// by staging it on `drag`, which the runtime made with Runtime::state, as a host change does: Runtime::validate
// checks can refuse a source or clear a target that would not move the item, and the composition reads the state to
// show feedback. A release over the target the state holds requests `command`, the ID of a typed command taking
// object_id `item` and `target` and enumeration `placement` (`before` or `after`).
struct CollectionReorder {
    Signal<std::optional<CollectionDrag>> drag;
    std::string command;
};
// The controlled selection of a multiselectable ListView or TreeView: every listed key is selected, and an
// empty list selects nothing. Keys are unique and name existing items, including collapsed descendants.
// Construct it explicitly, so `{}` still means an empty single selection.
struct MultipleSelection {
    explicit MultipleSelection(std::vector<std::string> keys) : keys(std::move(keys)) {}
    std::vector<std::string> keys;
    bool operator==(const MultipleSelection&) const = default;
};
template<class Item> class SharedRows;
template<class Item> class RowEdits;
template<class Item> SharedRows<Item> share_rows(std::vector<Item> rows);
// These rows after the edits, which are made in order. The result shares every row an edit does not touch, so both this
// and composing a collection with it cost what the edits and the realized rows do rather than all rows, apart from a
// small part for every few hundred. A collection shows what it would show given all rows anew. Diagnostics name
// the first edit that cannot be made, at /edits/<index>: an unknown key (`row_unknown`), an empty key or one another row
// has (`row_key`), a RowEdits::set with children (`row_children`) or more than 256 levels (`tree_depth`).
template<class Item> Result<SharedRows<Item>> edit_rows(const SharedRows<Item>&, RowEdits<Item>);
// The rows of a collection, which never change once shared, with what composing the collection needs to know of all of
// them. Copies share both. A collection given the same SharedRows again looks only at the rows it realizes, so with
// virtual rows an update costs the same for any number of them. A host makes one with share_rows, and others from it
// with edit_rows when some rows change, such as in a state or a computed value, and passes it to every composition; it
// equals only its own copies. Rows given as a vector are shared by each composition anew. Item is a ListItem, TreeItem,
// TableRow, DataGridRow, TreeTableRow or VirtualItem.
template<class Item> class SharedRows {
public:
    // All rows. Those of edit_rows are listed when this is first called, which copies every one.
    const std::vector<Item>& operator*() const;
    const std::vector<Item>* operator->() const { return &**this; }
    bool operator==(const SharedRows& other) const { return store_ == other.store_; }

private:
    friend SharedRows share_rows<Item>(std::vector<Item>);
    friend Result<SharedRows> edit_rows<Item>(const SharedRows&, RowEdits<Item>);
    template<class Row> friend std::vector<std::string> selectable_keys(const SharedRows<Row>&);
    friend struct detail::Lowerer;
    enum class Made { made };
    // No braced list converts to a deduced parameter, so one of rows always means the vector.
    template<class Tag>
        requires std::same_as<Tag, Made>
    SharedRows(Tag, std::shared_ptr<detail::RowStore<Item>> store) : store_(std::move(store)) {}
    std::shared_ptr<const detail::RowIndex> index() const;

    std::shared_ptr<detail::RowStore<Item>> store_;
};
template<class Item> struct detail::RowEdit {
    enum class Kind { set, replace, insert_before, insert_after, append, append_to, remove };
    Kind kind;
    std::string key;
    std::optional<Item> row;
};
// Changes of some rows for edit_rows. Each names a row by the key it has after the edits before it.
template<class Item> class RowEdits {
    using Kind = typename detail::RowEdit<Item>::Kind;

public:
    // Puts `row`, without children, in the place of the row with the key and keeps the rows below that one, such as for
    // another text, another key or a branch that expands. Collapsing or disabling a branch costs a look at each row
    // below it.
    void set(std::string key, Item row) { add(Kind::set, std::move(key), std::move(row)); }
    // Puts `row` and its children in the place of the row with the key and all rows below that one.
    void replace(std::string key, Item row) { add(Kind::replace, std::move(key), std::move(row)); }
    // Add a row with its children beside the row with the key, at the same level.
    void insert_before(std::string key, Item row) { add(Kind::insert_before, std::move(key), std::move(row)); }
    void insert_after(std::string key, Item row) { add(Kind::insert_after, std::move(key), std::move(row)); }
    // Adds a row with its children behind all others, at the first level.
    void append(Item row) { add(Kind::append, {}, std::move(row)); }
    // Adds a row with its children as the last child of the row with the key.
    void append_to(std::string parent, Item row)
        requires requires { row.children; }
    {
        add(Kind::append_to, std::move(parent), std::move(row));
    }
    // Removes the row with the key and those below it. A branch without its last child is a leaf, so `set` it where it is
    // expanded or names a toggle action.
    void remove(std::string key) { list_.push_back({Kind::remove, std::move(key), std::nullopt}); }
    bool empty() const { return list_.empty(); }

private:
    friend Result<SharedRows<Item>> edit_rows<Item>(const SharedRows<Item>&, RowEdits);
    void add(Kind kind, std::string key, Item row) { list_.push_back({kind, std::move(key), std::move(row)}); }
    std::vector<detail::RowEdit<Item>> list_;
};
// A scroll position as the logical row at the viewport's leading edge plus the offset within it.
struct VirtualAnchor {
    std::string key;
    float offset = 0;
    bool operator==(const VirtualAnchor&) const = default;
};
// One logical item of a VirtualGrid. The key is unique within it and forms <id>-item-<key>; the label names the item
// for assistive technology and may be empty for an item whose own Text names it.
struct VirtualItem {
    std::string key;
    std::string label;
    bool operator==(const VirtualItem&) const = default;
};
// How a VirtualGrid, or a collection with VirtualRows, was last laid out, which decides the items it realizes next.
// Runtime::virtual_layout keeps it for the one with an author ID; a host without the runtime facade starts from an empty
// one and keeps its own.
struct VirtualLayout {
    Size viewport;                       // Its padding box; empty before its first layout.
    float header = 0;                    // The height of what scrolls above its first line, such as a list's title.
    float covered = 0;                   // What a sticky header row covers at the top of the viewport.
    float offset = 0;                    // Its vertical scroll offset, used while no item anchors it.
    std::optional<VirtualAnchor> anchor; // The item at the leading edge and the offset within its line.
    std::optional<float> requested;      // A scroll offset to go to in the rows it is composed with, over its anchor.
    bool following = true;               // Whether a grid that follows its end still does.
    std::optional<std::string> reveal;   // The key of an item to bring into view with the least movement.
    std::vector<std::string> pinned;     // Items kept realized with the lines beside them, such as the focused one.
    // The heights of the measured items; a line without one uses the estimate.
    std::shared_ptr<const detail::RowHeights> heights;
    std::size_t slack = 0; // Lines realized beyond the overscan while the layout settles.
    // For a table with virtual columns: its horizontal scroll offset, the key of a column to bring into view with the
    // least movement and the columns kept realized, such as the one of the focused cell.
    float offset_x = 0;
    std::optional<std::string> reveal_column;
    std::vector<std::string> pinned_columns;
    bool operator==(const VirtualLayout& other) const;
};
// The commands that bring more rows to a virtual collection, each set only while there are more on that side. The runtime
// facade requests one when less than a viewport of rows is left there, at most once for each row that ends the
// collection on that side, and an empty collection requests `after`, or `before` without it. Leave a command out while
// its rows are on their way, or after it failed; setting it again requests it again.
struct VirtualLoading {
    std::optional<CommandHandle> before, after;
    bool operator==(const VirtualLoading&) const = default;
};
struct VirtualGridProps {
    Props node; // Required stable ID. Padding is zero and the gaps are the ones below.
    VirtualLayout layout;
    std::size_t columns = 1;  // At least 1, at most 64.
    float min_item_width = 0; // Positive: as many columns as fit items this wide, at most 64, in place of `columns`.
    float estimate = 40;      // The height of a line none of whose items was measured; positive.
    float column_gap = 0;
    float row_gap = 0;
    std::size_t overscan = 2; // Lines realized beyond each viewport edge, at most 64.
    bool follow_end = false;  // Stays at the end while items are added, until the user scrolls away.
    VirtualLoading loading;   // Only `before` with follow_end.
};
// Realizes only the rows of a collection near its viewport, so it can have any number of them. With `layout` from
// Runtime::virtual_layout, the runtime facade settles the realized rows, their measured heights and the scroll offset in
// one update, and keeps the row at the leading edge in place while others are added, removed or measured. The first and
// last enabled rows, the enabled rows beside the focused one, and the logical parents of a realized row stay realized
// for navigation. The collection needs a bounded height, and its padding and gap are the ones on its own node, zero by
// default. At most 1024 rows are realized at once.
struct VirtualRows {
    VirtualLayout layout;
    float estimate = 24;      // The height of a row that was never realized; positive.
    std::size_t overscan = 2; // Rows realized beyond each viewport edge, at most 64.
    bool follow_end = false;  // Stays at the end while rows are added, until the user scrolls away.
    VirtualLoading loading;   // Only `before` with follow_end.
};
struct CollectionProps {
    Props node; // Required stable ID; item keys are unique across the collection.
    bool disabled = false;
    std::optional<CollectionReorder> reorder; // ListView and TreeView only.
    std::optional<VirtualRows> virtual_rows;  // ListView and TreeView only; every row is realized without it.
    // ListView and TreeView only. What a row requests whose item names no `action`, and a TreeView branch whose item
    // names no `toggle_action`, so rows that all request one command need not each name it. Each is requested alike
    // for every row, `toggle` without arguments; the command reads which row it was from Change::control().
    std::optional<CommandHandle> select, toggle;
    // ListView and TreeView only. Fills every second shown row with the canvas token, counted over the rows expansion
    // shows; off by default.
    bool striped = false;
};
using ComboBoxOption = ListItem;
struct ExternalTextureProps {
    Props node;
    ExternalTextureFit fit = ExternalTextureFit::fill;
};
struct ComboBoxProps {
    Props node; // Required stable trigger ID; generated parts use it as a prefix.
    Props list; // Classes, styles and source for the <id>-list popup; its ID is generated.
    bool open = false;
    bool disabled = false; // Disables the trigger and every option.
    PopupSide side = PopupSide::bottom;
    float gap = 4;
};
// Commands requested by a SearchableComboBox's field.
struct SearchableComboBoxActions {
    std::string query;  // The field's edit command: the host applies TextEditRequests to the query.
    std::string toggle; // Opens or closes the list: the field's expand/collapse action and the arrow's press.
    // Makes another option active. The runtime facade requests it by ID, without arguments, when Up/Down or hover
    // moves the active option, with Change::active() naming the option; set it as props.active to accept it. Empty:
    // the runtime leaves the field's list alone, as for a list routed by SearchableComboBoxDispatcher.
    std::string active;
};
struct SearchableComboBoxProps {
    Props node; // Required stable field ID; generated parts use it as a prefix.
    Props list; // Classes, styles and source for the <id>-list popup; its ID is generated.
    bool open = false;
    bool disabled = false; // Disables the field and every option.
    // The option the list highlights and Enter would choose, projected as the listbox's selected option. It
    // names one of the supplied enabled options, or nullopt for none.
    std::optional<std::string> active;
    std::string placeholder;          // Muted <id>-placeholder Text while the presented query is empty; empty: none.
    std::string empty = "No matches"; // <id>-empty Text in the list while there are no options.
    float list_height = 200;          // The list's maximum height in logical units; it scrolls beyond it.
    PopupSide side = PopupSide::bottom;
    float gap = 4;
    // Instance style of the active option, after its generated layout. Empty by default, so the option's look fills
    // it with the `selection` token.
    StyleDeclarations active_style;
};
// Commands requested by a ColorPicker's trigger and panel controls. The host executes the area
// and hue commands with the color ColorPickerDispatcher requests.
struct ColorPickerActions {
    std::string toggle; // Trigger: opens or closes the panel.
    std::string area;   // Saturation/value area.
    std::string hue;    // Hue strip.
};
struct ColorPickerProps {
    Props node;  // Required stable trigger ID; generated parts use it as a prefix.
    Props panel; // Classes, styles and source for the <id>-panel popup; its ID is generated.
    bool open = false;
    bool disabled = false; // Disables the trigger and both panel controls.
    PopupSide side = PopupSide::bottom;
    float gap = 4;
    Size area{160, 120}; // Saturation/value area size in logical units; the hue strip shares its width.
};
class Element;
struct DockPanel;
// A panel tab drag in progress in a DockSpace that the runtime facade routes: the dragged panel's key, the pointer
// for a drag preview and the target a release would drop on, if any.
struct DockDrag {
    std::string panel;
    Point position;
    std::optional<DockDropTarget> target;
    bool operator==(const DockDrag&) const = default;
};
// Panel tab dragging that the runtime facade routes for a DockSpace. The runtime presents the drag in progress by
// staging it on `drag`, which the runtime made with Runtime::state, as a host change does: Runtime::validate checks
// can refuse a panel or clear a target, and the composition reads the state to show feedback, such as the target's
// indicator as DockSpaceProps::indicator. A release over the target the state holds requests `command`, the ID of a
// typed command taking `panel` and `target` (the stack's key) as strings or enumerations and enumeration `placement`
// (`center`, `left`, `right`, `top` or `bottom`).
struct DockRearrange {
    Signal<std::optional<DockDrag>> drag;
    std::string command;
};
struct DockSpaceProps {
    Props node;                                     // Required stable ID; generated parts use it as a prefix.
    SplitPaneLimits limits;                         // Horizontal splits' pane minima and handle size.
    std::optional<SplitPaneLimits> vertical_limits; // Vertical splits' limits; nullopt uses `limits`.
    std::string resize_action; // Requested by every split handle; route each handle with its SplitPaneDispatcher.
    // A drop preview in the DockSpace's padding-box coordinates, such as DockDropTarget::indicator, painted
    // above the panels as the <id>-indicator part; nullopt composes none.
    std::optional<Rect> indicator;
    // Tab dragging the runtime facade routes; a host composing the stages itself uses DockDragDispatcher.
    std::optional<DockRearrange> rearrange;
};
class InspectorRow;
struct AccordionSection;
struct ComboBoxParts;
struct MenuBarParts;
struct SearchableComboBoxParts;
struct ColorPickerParts;
struct PropertyGridProps {
    Props node;                 // Grid ID, classes, style and source; grid_columns and grid_rows are generated.
    GridTrack caption_column{}; // Content-sized by default.
    GridTrack control_column = GridTrack::fraction(1); // Remaining width by default.
    std::vector<std::string> caption_classes;          // Appended to each generated caption Label.
};
// If the parent cannot hold both minima, keep them and clip the overflow.
Result<float> split_pane_size_at(SplitPaneLimits, float available, float requested);

// One styled run of a RichText paragraph, such as a word in bold. LF in its text starts a new line.
struct RichSpan {
    std::string text;
    StyleDeclarations style;          // Applied to every Text the span becomes, such as text.weight or color.
    std::vector<std::string> classes; // Appended to every Text the span becomes.
};
// A run in bold: weight 700.
RichSpan Strong(std::string text);
// A command inside a RichText paragraph. Its text stays on one line and never wraps inside.
struct RichLink {
    std::string key;    // Unique and nonempty within the paragraph; forms <id>-link-<key>.
    std::string text;   // Nonempty, without LF.
    std::string action; // The command the link requests, such as opening a page or showing a section.
    bool disabled = false;
};
// One piece of a RichText paragraph: styled text, a link, or any element, such as an icon or a badge, that
// flows with the text as one unit that never wraps inside.
using RichContent = std::variant<RichSpan, RichLink, Element>;
struct RichTextProps {
    Props node; // Required stable ID; generated parts use it as a prefix.
    Props link; // Classes, styles and source for every link; IDs are generated.
};
// Immutable composition values. Copying shares descriptions, never state/owners.
class Element final {
public:
    Element(const Element&) = default;
    Element(Element&&) noexcept = default;
    Element& operator=(const Element&) = default;
    Element& operator=(Element&&) noexcept = default;

    // Modifiers return a new element composed again from the same arguments with changed node props, as if
    // those props had been passed in the first place: the composition's own rules, such as a Row's forced
    // direction, generated part IDs and their defaults, still apply. A later value for the same property
    // replaces an earlier one; different properties do not depend on order. The element itself is unchanged.
    // Compositions that cannot be composed again, such as the parts of a ComboBox, report
    // modifier_unsupported when lowered.
    Element id(std::string) const;
    Element classes(std::vector<std::string>) const; // Appended after the existing classes.
    Element style(const StyleDeclarations&) const;   // Each declared value replaces the existing one.
    Element source(SourceLocation) const;
    // Shorthands for style() with one declaration, in logical units where a length.
    Element width(float) const;
    Element width(Dimension) const;
    Element height(float) const;
    Element height(Dimension) const;
    Element gap(float) const;
    Element padding(float all) const;
    Element padding(float vertical, float horizontal) const;
    Element padding(Edges) const;
    Element grow(float) const;
    Element align(Align) const;
    Element align_self(AlignSelf) const;
    Element aspect_ratio(float) const;
    // Places the element at this column and row, from 0, of its Grid parent.
    Element grid_cell(std::uint16_t column, std::uint16_t row) const;
    Element justify(Justify) const;
    Element background(Color) const;
    Element color(Color) const;
    Element font_size(float) const;
    // Names the theme font role of the element's text; a later role replaces an earlier one.
    Element font_role(FontRole) const;
    // Declares the background's whole paint or geometry, replacing the earlier fill or shape of any kind.
    Element fill(const Fill&) const;
    Element shape(const Shape&) const;
    // Eases the properties `transition` names when this element's styles change, such as a fill on hover; the
    // runtime eases them under RuntimeOptions::transitions.
    Element transition(const Transition&) const;

private:
    explicit Element(std::shared_ptr<const detail::ElementData> data) : data_(std::move(data)) {}
    std::shared_ptr<const detail::ElementData> data_;
    friend struct detail::Lowerer;
    friend Element Document(SourcedDocument);
    friend Element Text(Value<std::string>, Props);
    friend Element Label(Value<std::string>, std::string, Props);
    friend Element Icon(std::string, IconProps);
    friend Element Spacer(Props);
    friend Element HorizontalSeparator(Props);
    friend Element VerticalSeparator(Props);
    friend Element Button(Value<std::string>, std::string, ButtonProps);
    friend Element Checkbox(Value<std::string>, Value<bool>, std::string, CheckboxProps);
    friend Element Switch(Value<std::string>, Value<bool>, std::string, SwitchProps);
    friend Element TextInput(Value<std::string>, Value<TextEditState>, std::string, TextInputProps);
    friend Element TextEditor(Value<std::string>, Value<TextEditState>, std::string, TextEditorProps);
    friend Element NumberInput(Value<std::string>, Value<TextEditState>, std::string, NumberInputProps);
    friend Element SearchBox(Value<std::string>, Value<TextEditState>, std::string, SearchBoxProps);
    friend Element FilePathInput(Value<std::string>, Value<TextEditState>, FilePathInputActions, FilePathInputProps);
    friend Element VectorInput(Value<std::string>, std::vector<VectorComponent>, VectorInputProps);
    friend Element Box(std::vector<Element>, Props);
    friend Element Row(std::vector<Element>, Props);
    friend Element Column(std::vector<Element>, Props);
    friend Element Stack(std::vector<Element>, Props);
    friend Element Grid(std::vector<Element>, Props);
    friend Element Center(std::vector<Element>, Props);
    friend Element Surface(std::vector<Element>, Props);
    friend Element Card(std::vector<Element>, CardProps);
    friend Element PropertyGrid(std::vector<InspectorRow>, PropertyGridProps);
    friend Element Portal(std::vector<Element>, Props);
    friend Element Popup(std::string, std::vector<Element>, PopupProps);
    friend Element Tooltip(std::string, Value<std::string>, TooltipProps);
    friend Element Tooltip(std::string, std::vector<Element>, TooltipProps);
    friend Element Menu(std::string, std::string, std::vector<MenuItem>, PopupProps, MenuActions);
    friend Element ContextMenu(std::string, std::string, Point, std::vector<MenuItem>, PopupProps, MenuActions);
    friend MenuBarParts MenuBar(std::string, std::vector<MenuBarMenu>, MenuBarProps);
    friend Element DragPreview(Point, std::vector<Element>, DragPreviewProps);
    friend Element Modal(std::vector<Element>, ModalProps);
    friend Element Dialog(Value<std::string>, std::vector<Element>, DialogProps);
    friend Element FloatingPanel(Value<std::string>, std::vector<Element>, FloatingPanelProps);
    friend Element CommandPalette(Value<std::string>, Value<TextEditState>, std::string,
                                  std::vector<CommandPaletteItem>, std::optional<std::string>, CommandPaletteProps);
    friend Element ListView(std::string, std::optional<std::string>, std::vector<ListItem>, CollectionProps);
    friend Element TreeView(std::string, std::optional<std::string>, std::vector<TreeItem>, CollectionProps);
    friend Element VirtualGrid(std::string, SharedRows<VirtualItem>, std::function<Element(std::size_t)>,
                               VirtualGridProps);
    friend Element RadioGroup(std::string, std::optional<std::string>, std::vector<RadioOption>, CollectionProps);
    friend Element Tabs(std::string, std::string, std::vector<TabOption>, std::vector<Element>, CollectionProps);
    friend Element Toolbar(std::string, std::vector<Element>, Props);
    friend Element ExternalTextureView(std::string, std::string, std::vector<Element>, ExternalTextureProps);
    friend Element Accordion(std::vector<AccordionSection>, CollectionProps);
    friend Element Dropdown(std::string, std::string, std::vector<DropdownOption>, std::string, DropdownProps);
    friend ComboBoxParts ComboBox(std::string, std::string, std::vector<ComboBoxOption>, std::string, ComboBoxProps);
    friend ComboBoxParts ComboBox(std::string, std::string, std::vector<ComboBoxOption>, const CommandHandle&,
                                  ComboBoxProps);
    friend SearchableComboBoxParts SearchableComboBox(std::string, Value<TextEditState>, std::optional<std::string>,
                                                      std::vector<ComboBoxOption>, SearchableComboBoxActions,
                                                      SearchableComboBoxProps);
    friend ColorPickerParts ColorPicker(std::string, HsvColor, ColorPickerActions, ColorPickerProps);
    friend Element Slider(std::string, int, SliderRange, std::string, SliderProps);
    friend Element ProgressBar(std::string, std::optional<double>, ProgressBarProps);
    friend Element Spinner(std::string, std::uint32_t, SpinnerProps);
    friend Element LinePlot(std::string, std::vector<PlotSeries>, LinePlotProps);
    friend Element StackedBarPlot(std::string, std::vector<PlotSeries>, LinePlotProps);
    friend Element ToastStack(std::vector<Toast>, ToastStackProps);
    friend Element Notice(std::string, NoticeProps);
    friend Element StatusBar(std::string, std::vector<StatusItem>, StatusBarProps);
    friend Element Breadcrumb(std::string, std::vector<BreadcrumbItem>, BreadcrumbProps);
    friend Element RichText(std::vector<RichContent>, RichTextProps);
    friend Element HorizontalSplitPane(Element, Element, float, std::string, SplitPaneProps);
    friend Element VerticalSplitPane(Element, Element, float, std::string, SplitPaneProps);
    friend Element DockSpace(std::string, const DockLayout&, std::vector<DockPanel>, DockSpaceProps);
};

// A loaded UI document's root composed as it was authored: every node keeps its kind, ID, classes, properties,
// events and extensions, so lowering presents the same nodes the document holds. Its events request the actions
// the runtime's commands register. With the source map that load_document_with_sources returns, each node keeps
// its authored spans, so a rejection at any later stage, such as an unknown action or a rejected layout, names the
// document's file and byte range. The document's own extensions are not composed. The element cannot be composed
// again: modifiers report modifier_unsupported, so style its nodes through the sheet.
Element Document(SourcedDocument);
Element Document(UiDocument);
namespace detail {
// An element whose lowering reports these diagnostics, for a composition that could not be made.
Element rejected_element(std::vector<Diagnostic> errors);
// This element, marked as one a later composition returns again only while everything it was composed from is
// unchanged, so that lowering can reuse what it lowered to.
Element reusable_element(Element element);
// The name under which the runtime facade's scope holds Session::open_list_, so that a composition that keeps its
// elements composes a ComboBox again when a list opens or closes; no view can write it.
inline constexpr std::string_view open_list_name = "<open list>";
// The same for Session::places_, where the floating panels are.
inline constexpr std::string_view panel_places_name = "<panel places>";
// This element with the rules of the loaded view it is the root of, which Presentation::sheets gives.
Element styled_element(Element element, StyleSheet sheet);
} // namespace detail
Element Text(Value<std::string>, Props = {});
// A read-only paragraph whose text mixes styles, links and inline elements and wraps as one flow. Text breaks
// after spaces and hyphens and between Japanese characters, never before closing punctuation or after opening
// punctuation; a word wider than the paragraph overflows. Each LF starts an <id>-line-<n> Row. Links are blue,
// underlined Tab stops that request their action. Projects a paragraph named by all of its text, holding a link
// entry for each link. Requires a stable ID.
Element RichText(std::vector<RichContent> content, RichTextProps = {});
// A Text naming the control with author ID `target` through `label_for`, which must resolve in the
// document. Hosts focus the target on a primary press through label_target(); the Label adds no
// activation, focus stop or semantic name of its own and leaves the target's name unchanged.
Element Label(Value<std::string> text, std::string target, Props = {});
// SVG markup in the vector_image subset, painted in a Box of its own: 16 by 16 units and not shrinking, unless the sheet
// or Props::style says otherwise. currentColor is the Box's text color, which it inherits. It takes no action and, without
// IconProps::accessible_name, has no semantic entry. Empty markup paints nothing, has no entry and keeps the Box.
Element Icon(std::string svg, IconProps = {});
// An empty Box taking the remaining main-axis space of its Row or Column: grow 1 unless Props::style
// sets grow. It is transparent to pointer hits and has no semantics. Set grow 0 with a width or
// height for a fixed space; Grid and Stack ignore grow.
Element Spacer(Props = {});
// A static divider: a Box with the separator marker and no action. It projects an unnamed
// `separator` semantic entry without actions, takes no focus and is transparent to pointer hits.
// HorizontalSeparator is a line 1 unit tall that spans a Column; VerticalSeparator is 1 unit wide
// and spans a Row. Each keeps its thickness (shrink 0) and paints a neutral background unless
// Props::style sets that height/width, shrink or background. It spans the cross axis only under
// stretch alignment, the default; otherwise set its length.
Element HorizontalSeparator(Props = {});
Element VerticalSeparator(Props = {});
// An ordinary activate action; the host maps it to a CommandRegistry descriptor. With ButtonProps::icon the
// Button is a centered Row of a decorative 16-unit vector_image Box (<id>-icon when the Button has an ID) and the
// label, 6 units apart unless Props::style sets direction, alignment or gap. The icon takes the Button's text
// color for currentColor and adds no name or semantic entry.
Element Button(Value<std::string> label, std::string action, ButtonProps = {});
// Requests the registered command, as Button(label, command.id()) would, with the arguments the handle carries;
// a Button given arguments needs a stable ID, which records them.
Element Button(Value<std::string> label, const CommandHandle& command, ButtonProps = {});
// Controlled value: activation only requests a host command. A row with a
// presentational "[x]" / "[ ]" marker Text and its <id>-label Text, the parts `marker` and `label`, which take
// the class <class>::<part> for each class of the Checkbox; it projects a
// checkbox named by the label with `selected` as its checked state. Requires a stable ID.
Element Checkbox(Value<std::string> label, Value<bool> checked, std::string action, CheckboxProps = {});
// Requests the registered command, as the form with command.id() would, with the arguments the handle carries.
Element Checkbox(Value<std::string> label, Value<bool> checked, const CommandHandle& command, CheckboxProps = {});
// Bound to state: requests the generated command, which toggles the state.
Element Checkbox(Value<std::string> label, Binding<bool> checked, CheckboxProps = {});
// The same controlled contract as an on/off switch: a 32x18 rounded <id>-track whose
// <id>-thumb sits at the start when off and the end when on, then the <id>-label Text.
// Projects a switch role; the track turns blue when on. Requires a stable ID.
Element Switch(Value<std::string> label, Value<bool> on, std::string action, SwitchProps = {});
Element Switch(Value<std::string> label, Value<bool> on, const CommandHandle& command, SwitchProps = {});
Element Switch(Value<std::string> label, Binding<bool> on, SwitchProps = {}); // Toggles the bound state.
// Controlled single-line observation: <id>-label, <id>-value (committed text) and byte
// selection Text children; an open composition presents its preedit instead. Projects a
// text_input named by its label whose value is the presented text. Requires a stable ID.
// The host routes edits through this activate owner.
Element TextInput(Value<std::string> label, Value<TextEditState> value, std::string action, TextInputProps = {});
// Bound to state: requests the generated command, which sets the state to the runtime's edit of the field.
Element TextInput(Value<std::string> label, Binding<TextEditState> value, TextInputProps = {});
// Controlled multiple-line observation with TextInput's parts: <id>-label, <id>-value (the
// presented text, one visual line per LF and wrapped to the field width) and the byte
// selection Text. Requires a TextLines::multiple state and a stable ID. Projects a
// text_editor named by its label whose value is the presented text. ui::Runtime routes edits,
// including Enter as an LF insertion and row-wise Home/End and Up/Down, through this activate owner.
Element TextEditor(Value<std::string> label, Value<TextEditState> value, std::string action, TextEditorProps = {});
Element TextEditor(Value<std::string> label, Binding<TextEditState> value, TextEditorProps = {}); // As TextInput.
// Controlled numeric draft: a row with <id>-label, an <id>-field holding the <id>-value
// draft Text, then presentational <id>-decrease / <id>-increase step parts. Projects a
// number_input named by its label whose value is the presented draft text. The host owns
// parsing (parse_number), stepping (step_number) and the accepted number; ui::Runtime requests
// edits, Enter/Escape, Up/Down and step-part presses through the action. Requires a stable ID.
Element NumberInput(Value<std::string> label, Value<TextEditState> draft, std::string action, NumberInputProps = {});
// Bound to the draft as TextInput is; parsing and stepping stay with the host.
Element NumberInput(Value<std::string> label, Binding<TextEditState> draft, NumberInputProps = {});
// Bound to the draft and to the accepted value within `range`: the generated command state.<draft> edits the draft,
// and applies, steps, scrubs or reverts it as a host command would, setting the value and the draft's
// format_number text, or the value's shortest text for a revert. A draft that is not a number in the range fails the
// change and stays as typed. The value is not watched: a host that sets it sets the draft's text too.
Element NumberInput(Value<std::string> label, Binding<TextEditState> draft, Binding<float> value, NumberRange range,
                    NumberInputProps = {});
// A double keeps every number as typed or stepped, where a float rounds it.
Element NumberInput(Value<std::string> label, Binding<TextEditState> draft, Binding<double> value, NumberRange range,
                    NumberInputProps = {});
// Controlled single-line search query: a row with the display-none <id>-label Text naming it, an
// <id>-field Row that grows and clips, holding the <id>-value query Text and, while the presented
// query is empty, the <id>-placeholder Text, then a presentational 20-unit <id>-clear part shown
// while the presented query is not empty. Projects a search_input named by its label whose value is
// the presented query, including any preedit. The host owns editing as for TextInput, maps Escape
// and presses on <id>-clear to clearing the query, and applies the query, for example with
// filter_items. Requires a single-line state and a stable ID.
Element SearchBox(Value<std::string> label, Value<TextEditState> query, std::string action, SearchBoxProps = {});
Element SearchBox(Value<std::string> label, Binding<TextEditState> query, SearchBoxProps = {}); // As TextInput.
// Controlled file or folder path with host-delegated browsing: a Column projecting a group named by its
// display-none <id>-label Text, holding an <id>-row Row with the <id>-path field and the <id>-browse
// Button, then the <id>-status Text while props.status is nonempty. <id>-path is a text_input named by
// <id>-label that grows and clips, holding the <id>-path-value Text and, while the presented path is
// empty, the <id>-placeholder Text; the host edits it as a TextInput through actions.edit. <id>-browse is
// an ordinary Button requesting actions.browse; the host answers it with file_dialog_request, its own
// chooser and apply_file_dialog_choice. Kumihimo opens no dialog and reads no file system. Requires a
// single-line state and a stable ID.
Element FilePathInput(Value<std::string> label, Value<TextEditState> path, FilePathInputActions,
                      FilePathInputProps = {});
// Controlled 2-4 component numeric vector (vec2/vec3/vec4): a row with the <id>-label Text and an
// <id>-fields row of components. Each component <id>-<key> holds <id>-<key>-label and an
// <id>-<key>-field with the <id>-<key>-value draft Text, shares the fields row equally and is
// its own Tab stop projecting a number_input named by its label. The owner projects a group
// named by <id>-label. The host owns each component's editing, parsing and stepping as for
// NumberInput; there are no step parts. Requires a stable ID; disabled disables every component.
Element VectorInput(Value<std::string> label, std::vector<VectorComponent> components, VectorInputProps = {});
// One component of a bound VectorInput: its key and label, and the draft and accepted value it binds.
struct BoundVectorComponent {
    std::string key;
    Value<std::string> label;
    Binding<TextEditState> draft;
    std::variant<Binding<float>, Binding<double>> value;
};
// Bound components that share `range`: each commits its draft to its value as a NumberInput bound to both does.
Element VectorInput(Value<std::string> label, std::vector<BoundVectorComponent> components, NumberRange range,
                    VectorInputProps = {});
// A general container, the counterpart of a Web div: its style chooses its layout, a flex column by default, or a
// row, wrapping, Stack or Grid through `display`, `direction` and `flex_wrap`. Row, Column, Stack and Grid are
// shorthands for a Box whose layout they choose, and lower to the same node.
Element Box(std::vector<Element> children, Props = {});
// A Box with direction row.
Element Row(std::vector<Element> children, Props = {});
// A Box with direction column.
Element Column(std::vector<Element> children, Props = {});
// A Box with display stack: overlapping children in one content box, later children on top. Each child's
// stack_horizontal/stack_vertical selects start/center/end/stretch independently.
// Ordinary clipping, visibility, focus and action routing still apply; no portal.
Element Stack(std::vector<Element> children, Props = {});
// A Box with display grid, placing its children in the tracks its style declares.
Element Grid(std::vector<Element> children, Props = {});
// A Box that centers its children on both axes: a column whose justify and align are center, replacing any in its
// supplied style.
Element Center(std::vector<Element> children, Props = {});
// A Box with the surface look, a panel on the canvas: a `surface` fill with `surface_radius` corners,
// `surface_padding` and `gap` between its children, in `text` color. Rules and the supplied style replace it.
Element Surface(std::vector<Element> children, Props = {});
// A Surface inside a 1-unit `border` border, holding its optional title, in the `heading` role, above its children.
Element Card(std::vector<Element> children, CardProps = {});

struct TableColumn {
    std::string key;
    std::string label;
    GridTrack width = GridTrack::fraction();
    // False keeps the text of the column's body cells on one line, clipped by the cell, so that rows keep one height
    // whatever the text and the width. Line breaks in it show as spaces; the semantic value stays the whole text.
    bool wrap = true;
    // The least width TableProps::widths gives the column, also of its fr share.
    float min_width = 24;
};
struct TableRow {
    std::string key;
    std::vector<std::string> cells;
};
struct DataGridCell {
    std::string text;
    std::string activate;          // Makes the displayed cell focusable and requests a host command.
    std::optional<Element> editor; // Replaces the displayed Text with an ordinary control; omit activate.
    // This cell's own text color and weight, over the `cell` part's rules and the table's `cell` style, such as a
    // dimmed value that can still be pressed.
    std::optional<Color> color;
    std::optional<std::uint16_t> weight;
};
struct DataGridRow {
    std::string key;
    std::vector<DataGridCell> cells;
};
struct TableProps {
    Props node; // Stable ID required. Its width sizes all columns and its height constrains scrolling.
    StyleDeclarations header;
    StyleDeclarations cell;
    // Fills every second body row with the canvas token, for wide tables read across; off by default.
    bool striped = false;
    std::optional<VirtualRows> virtual_rows; // Every row is realized without it.
    // With virtual_rows, realizes only the columns near the viewport too, with the ones that keyboard navigation goes
    // to from a focused cell. Every column's width is then in points, and there may be 4096 of them instead of 256.
    bool virtual_columns = false;
    // Lets a person drag the border at the right of each header, or move it by key, and holds the widths that gives:
    // set the state to give the first widths or restore earlier ones, and read it to keep them. Each header then holds
    // the handle <id>-resize-<key>, a separator named by the undisplayed <id>-sizing-<key>. The runtime facade routes
    // its input. A column keeps its fr share until it has a width of its own.
    std::optional<Binding<ColumnWidths>> widths;
};
// A labelled, scrollable table. Each row supplies one cell per column in column order.
// Use point or fractional column widths so every row uses the same tracks.
Element Table(std::string label, std::vector<TableColumn>, std::vector<TableRow>, TableProps = {});
Element Table(std::string label, std::vector<TableColumn>, SharedRows<TableRow>, TableProps = {});
// A Table whose rows select: activating a row, or moving to it with the arrow keys and activating it, sets the bound
// state to the row's key. The row whose key the state holds shows as selected, and no row does while it holds the
// empty string or a key no row has, as when the rows change under it. Lowers to a TreeTable without branches, so rows
// are its tree items with IDs <id>-item-<key>, and every row requests the generated state.<name> with its key.
Element Table(std::string label, Binding<std::string> selected, std::vector<TableColumn>, std::vector<TableRow>,
              TableProps = {});
Element Table(std::string label, Binding<std::string> selected, std::vector<TableColumn>, SharedRows<TableRow>,
              TableProps = {});
// A table with interactive cells. The host owns values, command execution and editor lifetime.
// Static, actionable and edited cells all keep the same address and semantic value.
Element DataGrid(std::string label, std::vector<TableColumn>, std::vector<DataGridRow>, TableProps = {});
Element DataGrid(std::string label, std::vector<TableColumn>, SharedRows<DataGridRow>, TableProps = {});
// Stable author ID of a cell in any table widget, including after reordering.
std::string table_cell_id(std::string_view table, std::string_view row, std::string_view column);

// One row of a TreeTable: a tree item whose cells line up under the table's columns.
struct TreeTableRow {
    std::string key;
    // One cell per column, in column order. The first cell shows the row's level and disclosure, and its
    // text names the row.
    std::vector<DataGridCell> cells;
    // Requested by activating the row, for example to select it. Required unless the table is bound to the selected key
    // or TreeTableProps::select is given.
    std::string action;
    // Required for branches, which have children, unless TreeTableProps::toggle is given; both expand and collapse
    // request this command.
    std::string toggle_action;
    bool expanded = false;
    bool disabled = false; // Also disables the row's logical descendants.
    std::vector<TreeTableRow> children;
    CommandArguments arguments;     // What the row requests `action` with; empty for none.
    bool unloaded_children = false; // As in TreeItem.
};
struct TreeTableProps {
    Props node; // Stable ID required. Its width sizes all columns and its height constrains scrolling.
    StyleDeclarations header;
    StyleDeclarations cell;
    // Instance style of each selected row, after its generated layout and over the row look's selection fill,
    // which theme and sheet rules replace.
    StyleDeclarations selected;
    float indent = 16; // Leading space per level in the first column, in logical units.
    bool disabled = false;
    // Fills every second shown row with the canvas token, counted over the rows expansion shows; off by default.
    bool striped = false;
    std::optional<VirtualRows> virtual_rows; // Every row is realized without it.
    bool virtual_columns = false; // As in TableProps; the first column, which names the row, is always realized.
    // What a row that names no `action`, and a branch that names no `toggle_action`, requests, as in CollectionProps.
    std::optional<CommandHandle> select, toggle;
    std::optional<Binding<ColumnWidths>> widths; // As in TableProps.
};
// A TreeView whose rows are DataGrid rows: hierarchical data such as a scene's prims with a column per
// property. Rows are tree items, so selection, Left/Right disclosure, Home/End, focus recovery,
// select_items and row dragging work as for TreeView; cells work as for DataGrid. IDs: <id>-title,
// <id>-header, <id>-column-<column>, <id>-item-<key> rows, <id>-label-<key> names, <id>-toggle-<key>
// disclosures and table_cell_id(id, key, column) cells. Rows under a collapsed branch stay display-none.
Element TreeTable(std::string label, std::optional<std::string> selected, std::vector<TableColumn>,
                  std::vector<TreeTableRow>, TreeTableProps = {});
Element TreeTable(std::string label, std::optional<std::string> selected, std::vector<TableColumn>,
                  SharedRows<TreeTableRow>, TreeTableProps = {});
Element TreeTable(std::string label, MultipleSelection, std::vector<TableColumn>, std::vector<TreeTableRow>,
                  TreeTableProps = {});
Element TreeTable(std::string label, MultipleSelection, std::vector<TableColumn>, SharedRows<TreeTableRow>,
                  TreeTableProps = {});
// Bound to the selected key, as the bound TreeView is: a row that names no action sets the state to its key.
Element TreeTable(std::string label, Binding<std::string> selected, std::vector<TableColumn>, std::vector<TreeTableRow>,
                  TreeTableProps = {});
Element TreeTable(std::string label, Binding<std::string> selected, std::vector<TableColumn>, SharedRows<TreeTableRow>,
                  TreeTableProps = {});
// The visible rows a user can select, in order, without disabled rows or descendants of a disabled branch.
std::vector<std::string> selectable_keys(const std::vector<TreeTableRow>&);

// One property row of a PropertyGrid: a caption in the caption column and a control in the control
// column, or one wide element spanning both.
class InspectorRow final {
public:
    // A caption Label naming the control with author ID `target`. The caption's ID is
    // <target>-caption unless caption.id is set; PropertyGridProps::caption_classes are appended.
    InspectorRow(Value<std::string> text, std::string target, Element control, Props caption = {})
        : text_(std::move(text)), target_(std::move(target)), caption_props_(std::move(caption)),
          control_(std::move(control)) {}
    // An authored caption, such as a Row holding a status mark and a Label; composed unchanged.
    InspectorRow(Element caption, Element control) : caption_(std::move(caption)), control_(std::move(control)) {}
    // An element spanning both columns, such as contextual help. Its grid_column_span is 2 unless
    // its style sets one.
    explicit InspectorRow(Element wide) : control_(std::move(wide)), wide_(true) {}

private:
    std::optional<Value<std::string>> text_;
    std::string target_;
    Props caption_props_;
    std::optional<Element> caption_;
    Element control_;
    bool wide_ = false;
    friend Element PropertyGrid(std::vector<InspectorRow>, PropertyGridProps);
};
// An Inspector property list: a Grid with the caption and control columns and one content-sized implicit row
// per InspectorRow, in order. Generated grid_columns, an empty grid_rows and an automatic grid_auto_rows
// replace any in node.style; column_gap
// and row_gap default to 8. Adds no state, semantics or wrapper nodes: captions and controls are
// the Grid's own children. Rejects an empty row list with property_grid_rows.
Element PropertyGrid(std::vector<InspectorRow> rows, PropertyGridProps = {});
// Content presented in the root's overlay layer wherever it is declared: outside the clips, transforms and opacity
// around it, above every ordinary box, with layers stacked in tree preorder and the Modal above the rest. Its box sits
// against the root-content/viewport boundary as an absolute child would against its containing box: offsets, sizes
// and limits apply, and without offsets it starts at the boundary's top-left corner. It keeps its declaration's
// identity, style inheritance, disabled state, modal scope, tree-preorder focus order and semantic parent; activation
// bubbling and collection, toolbar and drag owner lookups pass from it to the root instead. A Column; Popup, Tooltip, Modal and DragPreview are Portals with their own placement.
Element Portal(std::vector<Element> children, Props = {});
// An anchored Portal, usually declared beside its anchor. Missing, hidden or fully clipped anchors
// suppress the subtree. No modal scope or focus trap.
Element Popup(std::string anchor, std::vector<Element> children, PopupProps = {});
// Noninteractive popup that explains its anchor, with a text or with content such as a title over a description. It never
// takes pointer input, and content that requests an action or edits text is rejected (tooltip_content). The runtime
// facade shows at most one, for the hovered or focused control, unless TooltipProps::open decides.
Element Tooltip(std::string anchor, Value<std::string> text, TooltipProps = {});
Element Tooltip(std::string anchor, std::vector<Element> children, TooltipProps = {});
// Single-level command menus. Require a stable node ID; item IDs are <id>-item-<key>.
// ContextMenu uses a root-logical position, clamped to the viewport, while target
// remains its visibility/focus-recovery anchor. The host owns open/close state; route input through
// MenuDispatcher, which the runtime facade does for a menu with actions.close. A Menu rejects actions.open, and
// a ContextMenu actions.open without actions.close, with menu_actions.
Element Menu(std::string label, std::string anchor, std::vector<MenuItem>, PopupProps = {}, MenuActions = {});
Element ContextMenu(std::string label, std::string target, Point position, std::vector<MenuItem>, PopupProps = {},
                    MenuActions = {});
// Controlled application menu bar. `bar` is the inline <id> Row, projected as a menu_bar named by the
// display-none <id>-title, holding one <id>-<key> trigger per menu in order: a button showing the menu's
// label, whose `expanded` is the menu's open state and whose activate action is the menu's action. `menus`
// are the <id>-<key>-menu popups, one per menu in the same order, each an ordinary Menu named
// by the trigger label, below its trigger and at least as wide, with <id>-<key>-menu-item-<item> items.
// Each menu is followed by its submenus, depth first: a submenu item <menu>-item-<item> is a menu item
// whose `expanded` is its submenu's open state, ending in a <menu>-arrow-<item> Text, and its submenu is the
// Menu <menu>-item-<item>-menu named by the item's label, beside the item on its right. Only the menu whose
// key is `open` and the submenus along `submenus` are shown, and the open trigger takes open_style. Compose
// `bar` in place, usually first in the window, and `menus` anywhere below the root, usually right after it.
// The host owns the open key and the submenu path: a trigger's action opens its menu, closing any other
// menu and every submenu, and closes it while it is open; a submenu item's action opens its submenu,
// closing any other at its level and every deeper one, and closes it and every deeper one while it is open;
// an accepted command closes the menu. The triggers and menus take their parts' classes from the bar's classes, as
// `<class>::trigger` and `<class>::menu`. Route input through MenuBarDispatcher. Rejects an empty menu list, an
// empty menu, duplicate or empty keys and labels, a missing action, an open key that names no enabled menu,
// submenus nested more than 8 levels and a submenu path that does not follow enabled submenu items of the
// open menu.
struct MenuBarParts {
    Element bar;
    std::vector<Element> menus;
};
MenuBarParts MenuBar(std::string label, std::vector<MenuBarMenu> menus, MenuBarProps = {});
// Presentational Portal that follows a drag: a Column whose border box sits `offset` right of and
// below the root-logical `pointer`. On an axis where it would overflow the root's content box and the
// pointer's other side has more room, it flips there; then it clamps inside. It never takes pointer
// input and has no semantic entries, so targets under it stay reachable and observations are unchanged;
// its content cannot hold bindings, focusable nodes, labels or control roles. Declare it anywhere below the root,
// recomposing at every pointer move while the host's drag dispatcher reports a position.
Element DragPreview(Point pointer, std::vector<Element> children, DragPreviewProps = {});
// Controlled Portal filling the root-content boundary, above every other layer wherever it is declared. Background
// input/semantic actions are ineligible while shown; ordinary focus traversal stays inside. Several open ones
// stack in tree order: the last, or one declared inside another, is on top and alone takes input.
Element Modal(std::vector<Element> children, ModalProps = {});
// Title-labelled Modal; generated IDs are <id>-panel and <id>-title.
Element Dialog(Value<std::string> title, std::vector<Element> children, DialogProps = {});
// Controlled panel that floats over the content without blocking it: a Portal named by its <id>-title, which the person
// moves by dragging the <id>-header. The <id>-body holds the children and scrolls when they are taller than the panel;
// the <id>-close button is there with FloatingPanelProps::close. What is beside the panel keeps taking input. It is
// always inside the window, below open menus and popups. The runtime facade moves it and keeps where it is by ID, which
// Runtime::panel_position gives and Change::place_panel sets; opening it leaves focus where it is.
Element FloatingPanel(Value<std::string> title, std::vector<Element> children, FloatingPanelProps = {});
// Controlled searchable command list: a Modal named by the display-none <id>-title, holding the
// <id>-panel Column near the top with the <id>-search SearchBox (named by the title, showing the
// placeholder), the <id>-list ListView named by the display-none <id>-list-title, the <id>-empty Text
// while there are no items and the optional <id>-detail Text. Rows are <id>-list-item-<key> list items
// named by their <id>-list-label-<key> Text, after an optional muted <id>-list-category-<key> Text and
// before an optional muted <id>-list-shortcut-<key> Text at the row's end. Rows take no focus, so focus
// stays in the search box; the active row is the list's selected item and takes the active style.
// The list scrolls beyond list_height. The host owns the query, the items and their order (for
// example from search_palette), the active key and the open state: it moves the active key with
// Up/Down, requests the active row's activate action on Enter, closes on Escape through
// ModalDispatcher and reveals the active row; the runtime facade does this for a palette with actions.
// It is a Modal: compose it anywhere below the root.
// Requires a stable ID.
Element CommandPalette(Value<std::string> title, Value<TextEditState> query, std::string query_action,
                       std::vector<CommandPaletteItem> items, std::optional<std::string> active,
                       CommandPaletteProps = {});
// A Column with scroll overflow. Constrain its size through Props::style;
// the host owns offsets and routes wheel input/focus reveal through input/scroll.
Element ScrollView(std::vector<Element> children, Props = {});
// Compose beside a ScrollView using its accepted padding-box height and scroll
// geometry. Recompose after wheel/reveal/resize; no second scroll state is kept.
Element VerticalScrollbar(std::string label, float viewport, ScrollGeometry, std::string action, ScrollbarProps = {});
// The same control below a ScrollView, using its accepted padding-box width and horizontal offset.
Element HorizontalScrollbar(std::string label, float viewport, ScrollGeometry, std::string action, ScrollbarProps = {});
// Request the registered command, as the forms with command.id() would, with the arguments the handle carries.
Element VerticalScrollbar(std::string label, float viewport, ScrollGeometry, const CommandHandle& command,
                          ScrollbarProps = {});
Element HorizontalScrollbar(std::string label, float viewport, ScrollGeometry, const CommandHandle& command,
                            ScrollbarProps = {});
// Controlled single selection; nullopt means no selection. Branch expansion never
// changes selection. IDs: <id>-item-<key>, -label-<key>, -toggle-<key>, and <id>-title. An item's icon
// adds the decorative 16-unit vector_image Box <id>-icon-<key> before the label, in the row's text color, and
// centers the row's parts vertically.
// Both are scrollable Columns; constrain their size and retain host scroll offsets.
// Arrow navigation moves focus, Activate selects; tree Left/Right collapse/expand.
Element ListView(std::string label, std::optional<std::string> selected, std::vector<ListItem>, CollectionProps = {});
Element ListView(std::string label, std::optional<std::string> selected, SharedRows<ListItem>, CollectionProps = {});
Element TreeView(std::string label, std::optional<std::string> selected, std::vector<TreeItem>, CollectionProps = {});
Element TreeView(std::string label, std::optional<std::string> selected, SharedRows<TreeItem>, CollectionProps = {});
// Bound to the selected row's key: a row whose item names no `action` requests the generated state.<name> with its key,
// in place of CollectionProps::select. A key that names no row selects nothing.
Element TreeView(std::string label, Binding<std::string> selected, std::vector<TreeItem>, CollectionProps = {});
Element TreeView(std::string label, Binding<std::string> selected, SharedRows<TreeItem>, CollectionProps = {});
// Multiselectable forms: the same rows, IDs, actions and navigation, marking every selected row and the
// collection `multiselectable`. Activation still requests the item's action; the host decides how a
// request changes its selection, for example with select_items in input/collection_selection.
Element ListView(std::string label, MultipleSelection, std::vector<ListItem>, CollectionProps = {});
Element ListView(std::string label, MultipleSelection, SharedRows<ListItem>, CollectionProps = {});
Element TreeView(std::string label, MultipleSelection, std::vector<TreeItem>, CollectionProps = {});
Element TreeView(std::string label, MultipleSelection, SharedRows<TreeItem>, CollectionProps = {});
// A scrolling grid of any number of items that composes only the ones near its viewport: `item` makes the content of the
// item at an index, any elements of any height. Lines are as tall as their tallest item, measured once realized and
// estimated until then. With props.layout from Runtime::virtual_layout, the runtime facade settles the realized lines,
// the measured heights and the scroll offset in one update, and keeps the content at the leading edge in place while
// items are added, removed, measured or arranged in other columns. One column makes a list of varying heights, such as
// a log. Items are <id>-item-<key>, list items with their logical position. At most 256 lines and 1024 items are
// realized at once.
Element VirtualGrid(std::string label, std::vector<VirtualItem>, std::function<Element(std::size_t)> item,
                    VirtualGridProps = {});
Element VirtualGrid(std::string label, SharedRows<VirtualItem>, std::function<Element(std::size_t)> item,
                    VirtualGridProps = {});
// The visible logical rows in order: every list key, or each tree key whose ancestors are all expanded.
std::vector<std::string> virtual_keys(const std::vector<ListItem>&);
std::vector<std::string> virtual_keys(const std::vector<TreeItem>&);
// The visible logical rows a user can select: virtual_keys without disabled items or descendants of a
// disabled branch. Pass them to select_items as the selection order.
std::vector<std::string> selectable_keys(const std::vector<ListItem>&);
std::vector<std::string> selectable_keys(const std::vector<TreeItem>&);
// The same of shared rows, without listing them: ListItem, TreeItem or TreeTableRow.
template<class Item> std::vector<std::string> selectable_keys(const SharedRows<Item>&);
// Diagnoses chooser options a host cannot present: a filter without a label (`file_dialog_filter`), an
// empty extension or one holding a dot, a path separator, a wildcard or a control byte
// (`file_dialog_extension`), and filters on a folder chooser (`file_dialog_folder_filters`).
std::vector<Diagnostic> check_file_dialog_options(const FileDialogOptions&);
// The request a browse command opens: the options and the path's committed text, owner and revision.
FileDialogRequest file_dialog_request(const TextEditState& path, FileDialogOptions);
// Replaces the path with the chosen one, selecting nothing and placing the caret at its end, under a new
// revision. Rejects a path state other than the one the request was made against
// (`file_dialog_stale`), so a completion after an edit, an open composition or a different owner changes
// nothing, a choice with an embedded NUL (`file_dialog_nul`), and a choice the single-line editor would
// reject (a line break, malformed UTF-8 or more than max_text_edit_bytes) with the text editor's
// diagnostics. The host handles cancellation by not calling it.
Result<TextEditState> apply_file_dialog_choice(const TextEditState& path, const FileDialogRequest&, std::string chosen);
// Whether `path` names a file one of the filters accepts: no filters, a filter without extensions, or an
// extension equal to the text after the last dot of the last path component, compared ASCII
// case-insensitively. Both '/' and '\' separate components. A lexical check only: it reads no file system.
bool file_type_accepts(std::span<const FileTypeFilter> filters, std::string_view path);
// Whether `text` contains `query`, comparing ASCII letters case-insensitively and every other byte,
// including UTF-8 sequences, exactly. Leading and trailing ASCII whitespace of the query is ignored;
// an empty query matches every text. No Unicode case folding, normalization or fuzzy ranking.
bool search_matches(std::string_view query, std::string_view text);
// The items whose label matches `query`, in order, with their keys, actions and disabled state.
// For a tree, an item stays when its label or a descendant's label matches, keeping only the
// children that stay: a branch with remaining children is expanded so every match is visible, and
// an item without remaining children becomes a leaf without expanded state or toggle action. An item
// with unloaded_children stays as it is when its own label matches, since the children are not known.
// An empty query returns the items unchanged.
std::vector<ListItem> filter_items(std::vector<ListItem>, std::string_view query);
std::vector<TreeItem> filter_items(std::vector<TreeItem>, std::string_view query);
// Controlled single choice; nullopt means no option is checked. Each option is a radio
// button with a "(o)"/"( )" marker; only its label names it. IDs: <id>-title,
// <id>-option-<key> and <id>-label-<key>. A Column unless Props::style sets a direction.
// Tab enters at the checked option; arrows move focus with wrapping and request the
// newly focused option's action. Activate requests the focused option's action.
Element RadioGroup(std::string label, std::optional<std::string> selected, std::vector<RadioOption> options,
                   CollectionProps = {});
// Bound to the checked key, with the empty string for no checked option: each option requests the generated
// command state.<name>.<key>, which checks it, so a press, Activate or an arrow move checks through one path.
// Leave option actions empty and use keys as for bound Tabs.
Element RadioGroup(std::string label, Binding<std::string> selected, std::vector<RadioOption> options,
                   CollectionProps = {});
// Controlled tabs: the host owns the selected key and supplies only that tab's panel content.
// A Column with an <id>-list Row (tab_list named by the display-none <id>-title) of
// <id>-tab-<key> tabs, each named by its <id>-label-<key> Text, then the <id>-panel Column.
// Tab enters at the selected tab; Left/Right (wrapping) and Home/End move focus and request the
// newly focused tab's action; Up/Down keep geometric movement. Selected tabs show a bottom border.
Element Tabs(std::string label, std::string selected, std::vector<TabOption> tabs, std::vector<Element> panel,
             CollectionProps = {});
// Bound to the selected key: each tab requests the generated command state.<name>.<key>, which selects it, so
// a press, Activate or a focus move along the tab list selects through one path. Leave tab actions empty and use
// keys that are a lower-case letter followed by lower-case letters, digits or underscores, within the 128-byte
// command ID, as for a bound Dropdown. The composition still supplies the selected tab's panel.
Element Tabs(std::string label, Binding<std::string> selected, std::vector<TabOption> tabs, std::vector<Element> panel,
             CollectionProps = {});
// One tab of bound Tabs together with its panel content. The panel is required, so a tab list without panels still
// means the TabOption form.
struct TabPanel {
    TabPanel(std::string key, std::string label, std::vector<Element> panel, bool disabled = false)
        : key(std::move(key)), label(std::move(label)), panel(std::move(panel)), disabled(disabled) {}
    std::string key;
    std::string label;
    std::vector<Element> panel;
    bool disabled = false;
};
// Bound Tabs whose panels belong to their tabs: lowering reads the selected key and composes that tab's panel, so a
// composition made once still shows the selected tab's content. A key no tab has shows an empty panel.
Element Tabs(std::string label, Binding<std::string> selected, std::vector<TabPanel> tabs, CollectionProps = {});
// A Row of ordinary controls projected as a toolbar named by the display-none <id>-title.
// Requires a stable ID. Tab enters once at the first eligible control; Left/Right (wrapping)
// and Home/End move focus without requesting actions. No collections or nested toolbars.
Element Toolbar(std::string label, std::vector<Element> controls, Props = {});
// A Stack showing the host image bound to slot `texture` for each frame (PaintInput::external_textures) in its
// content box, under `overlay`, which stacks above it like any Stack's children. It projects an `image` entry named
// by the display-none <id>-title, so it requires a stable ID. Before the host binds a frame it shows its own
// background. Hosts size their producer from external_texture_requests() and map pointer positions with
// external_texture_texel(); see docs/guides/external-texture.md.
Element ExternalTextureView(std::string label, std::string texture, std::vector<Element> overlay = {},
                            ExternalTextureProps = {});
// One Accordion section: a disclosure header and, only while expanded, its content.
struct AccordionSection {
    std::string key; // Unique nonempty key within the Accordion; forms generated IDs.
    std::string label;
    std::string action; // Requested by the header to expand or collapse this section.
    bool expanded = false;
    bool disabled = false; // Disables the header only; the content keeps its own state.
    std::vector<Element> content;
};
// Controlled stacked disclosure sections. The host owns every section's expanded flag, so any number
// may be open, and recomposes after executing a header's action. A Column of <id>-section-<key>
// Columns, each holding the <id>-header-<key> Row (the presentational <id>-marker-<key> chevron icon, right
// while collapsed and down while expanded, and the <id>-label-<key> Text naming it) and, only while expanded, the <id>-panel-<key> Column of the
// content. Headers are ordinary Tab stops projecting a button with `expanded`; Activate requests the
// section's action. Requires a stable ID; CollectionProps::disabled disables every header. The section, header,
// marker, label and panel are the parts of those names, which take the class <class>::<part> for each class of
// the Accordion; the content takes none.
Element Accordion(std::vector<AccordionSection> sections, CollectionProps = {});
// One section of a bound Accordion: its key, label and content, and the bool state that says whether it is expanded.
struct BoundAccordionSection {
    std::string key;
    std::string label;
    Binding<bool> expanded;
    std::vector<Element> content;
    bool disabled = false; // Disables the header only; the content keeps its own state.
};
// Bound to each section's expanded state: each header requests its state's generated command state.<name>, which
// toggles it, so a press, Activate and a semantic request expand or collapse the section through one path.
Element Accordion(std::vector<BoundAccordionSection> sections, CollectionProps = {});
// Controlled inline dropdown: host commands own expansion and selected key.
// With a node ID, generated controls use <id>-trigger / <id>-option-<key>. The trigger is a Row of the Texts
// "<label>:" and the chosen option's label, which name it, and a chevron icon, down while collapsed and up while
// expanded; it carries `expanded`. They are the parts `trigger`, `label`, `value` and `marker`, which take the
// class <class>::<part> for each class of the Dropdown.
// Options are ordinary buttons in layout, reached through normal focus/scroll.
Element Dropdown(std::string label, std::string selected, std::vector<DropdownOption> options,
                 std::string toggle_action, DropdownProps = {});
// Bound to the selected key and the open state, composed from both as lowering reads them. The trigger requests
// the open state's generated command, which toggles it; each option requests state.<name>.<key>, which selects
// it and closes the choices. Closing either way focuses <id>-trigger when the Dropdown has an ID. Leave option actions empty and
// props.expanded unset, and use keys that are a lower-case letter followed by lower-case letters, digits or
// underscores, within the 128-byte command ID.
Element Dropdown(std::string label, Binding<std::string> selected, std::vector<DropdownOption> options,
                 Binding<bool> expanded, DropdownProps = {});
// Controlled select-only combobox. `field` is the inline <id> trigger, projected as a combobox
// named by the display-none <id>-title whose value is the selected label; it holds <id>-value and
// an <id>-arrow marker and requests toggle_action. `list` is the <id>-list listbox
// popup, at least as wide as the trigger, holding <id>-option-<key> options named by their
// <id>-label-<key> Text; the selected option is marked. Compose `field` in place and `list` anywhere
// below the root, usually right after `field`. The host owns the selected key and open state; route input
// through ComboBoxDispatcher.
struct ComboBoxParts {
    Element field;
    Element list;
};
ComboBoxParts ComboBox(std::string label, std::string selected, std::vector<ComboBoxOption> options,
                       std::string toggle_action, ComboBoxProps = {});
// Bound to the selected key and the open state; both parts are composed from them as lowering reads them. The
// trigger requests the open state's generated command, which toggles it and focuses the trigger when the list
// closes; each option requests state.<name>.<key>, which selects it, closes the list and focuses the trigger. The
// runtime facade routes the list's keys and presses through the same commands. Leave option actions empty and
// props.open unset, and key options as for a bound Dropdown. Neither part can be composed again: pass node and
// list props here.
ComboBoxParts ComboBox(std::string label, Binding<std::string> selected, std::vector<ComboBoxOption> options,
                       Binding<bool> open, ComboBoxProps = {});
// Shows `selected`, which the host owns, and requests `select` with its arguments when an option is chosen, so one of
// these can stand for each of many items without a state of its own. The runtime facade keeps the list that is open,
// at most one, closes it once the command succeeds, and tells the command which option it was, Change::chosen(), and
// which trigger, through its arguments or Change::control(). An option with an action of its own requests that
// instead. Leave props.open unset; the parts compose as the bound ones do.
ComboBoxParts ComboBox(std::string label, std::string selected, std::vector<ComboBoxOption> options,
                       const CommandHandle& select, ComboBoxProps = {});
// Controlled searchable combobox: an editable query field whose list shows the options matching the query.
// `field` is the inline <id> owner, projected as a combobox named by the display-none <id>-label whose value
// is the presented query and whose `expanded` is the open state. It holds the <id>-field Row (the <id>-value
// query Text and, while the query is empty, the muted <id>-placeholder) and the presentational 20-unit
// <id>-arrow part holding a chevron icon (down closed, up open). It requests actions.query for edits and actions.toggle as its
// expand/collapse actions. `list` is the <id>-list listbox popup, at least as wide as the
// field and scrolling beyond list_height, holding <id>-option-<key> options named by their <id>-label-<key>
// Text after a `*` marker on the chosen option, or the <id>-empty Text without options. Options take no
// focus, so focus stays in the field: the active option is the listbox's selected option and takes the
// active style. Compose `field` in place and `list` anywhere below the root, usually right after it. The host
// owns the query, the chosen key, the shown options (for example from search_options), the active key and
// the open state; route input through SearchableComboBoxDispatcher, which the runtime facade does for a field
// with an actions.active command. A chosen key the shown options leave out marks nothing.
struct SearchableComboBoxParts {
    Element field;
    Element list;
};
SearchableComboBoxParts SearchableComboBox(std::string label, Value<TextEditState> query,
                                           std::optional<std::string> chosen, std::vector<ComboBoxOption> options,
                                           SearchableComboBoxActions actions, SearchableComboBoxProps = {});
// The options a SearchableComboBox shows for `query`: every option while the query is exactly the chosen
// option's label, as it is before the person types, and otherwise those whose label search_matches the query,
// in order.
std::vector<ComboBoxOption> search_options(std::vector<ComboBoxOption> options, std::string_view query,
                                           std::optional<std::string_view> chosen = {});
// The key to make active among the shown options: `preferred` while it is shown and enabled, otherwise the
// first enabled option, or nullopt when none is enabled.
std::optional<std::string> active_option(const std::vector<ComboBoxOption>& shown,
                                         std::optional<std::string_view> preferred = {});
// Controlled HSV color picker. `field` is the inline <id> trigger, projected as a color_picker named
// by the display-none <id>-title whose value is the #RRGGBB color; it holds the <id>-swatch Box
// filled with the color and the <id>-value Text, and requests actions.toggle. `panel` is the
// <id>-panel popup, a group named by <id>-panel-title holding two focusable controls:
// the <id>-area saturation (left to right) / value (bottom to top) plane with its <id>-area-thumb,
// and the <id>-hue strip (0 to 360 degrees, left to right) with its <id>-hue-thumb. Each is a button
// named by its display-none <id>-area-label / <id>-hue-label Text stating its values. Compose
// `field` in place and `panel` anywhere below the root, usually right after it. The host owns the
// color and open state; route input through ColorPickerDispatcher, which the runtime facade does for you. The area's white and black
// overlays and the hue gradient interpolate in linear light, so the panel's fills approximate the
// sRGB HSV model; the swatch, value and thumbs are exact.
struct ColorPickerParts {
    Element field;
    Element panel;
};
ColorPickerParts ColorPicker(std::string label, HsvColor value, ColorPickerActions actions, ColorPickerProps = {});
// Bound to the color and the open state; both parts are composed from them as lowering reads them. The trigger
// requests the open state's generated command, which toggles it, and the area and hue strip request the color's
// state.<name>, which sets the color a press or drag requested. The runtime facade routes the panel through the same
// commands. Leave props.open unset. Neither part can be composed again: pass node and panel props here.
ColorPickerParts ColorPicker(std::string label, Binding<HsvColor> value, Binding<bool> open, ColorPickerProps = {});
// Controlled button semantics with a "<label>:" and value caption and a 200-unit track.
// Generated IDs: <id>-track, <id>-fill, <id>-thumb. The host owns input,
// commands and values; map thumb centers over the track's content width minus the thumb's width.
// The caption, label, value, track, fill and thumb are parts, taking <class>::<part> for each class of the
// Slider, and their look is widget defaults (Presentation::defaults), which theme and sheet rules replace.
Element Slider(std::string label, int value, SliderRange, std::string action, SliderProps = {});
// Bound to state, composed from its value as lowering reads it. Drags and keys request the generated command
// with the stop as Change::value(), which it sets; a request without one, such as Activate, steps up one stop,
// stopping at the maximum.
Element Slider(std::string label, Binding<int> value, SliderRange, SliderProps = {});
// Bound to decimal state, such as a roughness from 0 to 1: the Slider's stops are minimum + n * step, at most
// 10000 of them, so the step divides the range, and its caption shows the stop with format_number. A value off
// those stops is rejected with slider_value when the Slider is lowered; other ranges report slider_range. Drags,
// keys and Activate move between stops as the integer Slider does, and the generated command sets the state to
// the stop step_number gives, so 0.1 + 0.2 sets 0.3. SliderProps::continuous accepts a value between stops, such as
// a playing time: its caption shows the state's shortest decimal, and keys and Activate move to the next stop.
Element Slider(std::string label, Binding<float> value, NumberRange, SliderProps = {});
Element Slider(std::string label, Binding<double> value, NumberRange, SliderProps = {});
// Controlled indicator of host-run work: `progress` is the completed fraction in [0, 1], or nullopt while
// the amount is unknown. A Column <id> projected as a progress_bar named by its <id>-label Text, whose value
// is progress_percent_text(progress), absent while indeterminate. It holds the <id>-header Row (the label
// and, while determinate with show_value, the <id>-value percentage Text at its trailing edge, both
// presentational) and the clipping <id>-track Row: <id>-fill covers the completed share of the track and
// <id>-rest the remainder. While indeterminate, <id>-fill is a centered 40% segment between <id>-lead and
// <id>-rest. No focus, actions or animation; the host recomposes as its work advances.
Element ProgressBar(std::string label, std::optional<double> progress, ProgressBarProps = {});
// Controlled busy indicator of host-run work whose amount is unknown. A Row <id> projected as an
// indeterminate progress_bar (no value) named by its <id>-label Text. It holds the 16-unit <id>-ring with
// spinner_dots ellipse dots <id>-dot-<n>, clockwise from the top, then the presentational label. The dot
// at `step` modulo spinner_dots is the opaque head and the dots behind it fade, so recomposing with
// spinner_step(elapsed) turns it. No focus, actions or clock; the step changes no semantics.
Element Spinner(std::string label, std::uint32_t step, SpinnerProps = {});
// Controlled line plot of bounded host-owned samples, such as frame durations. A Column <id> projected as a
// `group` named by its <id>-label Text. It holds the label, the <id>-body Row of the <id>-axis Column (the
// <id>-maximum and <id>-minimum range Texts) and the <id>-area Box, which paints line_plot_geometry as one vector
// image: references, then the selected position's marker, then the series in order; the <id>-legend Row of
// <id>-series-<key> and <id>-reference-<n> Texts, each led by a colored mark, so series are told apart by name
// and not by color alone; and the <id>-summary Text, which reports each series' latest and highest available
// value and missing count, and the selected key's values. No focus, actions or clock: the host composes it again
// when its samples change, and selects a sample through its own controls, such as a frame table.
Element LinePlot(std::string label, std::vector<PlotSeries>, LinePlotProps = {});
// The same plot with one bar per sample position, which stacks the series' values, such as the stages of a frame:
// give it parts of a whole that overlap nowhere. Its props, parts and semantics are LinePlot's, with the references
// and the marker over the bars; its summary reports the latest and highest total and the selected key's values with
// their total. Takes up to max_stacked_bar_plot_series series of values of at least 0. Its diagnostics are LinePlot's
// under the prefix stacked_bar_plot, and stacked_bar_plot_value for a negative value.
Element StackedBarPlot(std::string label, std::vector<PlotSeries>, LinePlotProps = {});
// Controlled notifications in a corner: an absolute Column <id>, `inset` units from its parent's right and
// bottom padding edges and `width` units wide, holding the toasts in order from top to bottom, 8 units apart.
// Compose it directly under the root after ordinary content; popups, a Modal and other layers cover
// it. Each toast is a Row <id>-<key> projected as `status` or `alert` by its severity and named by its
// <id>-<key>-message Text: an <id>-<key>-mark color strip, then the <id>-<key>-body Row with the message,
// the optional <id>-<key>-action Button and the optional <id>-<key>-dismiss Button, which shows U+00D7 and is
// named by its hidden <id>-<key>-dismiss-label Text, Dismiss. The
// host owns the list, its order, expiry and every command; toasts take no focus by themselves.
Element ToastStack(std::vector<Toast> toasts, ToastStackProps = {});
// One such notification anywhere in the flow, such as a list in another corner: the Row <id> with a toast's look,
// role and parts, named <id>-mark, <id>-body, <id>-message, <id>-action, <id>-dismiss and <id>-dismiss-label.
Element Notice(std::string message, NoticeProps = {});
// Controlled application state along the bottom of a window: a 24-unit Row <id> with a top border, projected as
// a status_bar named by the display-none <id>-title Text. It holds the clipping <id>-leading Row, which takes the
// remaining width, and the <id>-trailing Row at the right edge; each holds its items' <id>-<key> Texts in order,
// 16 units apart, and each item is a text entry. Items never wrap: in a narrow bar the leading Row clips its end.
// Compose it as the root Column's last ordinary child, below the content it reports on. The host owns every
// item and recomposes when the state it reports changes; the bar takes no focus and has no actions.
Element StatusBar(std::string label, std::vector<StatusItem> items, StatusBarProps = {});
// The path from a root to the current location, such as Scene > Cube: a clipping Row <id> projected as a
// breadcrumb named by the display-none <id>-title Text. Every step but the last is a <id>-<key> Button requesting
// its action; the last, the current location, is a <id>-<key> Text entry. A static separator Box holding the
// separator Text sits between steps. When max_items is set and the path is longer, the first step is followed by
// the <id>-overflow Button, showing an ellipsis and named "<n> hidden steps" by its display-none
// <id>-overflow-label, and then the last max_items - 1 steps. The host owns the path and recomposes it when the
// location changes; steps are ordinary Tab stops.
Element Breadcrumb(std::string label, std::vector<BreadcrumbItem> items, BreadcrumbProps = {});
// Controlled first-pane border-box size in logical units. Flex clamps it to the
// parent; the host retains the resolved size and routes adjustment commands.
// Horizontal places panes left/right; Vertical places them top/bottom. Nest to
// compose more panes. Parts: <id>-first, -handle, -handle-label, -second.
Element HorizontalSplitPane(Element first, Element second, float size, std::string action, SplitPaneProps = {});
Element VerticalSplitPane(Element first, Element second, float size, std::string action, SplitPaneProps = {});
// Bound to the first-pane size, composed from it as lowering reads it. Handle drags and keys request the generated
// command with the size as Change::size(), which it sets; a request without one changes nothing.
Element HorizontalSplitPane(Element first, Element second, Binding<float> size, SplitPaneProps = {});
Element VerticalSplitPane(Element first, Element second, Binding<float> size, SplitPaneProps = {});
// One panel of a DockSpace: its tab and, only while its stack shows it, its content.
struct DockPanel {
    std::string key;              // A panel key of the layout.
    std::string title;            // The tab label naming the panel.
    std::string action;           // Requested by the tab to show the panel, for example through activate_panel.
    std::vector<Element> content; // Composed in the stack's panel part while the stack shows this panel.
    // The command that closes the panel, for example through close_panel; empty for one that cannot be closed. The
    // button beside the tabs requests it while the panel is shown, and so does Delete on the panel's tab, which the
    // runtime facade routes.
    std::string close;
};
// Controlled docking workspace: the host owns the DockLayout and recomposes after every move, resize
// or activation. A clipping Column <id> holding the layout: each split is a Horizontal/VerticalSplitPane
// <id>-split-<key> (parts -first, -handle, -handle-label, -second) named "Resize <label>" and requesting
// resize_action, and each stack is a Tabs <id>-stack-<key> (parts -list, -title, -tab-<panel>,
// -label-<panel>, -panel) named by its open panels' titles, whose -panel part fills the rest of the stack
// and clips. While the shown panel can be closed, a Row -bar holds the -list and the -close button, named
// "Close <title>" by its display-none -close-label. A stack or split whose panels are all closed composes
// nothing, and the pane beside it takes the space. Then the optional <id>-indicator, an absolute pointer-transparent preview. Every open layout panel
// needs exactly one DockPanel, a closed one may have one, and every DockPanel needs a layout panel
// (dock_space_panels); an invalid layout reports
// its validate() diagnostics. Route split handles with one SplitPaneDispatcher per split and tab drags
// with DockDragDispatcher, or let the runtime facade route both with DockSpaceProps::rearrange; see
// docs/guides/docking.md.
Element DockSpace(std::string label, const DockLayout& layout, std::vector<DockPanel> panels, DockSpaceProps = {});

// A Slider as lowering presented it, for the runtime facade's capture.
struct SliderControl {
    SliderRange range;
    int value = 0; // The stop it is at, or nearest to.
    // For a continuous Slider, whose stops are the indices 0..n: the track's length in steps, at most n, and the
    // value's distance from the minimum in steps while it lies between stops.
    std::optional<double> length;
    std::optional<double> between;
};
// A Scrollbar as lowering presented it: the scroll box it moves, its axis and the geometry it was composed from.
struct ScrollbarControl {
    std::string target;
    bool horizontal = false;
    float viewport = 0;
    ScrollGeometry scroll;
};
// A DockSpace whose tab drags the runtime facade routes: what a drop requests, the layout it was composed from and
// its split handle size, for the targets' edge sizes.
struct DockControl {
    DockRearrange rearrange;
    DockLayout layout;
    float handle_size = 8;
};

// The handle that resizes a table's column, whose drags and keys the runtime facade routes.
struct ColumnControl {
    std::string header;  // The author ID of the column's header, which is as wide as the column.
    float min_width = 0; // The least width it gives.
    bool operator==(const ColumnControl&) const = default;
};

// The command a bound control requests, as lowering presented it: the state it writes and what it writes there.
struct BoundCommand {
    std::variant<Signal<bool>, Signal<TextEditState>, Signal<int>, Signal<float>, Signal<std::string>, Signal<HsvColor>,
                 Signal<double>, Signal<ColumnWidths>>
        state;
    std::optional<SliderRange> range; // A Slider's stops, for the step a request without a value takes.
    // A decimal Slider's range. Its presented stops, `range`, are the indices 0..n of minimum + index * step.
    std::optional<NumberRange> decimal;
    // A Dropdown option's key and the open state it closes, and the author ID a Dropdown option or trigger
    // focuses when the choices close, empty for none. A string state without a key takes the one the request's `key`
    // argument names, as a selectable Table's rows do.
    std::string key;
    std::optional<Signal<bool>> closes;
    std::string focus;
    // A NumberInput's accepted value, which its draft state commits to within `decimal`.
    std::optional<std::variant<Signal<float>, Signal<double>>> value;
    bool apply_on_blur = false; // NumberInputProps::apply_on_blur, which the runtime facade routes.
    // Whether the command opens or closes the ComboBox list its `key` argument names, by the trigger's author ID, which
    // the string state then holds.
    bool toggles = false;
};

// A VirtualGrid, or a collection with VirtualRows, as lowering presented it, for the runtime facade to settle: what it
// was composed from and what that realized.
struct VirtualControl {
    std::shared_ptr<const detail::RowIndex> rows;
    VirtualLayout layout;
    std::size_t columns = 1; // VirtualGridProps, before the columns that fit are counted.
    float min_item_width = 0, estimate = 40, column_gap = 0, row_gap = 0;
    std::size_t overscan = 2;
    bool follow_end = false;
    std::size_t across = 1;                            // The columns it is laid out in.
    std::vector<std::size_t> lines;                    // The realized lines, ascending.
    float offset = 0;                                  // The scroll offset its lines are realized for.
    float lead = 0, tail = 0;                          // Its padding above the header and below the last line.
    std::string header;                                // The author ID of the element above its first line, if any.
    std::string prefix;                                // What an item's key follows in its author ID.
    bool disabled = false;                             // Whether no row takes focus.
    std::vector<std::size_t> kept;                     // Rows realized wherever the viewport is.
    std::shared_ptr<const detail::TableColumns> table; // Set for virtual columns.
    std::vector<std::size_t> realized_columns;         // Those realized, ascending.
    float offset_x = 0;                                // The horizontal offset they are realized for.
    VirtualLoading loading;                            // The commands that bring more rows.
};
// A Tooltip the runtime facade shows and hides.
struct TooltipControl {
    std::uint32_t node = 0; // NodeHandle::index of the Tooltip.
    float delay = 0;        // TooltipProps::delay.
};

struct Presentation {
    UiDocument document;
    std::vector<StyleDeclarations> styles; // Ordinary preorder instance overrides.
    // Preorder widget defaults, one per node: the look a widget gives a part it generates, such as a Slider's track
    // or a Button, which theme and sheet rules replace. Pass them as StyleInput::defaults beside `styles`.
    std::vector<WidgetDefault> defaults;
    DocumentSourceMap sources;
    // The settled editing state of each text field (an owner with edit_role) under its author ID.
    std::map<std::string, TextEditState, std::less<>> edits;
    // Controls whose pointer capture the runtime facade keeps, under their author IDs: each Slider with an ID,
    // each SplitPane, including a DockSpace's, and each Scrollbar.
    std::map<std::string, SliderControl, std::less<>> sliders;
    std::set<std::string, std::less<>> splits;
    std::map<std::string, ScrollbarControl, std::less<>> scrollbars;
    // The resize handle of each column of a table with TableProps::widths, under the handle's author ID.
    std::map<std::string, ColumnControl, std::less<>> columns;
    // The trigger author ID of each ComboBox, whose list the runtime facade routes.
    std::set<std::string, std::less<>> comboboxes;
    // The field author ID of each SearchableComboBox with an active command, whose list the runtime facade routes,
    // with that command.
    std::map<std::string, std::string, std::less<>> searchable_comboboxes;
    // The trigger author ID of each ColorPicker, whose panel the runtime facade routes, with its presented color.
    std::map<std::string, HsvColor, std::less<>> color_pickers;
    // The commands of each Menu and ContextMenu with a close command, whose input the runtime facade routes.
    std::map<std::string, MenuActions, std::less<>> menus;
    // Each Tooltip without TooltipProps::open under its anchor's author ID; the first of those that share an anchor.
    std::map<std::string, TooltipControl, std::less<>> tooltips;
    // Each VirtualGrid and collection with VirtualRows under its author ID, whose lines and scroll offset the runtime facade settles.
    std::map<std::string, VirtualControl, std::less<>> virtuals;
    // The style rules of the loaded views whose compose() gave an element here, each once. The runtime facade resolves
    // the presentation with them; a host that resolves styles itself adds them to its sheet.
    std::vector<std::shared_ptr<const StyleSheet>> sheets;
    // The bar author ID of each MenuBar, whose triggers and menus the runtime facade routes.
    std::set<std::string, std::less<>> menu_bars;
    // The commands of each CommandPalette with actions, whose Modal and rows the runtime facade routes.
    std::map<std::string, CommandPaletteActions, std::less<>> palettes;
    // The close command of each Modal and Dialog with one, whose input the runtime facade routes.
    std::map<std::string, std::string, std::less<>> modals;
    // Each FloatingPanel under its author ID with its close command, empty without one, which the runtime facade routes.
    std::map<std::string, std::string, std::less<>> floating_panels;
    // The row dragging of each ListView and TreeView with CollectionProps::reorder, under its author ID.
    std::map<std::string, CollectionReorder, std::less<>> reorders;
    // The tab dragging of each DockSpace with DockSpaceProps::rearrange, under its author ID.
    std::map<std::string, DockControl, std::less<>> docks;
    // The close command of each DockSpace tab whose panel can be closed, under the tab's author ID.
    std::map<std::string, std::string, std::less<>> dock_closes;
    // The arguments each control requests its command with, under the author ID of the node whose activation
    // requests it: a Button's, Checkbox's or Switch's own, a scrollbar's <id>-thumb, and a ListView, TreeView, menu,
    // MenuBar or CommandPalette row's <id>-item-<key>.
    std::map<std::string, CommandArguments, std::less<>> arguments;
    // What each bound control's generated command does, under its generated action. Lowering validates these
    // actions without the context naming them; a host maps each to a command that stages the control's value.
    std::map<std::string, BoundCommand, std::less<>> bindings;
};

namespace detail {
using PanelPlaces = std::map<std::string, Point, std::less<>>;
// What an accepted lowering made, in preorder, for the next one to reuse. Its caller adds the document and what
// eligibility changed in it.
struct Lowered {
    std::vector<std::shared_ptr<const ElementData>> elements; // What each node was lowered from,
    std::vector<std::shared_ptr<const ElementData>> authored; // and the element its composition holds there.
    std::vector<bool> independent; // Whether the node takes nothing from an element above it.
    // The nodes lowered from elements composed while lowering, from states those read then.
    std::vector<std::uint32_t> late;
    // The nodes that take a value when their document is bound, and those that register something beside themselves.
    std::vector<std::uint32_t> binding, registering;
    std::vector<std::uint32_t> ends;  // The index after each node's subtree.
    std::vector<std::uint8_t> depths; // The depth each node was lowered at, 1 for the root.
    ValidationContext actions;        // What the document was validated against.
    // The tree the document became, and the nodes command eligibility disabled in it, by index, with the `disabled`
    // property each had.
    const UiTree* tree = nullptr;
    std::vector<std::pair<std::uint32_t, std::optional<Property>>> ineligible;
    // What each node declares, borrowed from its element or shared by its kind.
    std::vector<kumihimo::detail::NodeStyles> looks;

    // Where each node of `document`, which these elements lowered to, comes from.
    static DocumentSourceMap source_map(const UiDocument& document,
                                        std::span<const std::shared_ptr<const ElementData>> elements);
    DocumentSourceMap source_map(const UiDocument& document) const { return source_map(document, elements); }
};
} // namespace detail

// One host-owned form lifetime on its creating UI thread. Compose once using
// ordinary typed C++ functions/props/children; no call-order state or remounting.
// All returned state/derived references expire with this session.
class Session final {
public:
    template<class T> Signal<T> state(std::string name, T initial) {
        return runtime_.signal(runtime_.root(), std::move(name), std::move(initial));
    }
    template<class Calculate> auto computed(std::string name, Calculate calculate) {
        using T = std::decay_t<std::invoke_result_t<Calculate&>>;
        return runtime_.computed<T>(runtime_.root(), std::move(name), std::move(calculate));
    }
    template<class Update> void update(Update update) { runtime_.batch(std::move(update)); }

    // Preflights the whole description, settles the graph, then copies accepted
    // values into a validated candidate. Does not replace/publish host snapshots.
    Result<Presentation> lower(const Element&, const ValidationContext& = {});
    // Call only after the host accepts style/layout/semantic/paint stages.
    void publish() { (void)runtime_.publish(); }

private:
    // Lowers as lower() does, taking what the elements that `previous` holds lowered to instead of lowering them again,
    // and fills `lowered` for the next lowering to take from. The result has no source map, which
    // Lowered::source_map makes, and no styles or defaults, which `lowered` has as `looks`.
    Result<Presentation> lower(const Element&, const ValidationContext&, const detail::Lowered* previous,
                               detail::Lowered* lowered);
    ReactiveRuntime runtime_;
    // The trigger's author ID of the ComboBox whose list the runtime facade keeps open; empty for none.
    std::optional<Signal<std::string>> open_list_;
    // Where each floating panel that was moved or placed is, by author ID; the runtime facade keeps it.
    std::optional<Signal<detail::PanelPlaces>> places_;
    friend class Runtime;
};
} // namespace kumihimo::authoring
