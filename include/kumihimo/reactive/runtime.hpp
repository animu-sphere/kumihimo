#pragma once

#include <kumihimo/ui/document.hpp>
#include <any>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace kumihimo {
inline constexpr std::size_t max_reactive_nodes = 4096;
inline constexpr std::size_t max_reactive_owners = 4096;
inline constexpr std::size_t max_reactive_depth = 32;
inline constexpr std::size_t max_reactive_cleanups = 4096;
inline constexpr std::size_t max_reactive_effect_rounds = 32;

// Host delivery points for values captured by a successful publication.
enum class EffectPhase {
    prepare, // After publication, before the host submits that generation.
    notify,  // After publication; implies no GPU completion.
};

class ReactiveError final : public std::runtime_error {
public:
    explicit ReactiveError(Diagnostic);
    const Diagnostic& diagnostic() const noexcept { return diagnostic_; }

private:
    Diagnostic diagnostic_;
};
namespace detail {
struct ReactiveState;
struct ReactiveRef {
    std::weak_ptr<ReactiveState> state;
    std::uint64_t id = 0;
};
// Reads like reactive_read and shares the stored value instead of copying it.
std::shared_ptr<const std::any> reactive_share(const ReactiveRef&);
// Tells whether two signals, or two computed values, are the same one, whatever it holds. No ID is used again.
struct ReactiveIdentity {
    template<class Handle> static bool same(const Handle& a, const Handle& b) noexcept {
        return a.ref_.id == b.ref_.id && !a.ref_.state.owner_before(b.ref_.state) &&
               !b.ref_.state.owner_before(a.ref_.state);
    }
    // Reads the value like read() and shares the stored one instead of copying it.
    template<class T, class Handle> static std::shared_ptr<const T> share(const Handle& handle) {
        auto held = reactive_share(handle.ref_);
        const auto* value = &std::any_cast<const T&>(*held);
        return {std::move(held), value};
    }
};
using ReactiveEqual = std::function<bool(const std::any&, const std::any&)>;
using ReactiveApply = std::function<std::function<void()>(const std::any&)>;
std::any reactive_read(const ReactiveRef&);
template<class T, class Visit> decltype(auto) reactive_visit(const ReactiveRef& ref, Visit&& visit) {
    const auto value = reactive_share(ref); // Keeps the value alive while visit runs.
    return std::invoke(std::forward<Visit>(visit), std::any_cast<const T&>(*value));
}
std::any reactive_snapshot_read(const ReactiveRef&, const std::shared_ptr<ReactiveState>&);
// Reads like reactive_snapshot_read and shares the stored value, which stays the same object until it changes.
std::shared_ptr<const std::any> reactive_snapshot_share(const ReactiveRef&, const std::shared_ptr<ReactiveState>&);
std::uint64_t reactive_revision(const ReactiveRef&);
std::string reactive_path(const ReactiveRef&);
bool reactive_write(const ReactiveRef&, std::any);
void reactive_dispose(const ReactiveRef&);
template<class T, class Equal> ReactiveEqual reactive_equal(Equal equal) {
    return [equal = std::move(equal)](const std::any& a, const std::any& b) mutable {
        return std::invoke(equal, std::any_cast<const T&>(a), std::any_cast<const T&>(b));
    };
}
}

// References neither prolong the runtime nor own the referenced scope/value.
class ReactiveOwner final {
public:
    ReactiveOwner() = default;
    void dispose() const { detail::reactive_dispose(ref_); }

private:
    explicit ReactiveOwner(detail::ReactiveRef ref) : ref_(std::move(ref)) {}
    detail::ReactiveRef ref_;
    friend class ReactiveRuntime;
};
template<class T> class Signal final {
public:
    Signal() = default;
    T read() const { return std::any_cast<T>(detail::reactive_read(ref_)); }
    // Reads like read() and passes the value to visit by const reference instead of copying it.
    template<class Visit> decltype(auto) read(Visit&& visit) const {
        return detail::reactive_visit<T>(ref_, std::forward<Visit>(visit));
    }
    bool write(T value) const { return detail::reactive_write(ref_, std::any(std::move(value))); }
    std::uint64_t revision() const { return detail::reactive_revision(ref_); }
    // The diagnostic path that names this value, such as /reactive/root/values/<escaped-name>.
    std::string path() const { return detail::reactive_path(ref_); }

private:
    explicit Signal(detail::ReactiveRef ref) : ref_(std::move(ref)) {}
    detail::ReactiveRef ref_;
    friend struct detail::ReactiveIdentity;
    friend class ReactiveRuntime;
};
template<class T> class Computed final {
public:
    Computed() = default;
    T read() const { return std::any_cast<T>(detail::reactive_read(ref_)); }
    // Reads like read() and passes the value to visit by const reference instead of copying it.
    template<class Visit> decltype(auto) read(Visit&& visit) const {
        return detail::reactive_visit<T>(ref_, std::forward<Visit>(visit));
    }
    // Refreshes the value without adding a dependency.
    std::uint64_t revision() const { return detail::reactive_revision(ref_); }

private:
    explicit Computed(detail::ReactiveRef ref) : ref_(std::move(ref)) {}
    detail::ReactiveRef ref_;
    friend struct detail::ReactiveIdentity;
    friend class ReactiveRuntime;
};

// One host UI thread; explicit graph flush, publication, and external delivery.
class ReactiveRuntime final {
public:
    ReactiveRuntime();
    ~ReactiveRuntime();
    ReactiveRuntime(const ReactiveRuntime&) = delete;
    ReactiveRuntime& operator=(const ReactiveRuntime&) = delete;
    ReactiveOwner root() const;
    ReactiveOwner owner(const ReactiveOwner& parent, std::string name);
    // An owner whose calculation failures flush contains: the boundary faults,
    // its subtree holds effects at their last published values, and the rest of
    // the graph keeps settling and publishing.
    ReactiveOwner boundary(const ReactiveOwner& parent, std::string name);
    // Host query: whether the most recent flush faulted a boundary enclosing this
    // owner, so the host presents that subtree's fallback.
    bool faulted(const ReactiveOwner&) const;
    // Owner disposal queues this callback; it never invokes external operations.
    // Cleanup callbacks must not enter any reactive runtime.
    void on_cleanup(const ReactiveOwner&, std::string name, std::function<void()>);
    // Host boundary, outside batches/calculations. Consumes each queued callback
    // once, continues after callable failures, and returns located diagnostics.
    // Runtime destruction releases captures without invoking pending callbacks.
    std::vector<Diagnostic> deliver_cleanups();
    template<class T, class Equal = std::equal_to<T>>
    Signal<T> signal(const ReactiveOwner& owner, std::string name, T value, Equal equal = {}) {
        static_assert(std::is_copy_constructible_v<T>, "Reactive values must be copyable owned values.");
        return Signal<T>(
            add(owner, std::move(name), std::any(std::move(value)), {}, detail::reactive_equal<T>(std::move(equal))));
    }
    template<class T, class Calculate, class Equal = std::equal_to<T>>
    Computed<T> computed(const ReactiveOwner& owner, std::string name, Calculate calculate, Equal equal = {}) {
        static_assert(std::is_copy_constructible_v<T>, "Reactive values must be copyable owned values.");
        return Computed<T>(add(
            owner, std::move(name), {},
            [calculate = std::move(calculate)]() mutable -> std::any { return T(std::invoke(calculate)); },
            detail::reactive_equal<T>(std::move(equal))));
    }
    // The pure calculation is tracked like a computed value. Each published
    // change applies on its phase after running the prior returned cleanup once;
    // owner disposal queues the latest cleanup for deliver_cleanups.
    template<class T, class Calculate, class Apply, class Equal = std::equal_to<T>>
    void effect(const ReactiveOwner& owner, std::string name, EffectPhase phase, Calculate calculate, Apply apply,
                Equal equal = {}) {
        static_assert(std::is_copy_constructible_v<T>, "Reactive values must be copyable owned values.");
        add_effect(
            owner, std::move(name), phase,
            [calculate = std::move(calculate)]() mutable -> std::any { return T(std::invoke(calculate)); },
            detail::reactive_equal<T>(std::move(equal)),
            [apply = std::move(apply)](const std::any& value) mutable -> std::function<void()> {
                const auto& typed = std::any_cast<const T&>(value);
                if constexpr (std::is_void_v<std::invoke_result_t<Apply&, const T&>>) {
                    std::invoke(apply, typed);
                    return {};
                } else {
                    return std::function<void()>(std::invoke(apply, typed));
                }
            });
    }
    void begin_batch();
    void end_batch(); // Closes only; the host calls flush after the outer batch.
    template<class Update> void batch(Update update) {
        begin_batch();
        try {
            std::invoke(update);
        } catch (...) {
            end_batch();
            throw;
        }
        end_batch();
    }
    // Demand reads are allowed within batches; flush is not. Returns each distinct
    // cause contained by a boundary once; the first failure outside every boundary
    // stops draining and throws. Accepted caches survive and failed/pending
    // calculations can retry.
    std::vector<Diagnostic> flush();
    // Host presentation boundary: checks publication eligibility without
    // evaluating values, capturing effects, or accepting a publication.
    void check_settled() const;
    // Copies an already settled value from this runtime without tracking or
    // demand evaluation. Faulted subtrees must be mapped to fallback by the host.
    template<class T> T snapshot(const Signal<T>& value) const {
        return std::any_cast<T>(detail::reactive_snapshot_read(value.ref_, state_));
    }
    template<class T> T snapshot(const Computed<T>& value) const {
        return std::any_cast<T>(detail::reactive_snapshot_read(value.ref_, state_));
    }
    // Reads a Signal or Computed like snapshot() and shares the stored value instead of copying it. The value stays
    // the same object until it changes, so a host can tell by its address that it did not.
    template<class T, class Handle> std::shared_ptr<const T> share_snapshot(const Handle& value) const {
        auto held = detail::reactive_snapshot_share(value.ref_, state_);
        const auto* shared = &std::any_cast<const T&>(*held);
        return {std::move(held), shared};
    }
    // Accepts the settled graph as the published candidate after the host has
    // built its presentation. Captures changed effect values and returns how
    // many deliveries were queued; failure queues nothing.
    std::size_t publish();
    // How many writes to sources changed their value, so a host can tell that no value
    // of the graph did since it last asked.
    std::uint64_t writes() const;
    // Host boundary, outside batches/calculations. Effects may read and write
    // sources; writes wait for a later flush/publication.
    std::vector<Diagnostic> deliver_effects(EffectPhase);

private:
    ReactiveOwner add_owner(const ReactiveOwner&, std::string, bool boundary);
    detail::ReactiveRef add(const ReactiveOwner&, std::string, std::any, std::function<std::any()>,
                            detail::ReactiveEqual);
    void add_effect(const ReactiveOwner&, std::string, EffectPhase, std::function<std::any()>, detail::ReactiveEqual,
                    detail::ReactiveApply);
    std::shared_ptr<detail::ReactiveState> state_;
};
} // namespace kumihimo
