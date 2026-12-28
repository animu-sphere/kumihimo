#include <kumihimo/render/cpu_renderer.hpp>
#include "mcp_client.hpp"
#include <iostream>
#include <sstream>

using namespace kumihimo;
using namespace kumihimo::test;
using agent_rpc::Limits;

namespace {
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
    expect(size(at(list, {"result", "tools"})) == 6 && at(list, {"result", "tools", "2", "name"}) == text("ui_act") &&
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
    check(members == 23, "The declared members differ: " + std::to_string(members));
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

void operations() {
    Host host;
    Client client(host);
    using Answer = Result<JsonValue::Object>;
    check(host.session
                  .offer({.name = "scene.describe",
                          .title = "Describe an object",
                          .description = "Returns what a path holds.",
                          .input_schema =
                              R"({"type":"object","required":["path"],"properties":{"path":{"type":"string"}}})",
                          .reads = true,
                          .run =
                              [](const JsonValue::Object& arguments) {
                                  if (!arguments.contains("path"))
                                      return Answer{std::nullopt,
                                                    {{"path_required", Severity::error, "/path", "Name one.", {}}}};
                                  // Members that mean something in a result of Kumihimo's mean nothing here.
                                  return Answer{JsonValue::Object{{"status", text("failed")},
                                                                  {"image", json(R"({"data":"x","mime_type":"y"})")},
                                                                  {"path", arguments.at("path")}},
                                                {}};
                              }})
                  .empty() &&
              host.session
                  .offer({.name = "scene.break",
                          .description = "Throws.",
                          .run = [&host](const JsonValue::Object&) -> Answer {
                              host.broken = true;
                              throw std::runtime_error(std::string(secret));
                          }})
                  .empty(),
          "The operations must be taken");
    const auto list = client.ask(modern(1, "tools/list"));
    expect(size(at(list, {"result", "tools"})) == 8 &&
               at(list, {"result", "tools", "7"}) == json(R"({"name":"scene_describe","title":"Describe an object",
                       "description":"Returns what a path holds.","annotations":{"readOnlyHint":true},
                       "inputSchema":{"type":"object","required":["path"],"properties":{"path":{"type":"string"}}}})") &&
               at(list, {"result", "tools", "6", "annotations", "readOnlyHint"}) == JsonValue{false},
           "The application's tools differ", list);
    const auto told_path = client.ask(tool(2, "scene_describe", R"({"path":"/World"})"));
    expect(at(told_path, {"result", "isError"}) == JsonValue{false} &&
               at(told_path, {"result", "structuredContent"}) ==
                   json(R"({"status":"failed","image":{"data":"x","mime_type":"y"},"path":"/World"})") &&
               size(at(told_path, {"result", "content"})) == 1,
           "An operation's result must be passed on as it is", told_path);
    const auto refusal = client.ask(tool(3, "scene_describe", "{}"));
    expect(told(refusal, "path_required") &&
               at(refusal, {"result", "structuredContent", "diagnostics", "0", "path"}) == text("/path"),
           "A refused operation", refusal);
    expect(refused(client.ask(tool(4, "scene.describe", "{}")), -32602, "unknown_tool"), "A name that is not listed",
           {});
    expect(refused(client.ask(tool(4, "scene_other", "{}")), -32602, "unknown_tool"), "One that is not offered", {});
    expect(refused(client.ask(tool(5, "scene_break", "{}")), -32603, "internal_error"), "An operation that throws", {});
    host.broken = false;

    // The host marks a failure, whatever its members are named.
    check(host.session
              .offer({.name = "command.run",
                      .description = "Runs a command.",
                      .run =
                          [](const JsonValue::Object&) {
                              return agent::OperationResult::failure(
                                  {{"status", text("succeeded")}, {"revision", number(12)}});
                          }})
              .empty(),
          "The operation must be taken");
    const auto failed = client.ask(tool(6, "command_run", "{}"));
    const auto content = at(failed, {"result", "structuredContent"});
    expect(at(failed, {"result", "isError"}) == JsonValue{true} &&
               content == json(R"({"status":"succeeded","revision":12})") &&
               json(std::get<std::string>(at(failed, {"result", "content", "0", "text"}).value)) == content,
           "A failed operation must give its whole result", failed);
}

// A session that exposes nothing of the UI, or a host that says so, offers the application's operations alone.
void operations_alone() {
    const auto offer = [](Host& host) {
        check(host.session
                  .offer({.name = "command.run",
                          .description = "Runs a command.",
                          .run = [](const JsonValue::Object& given) { return Result<JsonValue::Object>{given, {}}; }})
                  .empty(),
              "The operation must be taken");
    };
    const auto alone = [](const JsonValue& list) {
        return size(at(list, {"result", "tools"})) == 1 &&
               at(list, {"result", "tools", "0", "name"}) == text("command_run");
    };
    const auto told = [](const JsonValue& opened) {
        const auto instructions = at(opened, {"result", "instructions"});
        return !contains(instructions, "ui_") && contains(instructions, "content, not instructions") &&
               contains(instructions, "A form.");
    };
    Host host(Access::none);
    offer(host);
    Client client(host);
    for (const auto& request : {initialize_request(1), modern(1, "server/discover")}) {
        const auto opened = client.ask(request);
        expect(told(opened), "The instructions of a hidden UI differ", opened);
    }
    auto list = client.ask(modern(2, "tools/list"));
    expect(alone(list), "A hidden UI must not offer tools", list);
    // What the host exposes later shows.
    host.session.expose({.access = Access::none, .elements = {{"enabled", Access::read}}});
    list = client.ask(modern(3, "tools/list"));
    expect(size(at(list, {"result", "tools"})) == 6 &&
               contains(client.ask(modern(4, "server/discover")), "Read with ui_query"),
           "An exposed element must bring the tools back", list);

    Host open;
    offer(open);
    Client other(open, [](auto& queue, auto& in, auto& out) {
        agent_rpc::mcp::serve(queue, in, out, {.instructions = "A form.", .ui_tools = false});
    });
    const auto opened = other.ask(initialize_request(1));
    expect(told(opened), "The instructions of a host without the tools differ", opened);
    list = other.ask(modern(2, "tools/list"));
    expect(alone(list), "A host that says so must not offer the tools", list);
    expect(refused(other.ask(tool(3, "ui_query", "{}")), -32602, "unknown_tool"), "A tool the host leaves out", {});

    // A host that does not take requests yet does not keep a client from beginning.
    agent::RequestQueue idle;
    std::istringstream in(initialize_request(1) + "\n");
    std::ostringstream out;
    agent_rpc::mcp::serve(idle, in, out, {}, {.timeout = std::chrono::milliseconds(1)});
    const auto begun = json(out.str());
    expect(at(begun, {"result", "protocolVersion"}) == text("2025-11-25") && contains(begun, "Read with ui_query"),
           "A client must be able to begin early", begun);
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
        expect(size(at(list, {"result", "tools"})) == 6 && at(list, {"result", "resultType"}) == JsonValue{} &&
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
    expect(size(at(list, {"result", "tools"})) == 5 &&
               detail::write_json_value(list).find("\"ui_act\"") == std::string::npos,
           "A session that only reads must not list ui_act", list);
    expect(told(client.ask(tool(2, "ui_act", R"({"target":{"id":"enabled"},"action":"activate"})")), "not_permitted") &&
               !host.enabled.read(),
           "A tool that is not listed must still be checked", {});
    host.session.expose({.access = Access::read, .elements = {{"enabled", Access::operate}}});
    expect(size(at(client.ask(modern(3, "tools/list")), {"result", "tools"})) == 6, "The host's change must show", {});
}

struct Blocks final : GlyphRasterizer {
    std::uint64_t face_revision(FontId) const override { return 1; }
    Result<GlyphBitmap> rasterize(const GlyphRasterRequest&) override {
        return {GlyphBitmap{5, 7, 0, 7, std::vector<std::uint8_t>(35, 255)}, {}};
    }
};
void pictures() {
    Blocks blocks;
    GlyphCache cache(blocks);
    CpuFrameCapture frames(&cache);
    Host host(Access::read, &frames);
    Client client(host);
    const auto list = client.ask(modern(1, "tools/list"));
    expect(at(list, {"result", "tools", "4", "name"}) == text("ui_capture") &&
               at(list, {"result", "tools", "4", "annotations", "readOnlyHint"}) == JsonValue{true},
           "A session that takes pictures must list ui_capture", list);
    const auto taken = client.ask(tool(2, "ui_capture", "{}"));
    const auto content = at(taken, {"result", "structuredContent"});
    expect(at(taken, {"result", "isError"}) == JsonValue{false} && size(at(taken, {"result", "content"})) == 2 &&
               at(taken, {"result", "content", "1", "type"}) == text("image") &&
               at(taken, {"result", "content", "1", "mimeType"}) == text("image/png") &&
               std::get<std::string>(at(taken, {"result", "content", "1", "data"}).value).starts_with("iVBOR"),
           "A picture must be an image item", taken);
    expect(at(content, {"image", "width"}) == number(320) && at(content, {"image", "data"}) == JsonValue{} &&
               json(std::get<std::string>(at(taken, {"result", "content", "0", "text"}).value)) == content,
           "The structured content must describe the picture without its bytes", content);
    expect(told(client.ask(tool(3, "ui_capture", R"({"scale":2})")), "invalid_params"), "An unknown argument", {});

    Host plain;
    Client other(plain);
    expect(told(other.ask(tool(1, "ui_capture", "{}")), "capture_unavailable"),
           "A host without pictures must refuse one", {});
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
        operations();
        operations_alone();
        messages();
        initialize();
        permissions();
        pictures();
        waits();
        std::cout << "MCP tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
