#pragma once

#include <kumihimo/commands/arguments.hpp>
#include <kumihimo/input/focus.hpp>
#include <kumihimo/inspection/inspection.hpp>
#include <kumihimo/render/draw_list.hpp>
#include <kumihimo/semantics/semantics.hpp>
#include <kumihimo/semantics/semantic_snapshot.hpp>
#include <kumihimo/text/text_caret.hpp>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace kumihimo {

// In-process Replay recording; replay_serialization.hpp encodes Replay JSON v1/v2. Not a stable API.
// The replay version is distinct from document, semantic, and font-profile versions.
inline constexpr std::uint32_t replay_version = 1;
// Explicit opt-in for controlled host state/readiness; v1 recordings keep their schema and behavior.
inline constexpr std::uint32_t replay_host_version = 2;
inline constexpr std::size_t max_replay_steps = 10000;
inline constexpr std::size_t max_replay_host_slots = 64;

enum class ReplayReadiness : std::uint8_t { idle, loading, ready, failed, cancelled };
// A declared boolean host fixture slot, owned by an authored node. Request numbers never wrap/reuse.
// Initial declarations must be idle with request zero. No asset/provider objects enter core.
struct ReplayHostSlot {
    std::string id;
    std::string owner;
    std::uint32_t request = 0;
    ReplayReadiness readiness = ReplayReadiness::idle;
    bool value = false;
    bool operator==(const ReplayHostSlot&) const = default;
};

// What each control of a view requests its command with when activated, by the author ID of the node whose
// activation requests it, as a runtime's Presentation::arguments holds them. Empty for none.
using ReplayArguments = std::map<std::string, CommandArguments, std::less<>>;

// New logical viewport applied at an update point.
struct ReplayResize {
    Size viewport;
    bool operator==(const ReplayResize&) const = default;
};
// Device-scale change at an update point; logical geometry and input coordinates stay logical.
struct ReplayScale {
    float scale = 1;
    bool operator==(const ReplayScale&) const = default;
};
// Explicit animation-clock observation/update point, independent of input timestamps. Nonnegative,
// non-decreasing microseconds from the recording's origin; initial value is zero. Under
// ReplayAnimation::clock the tick's generation paints at this time.
struct ReplayTick {
    std::chrono::microseconds time{};
    bool operator==(const ReplayTick&) const = default;
};
// When a recorded caret blinks: shown from `from` on for `interval`, hidden for the next, as CaretBlink restarted at
// `from` shows it, on the animation clock. Only ReplayAnimation::clock blinks; under fixed the caret stays shown.
struct ReplayCaretBlink {
    std::chrono::microseconds from{};                 // May lie before the clock's current time, not before zero.
    std::chrono::microseconds interval{530'000};      // Positive.
    std::optional<std::chrono::microseconds> timeout; // How long after `from` it blinks; positive. Absent never stops.
    bool operator==(const ReplayCaretBlink&) const = default;
};
// What a text field shows of its editing: the Text node that presents its value, and UTF-8 byte offsets in that node's
// text. Playback places the rectangles by layout_text_carets in each generation's own layout and paints them as
// TextEditingPaint. It holds positions only, never text, clipboard contents or a candidate window.
struct ReplayTextEditing {
    std::string node; // Author ID, such as `<field>-value`.
    std::uint32_t caret = 0;
    std::uint32_t begin = 0, end = 0; // The selection, or the preedit, in either order; equal offsets mark nothing.
    bool composing = false;           // Underlines the range, as a preedit, instead of filling it.
    // Divide the range of a preedit, or none; each is underlined by itself (preedit_underlines).
    std::vector<PreeditClause> clauses;
    std::optional<Color> caret_color;      // The color of the node's text when absent.
    std::optional<Color> range_color;      // The caret's color when absent.
    std::optional<ReplayCaretBlink> blink; // Absent keeps the caret shown.
    bool operator==(const ReplayTextEditing&) const = default;
};
// Shows this editing state from a new generation on, or none. It stays, whatever has focus, until the next such step or
// a replacement view, which shows only what it carries itself.
struct ReplayEditing {
    std::optional<ReplayTextEditing> text_editing;
    bool operator==(const ReplayEditing&) const = default;
};
// Replaces the document at an update point. styles[i] belongs to the new tree's preorder node i.
// Pointer state follows the recording's compatible_pointer policy (off by default). Without offsets every scroll
// box starts at zero and, under reveal_focus, recovered focus is revealed. With offsets, even none, the view lays
// out at the requested offsets of the scroll boxes they name by author ID, every other box at zero, and focus is
// not revealed, as a host that keeps its offsets across replacements presents it.
struct ReplayReload {
    UiDocument document;
    std::vector<ResolvedStyle> styles;
    std::optional<std::map<std::string, Point, std::less<>>> offsets;
    ReplayArguments arguments;                     // The replacement's own; the earlier view's do not carry over.
    std::optional<ReplayTextEditing> text_editing; // Likewise.
    bool operator==(const ReplayReload&) const = default;
};
// One update point publishes a readiness transition, declared value, and host-built replacement view.
// Starting a newer request supersedes the previous one. Only a current loading request may complete.
// Replacing a view cancels other pending slots; a raw reload cancels every pending slot.
struct ReplayHostUpdate {
    ReplayHostSlot slot;
    ReplayReload view;
    bool operator==(const ReplayHostUpdate&) const = default;
};
// Host programmatic focus. The target is resolved by resolve_target in the current generation and focused
// through FocusDispatcher::focus.
struct ReplayFocus {
    InspectionTarget target;
    bool operator==(const ReplayFocus&) const = default;
};
// Semantic action invocation, e.g. from an accessibility or automation client. The target is resolved by
// resolve_target in the current generation and invoked through request_semantic_action.
struct ReplaySemanticAction {
    InspectionTarget target;
    std::string binding = "activate";
    bool operator==(const ReplaySemanticAction&) const = default;
};
// Input steps must be pointer, scroll, or logical focus commands (FocusNext/FocusPrevious/Navigate/Activate/
// Cancel); they share one non-decreasing timestamp stream. A scroll step is routed by route_scroll and
// applied at an update point; a command goes through FocusDispatcher. Keys are host-translated, not replayed.
// Focus and semantic action steps are untimed.
using ReplayStep = std::variant<InputEvent, ReplayResize, ReplayReload, ReplayFocus, ReplaySemanticAction, ReplayScale,
                                ReplayTick, ReplayHostUpdate, ReplayEditing>;

// Host input policies that playback applies on the host's behalf; all are off by default.
struct ReplayFocusPolicy {
    bool press_focus = false;        // A primary press that records a focusable press owner also focuses it.
    bool reveal_focus = false;       // Focus moved to another node by a command or focus step is scrolled into view.
    bool compatible_pointer = false; // Preserve compatible author-ID presses and stationary hover on replacement.
    bool operator==(const ReplayFocusPolicy&) const = default;
};

// The text service the host must inject. Playback uses the injected shaper and does not inspect it.
struct ReplayText {
    enum class Kind : std::uint8_t { placeholder, font_profile };
    Kind kind = Kind::placeholder; // placeholder: PlaceholderTextShaper; id and sha256 stay empty.
    std::string id;                // font_profile: host fixture identity of the profile, not a path or provider lookup.
    std::string sha256;            // font_profile: lowercase hex SHA-256 of the profile's canonical font profile JSON.
    bool operator==(const ReplayText&) const = default;
};
// How playback paints time-dependent output against the explicit animation clock.
// fixed: the clock is only observed. Procedural fills, custom shapes and layer effects paint at host time 0 and
//        every node paints its accepted target style, as recordings without the declaration always have.
// clock: each generation paints at its animation-clock time in seconds. Shader requests evaluate their phase
//        and rate at that time, and property transitions ease as a StyleTransitions host presents them: a view
//        replacement starts a track at the current clock time from the presented value, ticks advance it, boxes
//        whose transition names `layout` move as a LayoutTransitions host presents them, and
//        layout, input, focus, semantics and inspection keep the accepted target styles.
enum class ReplayAnimation : std::uint8_t { fixed, clock };

// Initial host configuration. Playback is logical and does not interpret locale. Scale and the explicit
// animation clock are recorded per generation. Text assets are ready before the initial snapshot;
// explicit v2 host slots start idle and change only through controlled host updates.
struct ReplayEnvironment {
    float scale = 1;            // Device pixels per logical unit; finite and positive.
    std::string locale = "und"; // BCP 47 tag syntax, compared exactly.
    ReplayText text;
    ReplayAnimation animation = ReplayAnimation::fixed;
    std::vector<ReplayHostSlot> host; // v2 only, bounded declarations; v1 requires an empty vector.
    bool operator==(const ReplayEnvironment&) const = default;
};

struct ReplayRecording {
    std::uint32_t version = replay_version;
    ValidationContext context; // Host action names declared for every document.
    ReplayFocusPolicy policy;
    ReplayEnvironment environment;
    Size viewport;
    UiDocument document;
    std::vector<ResolvedStyle> styles; // One per node in tree preorder; no stylesheet resolution.
    ReplayArguments arguments;         // The initial view's, until a reload or host update replaces them.
    std::vector<ReplayStep> steps;
    bool operator==(const ReplayRecording&) const = default;
};

// Observations own values and fixture identities only; no NodeHandle or tree identity escapes.
struct ReplayBox {
    std::uint32_t node = 0; // Tree preorder index within its generation.
    std::uint32_t parent = no_layout_parent;
    Rect border_box; // Presented bounds in root coordinates. Border, padding and scroll use allocation units.
    Edges border;
    Edges padding;
    bool visible = true;
    std::optional<Rect> clip;
    std::optional<ScrollGeometry> scroll;
    // Why the box has its allocation size; present exactly when the run was asked to explain layout.
    std::optional<LayoutExplanation> explanation;
    bool operator==(const ReplayBox&) const = default;
};
// Full-tree layout and paint plus the owned host conditions of one update generation: initial,
// resize/reload/scroll/scale/tick/editing steps, and focus reveals that change an offset.
struct ReplayGeneration {
    std::optional<std::size_t> step; // Producing step; absent for the initial snapshot.
    std::vector<ReplayBox> boxes;
    UiDrawList paint;
    Size viewport;
    float device_scale = 1;
    std::chrono::microseconds animation_time{};
    std::vector<ReplayHostSlot> host; // Owned conditions used to settle this generation.
    bool operator==(const ReplayGeneration&) const = default;
};
// Owned semantic entry; preorder indices replace the snapshot's handles.
using ReplaySemanticNode = SemanticRecord;
// Semantic projection of one generation with the focus held at an observation point: after each generation
// settles, after each command or focus step, and after a pointer step that moves focus.
struct ReplaySemantics {
    std::optional<std::size_t> step; // Observing step; absent for the initial snapshot.
    std::size_t generation = 0;
    std::optional<std::uint32_t> focused; // Focused node's preorder index, whether or not it has an entry.
    std::vector<ReplaySemanticNode> nodes;
    bool operator==(const ReplaySemantics&) const = default;
};
struct ReplayAction {
    std::size_t step = 0;       // Input or semantic action step whose dispatch requested it.
    std::size_t generation = 0; // Snapshot the request's target belongs to.
    std::string binding;
    std::string action;
    std::uint32_t node = 0;        // Binding owner's tree preorder index.
    std::optional<std::string> id; // Binding owner's author ID, when it has one.
    // What the request carries: the arguments its generation declares under the owner's author ID for an
    // `activate` request, as a runtime requests the command with them, and none otherwise.
    CommandArguments arguments;
    bool operator==(const ReplayAction&) const = default;
};
struct ReplayOutput {
    std::vector<ReplayGeneration> generations;
    std::vector<ReplaySemantics> semantics; // In observation order.
    std::vector<ReplayAction> actions;      // In request order.
    bool operator==(const ReplayOutput&) const = default;
};

// Plays the steps through UiTree::create, compute_layout, build_paint_list, PointerDispatcher,
// FocusDispatcher, scroll routing, build_semantic_tree, and inspection target resolution, with the
// host-injected shaper. Failures are located under the
// recording ("" for the initial snapshot, /steps/<index> for a step) and return no partial output; semantic
// warnings are located the same way and returned with the output. Renderer-free.
struct ReplayOptions {
    bool explain_layout = false; // Record each box's LayoutExplanation; geometry is unchanged.
};
Result<ReplayOutput> play_replay(const ReplayRecording&, TextShaper&, ReplayOptions = {});

namespace detail {
class ReplayPlayer;
}

// Incremental playback for in-process consumers and controlled host fixtures, without a window or renderer.
// It plays a recording as play_replay does and then accepts further steps one at a time; recording() holds
// the accepted steps, so replaying it reproduces output(). A step rejected by validation, ordering, target
// resolution, or eligibility leaves the session unchanged and unrecorded; a failure after a step has changed
// the session closes it, and later calls fail as closed_session.
class ReplaySession final {
public:
    // Fails, with no session, as play_replay fails; warnings accompany the session.
    static Result<ReplaySession> open(ReplayRecording, TextShaper&);
    ReplaySession(ReplaySession&&) noexcept;
    ReplaySession& operator=(ReplaySession&&) noexcept;
    ~ReplaySession();

    // Applies the step as /steps/<n>, n being the number of accepted steps, and returns n with the step's
    // semantic warnings. Diagnostics are located as for play_replay.
    Result<std::size_t> apply(ReplayStep);
    // Focus or invoke a node by a handle from the current tree, e.g. one resolved in capture(). The step is
    // recorded with the node's author ID, else its child-index path. A handle from another tree is
    // stale_target at /steps/<n>/target.
    Result<std::size_t> focus(NodeHandle target);
    Result<std::size_t> invoke(NodeHandle target, std::string binding = "activate");
    // Coherent inspection of the current generation with the current focus; its handles stay valid until a
    // reload replaces the tree. `sources` must describe the current document.
    Result<InspectionSnapshot> capture(const DocumentSourceMap* sources = nullptr) const;

    bool closed() const noexcept;
    const ReplayRecording& recording() const noexcept;
    const ReplayOutput& output() const noexcept;
    // The editing state the newest generation shows, and that generation's paint without it.
    const std::optional<ReplayTextEditing>& text_editing() const noexcept;
    const UiDrawList& paint_without_editing() const noexcept;

private:
    explicit ReplaySession(std::unique_ptr<detail::ReplayPlayer>);
    std::unique_ptr<detail::ReplayPlayer> player_;
};

// One replay_mismatch diagnostic per difference, located in the expected output. Box rectangles,
// edges, and scroll geometry match within geometry_tolerance logical units; all other values, including
// semantic observations, must be equal.
std::vector<Diagnostic> compare_replay(const ReplayOutput& expected, const ReplayOutput& actual,
                                       float geometry_tolerance = 0);

} // namespace kumihimo
