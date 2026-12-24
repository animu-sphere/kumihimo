#pragma once

#include <kumihimo/semantics/semantic_snapshot.hpp>
#include <kumihimo/ui/runtime.hpp>
#include <optional>
#include <string>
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

// The one entry an action addresses. A role and name must match exactly one entry.
using Target = std::variant<AuthorIdTarget, SemanticTarget, SemanticIdentity>;

struct Request {
    Target target;
    Action action = Action::activate;
    std::optional<std::string> value; // Required by set_value and refused by the other actions.
};

enum class Status : std::uint8_t {
    succeeded, // The request ran and its presentation was accepted.
    failed,    // It ran, and a command failed or the replacement it asked for was rejected.
    refused,   // It did not run: the target, action, value or command cannot be used now.
};

struct Outcome {
    Status status = Status::refused;
    // Whether the semantic entries differ from before the request. A request can succeed without changing them, such
    // as a command that only saves a file, and a failed one can change them, such as a number input's kept draft.
    bool changed = false;
    // The commands that ran, in order, with their arguments and results. Empty when the replacement was rejected.
    std::vector<CommandExecution> executions;
    std::vector<Diagnostic> diagnostics; // Why the request failed or was refused; empty when it succeeded.
};

// Borrows a runtime, which must outlive it, on the runtime's thread. It keeps no UI state of its own.
class Session final {
public:
    explicit Session(authoring::Runtime& runtime) noexcept : runtime_(&runtime) {}

    // The matching entries in document order; none matching is an empty result. Fails with runtime_unmounted before
    // mount and with target_not_found at /within when no element has that author ID.
    Result<std::vector<Entry>> query(const Query& = {}) const;
    // Runs one action on one entry with CommandSource::agent.
    Outcome act(const Request&);
    // Runs a command by ID without a control.
    Outcome invoke(std::string_view command, CommandArguments arguments = {});

private:
    authoring::Runtime* runtime_;
};

} // namespace kumihimo::agent
