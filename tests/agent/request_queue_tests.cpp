#include <kumihimo/agent/request_queue.hpp>
#include "../check.hpp"
#include <atomic>
#include <iostream>
#include <thread>

using namespace kumihimo;
using namespace kumihimo::agent;
using kumihimo::test::check;
using kumihimo::test::has;

namespace {
template<class T> T take(Result<T> result) {
    if (!result) throw std::runtime_error(result.diagnostics.front().code + ": " + result.diagnostics.front().message);
    return std::move(*result.value);
}

struct Host {
    PlaceholderTextShaper text;
    authoring::Runtime app{{.viewport = {100, 100}, .text = &text}};
    Session session{app};
};

void order_and_limits() {
    Host host;
    int woken = 0;
    RequestQueue queue(3, [&] { ++woken; });
    std::string log;
    const auto post = [&](char name) {
        return queue.post({.run = [&log, name](Session&) { log += name; },
                           .dropped = [&log, name](Dropped why) { log += {name, "cxz"[static_cast<int>(why)]}; }});
    };
    const auto a = take(post('a'));
    const auto b = take(post('b'));
    (void)take(post('c'));
    check(has(post('d').diagnostics, "queue_full", "") && woken == 3 && queue.waiting() == 3,
          "A full queue must refuse a request without calling it");
    check(queue.cancel(b) && !queue.cancel(b) && log == "bc", "A waiting request must be cancelled once");
    check(queue.drain(host.session, 1) == 1 && log == "bca" && !queue.cancel(a), "Draining must keep to its limit");
    check(queue.drain(host.session) == 1 && log == "bcac" && queue.drain(host.session) == 0, "Order differs");
    (void)take(post('e'));
    queue.close();
    check(log == "bcacez" && has(post('f').diagnostics, "queue_closed", "") && queue.drain(host.session) == 0,
          "Closing must drop what waits and refuse more");
}

void deadlines_and_reentry() {
    Host host;
    RequestQueue queue;
    std::vector<Dropped> dropped;
    int ran = 0;
    const auto now = std::chrono::steady_clock::now();
    const auto post = [&](auto run, std::optional<std::chrono::steady_clock::time_point> deadline = {}) {
        return take(queue.post({run, [&](Dropped why) { dropped.push_back(why); }, deadline}));
    };
    (void)post([&](Session&) { ++ran; }, now - std::chrono::seconds(1));
    (void)post([&](Session&) { ++ran; }, now + std::chrono::hours(1));
    check(queue.drain(host.session) == 1 && ran == 1 && dropped == std::vector{Dropped::expired},
          "Only a request past its deadline must expire");
    // A request can post more, which waits for the next drain, and cannot drain.
    (void)post([&](Session& session) {
        (void)post([&](Session&) { ++ran; });
        check(queue.drain(session) == 0, "A request must not drain the queue");
    });
    check(queue.drain(host.session) == 1 && ran == 1 && queue.drain(host.session) == 1 && ran == 2,
          "A request posted while draining must wait");
    // A request that throws ends its drain and leaves the rest waiting.
    (void)post([](Session&) { throw std::runtime_error("request"); });
    (void)post([&](Session&) { ++ran; });
    bool threw = false;
    try {
        (void)queue.drain(host.session);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    check(threw && queue.drain(host.session) == 1 && ran == 3, "A throwing request must not stop the queue for good");
}

// Requests from several threads all end exactly once, and all that run do so on the draining thread.
void threads() {
    Host host;
    RequestQueue queue(16);
    constexpr int senders = 4, each = 500;
    std::atomic<int> refused = 0, dropped = 0, finished = 0;
    int ran = 0; // Written only on this thread.
    std::atomic<bool> elsewhere = false;
    const auto ui = std::this_thread::get_id();
    {
        std::vector<std::jthread> threads;
        for (int s = 0; s < senders; ++s)
            threads.emplace_back([&, s] {
                for (int i = 0; i < each; ++i) {
                    const auto id = queue.post({[&](Session&) {
                                                    ++ran;
                                                    if (std::this_thread::get_id() != ui) elsewhere = true;
                                                },
                                                [&](Dropped) { ++dropped; }});
                    if (!id)
                        ++refused;
                    else if (i % 7 == s)
                        (void)queue.cancel(*id.value);
                }
                ++finished;
            });
        while (finished < senders || queue.waiting()) (void)queue.drain(host.session);
    }
    check(!elsewhere && ran > 0 && ran + dropped + refused == senders * each,
          "Every request must end once, on the draining thread");
}
} // namespace

int main() {
    try {
        order_and_limits();
        deadlines_and_reentry();
        threads();
        std::cout << "Agent request queue tests passed.\n";
    } catch (const std::exception& failure) {
        std::cerr << failure.what() << '\n';
        return 1;
    }
}
