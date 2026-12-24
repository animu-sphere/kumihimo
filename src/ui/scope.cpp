#include <kumihimo/ui/scope.hpp>

#include <algorithm>

namespace kumihimo::authoring {
namespace detail {
namespace {
// Leaves room for the serial in a reactive owner's name of at most 256 bytes.
constexpr std::size_t max_scope_path = 200;
} // namespace

LocalStates::~LocalStates() = default; // The runtime's root owner disposes them.

Scope LocalStates::root() { return Scope(*this); }
void LocalStates::begin() {
    claims_.clear();
    errors_.clear();
    for (auto* entries : {&accepted_, &created_})
        for (auto& [key, entry] : *entries) {
            entry.used = entry.held = false;
            entry.candidate_within.clear();
        }
}
void LocalStates::report(std::string code, const std::string& path, std::string message) {
    errors_.push_back({std::move(code), Severity::error, "/scopes/" + path, std::move(message)});
}
bool LocalStates::claimed(const std::string& path) const {
    return std::binary_search(claims_.begin(), claims_.end(), path);
}
bool LocalStates::claim(const std::string& path) {
    const auto at = std::lower_bound(claims_.begin(), claims_.end(), path);
    if (at != claims_.end() && *at == path) return false;
    claims_.insert(at, path);
    return true;
}
LocalStates::Entry* LocalStates::find(const Key& key, std::string_view kind, std::type_index type) {
    for (auto* entries : {&created_, &accepted_})
        if (const auto found = entries->find(key);
            found != entries->end() && found->second.kind == kind && found->second.type == type)
            return &found->second;
    return nullptr;
}
LocalStates::Entry& LocalStates::add(Key key, std::string_view kind, std::type_index type, ReactiveOwner owner,
                                     std::any signal, std::string action, std::uint64_t serial) {
    if (const auto earlier = created_.find(key); earlier != created_.end()) {
        // Used already, it is one name for two types; otherwise an earlier composition of the candidate made it.
        if (earlier->second.used)
            report("scope_state", key.first,
                   "State '" + key.second + "' has two types in one instance; give each its own name.");
        garbage_.push_back(earlier->second.owner);
        created_.erase(earlier);
    }
    return created_
        .emplace(std::move(key), Entry{.kind = std::string(kind),
                                       .type = type,
                                       .signal = std::move(signal),
                                       .owner = std::move(owner),
                                       .action = std::move(action),
                                       .serial = serial,
                                       .within = {},
                                       .candidate_within = {}})
        .first->second;
}
ReactiveOwner LocalStates::owner(const std::string& path, std::uint64_t serial) {
    // The serial keeps a state apart from the one it replaces, which stays until the change is accepted.
    return runtime_.owner(runtime_.root(), "scope:" + std::to_string(serial) + ":" + path);
}
void LocalStates::use(Entry& entry, const std::vector<std::string>& within) {
    entry.used = true;
    entry.candidate_within = within;
}
bool LocalStates::reuse(const Key& key, std::uint64_t serial, const std::vector<std::string>& within) {
    for (auto* entries : {&created_, &accepted_})
        if (const auto found = entries->find(key); found != entries->end() && found->second.serial == serial) {
            use(found->second, within);
            return true;
        }
    return false;
}
std::uint64_t LocalStates::serial(const std::string& path, const std::string& name) const {
    for (const auto* entries : {&created_, &accepted_})
        if (const auto found = entries->find({path, name}); found != entries->end()) return found->second.serial;
    return 0;
}
void LocalStates::hold(const std::string& content) {
    for (auto& [key, entry] : accepted_)
        if (std::find(entry.within.begin(), entry.within.end(), content) != entry.within.end()) entry.held = true;
}
std::vector<std::string> LocalStates::retired() const {
    std::vector<std::string> actions;
    for (const auto& [key, entry] : accepted_) {
        if (entry.used || entry.held || entry.action.empty()) continue;
        const auto replaced = created_.find(key);
        if (replaced == created_.end() || !replaced->second.used) actions.push_back(entry.action);
    }
    return actions;
}
void LocalStates::accept() {
    std::erase_if(accepted_, [&](auto& item) {
        auto& entry = item.second;
        if (entry.used)
            entry.within = std::move(entry.candidate_within);
        else if (!entry.held)
            garbage_.push_back(entry.owner);
        return !entry.used && !entry.held;
    });
    for (auto& [key, entry] : created_) {
        if (!entry.used) {
            garbage_.push_back(entry.owner);
            continue;
        }
        entry.within = std::move(entry.candidate_within);
        accepted_.insert_or_assign(key, std::move(entry));
    }
    created_.clear();
}
void LocalStates::reject() {
    for (auto& [key, entry] : created_) garbage_.push_back(entry.owner);
    created_.clear();
    collect();
}
void LocalStates::collect() {
    for (const auto& owner : std::exchange(garbage_, {})) owner.dispose();
}
} // namespace detail

Scope Scope::child(const ScopeKey& key) const {
    auto path = id(key.key);
    if (key.key.empty() || path.size() > detail::max_scope_path) {
        states_->report("scope_key", path,
                        key.key.empty() ? "Give the instance a key that is not empty."
                                        : "Keep an instance's keys, joined by '/', within 200 bytes.");
        path = id("?");
    } else if (!states_->claim(path)) {
        states_->report("scope_key", path,
                        "Two instances have the key '" + key.key + "' in one scope; give each its own key.");
    }
    return Scope(*states_, std::move(path), key.kind);
}

Signal<TextEditState> Scope::text_state(const std::string& name, std::string text, TextLines lines) const {
    return states_->state<TextEditState>(path_, kind_, name, [&] {
        auto made = states_->text_(std::move(text), lines);
        if (made) return std::move(*made.value);
        states_->errors_.insert(states_->errors_.end(), made.diagnostics.begin(), made.diagnostics.end());
        return *states_->text_("", lines).value;
    });
}
} // namespace kumihimo::authoring
