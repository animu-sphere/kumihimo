#include <kumihimo/agent/request_queue.hpp>
#include <algorithm>
#include <deque>
#include <list>
#include <mutex>
#include <utility>

namespace kumihimo::agent {

struct RequestQueue::State {
    struct Waiting {
        Id id;
        QueuedRequest request;
    };
    struct Watching {
        Id id;
        Watch watch;
        std::optional<std::uint64_t> checked = {}; // The revision of the last check.
        std::optional<Dropped> ending = {};        // Asked to end while it is being checked.
    };
    mutable std::mutex mutex;
    std::deque<Waiting> waiting;
    std::list<Watching> watching; // An entry being checked stays, and only the draining thread removes it.
    const Watching* checking = nullptr;
    std::size_t capacity;
    std::function<void()> wake;
    Id last = 0;
    bool closed = false;
    bool draining = false; // Read and written only on the session's thread.
};

namespace {
template<class Request> void drop(const Request& request, Dropped why) {
    if (request.dropped) request.dropped(why);
}
Result<RequestQueue::Id> refused(std::string code, std::string message) {
    return {std::nullopt, {{std::move(code), Severity::error, {}, std::move(message), {}}}};
}
} // namespace

RequestQueue::RequestQueue(std::size_t capacity, std::function<void()> wake) : state_(std::make_unique<State>()) {
    state_->capacity = capacity;
    state_->wake = std::move(wake);
}

RequestQueue::~RequestQueue() { close(); }

Result<RequestQueue::Id> RequestQueue::post(QueuedRequest request) {
    Id id = 0;
    {
        std::lock_guard lock(state_->mutex);
        if (state_->closed) return refused("queue_closed", "The host closed the session's queue.");
        if (state_->waiting.size() >= state_->capacity)
            return refused("queue_full", "Wait for earlier requests to finish before sending more.");
        id = ++state_->last;
        state_->waiting.push_back({id, std::move(request)});
    }
    if (state_->wake) state_->wake();
    return {id, {}};
}

Result<RequestQueue::Id> RequestQueue::watch(Watch watch) {
    Id id = 0;
    {
        std::lock_guard lock(state_->mutex);
        if (state_->closed) return refused("queue_closed", "The host closed the session's queue.");
        if (state_->watching.size() >= state_->capacity)
            return refused("queue_full", "Wait for earlier watches to end before adding more.");
        id = ++state_->last;
        state_->watching.push_back({id, std::move(watch)});
    }
    if (state_->wake) state_->wake();
    return {id, {}};
}

bool RequestQueue::cancel(Id id) {
    std::list<State::Watching> watch;
    {
        std::lock_guard lock(state_->mutex);
        const auto found = std::find_if(state_->watching.begin(), state_->watching.end(),
                                        [&](const auto& watching) { return watching.id == id; });
        if (found != state_->watching.end()) {
            if (&*found == state_->checking) {
                if (!found->ending) found->ending = Dropped::cancelled;
                return true;
            }
            watch.splice(watch.end(), state_->watching, found);
        }
    }
    if (!watch.empty()) {
        drop(watch.front().watch, Dropped::cancelled);
        return true;
    }
    QueuedRequest request;
    {
        std::lock_guard lock(state_->mutex);
        const auto found = std::find_if(state_->waiting.begin(), state_->waiting.end(),
                                        [&](const auto& waiting) { return waiting.id == id; });
        if (found == state_->waiting.end()) return false;
        request = std::move(found->request);
        state_->waiting.erase(found);
    }
    drop(request, Dropped::cancelled);
    return true;
}

std::size_t RequestQueue::drain(Session& session, std::size_t limit) {
    if (state_->draining) return 0;
    struct Draining {
        bool& flag;
        explicit Draining(bool& flag) : flag(flag) { flag = true; }
        ~Draining() { flag = false; }
    } draining(state_->draining);
    Id last = 0;
    {
        std::lock_guard lock(state_->mutex);
        last = state_->last;
    }
    std::size_t ran = 0;
    while (ran < limit) {
        QueuedRequest request;
        {
            std::lock_guard lock(state_->mutex);
            if (state_->waiting.empty() || state_->waiting.front().id > last) break;
            request = std::move(state_->waiting.front().request);
            state_->waiting.pop_front();
        }
        if (request.deadline && *request.deadline <= std::chrono::steady_clock::now()) {
            drop(request, Dropped::expired);
            continue;
        }
        ++ran;
        if (request.run) request.run(session);
    }
    check(session);
    return ran;
}

void RequestQueue::check(Session& session) {
    Id next = 0;
    std::optional<std::uint64_t> revision;
    for (bool read = false;;) {
        std::list<State::Watching>::iterator at;
        std::list<State::Watching> ended;
        const auto end = [&](Dropped why) {
            ended.splice(ended.end(), state_->watching, at);
            ended.front().ending = why;
        };
        {
            std::lock_guard lock(state_->mutex);
            // By ID, since a check can add, cancel or close.
            at = std::find_if(state_->watching.begin(), state_->watching.end(),
                              [&](const auto& watching) { return watching.id > next; });
            if (at == state_->watching.end()) return;
            next = at->id;
            if (at->watch.deadline && *at->watch.deadline <= std::chrono::steady_clock::now())
                end(Dropped::expired);
            else
                state_->checking = &*at;
        }
        if (ended.empty()) {
            struct Checking {
                State& state;
                std::list<State::Watching>::iterator at;
                std::list<State::Watching>& ended;
                bool done = true; // Also when the check throws.
                ~Checking() {
                    std::lock_guard lock(state.mutex);
                    state.checking = nullptr;
                    if (done || at->ending) ended.splice(ended.end(), state.watching, at);
                    if (done && !ended.empty()) ended.front().ending.reset();
                }
            } checking{*state_, at, ended};
            // Read once, and only when something watches.
            if (!std::exchange(read, true)) revision = session.revision().value;
            // Without a revision the check reports why.
            checking.done = (!revision || at->checked != revision) && at->watch.check(session);
            at->checked = revision;
        }
        if (!ended.empty() && ended.front().ending) drop(ended.front().watch, *ended.front().ending);
    }
}

void RequestQueue::close() {
    std::deque<State::Waiting> waiting;
    std::list<State::Watching> watching;
    {
        std::lock_guard lock(state_->mutex);
        state_->closed = true;
        waiting.swap(state_->waiting);
        for (auto at = state_->watching.begin(); at != state_->watching.end();) {
            const auto item = at++;
            if (&*item == state_->checking)
                item->ending = Dropped::closed;
            else
                watching.splice(watching.end(), state_->watching, item);
        }
    }
    for (const auto& item : waiting) drop(item.request, Dropped::closed);
    for (const auto& item : watching) drop(item.watch, Dropped::closed);
}

std::size_t RequestQueue::watching() const {
    std::lock_guard lock(state_->mutex);
    return state_->watching.size();
}

std::size_t RequestQueue::waiting() const {
    std::lock_guard lock(state_->mutex);
    return state_->waiting.size();
}

} // namespace kumihimo::agent
