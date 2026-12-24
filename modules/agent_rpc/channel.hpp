#pragma once

#include "protocol.hpp"
#include <algorithm>
#include <istream>
#include <memory>
#include <optional>
#include <ostream>
#include <stop_token>
#include <string>
#include <string_view>

namespace kumihimo::agent_rpc::detail {

// One connection's bytes. One thread reads while another writes.
class Channel {
public:
    virtual ~Channel() = default;
    // Waits for at least one byte; 0 at the end of the input, after a failure or once stopped.
    virtual std::size_t read(char* data, std::size_t size) = 0;
    // Writes all of it; false after a failure or once stopped.
    virtual bool write(std::string_view) = 0;
};

struct Input {
    std::string text;
    bool too_large = false; // The line had more bytes than the limit, and none were kept.
};

// Splits a connection's bytes into lines.
class Lines final {
public:
    explicit Lines(Channel& channel) : channel_(channel) {}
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
    Channel& channel_;
    char buffer_[4096];
    std::size_t at_ = 0, size_ = 0;
};

class Streams final : public Channel {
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

// The client's end of a local connection.
class LocalConnection : public Channel {
public:
    // Ends a read or write in progress and every later one, from any thread.
    virtual void stop() = 0;
};
// Connects to a server of this user; empty when none listens there, or when another client has its place.
std::unique_ptr<LocalConnection> connect(const std::string& address, bool& busy);

// Serves one connection. A stop ends the call without waiting for the host's thread: a message it has not started is
// taken back.
void serve(agent::RequestQueue&, Channel&, Protocol&, const Limits&, const std::stop_token& stop = {});
void serve(agent::RequestQueue&, Protocol&, std::istream&, std::ostream&, const Limits&);
// Makes the process's standard streams carry a protocol.
void prepare_stdio();
void serve_stdio(agent::RequestQueue&, Protocol&, const Limits&);

} // namespace kumihimo::agent_rpc::detail
