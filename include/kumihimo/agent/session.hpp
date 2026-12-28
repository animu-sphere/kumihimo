#pragma once

#include <kumihimo/inspection/invariants.hpp>
#include <kumihimo/inspection/semantic_diff.hpp>
#include <kumihimo/render/capture.hpp>
#include <kumihimo/ui/runtime.hpp>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// Finds and operates the controls of a running UI by meaning, for agents, tests and tools in the host's process.
// Every request takes the path a person's input takes, so eligibility, commands, validation rules and rejection apply.
namespace kumihimo::agent {

enum class Action : std::uint8_t {
    activate,  // What a press, or Activate on the focused control, requests; it also selects an item, tab or option.
    focus,     // Gives the control keyboard focus and scrolls it into view.
    set_value, // Replaces a text field's whole text; a number input also applies it, as Enter does.
    expand,
    collapse,
};

// One semantic entry of the accepted presentation, as Session::query read it.
struct Entry {
    // Names this entry until the next replacement, for entries without an author ID.
    SemanticIdentity identity;
    std::optional<SemanticIdentity> parent; // The nearest semantic ancestor.
    std::optional<std::string> id;          // Author ID, which also names the entry after a replacement.
    SemanticRole role = SemanticRole::root;
    std::string name;
    bool enabled = true;
    bool focused = false;
    std::optional<bool> selected;
    std::optional<bool> expanded;
    std::optional<std::string> value;
    bool withheld =
        false; // Exposure::sensitive covers this entry, so `value`, or a name read from content, is left out.
    std::optional<std::uint64_t> item_count;
    std::optional<std::uint64_t> item_position;
    std::optional<bool> multiselectable;
    std::vector<Action> actions; // What Session::act accepts now, in Action order; empty when disabled.
    bool operator==(const Entry&) const = default;
};

// Every given filter must hold; an empty query matches every entry.
struct Query {
    std::optional<std::string> id;
    std::optional<SemanticRole> role;
    std::optional<std::string> name; // Exact match.
    std::optional<bool> enabled;
    std::optional<bool> focused;
    std::optional<bool> selected; // An entry without the state matches neither value.
    std::optional<bool> expanded; // Likewise.
    std::optional<Action> action; // Entries that accept this action now.
    // Entries below the element with this author ID, in the document or in the semantic hierarchy. The element
    // needs no entry of its own, such as a Column.
    std::optional<std::string> within;
};

// The entries of one query, all read at `revision`.
struct Entries {
    std::uint64_t revision = 0;
    std::vector<Entry> entries;
    bool operator==(const Entries&) const = default;
};

// The one entry an action addresses. A role and name must match exactly one entry.
using Target = std::variant<AuthorIdTarget, SemanticTarget, SemanticIdentity>;

struct Request {
    Target target;
    Action action = Action::activate;
    std::optional<std::string> value; // Required by set_value and refused by the other actions.
    // Refuses the request with stale_revision once the UI means something else than at this revision.
    std::optional<std::uint64_t> expected_revision;
};

enum class Status : std::uint8_t {
    succeeded, // The request ran and its presentation was accepted.
    failed,    // It ran, and a command failed or the replacement it asked for was rejected.
    refused,   // It did not run: the target, action, value or command cannot be used now.
};

struct CommandRun {
    std::string command;
    CommandOutcomeStatus status = CommandOutcomeStatus::success;
    CommandArguments results; // The command's declared result.
    bool operator==(const CommandRun&) const = default;
};

struct Outcome {
    Status status = Status::refused;
    std::uint64_t revision = 0; // After the request; 0 before mount.
    // Whether the semantic entries differ from before the request, so the revision advanced. A request can succeed without changing them, such
    // as a command that only saves a file, and a failed one can change them, such as a number input's kept draft.
    bool changed = false;
    // The commands that ran, in order, without those the session may not see. Empty when the replacement was rejected.
    std::vector<CommandRun> commands;
    // Why the request failed or was refused; empty when it succeeded. For a target Exposure::sensitive covers, a
    // failure keeps its codes but not its messages, which can quote the value.
    std::vector<Diagnostic> diagnostics;
};

// What the UI's meaning changed between two revisions. The diff's generations are the command generations its
// snapshots were read in, so {diff.to_generation(), change.after_node} is an entry's identity.
struct Changes {
    std::uint64_t from = 0, to = 0;
    SemanticDiff diff;
};

// How the accepted presentation compares with the declared invariants. An observed target is the entry or element with
// the identity {generation, target.index}.
struct Verification {
    std::uint64_t revision = 0;
    std::uint64_t generation = 0; // The command generation, as in SemanticIdentity.
    InvariantReport report;
};

// The accepted frame as pixels, at one pixel per logical unit.
struct Picture {
    std::uint64_t revision = 0;
    std::uint64_t generation = 0; // The command generation, as in SemanticIdentity.
    Size viewport;
    CapturedImage image;
};

// How a recording ended when it was played back, beside the running UI, which it does not touch.
struct Playback {
    std::size_t steps = 0;
    std::size_t generations = 0; // Presentations the recording settled, the first one included.
    Size viewport;               // Of the last one.
    // The last one as pixels, when the session takes pictures.
    std::optional<CapturedImage> image;
};

struct ActionDescriptor {
    Action action = Action::activate;
    std::string_view name; // As JSON spells it, such as "set_value".
    std::string_view description;
    bool takes_value = false;
};
// Every action, in Action order.
std::span<const ActionDescriptor> action_descriptors() noexcept;

// What a caller can ask of this UI now: the actions, the commands available in the runtime's mode, among them the
// ones the application registered and the ones bound controls generated, and the object IDs they accept.
struct Schema {
    std::uint64_t revision = 0;
    std::vector<CommandInfo> commands; // Ordered by ID.
    CommandObjectIds objects;
};
// Canonical kumihimo-agent-schema JSON v1, ending with a newline: the schema, the actions and the widget kinds
// and properties a `.kumihimo` view accepts.
std::string save_schema(const Schema&);

enum class Access : std::uint8_t {
    none,    // As if it did not exist: requests that name it are answered as for an unknown name.
    read,    // Listed and described, but requests to act on it are refused with not_permitted.
    operate, // Also acted on.
};

// What a session's caller may see and do, which its host decides. Being enabled does not grant it. It is applied when a
// request runs, before eligibility and arguments, and covers every result of the session alike.
struct Exposure {
    // For the elements and commands not named below.
    Access access = Access::read;
    // By author ID, for that element and everything below it in the document; the nearest named one applies.
    std::map<std::string, Access, std::less<>> elements;
    // By command ID, for running the command by ID and for acting on a control that requests it.
    std::map<std::string, Access, std::less<>> commands;
    // Author IDs of elements whose values are left out, with everything below them, such as a password field. Names
    // read from their content are left out too; names from a label stay. Their values can still be set. A picture
    // leaves out all they paint.
    std::set<std::string, std::less<>> sensitive;
};

// How a host's operation ended. A Result, which also converts to one, tells of success or of a refusal: without a value it
// did not run, for the reason its first diagnostic's code gives.
struct OperationResult : Result<JsonValue::Object> {
    OperationResult() = default;
    OperationResult(Result<JsonValue::Object> result) : Result(std::move(result)) {}
    OperationResult(std::optional<JsonValue::Object> value, std::vector<Diagnostic> diagnostics)
        : Result{std::move(value), std::move(diagnostics)} {}
    // It ran, and what it was asked for did not work. Callers get the whole result, marked as a failure.
    static OperationResult failure(JsonValue::Object value) {
        OperationResult result(std::move(value), {});
        result.failed = true;
        return result;
    }
    bool failed = false; // Means nothing without a value.
};

// Something the host answers itself, such as a query of data that no control shows. A transport offers it to its clients
// beside the requests of the session.
struct Operation {
    // At most 64 ASCII letters, digits, '.', '_' and '-', beginning with a letter, such as "scene.describe". '.' and '_'
    // name the same operation, since some clients take no '.'. Names that begin with agent, ui or rpc and one of them are
    // Kumihimo's.
    std::string name;
    std::string title;       // For people; the name when empty.
    std::string description; // Tells a caller, which can be a model, what it does and returns.
    // A JSON Schema of the arguments, as JSON text: an object with "type": "object". Callers are shown it, and nothing
    // checks the arguments against it before `run` does.
    std::string input_schema = R"({"type":"object"})";
    bool reads = false; // It changes nothing, which callers are told.
    // Runs on the session's thread. It may return a Result<JsonValue::Object> when it has no failure to tell.
    // What it permits is the host's own to decide: Exposure does not cover it.
    std::function<OperationResult(const JsonValue::Object& arguments)> run;
};

// Lets a session record what happens to the UI and play recordings back.
struct RecordingOptions {
    // What a recording declares and a played one must have been made with: the text service must be the same.
    ReplayEnvironment environment;
    TextShaper* text = nullptr; // Required: the service `environment` declares, which must outlive the session.
};

struct SessionOptions {
    Exposure exposure;
    // How many revisions changes_since can compare from, and the bytes they may take together. The present
    // revision is kept in any case.
    std::size_t max_revisions = 64;
    std::size_t max_revision_bytes = std::size_t(8) << 20;
    // Renders Session::capture, on the session's thread; without it the session takes no pictures. It is borrowed and
    // must outlive the session. Give it the glyphs and images the host's own frames use.
    FrameCapture* frames = nullptr;
    // Without it the session neither records nor plays recordings back.
    std::optional<RecordingOptions> recording;
};

// Borrows a runtime, which must outlive it, on the runtime's thread. A revision numbers one meaning of the UI, its
// semantic entries, within this session, from 1. Every call first reads the accepted presentation and advances the
// revision when its entries differ from those last read, so paint, animation and restyles advance nothing, and
// meanings that came and went between two calls are not numbered.
class Session final {
public:
    explicit Session(authoring::Runtime& runtime, SessionOptions options = {})
        : runtime_(&runtime), options_(std::move(options)) {}
    ~Session(); // Ends a recording it began.
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    const Exposure& exposure() const noexcept { return options_.exposure; }
    bool captures() const noexcept { return options_.frames != nullptr; }
    bool records() const noexcept { return options_.recording && options_.recording->text; }
    // Replaces what the caller may see and do, from the next request on. Earlier revisions could hold what is hidden
    // now, so they are dropped and changes_since asks for a new read. It drops a recording if anything is withheld now.
    void expose(Exposure);

    // The present revision. Like the other reads, it fails with runtime_unmounted before mount.
    Result<std::uint64_t> revision();
    // The matching entries in document order; none matching is an empty result. Fails with target_not_found at
    // /within when no element has that author ID.
    Result<Entries> query(const Query& = {});
    // What changed from a revision to the present one, as diff_semantics reports it. Fails at /revision with
    // resync_required when the revision is no longer kept, after which the caller queries the UI again, and with
    // unknown_revision when this session never had it.
    Result<Changes> changes_since(std::uint64_t revision, const SemanticDiffOptions& = {});
    Result<Schema> schema();
    // Evaluates declared invariants against the accepted presentation, as evaluate_invariants does with the runtime's
    // viewport. Targets are author IDs or roles and names, without a scope. A report that did not pass is a success
    // of this call; look at report.passed(). Layout is not meaning, so a report can change within one revision.
    Result<Verification> verify(std::span<const UiInvariant>);
    // Renders the accepted frame without what hidden and sensitive elements paint; exposed elements inside a hidden one
    // stay. Space such an element takes stays empty. Paint is not meaning, so pictures can differ within one revision.
    // Fails with capture_unavailable when the host gave no SessionOptions::frames.
    Result<Picture> capture();
    // Records what happens to the UI from now on, a person's input included, as Runtime::record does. A recording holds
    // the whole UI, so it fails with recording_withheld while the exposure hides or withholds anything, whether or not
    // the UI has it now. Fails with recording_unavailable when the host gave no SessionOptions::recording, and with
    // recording_active when the runtime records already. Each accepted presentation adds its whole document.
    std::vector<Diagnostic> record();
    // Ends the recording and returns it. Fails with recording_inactive when this session has none, and with the
    // diagnostic that ended it, as Runtime::stop_recording does.
    Result<ReplayRecording> stop_recording();
    // Plays a recording back without a window, as run_offscreen does but rendering its last presentation only. It
    // neither reads nor changes the running UI, and takes the session's thread until it ends. Diagnostics are located
    // in the recording.
    Result<Playback> replay(const ReplayRecording&);
    // Runs one action on one entry with CommandSource::agent.
    Outcome act(const Request&);
    // Runs a command by ID without a control.
    Outcome invoke(std::string_view command, CommandArguments arguments = {},
                   std::optional<std::uint64_t> expected_revision = {});

    // Offers an operation of the host's from the next request on. Fails with invalid_operation at the member that is
    // wrong, and with duplicate_operation at /name.
    std::vector<Diagnostic> offer(Operation);
    // False when none has the name.
    bool withdraw(std::string_view name);
    // By name; empty when none has it. It stays valid when it is withdrawn.
    std::shared_ptr<const Operation> operation(std::string_view name) const;
    std::vector<std::shared_ptr<const Operation>> operations() const; // Ordered by name.

private:
    struct Revision {
        std::uint64_t number = 0;
        std::size_t bytes = 0;
        SemanticSnapshot snapshot;
    };
    // Reads the accepted presentation into the last of revisions_.
    std::vector<Diagnostic> observe();
    Outcome refused(std::vector<Diagnostic>) const;
    std::optional<Outcome> stale(std::optional<std::uint64_t> expected) const;
    Result<CapturedImage> render(const UiDrawList&, std::uint64_t generation, Size viewport, float scale,
                                 std::chrono::microseconds time);
    template<class Work> Outcome run(bool sensitive, Work&&);
    Access access(std::string_view command) const;
    bool permits(Access element, const SemanticNode&, Action) const;

    authoring::Runtime* runtime_;
    SessionOptions options_;
    std::deque<Revision> revisions_; // Oldest first; the last is the present one.
    std::size_t bytes_ = 0;
    bool recording_ = false; // The runtime's recording is this session's.
    std::uint64_t last_ = 0; // The last revision given, which survives expose().
    std::map<std::string, std::shared_ptr<const Operation>, std::less<>> operations_; // By name with '_' for '.'.
};

} // namespace kumihimo::agent
