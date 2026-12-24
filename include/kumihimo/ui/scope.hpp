#pragma once

#include <kumihimo/ui/authoring.hpp>
#include <any>
#include <concepts>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <typeindex>
#include <type_traits>
#include <utility>
#include <vector>

namespace kumihimo::authoring {
class LoadedView;
class Scope;
namespace detail {
struct ViewLoader;
struct ViewMemo;

// The local state of a runtime's component instances. Each composition says which instances and states it uses; the
// accepted composition's stay, and those it no longer uses, or a rejected candidate created, are disposed.
class LocalStates final {
public:
    using MakeText = std::function<Result<TextEditState>(std::string, TextLines)>;
    LocalStates(ReactiveRuntime& runtime, MakeText text) : runtime_(runtime), text_(std::move(text)) {}
    ~LocalStates();
    LocalStates(const LocalStates&) = delete;
    LocalStates& operator=(const LocalStates&) = delete;

    Scope root(); // The scope around every instance.
    void begin(); // One composition of a candidate; a later one of the same candidate finds the states it created.
    // What this composition did wrong, such as a repeated key.
    std::vector<Diagnostic> take_errors() { return std::exchange(errors_, {}); }
    // The generated commands of the accepted states that this composition no longer uses, and of what they choose.
    std::vector<std::string> retired() const;
    void accept();  // Keeps what the last composition used; collect() disposes the rest.
    void reject();  // Disposes what the candidate created.
    void collect(); // Call after the accepted change's own work, which may still read a state that left.

private:
    using Key = std::pair<std::string, std::string>; // The instance's path and the state's name.
    struct Entry {
        std::string kind;
        std::type_index type;
        std::any signal;
        ReactiveOwner owner;
        std::string action;
        std::uint64_t serial;
        std::vector<std::string> within; // The hidden-able content that held it when it was last accepted.
        std::vector<std::string> candidate_within;
        bool used = false, held = false;
    };
    using Entries = std::map<Key, Entry>;
    bool claim(const std::string& path); // False when this composition already has an instance at the path.
    bool claimed(const std::string& path) const;
    // The entry this instance's state has, or null for a new one or one of another kind or type.
    Entry* find(const Key&, std::string_view kind, std::type_index type);
    Entry& add(Key, std::string_view kind, std::type_index type, ReactiveOwner owner, std::any signal,
               std::string action, std::uint64_t serial);
    ReactiveOwner owner(const std::string& path, std::uint64_t serial);
    void use(Entry&, const std::vector<std::string>& within);
    // Marks the state this serial names as used, unless it is gone.
    bool reuse(const Key&, std::uint64_t serial, const std::vector<std::string>& within);
    // The serial of the state a composition of this candidate would find there, or 0.
    std::uint64_t serial(const std::string& path, const std::string& name) const;
    // Keeps the states of content that is hidden rather than removed.
    void hold(const std::string& content);
    void report(std::string code, const std::string& path, std::string message);

    template<class T>
    Signal<T> state(const std::string& path, std::string_view kind, const std::string& name,
                    const std::function<T()>& initial, const std::vector<std::string>& within = {}) {
        const Key key{path, name};
        if (auto* entry = find(key, kind, typeid(T))) {
            use(*entry, within);
            return std::any_cast<Signal<T>>(entry->signal);
        }
        const auto serial = ++serial_;
        auto owned = owner(path, serial);
        auto signal = runtime_.signal(owned, name, initial());
        std::string action;
        if (auto made = state_action(signal.path())) action = std::move(*made.value);
        use(add(key, kind, typeid(T), std::move(owned), signal, std::move(action), serial), within);
        return signal;
    }

    ReactiveRuntime& runtime_;
    MakeText text_;
    Entries accepted_, created_;
    std::vector<std::string> claims_; // Sorted.
    std::vector<ReactiveOwner> garbage_;
    std::vector<Diagnostic> errors_;
    std::uint64_t serial_ = 0;
    friend class authoring::Scope;
    friend struct ViewLoader;
};
} // namespace detail

// What tells one component instance from its siblings: a stable key, such as a record's ID and never a list index,
// and optionally the kind of component, whose change starts the instance afresh as another key would.
struct ScopeKey {
    std::string key;
    std::string kind;
    ScopeKey(std::string key, std::string kind = {}) : key(std::move(key)), kind(std::move(kind)) {}
    ScopeKey(const char* key) : key(key) {}
    ScopeKey(std::string_view key) : key(key) {}
    template<std::integral T>
        requires(!std::same_as<T, bool> && !std::same_as<T, char>)
    ScopeKey(T key) : key(std::to_string(key)) {}
};

// The identity of one component instance while Runtime::mount's function composes: it qualifies the author IDs the
// component writes and holds its local state, so instances of one component stay apart. Use it while composing only;
// the handles state() returns may go into command work, and expire once the instance leaves the presentation.
class Scope final {
public:
    // The keys of this instance and those around it, outermost first, joined by '/'; empty for the runtime's root.
    const std::string& path() const noexcept { return path_; }
    // The author ID `<path>/<name>`, as a `.kumihimo` component's IDs are qualified by its invocations.
    std::string id(std::string_view name) const {
        return path_.empty() ? std::string(name) : path_ + "/" + std::string(name);
    }
    // The instance with this key inside this one. A composition makes each instance once: a repeated key rejects it
    // with scope_key.
    Scope child(const ScopeKey& key) const;
    // Transient UI state that belongs to this instance, such as whether its choices are open. The first composition
    // with the instance creates it with `initial`; later ones return the same state while each accepted presentation
    // still asks for it. An instance that leaves, or returns under another key or kind, starts afresh, and a rejected
    // change keeps what was accepted. Bind it as a state of Runtime::state; its command is the instance's own.
    template<class T>
        requires(!std::same_as<T, TextEditState>)
    Signal<T> state(const std::string& name, T initial) const {
        return states_->state<T>(path_, kind_, name, [&] { return std::move(initial); });
    }
    // The editing state of a text field, seeded with this text as Runtime::text_edit_state seeds one.
    Signal<TextEditState> text_state(const std::string& name, std::string text,
                                     TextLines lines = TextLines::single) const;

private:
    explicit Scope(detail::LocalStates& states, std::string path = {}, std::string kind = {})
        : states_(&states), path_(std::move(path)), kind_(std::move(kind)) {}
    detail::LocalStates* states_;
    std::string path_, kind_;
    friend class detail::LocalStates;
    friend struct detail::ViewLoader;
};

// Composes one instance per item, in order, each in the child of `scope` its key names, so reordering the items moves
// each one's local state, focus and edits with it. `key(item)` gives a string, an integer or a ScopeKey and
// `make(row, item)` the element. Give two lists of one component their own child scopes if their keys can meet.
template<class Items, class KeyOf, class Make>
std::vector<Element> ForEach(const Scope& scope, const Items& items, KeyOf key, Make make) {
    std::vector<Element> made;
    for (const auto& item : items) made.push_back(make(scope.child(ScopeKey(key(item))), item));
    return made;
}

} // namespace kumihimo::authoring
