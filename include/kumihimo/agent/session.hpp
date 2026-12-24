#pragma once

#include <kumihimo/inspection/semantic_diff.hpp>
#include <kumihimo/ui/runtime.hpp>
#include <deque>
#include <optional>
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

struct Outcome {
    Status status = Status::refused;
    std::uint64_t revision = 0; // After the request; 0 before mount.
    // Whether the semantic entries differ from before the request, so the revision advanced. A request can succeed without changing them, such
    // as a command that only saves a file, and a failed one can change them, such as a number input's kept draft.
    bool changed = false;
    // The commands that ran, in order, with their arguments and results. Empty when the replacement was rejected.
    std::vector<CommandExecution> executions;
    std::vector<Diagnostic> diagnostics; // Why the request failed or was refused; empty when it succeeded.
};

// What the UI's meaning changed between two revisions. The diff's generations are the command generations its
// snapshots were read in, so {diff.to_generation(), change.after_node} is an entry's identity.
struct Changes {
    std::uint64_t from = 0, to = 0;
    SemanticDiff diff;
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

struct SessionOptions {
    // How many revisions changes_since can compare from, and the bytes they may take together. The present
    // revision is kept in any case.
    std::size_t max_revisions = 64;
    std::size_t max_revision_bytes = std::size_t(8) << 20;
};

// Borrows a runtime, which must outlive it, on the runtime's thread. A revision numbers one meaning of the UI, its
// semantic entries, within this session, from 1. Every call first reads the accepted presentation and advances the
// revision when its entries differ from those last read, so paint, animation and restyles advance nothing, and
// meanings that came and went between two calls are not numbered.
class Session final {
public:
    explicit Session(authoring::Runtime& runtime, SessionOptions options = {}) noexcept
        : runtime_(&runtime), options_(options) {}
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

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
    // Runs one action on one entry with CommandSource::agent.
    Outcome act(const Request&);
    // Runs a command by ID without a control.
    Outcome invoke(std::string_view command, CommandArguments arguments = {},
                   std::optional<std::uint64_t> expected_revision = {});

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
    template<class Work> Outcome run(Work&&);

    authoring::Runtime* runtime_;
    SessionOptions options_;
    std::deque<Revision> revisions_; // Oldest first; the last is the present one.
    std::size_t bytes_ = 0;
};

} // namespace kumihimo::agent
