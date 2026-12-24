#include <kumihimo/agent/request_queue.hpp>
#include <algorithm>
#include <deque>
#include <mutex>
#include <utility>

namespace kumihimo::agent {

struct RequestQueue::State {
    struct Waiting {
        Id id;
        QueuedRequest request;
    };
    mutable std::mutex mutex;
    std::deque<Waiting> waiting;
    std::size_t capacity;
    std::function<void()> wake;
    Id last = 0;
    bool closed = false;
    bool draining = false; // Read and written only on the session's thread.
};

namespace {
void drop(const QueuedRequest& request, Dropped why) {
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

bool RequestQueue::cancel(Id id) {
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
    return ran;
}

void RequestQueue::close() {
    std::deque<State::Waiting> waiting;
    {
        std::lock_guard lock(state_->mutex);
        state_->closed = true;
        waiting.swap(state_->waiting);
    }
    for (const auto& item : waiting) drop(item.request, Dropped::closed);
}

std::size_t RequestQueue::waiting() const {
    std::lock_guard lock(state_->mutex);
    return state_->waiting.size();
}

} // namespace kumihimo::agent
