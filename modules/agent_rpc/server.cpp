#include "channel.hpp"
#include "protocol.hpp"
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#else
#include <csignal>
#endif

namespace kumihimo::agent_rpc {
namespace {
// One connection's answers, between the reader, the thread that writes them and the host's thread. Shared, because the
// queue can keep a function of a request until just after the request ended.
class Connection final {
public:
    using Clock = std::chrono::steady_clock;
    // A wait that has begun, or room for one.
    struct Waiting {
        std::optional<agent::RequestQueue::Id> id;
        Clock::time_point deadline;
        std::string timed_out;
        JsonValue request; // Its ID.
        bool expired = false;
    };

    void answer(std::string text) {
        change([&] { push(std::move(text)); });
    }
    template<class Change> void change(Change&& change) {
        {
            const std::lock_guard lock(mutex);
            change();
        }
        changed.notify_all();
    }
    // With the lock held.
    void push(std::string text) {
        if (!text.empty()) answers.push_back(std::move(text));
    }

    std::mutex mutex;
    std::condition_variable_any changed;
    std::deque<std::string> answers; // Not yet written.
    bool writing = false;
    bool broken = false; // The output failed.
    bool ended = false;  // The reader is done.
    std::map<std::uint64_t, Waiting> waits;
};

// Writes the answers as they come, and ends the waits whose time ran out, even when the host does not drain.
void write_answers(agent::RequestQueue& queue, detail::Channel& channel, Connection& connection) {
    std::unique_lock lock(connection.mutex);
    for (;;) {
        std::optional<Connection::Clock::time_point> next;
        std::optional<agent::RequestQueue::Id> expired;
        for (auto& [key, wait] : connection.waits) {
            if (!wait.id || wait.expired) continue;
            if (wait.deadline <= Connection::Clock::now()) {
                wait.expired = true;
                expired = wait.id;
                break;
            }
            if (!next || wait.deadline < *next) next = wait.deadline;
        }
        if (expired) {
            lock.unlock();
            queue.cancel(*expired); // Its answer comes from the dropped watch, unless it was met just now.
            lock.lock();
            continue;
        }
        if (!connection.answers.empty()) {
            auto text = std::move(connection.answers.front());
            connection.answers.pop_front();
            connection.writing = true;
            lock.unlock();
            const bool written = channel.write(text += '\n');
            lock.lock();
            connection.writing = false;
            if (!written) connection.broken = true;
            connection.changed.notify_all();
            if (!written) return;
            continue;
        }
        if (connection.ended) return;
        if (next)
            connection.changed.wait_until(lock, *next);
        else
            connection.changed.wait(lock);
    }
}
} // namespace

Reply handle(agent::Session& session, std::string_view message, const Limits& limits) {
    return detail::answer(session, detail::parse(message, limits), limits);
}

void detail::serve(agent::RequestQueue& queue, Channel& channel, Protocol& protocol, const Limits& limits,
                   const std::stop_token& stop) {
    const auto connection = std::make_shared<Connection>();
    // Until everything answered so far is written; false when the connection is over.
    const auto written = [&] {
        std::unique_lock lock(connection->mutex);
        connection->changed.wait(
            lock, stop, [&] { return connection->broken || (connection->answers.empty() && !connection->writing); });
        return !connection->broken && !stop.stop_requested();
    };
    const auto answer = [&](std::string text) {
        connection->answer(std::move(text));
        return written();
    };

    // Begins a wait and leaves its answer to the end of it.
    std::uint64_t last_wait = 0;
    const auto begin = [&](const std::shared_ptr<const Message>& message, Wait wait) {
        const auto key = ++last_wait;
        bool room = false;
        connection->change([&] {
            room = connection->waits.size() < limits.max_waits;
            if (room)
                connection->waits[key] = {
                    {}, Connection::Clock::now() + wait.timeout, std::move(wait.timed_out), message->calls.front().id};
        });
        if (!room) return answer(refuse(*message, busy()));
        const auto id = queue.watch({[connection, key, check = std::move(wait.check)](agent::Session& session) {
                                         auto reply = check(session);
                                         if (!reply) return false;
                                         connection->change([&] {
                                             if (connection->waits.erase(key)) connection->push(std::move(reply->text));
                                         });
                                         if (reply->thrown) std::rethrow_exception(reply->thrown);
                                         return true;
                                     },
                                     [connection, key, message](agent::Dropped why) {
                                         connection->change([&] {
                                             const auto found = connection->waits.find(key);
                                             if (found == connection->waits.end()) return;
                                             auto text = found->second.expired ? std::move(found->second.timed_out)
                                                         : why == agent::Dropped::closed ? refuse(*message, closed())
                                                                                         : std::string();
                                             connection->waits.erase(found);
                                             connection->push(std::move(text));
                                         });
                                     },
                                     {}});
        if (id) {
            connection->change([&] {
                // It may have ended already.
                if (const auto found = connection->waits.find(key); found != connection->waits.end())
                    found->second.id = *id.value;
            });
            return true;
        }
        connection->change([&] { connection->waits.erase(key); });
        const bool full = id.diagnostics.front().code == "queue_full";
        return answer(refuse(*message, full ? busy() : closed())) && full;
    };

    // Forgets the waits a condition picks, so that nothing answers them and nothing of them stays in the queue.
    const auto forget = [&](auto&& picked) {
        std::vector<agent::RequestQueue::Id> left;
        connection->change([&] {
            std::erase_if(connection->waits, [&](const auto& item) {
                if (!picked(item.second)) return false;
                if (item.second.id) left.push_back(*item.second.id);
                return true;
            });
        });
        for (const auto id : left) queue.cancel(id);
    };

    // Ends the wait a client no longer needs, with the answer of one whose time ran out.
    const auto end = [&](const JsonValue& request) {
        connection->change([&] {
            for (auto& [key, wait] : connection->waits)
                if (wait.request == request) wait.deadline = Connection::Clock::now();
        });
    };

    // Runs a message on the host's thread and answers it before the next one is read.
    const auto run = [&](const std::shared_ptr<const Message>& message) {
        struct Ending {
            std::optional<std::string> text;
            std::optional<agent::Dropped> dropped;
            bool over() const { return text || dropped; }
        };
        const auto ending = std::make_shared<Ending>(); // Guarded by the connection's lock.
        const auto deadline = Connection::Clock::now() + limits.timeout;
        const auto id = queue.post(
            {[message, connection, ending, limits](agent::Session& session) {
                 auto reply = detail::answer(session, *message, limits);
                 connection->change([&] { ending->text = std::move(reply.text); });
                 if (reply.thrown) std::rethrow_exception(reply.thrown);
             },
             [connection, ending](agent::Dropped why) { connection->change([&] { ending->dropped = why; }); },
             deadline});
        if (!id) {
            const bool full = id.diagnostics.front().code == "queue_full";
            return answer(refuse(*message, full ? busy() : closed())) && full;
        }
        std::unique_lock lock(connection->mutex);
        const auto over = [&] { return ending->over(); };
        if (!connection->changed.wait_until(lock, stop, deadline, over)) {
            // The host is not draining, or it ends the connection. A request it did not start is taken back; one it
            // started is waited for.
            lock.unlock();
            queue.cancel(*id.value);
            lock.lock();
            connection->changed.wait(lock, over);
        }
        const auto dropped = ending->dropped;
        auto text = std::move(ending->text);
        lock.unlock();
        if (!dropped) return answer(std::move(*text));
        if (*dropped != agent::Dropped::closed) return answer(refuse(*message, timed_out()));
        answer(refuse(*message, closed()));
        return false;
    };

    std::jthread writer([&] { write_answers(queue, channel, *connection); });
    Lines lines(channel);
    while (auto line = lines.next(limits.max_message_bytes)) {
        bool open = true;
        if (line->too_large) {
            open = answer(refuse(protocol.refused(too_large(limits)), {}));
        } else if (!line->text.empty()) {
            const auto message = std::make_shared<const Message>(protocol.read(line->text, limits));
            if (message->cancels) forget([&](const auto& wait) { return wait.request == *message->cancels; });
            if (message->ends) end(*message->ends);
            if (message->ready)
                open = answer(*message->ready);
            else if (auto wait = read_wait(*message, limits))
                open = begin(message, std::move(*wait));
            else
                open = run(message);
        }
        if (!open) break;
    }
    // Nobody is left to answer.
    forget([](const auto&) { return true; });
    connection->change([&] { connection->ended = true; });
}

void detail::serve(agent::RequestQueue& queue, Protocol& protocol, std::istream& in, std::ostream& out,
                   const Limits& limits) {
    Streams streams(in, out);
    serve(queue, streams, protocol, limits);
}

void detail::prepare_stdio() {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#else
    struct sigaction current{};
    if (sigaction(SIGPIPE, nullptr, &current) == 0 && current.sa_handler == SIG_DFL) std::signal(SIGPIPE, SIG_IGN);
#endif
}
void detail::serve_stdio(agent::RequestQueue& queue, Protocol& protocol, const Limits& limits) {
    prepare_stdio();
    serve(queue, protocol, std::cin, std::cout, limits);
}

void serve(agent::RequestQueue& queue, std::istream& in, std::ostream& out, const Limits& limits) {
    detail::JsonRpc protocol;
    detail::serve(queue, protocol, in, out, limits);
}

void serve_stdio(agent::RequestQueue& queue, const Limits& limits) {
    detail::JsonRpc protocol;
    detail::serve_stdio(queue, protocol, limits);
}

} // namespace kumihimo::agent_rpc
