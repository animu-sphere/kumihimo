#pragma once

#include <kumihimo/agent/session.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>

namespace kumihimo::agent {

// Why a request never ran.
enum class Dropped : std::uint8_t { cancelled, expired, closed };

struct QueuedRequest {
    std::function<void(Session&)> run; // Called on the thread that drains the queue.
    // Optional. Called instead of `run`, on the thread that cancelled, drained or closed.
    std::function<void(Dropped)> dropped;
    // A request not started by then is dropped at the next drain. One that started always finishes.
    std::optional<std::chrono::steady_clock::time_point> deadline;
};

// Carries requests from other threads, such as a transport's reader, to the UI thread, which drains them at an update
// point. Every accepted request ends exactly once: it runs or it is dropped. No lock is held while a request runs or
// is dropped, so either may post, cancel or close. The work a caller did not cancel in time is not undone.
class RequestQueue final {
public:
    using Id = std::uint64_t;
    // `wake` is optional and called after each post, on the posting thread, so a host that sleeps between events
    // drains soon, such as by posting a message to its window.
    explicit RequestQueue(std::size_t capacity = 64, std::function<void()> wake = {});
    ~RequestQueue(); // Closes the queue.
    RequestQueue(const RequestQueue&) = delete;
    RequestQueue& operator=(const RequestQueue&) = delete;

    // From any thread. Fails with queue_full, or queue_closed after close(), and then calls neither function.
    Result<Id> post(QueuedRequest);
    // From any thread. False when the request has started, has ended or was never posted.
    bool cancel(Id);
    // On the session's thread. Runs the requests that waited when it was called, at most `limit` of them, in posting
    // order, and returns how many ran. A request that drains runs nothing. When a request throws, the exception
    // propagates and the ones after it keep waiting.
    std::size_t drain(Session&, std::size_t limit = 16);
    // From any thread. Drops what waits and refuses later posts.
    void close();
    std::size_t waiting() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace kumihimo::agent
