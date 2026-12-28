// Starts a host that serves the agent API over its standard input and output, and operates the Settings starter's form
// as an agent would: discover, query, act and compare. It shares nothing with the host but the two pipes, or the name
// a host already running listens at.
#include "../../src/ui/json_detail.hpp"
#include "../check.hpp"
#include "local_client.hpp"
#include <algorithm>
#include <iostream>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#else
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace kumihimo;
using kumihimo::test::check;

namespace {
#ifdef _WIN32
class Process final {
public:
    explicit Process(const std::string& path, const std::string& option = "--agent-stdio",
                     const std::string& value = {}) {
        SECURITY_ATTRIBUTES inherited{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        HANDLE child_in = nullptr, child_out = nullptr;
        check(CreatePipe(&child_in, &in_, &inherited, 0) && CreatePipe(&out_, &child_out, &inherited, 0), "No pipe");
        SetHandleInformation(in_, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(out_, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOA startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = child_in;
        startup.hStdOutput = child_out;
        startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        PROCESS_INFORMATION process{};
        auto command = "\"" + path + "\" " + option + (value.empty() ? "" : " " + value);
        const bool started = CreateProcessA(path.c_str(), command.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr,
                                            &startup, &process);
        CloseHandle(child_in);
        CloseHandle(child_out);
        check(started, "The host did not start");
        CloseHandle(process.hThread);
        process_ = process.hProcess;
    }
    ~Process() {
        close_input();
        close_output();
        if (process_) {
            if (WaitForSingleObject(process_, 5000) != WAIT_OBJECT_0) TerminateProcess(process_, 1);
            CloseHandle(process_);
        }
    }
    void write(std::string_view text) {
        DWORD written = 0;
        check(WriteFile(in_, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size(),
              "The host closed its input");
    }
    std::size_t read(char* data, std::size_t size) {
        DWORD count = 0;
        return ReadFile(out_, data, static_cast<DWORD>(size), &count, nullptr) ? count : 0;
    }
    void close_input() { close(in_); }
    void close_output() { close(out_); }
    int wait() {
        check(WaitForSingleObject(process_, 20000) == WAIT_OBJECT_0, "The host did not end");
        DWORD status = 1;
        GetExitCodeProcess(process_, &status);
        return static_cast<int>(status);
    }

private:
    static void close(HANDLE& handle) {
        if (handle) CloseHandle(std::exchange(handle, nullptr));
    }
    HANDLE in_ = nullptr, out_ = nullptr, process_ = nullptr;
};
#else
class Process final {
public:
    explicit Process(const std::string& path, const std::string& option = "--agent-stdio",
                     const std::string& value = {}) {
        int to[2], from[2];
        check(pipe(to) == 0 && pipe(from) == 0, "No pipe");
        process_ = fork();
        check(process_ >= 0, "The host did not start");
        if (process_ == 0) {
            dup2(to[0], 0);
            dup2(from[1], 1);
            for (const int file : {to[0], to[1], from[0], from[1]}) ::close(file);
            execl(path.c_str(), path.c_str(), option.c_str(), value.empty() ? nullptr : value.c_str(), nullptr);
            _exit(127);
        }
        ::close(to[0]);
        ::close(from[1]);
        in_ = to[1];
        out_ = from[0];
    }
    ~Process() {
        close_input();
        close_output();
        if (process_ > 0) {
            kill(process_, SIGKILL);
            waitpid(process_, nullptr, 0);
        }
    }
    void write(std::string_view text) {
        while (!text.empty()) {
            const auto count = ::write(in_, text.data(), text.size());
            check(count > 0, "The host closed its input");
            text.remove_prefix(static_cast<std::size_t>(count));
        }
    }
    std::size_t read(char* data, std::size_t size) {
        const auto count = ::read(out_, data, size);
        return count > 0 ? static_cast<std::size_t>(count) : 0;
    }
    void close_input() { close(in_); }
    void close_output() { close(out_); }
    int wait() { // CTest's timeout ends a host that does not.
        int status = 0;
        waitpid(std::exchange(process_, -1), &status, 0);
        return WIFEXITED(status) ? WEXITSTATUS(status) : 128;
    }

private:
    static void close(int& file) {
        if (file >= 0) ::close(std::exchange(file, -1));
    }
    int in_ = -1, out_ = -1;
    pid_t process_ = -1;
};
#endif

class Client final {
public:
    explicit Client(const std::string& path, const std::string& option = "--agent-stdio") : process(path, option) {}
    // Calls an MCP tool, or lists them all when no name is given.
    JsonValue::Object tool(const std::string& name, const std::string& arguments = "{}") {
        const std::string meta = R"({"_meta":{"io.modelcontextprotocol/protocolVersion":"2026-07-28",)"
                                 R"("io.modelcontextprotocol/clientCapabilities":{}})";
        if (name.empty()) return call("tools/list", meta + "}");
        return call("tools/call", meta + ",\"name\":\"" + name + "\",\"arguments\":" + arguments + "}");
    }
    // Sends one request and returns its result.
    JsonValue::Object call(std::string_view method, std::string_view params = "{}") {
        const auto id = std::to_string(++last_);
        process.write("{\"jsonrpc\":\"2.0\",\"id\":" + id + ",\"method\":\"" + std::string(method) +
                      "\",\"params\":" + std::string(params) + "}\n");
        const auto line = read();
        auto response = detail::parse_json(line, std::size_t(1) << 26, 1000000);
        check(response.value.has_value(), "Standard output holds something else than the protocol: " + line);
        auto& object = std::get<JsonValue::Object>(response.value->root.value);
        check(object.at("id") == JsonValue{static_cast<double>(last_)}, "The answer is to another request");
        const auto member = object.contains("result") ? "result" : "error";
        return std::get<JsonValue::Object>(std::move(object.at(member).value));
    }
    std::string read() {
        for (;;) {
            if (const auto end = buffer_.find('\n'); end != std::string::npos) {
                auto line = buffer_.substr(0, end);
                buffer_.erase(0, end + 1);
                return line;
            }
            char data[4096];
            const auto count = process.read(data, sizeof(data));
            check(count > 0, "The host closed its output");
            buffer_.append(data, count);
        }
    }
    Process process;

private:
    std::string buffer_;
    int last_ = 0;
};

std::string text(const JsonValue::Object& object, const char* name) {
    return std::get<std::string>(object.at(name).value);
}
// The only entry a query finds.
JsonValue::Object find(Client& client, std::string_view params) {
    auto result = client.call("ui.query", params);
    auto& nodes = std::get<JsonValue::Array>(result.at("nodes").value);
    check(nodes.size() == 1, "Expected one entry for " + std::string(params));
    return std::get<JsonValue::Object>(std::move(nodes[0].value));
}

// What must hold for the form whatever a client does with it.
constexpr std::string_view invariants = R"({"invariants":[
    {"name":"username takes input","check":"enabled","target":{"id":"username"}},
    {"name":"username is shown","check":"visible","target":{"role":"text_input","name":"Username"}},
    {"name":"username fits","check":"inside_viewport","target":{"id":"username"}},
    {"name":"apply and cancel are apart","check":"no_overlap","target":{"id":"apply"},"other":{"id":"cancel"}}]})";
std::string one_line(std::string_view json) {
    std::string line(json);
    std::replace(line.begin(), line.end(), '\n', ' ');
    return line;
}
void verify(Client& client) {
    const auto report = client.call("ui.verify", one_line(invariants));
    check(report.contains("passed") && report.at("passed") == JsonValue{true},
          "The form's invariants differ: " + detail::write_json_value({report}));
}

void operate(const std::string& path) {
    Client client(path);
    const auto capabilities = client.call("agent.capabilities");
    check(capabilities.at("api_version") == JsonValue{1.} && capabilities.at("operate") == JsonValue{true},
          "Capabilities differ");
    const auto before = text(client.call("ui.query"), "revision");

    verify(client);
    constexpr std::string_view unsaved = R"({"invariants":[{"name":"unsaved","check":"semantic_name",)"
                                         R"("target":{"id":"save-result"},"expected":"Not saved"}]})";
    check(client.call("ui.verify", unsaved).at("passed") == JsonValue{true}, "The form starts as not saved");

    // Fill the form and save it, by meaning alone.
    const auto field = find(client, R"({"role":"text_input","name":"Username"})");
    check(text(field, "id") == "username" && text(field, "value") == "Ada", "The username field differs");
    const auto edited = client.call(
        "ui.act",
        R"({"target":{"id":"username"},"action":"set_value","value":"Grace","expected_revision":")" + before + "\"}");
    check(text(edited, "status") == "succeeded" && text(edited, "revision") != before, "The edit was not accepted");
    const auto stale = client.call(
        "ui.act",
        R"({"target":{"id":"username"},"action":"set_value","value":"Late","expected_revision":")" + before + "\"}");
    check(text(std::get<JsonValue::Object>(stale.at("data").value), "reason") == "stale_revision",
          "A stale request must be refused");
    const auto saved = client.call("ui.act", R"({"command":"settings.apply"})");
    check(text(saved, "status") == "succeeded" && saved.at("changed") == JsonValue{true}, "Apply failed");
    check(text(find(client, R"({"id":"username"})"), "value") == "Grace", "The edit is not shown");

    // What must hold still does, and what the change ended no longer does.
    verify(client);
    check(client.call("ui.verify", unsaved).at("passed") == JsonValue{false}, "A broken invariant must be reported");

    // Two pictures of one state are the same, and an edit shows.
    const auto picture = [&] { return client.call("ui.capture").at("image"); };
    const auto shown = picture();
    check(shown == picture(), "Two pictures of one state differ");
    (void)client.call("ui.act", R"({"target":{"id":"username"},"action":"set_value","value":"Linus"})");
    check(shown != picture(), "An edit does not show in a picture");

    // What was done plays back to what was seen, here and in a host started later, without a window.
    check(client.call("ui.record", R"({"active":true})").at("active") == JsonValue{true}, "Recording did not start");
    (void)client.call("ui.act", R"({"target":{"id":"username"},"action":"set_value","value":"Mary"})");
    (void)client.call("ui.act", R"({"command":"settings.apply"})");
    const auto recorded = client.call("ui.record", R"({"active":false})");
    const auto again = detail::write_json_value({JsonValue::Object{{"recording", recorded.at("recording")}}});
    const auto last = picture();
    check(client.call("ui.replay", again).at("image") == last, "Playback does not end at the picture taken");
    {
        Client later(path);
        check(later.call("ui.capture").at("image") != last && later.call("ui.replay", again).at("image") == last,
              "Playback in another host does not end at the picture taken");
    }
    const auto damaged = client.call("ui.replay", R"({"recording":"{}"})");
    check(damaged.contains("code"), "A damaged recording must be refused");

    // The comparison names what changed since the first read.
    const auto changes = client.call("ui.diff", "{\"revision\":\"" + before + "\"}");
    const auto written = detail::write_json_value(changes.at("diff"));
    check(text(changes, "from") == before && written.find("\"username\"") != std::string::npos &&
              written.find("\"save-result\"") != std::string::npos,
          "The changes since the first read differ: " + written);

    client.process.close_input();
    check(client.process.wait() == 0, "The host must end when its client closes the connection");
}

// The same work through MCP, as a client that hosts a model does it.
void operate_as_tools(Client& client) {
    const auto tool = [&](const std::string& name, const std::string& arguments) {
        const auto result = client.tool(name, arguments);
        check(result.at("isError") == JsonValue{false}, name + " failed: " + detail::write_json_value({result}));
        return std::get<JsonValue::Object>(result.at("structuredContent").value);
    };
    const auto listed = detail::write_json_value({client.tool("")});
    check(listed.find("\"ui_act\"") != std::string::npos, "The tools differ: " + listed);
    const auto before = text(tool("ui_query", R"({"id":"username"})"), "revision");
    (void)tool("ui_act", R"({"target":{"id":"username"},"action":"set_value","value":"Grace","expected_revision":")" +
                             before + "\"}");
    (void)tool("ui_act", R"({"command":"settings.apply"})");
    check(tool("ui_verify", one_line(invariants)).at("passed") == JsonValue{true}, "The form's invariants differ");
    const auto taken = detail::write_json_value({client.tool("ui_capture")});
    check(taken.find("\"type\":\"image\"") != std::string::npos, "The form's picture differs");
    const auto changes = detail::write_json_value({tool("ui_diff", "{\"revision\":\"" + before + "\"}")});
    check(changes.find("Grace") != std::string::npos && changes.find("\"save-result\"") != std::string::npos,
          "The changes made through tools differ: " + changes);
}
void serve_tools(const std::string& path) {
    Client client(path, "--agent-mcp");
    operate_as_tools(client);
    client.process.close_input();
    check(client.process.wait() == 0, "The host must end when its client closes the connection");
}
std::string unique_name() {
    return "stdio-client-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
}
std::string first_line(Process& process) {
    std::string line;
    for (char byte = 0; process.read(&byte, 1) == 1 && byte != '\n';)
        if (byte != '\r') line += byte;
    return line;
}
// A client starts the relay, and the application is started by neither, after it.
void relay_tools(const std::string& path, const std::string& relay) {
    const auto name = unique_name();
    Client client(relay, name);
    const auto absent = detail::write_json_value({client.tool("ui_query")});
    check(absent.find("not_running") != std::string::npos, "A call without the application differs: " + absent);
    Process host(path, "--agent-local", name);
    (void)first_line(host);
    operate_as_tools(client);
    host.close_input();
    check(host.wait() == 0, "The host must end while a relay is connected");
    client.process.close_input();
    check(client.process.wait() == 0, "The relay must end when its client closes the connection");
}

// The relay without the tools for the UI, which the application is not needed for. It tells when that has started.
void relay_without_ui(const std::string& path, const std::string& relay) {
    const auto name = unique_name();
    Process process(relay, "--no-ui", name);
    process.write(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25",)"
                  R"("capabilities":{},"clientInfo":{"name":"test","version":"1"}}})"
                  "\n");
    const auto opened = first_line(process);
    check(opened.find("instructions") != std::string::npos && opened.find("ui_") == std::string::npos,
          "The relay without the UI differs: " + opened);
    process.write(R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})"
                  "\n");
    const auto listed = first_line(process);
    check(listed.find("\"tools\":[]") != std::string::npos, "The list without the application differs: " + listed);
    Process host(path, "--agent-local", name);
    (void)first_line(host);
    const auto notice = first_line(process);
    check(notice.find("notifications/tools/list_changed") != std::string::npos,
          "The client must be told to list again: " + notice);
    host.close_input();
    check(host.wait() == 0, "The host must end after the relay looked for it");
    process.close_input();
    check(process.wait() == 0, "The relay must end");
}

// A client that disappears within a message, or without reading its answer, ends the host and nothing else.
void disconnect(const std::string& path) {
    {
        Client client(path);
        (void)client.call("agent.capabilities");
        client.process.write(R"({"jsonrpc":"2.0","id":1,"met)");
        client.process.close_input();
        check(client.process.wait() == 0, "A cut-off message must end the host normally");
    }
    Client client(path);
    client.process.close_output();
    client.process.write("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ui.schema\"}\n");
    check(client.process.wait() == 0, "A client that stopped reading must end the host normally");
}

// Two programs in turn connect to a host that was started by neither.
void connect_by_name(const std::string& path) {
    Process host(path, "--agent-local", unique_name());
    const auto address = first_line(host);
    std::string revision;
    {
        test::LocalClient client(address);
        const auto read = client.ask(R"({"jsonrpc":"2.0","id":1,"method":"ui.query","params":{"id":"username"}})");
        check(read.find("\"value\":\"Ada\"") != std::string::npos, "The first program reads something else: " + read);
        const auto set = client.ask(
            R"({"jsonrpc":"2.0","id":2,"method":"ui.act","params":{"target":{"id":"username"},"action":"set_value","value":"Grace"}})");
        check(set.find("\"status\":\"succeeded\"") != std::string::npos, "The first program cannot act: " + set);
    }
    {
        // One program waits for a change and makes it on the same connection.
        test::LocalClient client(address);
        const auto read = client.ask(R"({"jsonrpc":"2.0","id":1,"method":"ui.query","params":{"id":"username"}})");
        check(client.send(R"({"jsonrpc":"2.0","id":2,"method":"ui.wait","params":{"revision":"2"}})"
                          "\n"
                          R"({"jsonrpc":"2.0","id":3,"method":"ui.act","params":{"command":"settings.apply"}})"
                          "\n"),
              "The host closed the connection");
        const auto one = client.line(), other = client.line();
        check(read.find("\"revision\":\"2\"") != std::string::npos &&
                  (one + other).find("save-result") != std::string::npos &&
                  (one + other).find("\"met\":true") != std::string::npos,
              "The wait did not end with the change: " + one + other);
    }
    {
        test::LocalClient client(address);
        const auto diff = client.ask(R"({"jsonrpc":"2.0","id":1,"method":"ui.diff","params":{"revision":"1"}})");
        check(diff.find("Grace") != std::string::npos, "The second program does not see the change: " + diff);
    }
    host.close_input();
    check(host.wait() == 0, "The host must end normally");
}
} // namespace

int main(int argc, char** argv) {
    try {
        check(argc == 2 || argc == 3, "Usage: agent_stdio_client <settings starter> [<kumihimo_mcp>]");
#ifndef _WIN32
        std::signal(SIGPIPE, SIG_IGN);
#endif
        operate(argv[1]);
        serve_tools(argv[1]);
        if (argc == 3) {
            relay_tools(argv[1], argv[2]);
            relay_without_ui(argv[1], argv[2]);
        }
        disconnect(argv[1]);
        connect_by_name(argv[1]);
        std::cout << "A client in another process operated the Settings form\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
