#include "channel.hpp"
#include "protocol.hpp"
#include <algorithm>
#include <condition_variable>
#include <iostream>
#include <memory>
#include <mutex>
#include <utility>
#ifdef _WIN32
#include <cstdio>
#include <fcntl.h>
#include <io.h>
#else
#include <csignal>
#endif

namespace kumihimo::agent_rpc {
namespace {
struct Input {
    std::string text;
    bool too_large = false; // The line had more bytes than the limit, and none were kept.
};

// Splits a connection's bytes into lines.
class Lines final {
public:
    explicit Lines(detail::Channel& channel) : channel_(channel) {}
    // The next line without its end, or nothing at the end of the input, where an unfinished line is dropped.
    std::optional<Input> next(std::size_t limit) {
        Input line;
        for (;;) {
            if (at_ == size_) {
                at_ = 0;
                size_ = channel_.read(buffer_, sizeof(buffer_));
                if (!size_) return std::nullopt;
            }
            const auto byte = buffer_[at_++];
            if (byte == '\n') {
                if (!line.text.empty() && line.text.back() == '\r') line.text.pop_back();
                if (line.text.size() > limit) line.too_large = true;
                return line;
            }
            // One byte over the limit is kept until the end shows whether it was a carriage return.
            if (line.text.size() > limit) {
                line.too_large = true;
                line.text.clear();
            }
            if (!line.too_large) line.text += byte;
        }
    }

private:
    detail::Channel& channel_;
    char buffer_[4096];
    std::size_t at_ = 0, size_ = 0;
};

class Streams final : public detail::Channel {
public:
    Streams(std::istream& in, std::ostream& out) : in_(in), out_(out) {}
    std::size_t read(char* data, std::size_t size) override {
        // Waits for one byte and takes only what is there with it, since a client waits for its answer.
        using Traits = std::istream::traits_type;
        auto* buffer = in_.rdbuf();
        const auto first = buffer->sbumpc();
        if (Traits::eq_int_type(first, Traits::eof())) return 0;
        data[0] = Traits::to_char_type(first);
        const auto more = std::min(buffer->in_avail(), static_cast<std::streamsize>(size - 1));
        return more > 0 ? 1 + static_cast<std::size_t>(buffer->sgetn(data + 1, more)) : 1;
    }
    bool write(std::string_view text) override {
        out_ << text << std::flush;
        return static_cast<bool>(out_);
    }

private:
    std::istream& in_;
    std::ostream& out_;
};

// What the reader waits for and the host's thread fills. Shared, because a dropped request can outlive neither.
struct Pending {
    std::mutex mutex;
    std::condition_variable_any changed;
    std::optional<std::string> text;
    std::optional<agent::Dropped> dropped;
    template<class Change> void end(Change&& change) {
        {
            const std::lock_guard lock(mutex);
            change();
        }
        changed.notify_all();
    }
    bool ended() const { return text || dropped; }
};
} // namespace

Reply handle(agent::Session& session, std::string_view message, const Limits& limits) {
    return detail::answer(session, detail::parse(message, limits), limits);
}

void detail::serve(agent::RequestQueue& queue, Channel& channel, const Limits& limits, const std::stop_token& stop) {
    const auto write = [&](std::string text) { return text.empty() || channel.write(text += '\n'); };
    Lines lines(channel);
    while (auto line = lines.next(limits.max_message_bytes)) {
        if (line->too_large) {
            detail::Message message;
            message.calls.emplace_back().error = detail::too_large(limits);
            if (!write(detail::refuse(message, {}))) return;
            continue;
        }
        if (line->text.empty()) continue;
        const auto message = std::make_shared<const detail::Message>(detail::parse(line->text, limits));
        const auto pending = std::make_shared<Pending>();
        const auto deadline = std::chrono::steady_clock::now() + limits.timeout;
        const auto id =
            queue.post({[message, pending, limits](agent::Session& session) {
                            auto reply = detail::answer(session, *message, limits);
                            pending->end([&] { pending->text = std::move(reply.text); });
                            if (reply.thrown) std::rethrow_exception(reply.thrown);
                        },
                        [pending](agent::Dropped why) { pending->end([&] { pending->dropped = why; }); }, deadline});
        if (!id) {
            const bool full = id.diagnostics.front().code == "queue_full";
            if (!write(detail::refuse(*message, full ? detail::busy() : detail::closed())) || !full) return;
            continue;
        }
        std::unique_lock lock(pending->mutex);
        const auto ended = [&] { return pending->ended(); };
        if (!pending->changed.wait_until(lock, stop, deadline, ended)) {
            // The host is not draining, or it ends the connection. A request it did not start is taken back; one it started is waited for.
            lock.unlock();
            queue.cancel(*id.value);
            lock.lock();
            pending->changed.wait(lock, ended);
        }
        const auto dropped = pending->dropped;
        const auto text = std::move(pending->text);
        lock.unlock();
        if (stop.stop_requested()) return;
        if (!dropped) {
            if (!write(*text)) return;
        } else if (*dropped == agent::Dropped::closed) {
            write(detail::refuse(*message, detail::closed()));
            return;
        } else if (!write(detail::refuse(*message, detail::timed_out())))
            return;
    }
}

void serve(agent::RequestQueue& queue, std::istream& in, std::ostream& out, const Limits& limits) {
    Streams streams(in, out);
    detail::serve(queue, streams, limits);
}

void serve_stdio(agent::RequestQueue& queue, const Limits& limits) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#else
    struct sigaction current{};
    if (sigaction(SIGPIPE, nullptr, &current) == 0 && current.sa_handler == SIG_DFL) std::signal(SIGPIPE, SIG_IGN);
#endif
    serve(queue, std::cin, std::cout, limits);
}

} // namespace kumihimo::agent_rpc
