#include <kumihimo/agent_rpc/local.hpp>
#include "local_client.hpp"
#include "mcp_client.hpp"
#include <iostream>
#include <sstream>

using namespace kumihimo;
using namespace kumihimo::test;
using agent_rpc::LocalServer;
using Clock = std::chrono::steady_clock;

namespace {
// A name no other run of this test has.
std::string name(std::string_view suffix) {
    static const auto run = std::to_string(Clock::now().time_since_epoch().count());
    return "relay-" + run + "." + std::string(suffix);
}
Client::Serve relay(const std::string& name) {
    return [name](agent::RequestQueue&, std::istream& in, std::ostream& out) {
        check(agent_rpc::mcp::relay(name, in, out, {"kumihimo", "1.2.3", ""}).empty(), "The relay failed");
    };
}
constexpr std::string_view wait_forever = R"({"query":{"id":"absent"}})";

void operates() {
    Host host;
    Client client(host, relay(name("form")));
    // The application need not run for a client to begin.
    expect(at(client.ask(modern(1, "server/discover")), {"result", "supportedVersions", "0"}) == text("2026-07-28"),
           "Discovery without the application", {});
    expect(size(at(client.ask(modern(2, "tools/list")), {"result", "tools"})) == 7, "Tools without the application",
           {});
    const auto absent = client.ask(tool(3, "ui_query", "{}"));
    expect(told(absent, "not_running") && at(absent, {"result", "structuredContent", "retryable"}) == JsonValue{true},
           "A call without the application", absent);

    auto server = take(LocalServer::listen(client.queue, name("form")));
    const auto query = client.ask(tool(4, "ui_query", R"({"id":"enabled"})"));
    expect(at(query, {"id"}) == number(4) && at(query, {"result", "isError"}) == JsonValue{false} &&
               size(at(query, {"result", "structuredContent", "nodes"})) == 1,
           "A query differs", query);
    const auto revision = std::get<std::string>(at(query, {"result", "structuredContent", "revision"}).value);
    const auto acted = client.ask(tool(
        5, "ui_act", R"({"target":{"id":"enabled"},"action":"activate","expected_revision":")" + revision + "\"}"));
    expect(at(acted, {"result", "structuredContent", "status"}) == text("succeeded") && host.enabled.read(),
           "Acting differs", acted);
    const auto stale = client.ask(tool(
        6, "ui_act", R"({"target":{"id":"enabled"},"action":"activate","expected_revision":")" + revision + "\"}"));
    expect(told(stale, "stale_revision") &&
               at(stale, {"result", "structuredContent", "retryable"}) == JsonValue{true} &&
               at(stale, {"result", "structuredContent", "revision"}) != JsonValue{} &&
               at(stale, {"result", "structuredContent", "diagnostics", "0", "path"}) == text("/expected_revision"),
           "A refusal must arrive whole", stale);
    const auto schema = client.ask(tool(7, "ui_schema", "{}"));
    expect(size(at(schema, {"result", "structuredContent", "commands"})) > 0 &&
               at(schema, {"result", "structuredContent", "view"}) == JsonValue{},
           "The schema differs", schema);
    expect(refused(client.ask(tool(8, "ui_delete", "{}")), -32602, "unknown_tool"), "An unknown tool", {});
    expect(refused(client.ask("broken"), -32700, "parse_error"), "A broken line", {});

    // The host's permissions show in the list and hold.
    host.session.expose({.access = Access::read, .elements = {}, .commands = {}, .sensitive = {"password"}});
    expect(size(at(client.ask(modern(9, "tools/list")), {"result", "tools"})) == 5, "The list differs", {});
    expect(told(client.ask(tool(10, "ui_act", R"({"command":"form.fail"})")), "not_permitted"), "Permission", {});

    // The application ends and another one takes its name.
    server.reset();
    expect(told(client.ask(tool(11, "ui_query", "{}")), "not_running"), "A call after the end", {});
    server = take(LocalServer::listen(client.queue, name("form")));
    expect(at(client.ask(tool(12, "ui_query", "{}")), {"result", "isError"}) == JsonValue{false},
           "A call after the application came back", {});
}

// The application's own operations are learned from it, also by a client that listed the tools before it ran.
void operations() {
    Host host;
    check(
        host.session
            .offer({.name = "scene.describe",
                    .description = "Describes.",
                    .reads = true,
                    .run = [](const JsonValue::Object& arguments) { return Result<JsonValue::Object>{arguments, {}}; }})
            .empty(),
        "The operation must be taken");
    Client client(host, relay(name("own")));
    const auto opened = client.ask(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":)"
                                   R"("2025-11-25","capabilities":{},"clientInfo":{"name":"test","version":"1"}}})");
    expect(at(opened, {"result", "capabilities"}) == json(R"({"tools":{"listChanged":true}})"), "Capabilities", opened);
    const std::string list = R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})",
                      call = R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"scene_describe",)"
                             R"("arguments":{"path":"/"}}})";
    expect(size(at(client.ask(list), {"result", "tools"})) == 7, "Tools without the application", {});
    expect(told(client.ask(call), "not_running"), "An operation without the application", {});

    const auto server = take(LocalServer::listen(client.queue, name("own")));
    const auto notice = client.ask(call);
    expect(at(notice, {"method"}) == text("notifications/tools/list_changed") && at(notice, {"id"}) == JsonValue{},
           "The client must be told to list the tools again", notice);
    const auto answer = client.next();
    expect(at(answer, {"id"}) == number(3) && at(answer, {"result", "isError"}) == JsonValue{false} &&
               at(answer, {"result", "structuredContent"}) == json(R"({"path":"/"})"),
           "An operation through the relay differs", answer);
    const auto listed = client.ask(list);
    expect(size(at(listed, {"result", "tools"})) == 7 &&
               at(listed, {"result", "tools", "6", "name"}) == text("scene_describe") &&
               at(listed, {"result", "tools", "6", "annotations", "readOnlyHint"}) == JsonValue{true},
           "The relay must list the application's tools", listed);
    expect(refused(client.ask(tool(4, "scene_other", "{}")), -32602, "unknown_tool"), "One that is not offered", {});
}

// A program around the relay can leave the UI out, also before the application is reached.
void operations_alone() {
    Host host(Access::none);
    check(host.session
              .offer({.name = "command.run",
                      .description = "Runs a command.",
                      .run =
                          [](const JsonValue::Object&) {
                              return agent::OperationResult::failure(
                                  {{"status", text("refused")}, {"messages", json(R"(["No."])")}});
                          }})
              .empty(),
          "The operation must be taken");
    const auto own = name("alone");
    Client client(host, [own](agent::RequestQueue&, std::istream& in, std::ostream& out) {
        check(agent_rpc::mcp::relay(own, in, out, {.instructions = "A stage.", .ui_tools = false}).empty(),
              "The relay failed");
    });
    const auto opened = client.ask(initialize_request(1));
    const auto instructions = at(opened, {"result", "instructions"});
    expect(!contains(instructions, "ui_") && contains(instructions, "A stage."), "The instructions differ", opened);
    auto list = client.ask(modern(2, "tools/list"));
    expect(at(list, {"result", "tools"}) == json("[]"), "The list without the application differs", list);
    expect(refused(client.ask(tool(3, "ui_wait", "{}")), -32602, "unknown_tool"), "A tool that is left out", {});

    const auto server = take(LocalServer::listen(client.queue, own));
    const auto notice = client.ask(tool(4, "command_run", "{}"));
    expect(at(notice, {"method"}) == text("notifications/tools/list_changed"), "The client must list again", notice);
    const auto failed = client.next();
    expect(at(failed, {"id"}) == number(4) && at(failed, {"result", "isError"}) == JsonValue{true} &&
               at(failed, {"result", "structuredContent"}) == json(R"({"status":"refused","messages":["No."]})"),
           "A failed operation must arrive whole", failed);
    list = client.ask(modern(5, "tools/list"));
    expect(size(at(list, {"result", "tools"})) == 1, "The application's list differs", list);

    // Without being told, the relay learns from the application that its UI is hidden.
    Client other(host, relay(own));
    other.send(modern(1, "tools/list"));
    list = client.drain_until([&] { return other.line(); });
    expect(size(at(list, {"result", "tools"})) == 1, "The tools of a hidden UI must not be listed", list);
}

// A client that has no tool to call is told once the application answers, and another client's turn comes first.
void tells() {
    Host host(Access::none);
    check(
        host.session
            .offer({.name = "scene.read",
                    .description = "Reads.",
                    .reads = true,
                    .run = [](const JsonValue::Object&) { return Result<JsonValue::Object>{JsonValue::Object{}, {}}; }})
            .empty(),
        "The operation must be taken");
    const auto own = name("late");
    Client client(host, [own](agent::RequestQueue&, std::istream& in, std::ostream& out) {
        check(agent_rpc::mcp::relay(own, in, out, {.ui_tools = false}).empty(), "The relay failed");
    });
    const std::string list = R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})";
    const auto told_again = [](const JsonValue& notice) {
        expect(at(notice, {"method"}) == text("notifications/tools/list_changed"), "The client must list again",
               notice);
    };
    (void)client.ask(initialize_request(1));
    expect(at(client.ask(list), {"result", "tools"}) == json("[]"), "The list without the application differs", {});
    auto server = take(LocalServer::listen(client.queue, own));
    told_again(client.next());
    expect(size(at(client.ask(list), {"result", "tools"})) == 1, "The application's list differs", {});

    // Again after the application ended, now with another client that keeps the application's one place.
    server.reset();
    expect(at(client.ask(list), {"result", "tools"}) == json("[]"), "The list after the end differs", {});
    server = take(LocalServer::listen(client.queue, own));
    auto other = std::make_unique<LocalClient>(server->address());
    check(other->send(R"({"jsonrpc":"2.0","id":1,"method":"ui.wait","params":{"query":{"id":"absent"}}})"
                      "\n"),
          "The other client cannot ask");
    // The relay may have been first for a moment, and then it has told its client.
    client.waiting(1);
    std::optional<std::string> early;
    for (const auto until = Clock::now() + std::chrono::milliseconds(2500); Clock::now() < until && !early;) {
        client.waiting(1);
        early = client.line();
    }
    check(other->send(R"({"jsonrpc":"2.0","id":2,"method":"ui.cancel","params":{"request":1}})"
                      "\n"),
          "The other client must keep its place");
    client.waiting(0);
    other.reset();
    told_again(early ? json(*early) : client.next());
    expect(size(at(client.ask(list), {"result", "tools"})) == 1, "The list after the other client differs", {});
}

void waits() {
    Host host;
    Client client(host, relay(name("waits")));
    auto server = take(LocalServer::listen(client.queue, name("waits")));
    client.send(tool(1, "ui_wait", R"({"query":{"id":"enabled","selected":true}})"));
    client.send(tool(2, "ui_wait", wait_forever));
    client.waiting(2);
    // Cancelling reaches the application, and nobody answers.
    client.send(R"({"jsonrpc":"2.0","method":"notifications/cancelled","params":{"requestId":2}})");
    client.waiting(1);
    expect(at(client.ask(tool(3, "ui_query", "{}")), {"id"}) == number(3), "A call beside a wait", {});
    take(host.app.update([&](auto& change) { change.set(host.enabled, true); }));
    const auto met = client.next();
    expect(at(met, {"id"}) == number(1) && at(met, {"result", "structuredContent", "met"}) == JsonValue{true},
           "The wait differs", met);

    // The application ends while a wait is open.
    client.send(tool(4, "ui_wait", wait_forever));
    client.waiting(1);
    server.reset();
    const auto lost = client.next();
    expect(at(lost, {"id"}) == number(4) && told(lost, "connection_lost") &&
               at(lost, {"result", "structuredContent", "retryable"}) == JsonValue{false},
           "A lost wait differs", lost);
    // A client that leaves takes its wait with it.
    server = take(LocalServer::listen(client.queue, name("waits")));
    client.send(tool(5, "ui_wait", wait_forever));
    client.waiting(1);
    client.hang_up();
    client.waiting(0);
}

// The application serves one client at a time, so a relay does not keep it.
void shares() {
    Host host;
    Client client(host, relay(name("shared")));
    const auto server = take(LocalServer::listen(client.queue, name("shared")));
    expect(at(client.ask(tool(1, "ui_query", "{}")), {"result", "isError"}) == JsonValue{false}, "The first", {});
    Client other(host, relay(name("shared")));
    other.send(tool(2, "ui_query", "{}"));
    expect(at(client.drain_until([&] { return other.line(); }), {"id"}) == number(2),
           "Another client must be served once the first is idle", {});
}

// Calls sent ahead of the end are answered, and a name is checked.
void ends() {
    Host host;
    Client client(host, relay(name("ends")));
    const auto server = take(LocalServer::listen(client.queue, name("ends")));
    for (int i = 0; i < 20; ++i) client.send(tool(i, "ui_query", "{}"));
    client.hang_up();
    for (int i = 0; i < 20; ++i)
        expect(at(client.next(), {"id"}) == number(i), "Calls sent before the end must be answered in order", {});
    std::istringstream in;
    std::ostringstream out;
    check(has(agent_rpc::mcp::relay("a/b", in, out), "invalid_name", ""), "A bad name must be refused");
}
} // namespace

int main() {
    try {
        operates();
        operations();
        operations_alone();
        tells();
        waits();
        shares();
        ends();
        std::cout << "MCP relay tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
