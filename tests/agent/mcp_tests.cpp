#include <kumihimo/agent_rpc/mcp.hpp>
#include "../../src/ui/json_detail.hpp"
#include "../check.hpp"
#include <chrono>
#include <iostream>
#include <mutex>
#include <condition_variable>
#include <optional>
#include <streambuf>
#include <thread>

using namespace kumihimo;
using agent::Access;
using agent_rpc::Limits;
using kumihimo::test::check;

namespace {
template<class T> T take(Result<T> result) {
    if (!result) throw std::runtime_error(result.diagnostics.front().code + ": " + result.diagnostics.front().message);
    return std::move(*result.value);
}
JsonValue json(std::string_view text) {
    auto parsed = detail::parse_json(text, std::size_t(1) << 26, 1000000);
    if (!parsed) throw std::runtime_error("Not JSON: " + std::string(text));
    return std::move(parsed.value->root);
}
// The value at a path of member names and array indices, or null.
JsonValue at(JsonValue value, std::initializer_list<std::string_view> path) {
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
JsonValue text(std::string_view value) { return JsonValue{std::string(value)}; }
JsonValue number(double value) { return JsonValue{value}; }
std::size_t size(const JsonValue& value) {
    const auto* array = std::get_if<JsonValue::Array>(&value.value);
    return array ? array->size() : 0;
}
void expect(bool condition, const std::string& message, const JsonValue& answer) {
    check(condition, message + ": " + detail::write_json_value(answer));
}

constexpr std::string_view secret = "hunter2-secret";

struct Host {
    explicit Host(Access access = Access::operate)
        : session(app, {.exposure = {.access = access, .elements = {}, .commands = {}, .sensitive = {"password"}}}) {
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
    explicit Client(Host& host, Limits limits = {})
        : host_(host), reader_([this, limits] {
              std::istream in(&in_);
              std::ostream out(&out_);
              agent_rpc::mcp::serve(queue, in, out, {"form", "1.2.3", "A form."}, limits);
          }) {}
    ~Client() { in_.close(); }
    void send(std::string_view line) { in_.add(std::string(line) + "\n"); }
    JsonValue next() {
        for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);;) {
            if (const auto line = out_.line()) {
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
std::string modern(int id, std::string_view method, std::string_view params = "",
                   std::string_view version = "2026-07-28") {
    return R"({"jsonrpc":"2.0","id":)" + std::to_string(id) + R"(,"method":")" + std::string(method) +
           R"(","params":{"_meta":{"io.modelcontextprotocol/protocolVersion":")" + std::string(version) +
           R"(","io.modelcontextprotocol/clientInfo":{"name":"test","version":"1"},)" +
           R"("io.modelcontextprotocol/clientCapabilities":{}})" + (params.empty() ? "" : ",") + std::string(params) +
           "}}";
}
std::string tool(int id, std::string_view name, std::string_view arguments) {
    return modern(id, "tools/call", R"("name":")" + std::string(name) + R"(","arguments":)" + std::string(arguments));
}
bool refused(const JsonValue& answer, double code, std::string_view reason) {
    return at(answer, {"error", "code"}) == number(code) && at(answer, {"error", "data", "reason"}) == text(reason);
}
bool told(const JsonValue& answer, std::string_view reason) {
    return at(answer, {"result", "isError"}) == JsonValue{true} &&
           at(answer, {"result", "structuredContent", "reason"}) == text(reason);
}

void discover_and_operate() {
    Host host;
    Client client(host);
    const auto found = client.ask(modern(1, "server/discover"));
    expect(at(found, {"id"}) == number(1) && at(found, {"result", "resultType"}) == text("complete") &&
               at(found, {"result", "supportedVersions"}) == json(R"(["2026-07-28"])") &&
               at(found, {"result", "capabilities"}) == json(R"({"tools":{}})") &&
               at(found, {"result", "_meta", "io.modelcontextprotocol/serverInfo"}) ==
                   json(R"({"name":"form","version":"1.2.3"})") &&
               at(found, {"result", "ttlMs"}) == number(0) && at(found, {"result", "cacheScope"}) == text("private"),
           "Discovery differs", found);

    const auto list = client.ask(modern(2, "tools/list"));
    expect(size(at(list, {"result", "tools"})) == 5 && at(list, {"result", "tools", "2", "name"}) == text("ui_act") &&
               at(list, {"result", "tools", "2", "annotations", "readOnlyHint"}) == JsonValue{false} &&
               at(list, {"result", "tools", "0", "annotations", "readOnlyHint"}) == JsonValue{true} &&
               at(list, {"result", "ttlMs"}) == number(0) && at(list, {"result", "resultType"}) == text("complete"),
           "The tools differ", list);

    const auto query = client.ask(tool(3, "ui_query", R"({"role":"checkbox"})"));
    const auto content = at(query, {"result", "structuredContent"});
    expect(at(query, {"result", "isError"}) == JsonValue{false} && size(at(content, {"nodes"})) == 1 &&
               at(query, {"result", "content", "0", "type"}) == text("text") &&
               json(std::get<std::string>(at(query, {"result", "content", "0", "text"}).value)) == content,
           "A tool's text must hold its structured content", query);

    const auto acted =
        client.ask(tool(4, "ui_act", R"({"target":{"id":"enabled"},"action":"activate","expected_revision":"1"})"));
    expect(at(acted, {"result", "structuredContent", "status"}) == text("succeeded") && host.enabled.read(),
           "Acting differs", acted);
    const auto diff = client.ask(tool(5, "ui_diff", R"({"revision":"1"})"));
    expect(at(diff, {"result", "structuredContent", "diff", "changes", "0", "target", "id"}) == text("enabled"),
           "The changes differ", diff);
    const auto schema = client.ask(tool(6, "ui_schema", "{}"));
    expect(size(at(schema, {"result", "structuredContent", "commands"})) > 0 &&
               at(schema, {"result", "structuredContent", "view"}) == JsonValue{},
           "The schema lists commands and not the view vocabulary", schema);
}

// Every member a tool declares is one its method reads.
void declared_inputs() {
    Host host;
    Client client(host);
    const auto list = client.ask(modern(1, "tools/list"));
    std::size_t members = 0;
    for (std::size_t i = 0; i < size(at(list, {"result", "tools"})); ++i) {
        const auto item = at(list, {"result", "tools", std::to_string(i)});
        const auto name = std::get<std::string>(at(item, {"name"}).value);
        const auto properties = at(item, {"inputSchema", "properties"});
        if (const auto* declared = std::get_if<JsonValue::Object>(&properties.value))
            for (const auto& [member, schema] : *declared) {
                // A value of a wrong type is refused by its place, and an unread one as not known.
                const auto answer = client.ask(tool(2, name, "{\"" + member + "\":[]}"));
                const auto written = detail::write_json_value(answer);
                expect(told(answer, "invalid_params") && written.find("not known here") == std::string::npos,
                       name + " declares " + member, answer);
                ++members;
            }
        expect(told(client.ask(tool(3, name, R"({"surprise":1})")), "invalid_params"),
               name + " must refuse an unknown argument", item);
    }
    check(members == 22, "The declared members differ: " + std::to_string(members));
}

void outcomes() {
    Host host;
    Client client(host);
    // What a model can correct is the tool's outcome.
    expect(told(client.ask(tool(1, "ui_act", R"({"target":{"id":"absent"},"action":"activate"})")), "target_not_found"),
           "A refused action", {});
    expect(told(client.ask(tool(1, "ui_wait", R"({"timeout_ms":-1})")), "invalid_params"), "A bad wait", {});
    (void)client.ask(tool(1, "ui_query", "{}"));
    expect(told(client.ask(tool(1, "ui_diff", R"({"revision":"99"})")), "unknown_revision"), "An unknown revision", {});
    const auto failed = client.ask(tool(1, "ui_act", R"({"command":"form.fail"})"));
    expect(at(failed, {"result", "isError"}) == JsonValue{true} &&
               at(failed, {"result", "structuredContent", "status"}) == text("failed"),
           "A command that failed", failed);
    // What it cannot correct is an error of the protocol.
    expect(refused(client.ask(tool(1, "ui_delete", "{}")), -32602, "unknown_tool"), "An unknown tool", {});
    expect(refused(client.ask(tool(1, "ui.query", "{}")), -32602, "unknown_tool"), "A method is not a tool", {});
    expect(refused(client.ask(tool(1, "ui_query", "[]")), -32602, "invalid_params"), "Positional arguments", {});
    expect(refused(client.ask(modern(1, "tools/call")), -32602, "unknown_tool"), "A call without a name", {});
    expect(refused(client.ask(modern(1, "tools/list", R"("cursor":"x")")), -32602, "invalid_params"), "A cursor", {});
    for (const auto method : {"ui.query", "resources/list", "initialize", "ping"})
        expect(refused(client.ask(modern(1, method)), -32601, "method_not_found"), method, {});

    host.broken = true;
    const auto threw = client.ask(tool(1, "ui_act", R"({"target":{"id":"enabled"},"action":"activate"})"));
    host.broken = false;
    expect(refused(threw, -32603, "internal_error"), "An exception differs", threw);
}

void messages() {
    Host host;
    Client client(host, {.max_message_bytes = 1000});
    for (const auto& [line, code, reason] : std::initializer_list<std::tuple<std::string, double, const char*>>{
             {"broken", -32700, "parse_error"},
             {std::string(2000, 'x'), -32600, "message_too_large"},
             {"[" + modern(1, "tools/list") + "]", -32600, "invalid_request"},
             {R"({"jsonrpc":"2.0","id":null,"method":"tools/list"})", -32600, "invalid_request"}}) {
        const auto answer = client.ask(line);
        const auto* object = std::get_if<JsonValue::Object>(&answer.value);
        expect(refused(answer, code, reason) && !object->contains("id"), "An answer without a request differs", answer);
    }
    // Each request names a version this server has, and the client's capabilities.
    const auto other = client.ask(modern(4, "tools/list", "", "2030-01-01"));
    expect(at(other, {"error", "code"}) == number(-32022) && at(other, {"id"}) == number(4) &&
               at(other, {"error", "data"}) == json(R"({"supported":["2026-07-28"],"requested":"2030-01-01"})"),
           "Another version differs", other);
    const auto bare = client.ask(R"({"jsonrpc":"2.0","id":5,"method":"tools/list"})");
    expect(refused(bare, -32602, "invalid_params") &&
               detail::write_json_value(bare).find("2026-07-28") != std::string::npos,
           "A request without a version must be told the ones there are", bare);
    expect(refused(client.ask(R"({"jsonrpc":"2.0","id":5,"method":"tools/list","params":{"_meta":)"
                              R"({"io.modelcontextprotocol/protocolVersion":"2026-07-28"}}})"),
                   -32602, "invalid_params"),
           "A request without capabilities", {});
    // Notifications are never answered.
    client.send(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":77}})");
    client.send(R"({"jsonrpc":"2.0","method":"notifications/cancelled"})");
    client.send(R"({"jsonrpc":"2.0","method":"notifications/other"})");
    expect(at(client.ask(modern(6, "tools/list")), {"id"}) == number(6), "A notification was answered", {});
}

void initialize() {
    Host host;
    for (const auto& [asked, given] : std::initializer_list<std::pair<std::string, const char*>>{
             {"2025-11-25", "2025-11-25"}, {"2025-06-18", "2025-06-18"}, {"2024-11-05", "2025-11-25"}}) {
        Client client(host);
        expect(at(client.ask(R"({"jsonrpc":"2.0","id":1,"method":"ping"})"), {"result"}) == json("{}"), "Ping", {});
        const auto opened =
            client.ask(R"({"jsonrpc":"2.0","id":"a","method":"initialize","params":{"protocolVersion":")" + asked +
                       R"(","capabilities":{},"clientInfo":{"name":"test","version":"1"}}})");
        expect(at(opened, {"id"}) == text("a") && at(opened, {"result", "protocolVersion"}) == text(given) &&
                   at(opened, {"result", "serverInfo", "name"}) == text("form") &&
                   at(opened, {"result", "capabilities"}) == json(R"({"tools":{}})"),
               "Initialization differs", opened);
        client.send(R"({"jsonrpc":"2.0","method":"notifications/initialized"})");
        const auto list = client.ask(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})");
        expect(size(at(list, {"result", "tools"})) == 5 && at(list, {"result", "resultType"}) == JsonValue{} &&
                   at(list, {"result", "ttlMs"}) == JsonValue{},
               "The earlier version's list differs", list);
        const auto query = client.ask(
            R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"ui_query","_meta":{"progressToken":1}}})");
        expect(at(query, {"result", "structuredContent", "revision"}) != JsonValue{}, "The earlier call differs",
               query);
        // A client may use both on one connection.
        expect(at(client.ask(modern(4, "tools/list")), {"result", "resultType"}) == text("complete"), "Both", {});
    }
}

void permissions() {
    Host host(Access::read);
    Client client(host);
    const auto list = client.ask(modern(1, "tools/list"));
    expect(size(at(list, {"result", "tools"})) == 4 &&
               detail::write_json_value(list).find("\"ui_act\"") == std::string::npos,
           "A session that only reads must not list ui_act", list);
    expect(told(client.ask(tool(2, "ui_act", R"({"target":{"id":"enabled"},"action":"activate"})")), "not_permitted") &&
               !host.enabled.read(),
           "A tool that is not listed must still be checked", {});
    host.session.expose({.access = Access::read, .elements = {{"enabled", Access::operate}}});
    expect(size(at(client.ask(modern(3, "tools/list")), {"result", "tools"})) == 5, "The host's change must show", {});
}

void waits() {
    Host host;
    Client client(host);
    client.send(tool(1, "ui_wait", R"({"query":{"id":"enabled","selected":true}})"));
    client.send(tool(2, "ui_wait", R"({"query":{"id":"absent"}})"));
    client.send(tool(3, "ui_wait", R"({"query":{"id":"absent"},"timeout_ms":10})"));
    const auto late = client.next();
    expect(at(late, {"id"}) == number(3) && at(late, {"result", "isError"}) == JsonValue{false} &&
               at(late, {"result", "structuredContent", "met"}) == JsonValue{false},
           "A wait that ran out differs", late);
    client.waiting(2);
    // A cancelled wait is never answered and leaves the queue.
    client.send(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":2,"reason":"Enough"}})");
    client.waiting(1);
    take(host.app.update([&](auto& change) { change.set(host.enabled, true); }));
    const auto met = client.next();
    expect(at(met, {"id"}) == number(1) && at(met, {"result", "structuredContent", "met"}) == JsonValue{true},
           "A wait that was met differs", met);
    expect(at(client.ask(modern(4, "tools/list")), {"id"}) == number(4), "A cancelled wait was answered", {});
}
} // namespace

int main() {
    try {
        discover_and_operate();
        declared_inputs();
        outcomes();
        messages();
        initialize();
        permissions();
        waits();
        std::cout << "MCP tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
