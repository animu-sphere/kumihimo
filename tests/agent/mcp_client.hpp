#pragma once

// A client of an MCP server, on another thread than the host whose UI it operates.
#include <kumihimo/agent_rpc/mcp.hpp>
#include "../../src/ui/json_detail.hpp"
#include "../check.hpp"
#include <chrono>
#include <condition_variable>
#include <functional>
#include <istream>
#include <mutex>
#include <optional>
#include <ostream>
#include <streambuf>
#include <thread>

namespace kumihimo::test {
using agent::Access;

template<class T> T take(Result<T> result) {
    if (!result) throw std::runtime_error(result.diagnostics.front().code + ": " + result.diagnostics.front().message);
    return std::move(*result.value);
}
inline JsonValue json(std::string_view text) {
    auto parsed = detail::parse_json(text, std::size_t(1) << 26, 1000000);
    if (!parsed) throw std::runtime_error("Not JSON: " + std::string(text));
    return std::move(parsed.value->root);
}
// The value at a path of member names and array indices, or null.
inline JsonValue at(JsonValue value, std::initializer_list<std::string_view> path) {
    for (const auto step : path) {
        JsonValue next;
        if (const auto* object = std::get_if<JsonValue::Object>(&value.value)) {
            if (const auto found = object->find(step); found != object->end()) next = found->second;
        } else if (const auto* array = std::get_if<JsonValue::Array>(&value.value)) {
            if (const auto index = std::stoul(std::string(step)); index < array->size()) next = (*array)[index];
        }
        value = std::move(next);
    }
    return value;
}
inline JsonValue text(std::string_view value) { return JsonValue{std::string(value)}; }
inline JsonValue number(double value) { return JsonValue{value}; }
inline std::size_t size(const JsonValue& value) {
    const auto* array = std::get_if<JsonValue::Array>(&value.value);
    return array ? array->size() : 0;
}
inline void expect(bool condition, const std::string& message, const JsonValue& answer) {
    check(condition, message + ": " + detail::write_json_value(answer));
}

constexpr std::string_view secret = "hunter2-secret";

struct Host {
    explicit Host(Access access = Access::operate, FrameCapture* frames = nullptr)
        : session(app, {.exposure = {.access = access, .elements = {}, .commands = {}, .sensitive = {"password"}},
                        .frames = frames}) {
        using authoring::Change;
        using authoring::Command;
        (void)app.command(Command("form.fail", "Fail").run([](Change& change) {
            change.fail("form_failed", "The form refused the change.");
        }));
        take(app.mount([this] {
            if (broken) throw std::runtime_error(std::string(secret));
            return authoring::Column({authoring::Checkbox("Enabled", authoring::bind(enabled)).id("enabled"),
                                      authoring::TextInput("Password", authoring::bind(password)).id("password")});
        }));
    }
    PlaceholderTextShaper shaper;
    authoring::Runtime app{{.viewport = {320, 320}, .text = &shaper}};
    Signal<bool> enabled = app.state("enabled", false);
    Signal<TextEditState> password = app.state("password", take(make_text_edit_state(1, std::string(secret))));
    bool broken = false; // Composing throws.
    agent::Session session;
};

// One direction of a connection.
class Pipe final : public std::streambuf {
public:
    void add(std::string_view text) {
        const std::lock_guard lock(mutex_);
        text_ += text;
        changed_.notify_all();
    }
    void close() {
        const std::lock_guard lock(mutex_);
        closed_ = true;
        changed_.notify_all();
    }
    std::optional<std::string> line() {
        const std::lock_guard lock(mutex_);
        const auto end = text_.find('\n');
        if (end == std::string::npos) return std::nullopt;
        auto result = text_.substr(0, end);
        text_.erase(0, end + 1);
        return result;
    }

protected:
    int_type underflow() override {
        std::unique_lock lock(mutex_);
        changed_.wait(lock, [&] { return closed_ || !text_.empty(); });
        if (text_.empty()) return traits_type::eof();
        byte_ = text_.front();
        text_.erase(0, 1);
        setg(&byte_, &byte_, &byte_ + 1);
        return traits_type::to_int_type(byte_);
    }
    std::streamsize xsputn(const char* data, std::streamsize count) override {
        add({data, static_cast<std::size_t>(count)});
        return count;
    }
    int_type overflow(int_type byte) override {
        const char one = traits_type::to_char_type(byte);
        add({&one, 1});
        return byte;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::string text_;
    bool closed_ = false;
    char byte_ = 0;
};

// A client that keeps its connection while this thread is the host.
class Client final {
public:
    // Serves one connection, on a thread of its own.
    using Serve = std::function<void(agent::RequestQueue&, std::istream&, std::ostream&)>;
    Client(Host& host, Serve serve)
        : host_(host), reader_([this, serve = std::move(serve)] {
              std::istream in(&in_);
              std::ostream out(&out_);
              serve(queue, in, out);
              out_.close();
          }) {}
    explicit Client(Host& host, agent_rpc::Limits limits = {})
        : Client(host, [limits](auto& queue, auto& in, auto& out) {
              agent_rpc::mcp::serve(queue, in, out, {"form", "1.2.3", "A form."}, limits);
          }) {}
    ~Client() { in_.close(); }
    void hang_up() { in_.close(); }
    void send(std::string_view line) { in_.add(std::string(line) + "\n"); }
    // An answer that has come.
    std::optional<std::string> line() { return out_.line(); }
    JsonValue next() {
        return drain_until([&] { return line(); });
    }
    // Drains until a line comes, from this client or from another one of the same host.
    JsonValue drain_until(const std::function<std::optional<std::string>()>& answer) {
        for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);;) {
            if (const auto line = answer()) {
                check(line->find(secret) == std::string::npos, "An answer holds the sensitive value");
                return json(*line);
            }
            check(std::chrono::steady_clock::now() < until, "No answer came");
            drain();
        }
    }
    JsonValue ask(std::string_view line) {
        send(line);
        return next();
    }
    // Drains until this many waits have begun.
    void waiting(std::size_t waits) {
        for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
             queue.watching() != waits;) {
            check(std::chrono::steady_clock::now() < until, "The number of waits differs");
            drain();
        }
    }
    agent::RequestQueue queue;

private:
    void drain() {
        try {
            (void)queue.drain(host_.session);
        } catch (const std::runtime_error&) {
            check(host_.broken, "The host threw");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    Host& host_;
    Pipe in_, out_;
    std::jthread reader_;
};

// A request of the version that names itself in each one.
inline std::string modern(int id, std::string_view method, std::string_view params = "",
                          std::string_view version = "2026-07-28") {
    return R"({"jsonrpc":"2.0","id":)" + std::to_string(id) + R"(,"method":")" + std::string(method) +
           R"(","params":{"_meta":{"io.modelcontextprotocol/protocolVersion":")" + std::string(version) +
           R"(","io.modelcontextprotocol/clientInfo":{"name":"test","version":"1"},)" +
           R"("io.modelcontextprotocol/clientCapabilities":{}})" + (params.empty() ? "" : ",") + std::string(params) +
           "}}";
}
inline std::string tool(int id, std::string_view name, std::string_view arguments) {
    return modern(id, "tools/call", R"("name":")" + std::string(name) + R"(","arguments":)" + std::string(arguments));
}
inline std::string initialize_request(int id) {
    return R"({"jsonrpc":"2.0","id":)" + std::to_string(id) + R"(,"method":"initialize","params":{"protocolVersion":)" +
           R"("2025-11-25","capabilities":{},"clientInfo":{"name":"test","version":"1"}}})";
}
inline bool contains(const JsonValue& answer, std::string_view part) {
    return detail::write_json_value(answer).find(part) != std::string::npos;
}
inline bool refused(const JsonValue& answer, double code, std::string_view reason) {
    return at(answer, {"error", "code"}) == number(code) && at(answer, {"error", "data", "reason"}) == text(reason);
}
inline bool told(const JsonValue& answer, std::string_view reason) {
    return at(answer, {"result", "isError"}) == JsonValue{true} &&
           at(answer, {"result", "structuredContent", "reason"}) == text(reason);
}

} // namespace kumihimo::test
