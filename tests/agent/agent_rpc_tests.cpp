#include <kumihimo/agent_rpc/server.hpp>
#include "../../src/ui/json_detail.hpp"
#include <kumihimo/render/cpu_renderer.hpp>
#include "../check.hpp"
#include <algorithm>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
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
std::string string(const JsonValue& value) {
    const auto* text = std::get_if<std::string>(&value.value);
    return text ? *text : "<not a string>";
}
std::size_t size(const JsonValue& value) {
    const auto* array = std::get_if<JsonValue::Array>(&value.value);
    return array ? array->size() : 0;
}
JsonValue number(double value) { return JsonValue{value}; }

constexpr std::string_view secret = "hunter2-secret";

struct Host {
    PlaceholderTextShaper text;
    authoring::Runtime app{{.viewport = {320, 320}, .text = &text}};
    Signal<bool> enabled = app.state("enabled", false);
    Signal<TextEditState> password = app.state("password", take(make_text_edit_state(1, std::string(secret))));
    std::vector<CommandArguments> moves;
    bool broken = false; // Composing throws.
    agent::Session session{app,
                           {.exposure = {.access = Access::operate,
                                         .elements = {{"hidden", Access::none}, {"fixed", Access::read}},
                                         .commands = {{"form.hidden", Access::none}},
                                         .sensitive = {"password"}}}};

    Host() {
        using authoring::Change;
        using authoring::Command;
        CommandParameter to{.name = "to", .type = CommandParameterType::record};
        to.fields = {{.name = "x", .type = CommandParameterType::number},
                     {.name = "tags",
                      .type = CommandParameterType::list,
                      .required = false,
                      .fields = {{.name = "item", .type = CommandParameterType::string}}}};
        (void)app.command(Command("form.move", "Move")
                              .parameter({.name = "node", .type = CommandParameterType::object_id})
                              .parameter(to)
                              .run([this](Change& change) { moves.push_back(change.arguments()); }));
        (void)app.command(Command("form.fail", "Fail").run([](Change& change) {
            change.fail("form_failed", "The form refused the change.");
        }));
        (void)app.command(
            Command("form.throw", "Throw").run([](Change&) { throw std::runtime_error(std::string(secret)); }));
        (void)app.command(Command("form.hidden", "Hidden").run([](Change&) {}));
        (void)app.objects(CommandObjectIds{"lamp", "camera"});
        take(app.mount([this] {
            if (broken) throw std::runtime_error(std::string(secret));
            return authoring::Column({authoring::Checkbox("Enabled", authoring::bind(enabled)).id("enabled"),
                                      authoring::TextInput("Password", authoring::bind(password)).id("password"),
                                      authoring::Button("Fail", "form.fail").id("fail"),
                                      authoring::Button("Fixed", "form.fail").id("fixed"),
                                      authoring::Button("Hidden", "form.fail").id("hidden")});
        }));
    }
    JsonValue ask(std::string_view message, const Limits& limits = {}) {
        const auto reply = agent_rpc::handle(session, message, limits);
        check(reply.text.find(secret) == std::string::npos, "A response holds the sensitive value");
        check(reply.text.find('\n') == std::string::npos, "A response must be one line");
        return reply.text.empty() ? JsonValue{} : json(reply.text);
    }
    JsonValue call(std::string_view method, std::string_view params = "{}") {
        auto response = ask("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"" + std::string(method) +
                            "\",\"params\":" + std::string(params) + "}");
        check(string(at(response, {"jsonrpc"})) == "2.0" && at(response, {"id"}) == number(7), "Envelope differs");
        return response;
    }
};
void expect_error(const JsonValue& response, int code, std::string_view reason) {
    if (at(response, {"error", "code"}) != number(code) || string(at(response, {"error", "data", "reason"})) != reason)
        throw std::runtime_error("Expected " + std::string(reason) + ", got " + detail::write_json_value(response));
}

void discover_query_act_diff() {
    Host host;
    const auto capabilities = host.call("agent.capabilities");
    check(at(capabilities, {"result", "api_version"}) == number(1) &&
              size(at(capabilities, {"result", "methods"})) == 11 &&
              at(capabilities, {"result", "ui"}) == JsonValue{true} &&
              at(capabilities, {"result", "operate"}) == JsonValue{true} &&
              at(capabilities, {"result", "limits", "batch"}) == number(32),
          "Capabilities differ");

    const auto all = host.call("ui.query");
    const auto revision = string(at(all, {"result", "revision"}));
    check(revision == "1" && size(at(all, {"result", "nodes"})) >= 4, "An empty query must read every entry");
    check(size(at(host.call("ui.query", R"({"id":"hidden"})"), {"result", "nodes"})) == 0, "A hidden entry is listed");
    const auto box = host.call("ui.query", R"({"role":"checkbox","name":"Enabled","selected":false})");
    check(size(at(box, {"result", "nodes"})) == 1 && string(at(box, {"result", "nodes", "0", "id"})) == "enabled" &&
              string(at(box, {"result", "nodes", "0", "actions", "0"})) == "activate",
          "The filtered query differs");
    const auto key = detail::write_json_value(at(box, {"result", "nodes", "0", "key"}));

    const auto acted = host.call("ui.act", R"({"target":)"
                                           "{\"key\":" +
                                               key + R"(},"action":"activate","expected_revision":"1"})");
    check(string(at(acted, {"result", "status"})) == "succeeded" && host.enabled.read() &&
              string(at(acted, {"result", "revision"})) == "2" && at(acted, {"result", "changed"}) == JsonValue{true} &&
              size(at(acted, {"result", "commands"})) == 1,
          "Acting by key differs");
    const auto diff = host.call("ui.diff", R"({"revision":"1"})");
    check(string(at(diff, {"result", "from"})) == "1" && string(at(diff, {"result", "to"})) == "2" &&
              string(at(diff, {"result", "diff", "changes", "0", "target", "id"})) == "enabled",
          "The diff does not name the checkbox: " + detail::write_json_value(diff));

    const auto stale =
        host.call("ui.act", R"({"target":{"id":"enabled"},"action":"activate","expected_revision":"1"})");
    expect_error(stale, -32001, "stale_revision");
    check(at(stale, {"error", "data", "retryable"}) == JsonValue{true} &&
              string(at(stale, {"error", "data", "revision"})) == "2" && host.enabled.read(),
          "A stale request must tell the present revision and change nothing");
    check(string(at(host.call("ui.act", R"({"target":{"role":"checkbox","name":"Enabled"},"action":"activate"})"),
                    {"result", "status"})) == "succeeded" &&
              !host.enabled.read(),
          "Acting by role and name differs");

    // A command that ran and failed is a result; one that did not run is an error.
    const auto failed = host.call("ui.act", R"({"target":{"id":"fail"},"action":"activate"})");
    check(string(at(failed, {"result", "status"})) == "failed" &&
              string(at(failed, {"result", "diagnostics", "0", "code"})) == "form_failed",
          "A failed command differs");
    expect_error(host.call("ui.act", R"({"target":{"id":"fixed"},"action":"activate"})"), -32003, "not_permitted");
    expect_error(host.call("ui.act", R"({"target":{"id":"hidden"},"action":"activate"})"), -32003, "target_not_found");
    expect_error(host.call("ui.act", R"({"target":{"id":"nowhere"},"action":"activate"})"), -32003, "target_not_found");
    expect_error(host.call("ui.diff", R"({"revision":"99"})"), -32003, "unknown_revision");
    host.session.expose(host.session.exposure());
    expect_error(host.call("ui.diff", R"({"revision":"1"})"), -32002, "resync_required");
}

void verification() {
    Host host;
    const auto verify = [&](const std::string& list) {
        return host.call("ui.verify", "{\"invariants\":" + list + "}");
    };
    const auto answer = verify(R"([
        {"name":"shown","check":"visible","target":{"id":"enabled"}},
        {"name":"off","check":"enabled","target":{"role":"button","name":"Fail"},"expected":false},
        {"name":"focusable","check":"focusable","target":{"id":"fail"},"expected":true},
        {"name":"named","check":"semantic_name","target":{"id":"fail"},"expected":"Fail"},
        {"name":"fits","check":"inside_viewport","target":{"id":"fail"},"tolerance":0.5},
        {"name":"apart","check":"no_overlap","target":{"id":"fail"},"other":{"id":"fixed"}},
        {"name":"gone","check":"visible","target":{"id":"hidden"},"expected":false}])");
    std::string statuses;
    for (std::size_t i = 0; i < size(at(answer, {"result", "results"})); ++i)
        statuses += string(at(answer, {"result", "results", std::to_string(i), "status"})) + ' ';
    check(statuses == "passed failed passed passed passed passed error " &&
              at(answer, {"result", "passed"}) == JsonValue{false} &&
              string(at(answer, {"result", "revision"})) == "1" &&
              at(answer, {"result", "viewport", "width"}) == number(320) &&
              at(answer, {"result", "results", "1", "observations", "0", "state"}) == JsonValue{true} &&
              string(at(answer, {"result", "results", "1", "diagnostics", "0", "code"})) == "invariant_failed" &&
              string(at(answer, {"result", "results", "3", "observations", "0", "semantic_name"})) == "Fail" &&
              size(at(answer, {"result", "results", "5", "observations"})) == 2 &&
              string(at(answer, {"result", "results", "6", "diagnostics", "0", "code"})) == "target_not_found",
          "The verification differs: " + detail::write_json_value(answer));
    // An observed key is one ui.act takes.
    const auto key = detail::write_json_value(at(answer, {"result", "results", "0", "observations", "0", "key"}));
    check(string(at(host.call("ui.act", "{\"target\":{\"key\":" + key + "},\"action\":\"activate\"}"),
                    {"result", "status"})) == "succeeded",
          "An observed key must address its entry");

    const std::string start = R"([{"name":"a","target":{"id":"fail"},"check":)";
    for (const std::string list :
         {std::string("[]"), std::string("[1]"), std::string(R"([{"name":"a","check":"visible"}])"),
          start + R"("shiny"}])", start + R"("visible","expected":"yes"}])", start + R"("visible","tolerance":1}])",
          start + R"("semantic_name"}])", start + R"("no_overlap"}])", start + R"("inside_viewport","tolerance":-1}])",
          start + R"("inside_viewport","tolerance":1e300}])",
          std::string(R"([{"name":"a","check":"visible","target":{"key":{"generation":"1","node":0}}}])")})
        expect_error(verify(list), -32602, "invalid_params");
    expect_error(verify(start + R"("visible"},{"name":"a","target":{"id":"fail"},"check":"enabled"}])"), -32003,
                 "invariant_duplicate_name");
}

void commands_and_schema() {
    Host host;
    const auto schema = host.call("ui.schema");
    check(string(at(schema, {"result", "format"})) == "kumihimo-agent-schema" &&
              detail::write_json_value(schema).find("form.hidden") == std::string::npos,
          "The schema differs");
    // Object IDs are strings in the message and take their type from the schema.
    const auto moved =
        host.call("ui.act", R"({"command":"form.move","arguments":{"node":"lamp","to":{"x":1.5,"tags":["a","b"]}}})");
    check(string(at(moved, {"result", "status"})) == "succeeded" && host.moves.size() == 1 &&
              std::get<CommandObjectId>(host.moves[0].at("node")).value == "lamp" &&
              std::get<CommandList>(std::get<CommandRecord>(host.moves[0].at("to")).fields.at("tags")).items.size() ==
                  2,
          "Typed arguments differ: " + detail::write_json_value(moved));
    const auto refused = [&](std::string_view params) {
        const auto response = host.call("ui.act", params);
        check(at(response, {"error", "code"}) == number(-32003) && host.moves.size() == 1,
              "Expected a refusal: " + detail::write_json_value(response));
    };
    refused(R"({"command":"form.move","arguments":{"node":"unknown","to":{"x":1}}})");
    refused(R"({"command":"form.move","arguments":{"node":"lamp"}})");
    refused(R"({"command":"form.move","arguments":{"node":"lamp","to":"x"}})");
    // A hidden command and an unknown one are told apart by nothing, whatever the arguments.
    const auto hidden = host.call("ui.act", R"({"command":"form.hidden","arguments":{"a":null}})");
    expect_error(hidden, -32003, "unknown_command");
    check(hidden == host.call("ui.act", R"({"command":"form.absent","arguments":{"a":null}})"),
          "A hidden command is told apart");
}

void messages() {
    Host host;
    for (const auto text : {"{", "", "nonsense", "{\"id\":1,}", "\"\xff\"", "{\"a\":1,\"a\":2}"}) {
        const auto response = host.ask(text);
        expect_error(response, -32700, "parse_error");
        check(at(response, {"id"}) == JsonValue{}, "A parse error has no id");
    }
    for (const auto text :
         {R"(1)", R"([])", R"({"id":1,"method":"ui.query"})", R"({"jsonrpc":"1.0","id":1,"method":"ui.query"})",
          R"({"jsonrpc":"2.0","id":1})", R"({"jsonrpc":"2.0","id":1,"method":5})",
          R"({"jsonrpc":"2.0","id":true,"method":"ui.query"})", R"({"jsonrpc":"2.0","id":1.5,"method":"ui.query"})",
          R"({"jsonrpc":"2.0","id":1e300,"method":"ui.query"})",
          R"({"jsonrpc":"2.0","id":1,"method":"ui.query","params":3})"})
        expect_error(host.ask(text), -32600, "invalid_request");
    expect_error(host.call("ui.press"), -32601, "method_not_found");
    for (const auto params :
         {R"({"unknown":1})", R"({"role":"gadget"})", R"({"enabled":"yes"})", R"({"action":"x"})", R"([])"})
        expect_error(host.call("ui.query", params), -32602, "invalid_params");
    for (const auto params : {R"({})", R"({"target":{"id":"enabled"}})", R"({"target":{},"action":"activate"})",
                              R"({"target":{"id":"enabled","role":"checkbox"},"action":"activate"})",
                              R"({"target":{"id":"enabled"},"action":"activate","command":"form.fail"})",
                              R"({"target":{"id":"enabled"},"action":"activate","expected_revision":1})",
                              R"({"target":{"id":"enabled"},"action":"activate","expected_revision":"01"})",
                              R"({"target":{"key":{"generation":"1","node":-1}},"action":"activate"})"})
        expect_error(host.call("ui.act", params), -32602, "invalid_params");
    expect_error(host.call("ui.diff"), -32602, "invalid_params");
    check(!host.enabled.read() && host.moves.empty(), "A malformed message must run nothing");

    // IDs come back as they were sent, and a notification runs nothing.
    for (const auto id : {R"("a\"b")", "0", "-3", "1234567", "9007199254740991", "null"}) {
        const auto reply = agent_rpc::handle(
            host.session, std::string(R"({"jsonrpc":"2.0","method":"agent.capabilities","id":)") + id + "}");
        check(reply.text.find("\"id\":" + std::string(id) + ",") != std::string::npos &&
                  reply.text.find("\"message_bytes\":8388608,") != std::string::npos,
              "An id or a whole number is written differently: " + reply.text);
    }
    check(agent_rpc::handle(
              host.session,
              R"({"jsonrpc":"2.0","method":"ui.act","params":{"target":{"id":"enabled"},"action":"activate"}})")
                  .text.empty() &&
              !host.enabled.read(),
          "A notification must run nothing and have no answer");
}

void batches_and_limits() {
    Host host;
    const std::string act =
        R"({"jsonrpc":"2.0","id":2,"method":"ui.act","params":{"target":{"id":"enabled"},"action":"activate"}})";
    const std::string notice = R"({"jsonrpc":"2.0","method":"ui.query"})";
    const auto batch = host.ask("[" + act + "," + notice + R"(,5,{"jsonrpc":"2.0","id":3,"method":"none"}])");
    check(size(batch) == 3 && string(at(batch, {"0", "result", "status"})) == "succeeded" && host.enabled.read(),
          "A batch must answer each request but not a notification");
    expect_error(at(batch, {"1"}), -32600, "invalid_request");
    expect_error(at(batch, {"2"}), -32601, "method_not_found");
    check(agent_rpc::handle(host.session, "[" + notice + "]").text.empty(), "A batch of notifications has no answer");
    expect_error(host.ask("[" + act + "," + act + "]", {.max_batch = 1}), -32600, "batch_too_large");
    check(host.enabled.read(), "An oversized batch must run nothing");
    expect_error(host.ask(act, {.max_message_bytes = act.size() - 1}), -32005, "message_too_large");
    expect_error(host.ask(R"({"jsonrpc":"2.0","id":1,"method":"ui.schema"})", {.max_response_bytes = 400}), -32006,
                 "response_too_large");
    // An action whose outcome is too long still tells that it ran.
    const auto shortened = host.ask(act, {.max_response_bytes = 150});
    check(string(at(shortened, {"result", "status"})) == "succeeded" &&
              at(shortened, {"result", "truncated"}) == JsonValue{true} && !host.enabled.read(),
          "A truncated outcome differs");
    // What an application throws is answered without its text, and handed to the host.
    const auto thrown = agent_rpc::handle(
        host.session, R"([{"jsonrpc":"2.0","id":1,"method":"ui.act","params":{"command":"form.throw"}},)" + act + "]");
    check(thrown.text.find(secret) == std::string::npos && host.enabled.read(), "An exception must not stop the batch");
    check(string(at(json(thrown.text), {"0", "result", "diagnostics", "0", "code"})) == "host_exception",
          "A command's exception must fail the command");
    host.broken = true;
    const auto composing = agent_rpc::handle(host.session, "[" + act + "," + act + "]");
    expect_error(at(json(composing.text), {"0"}), -32603, "internal_error");
    check(composing.thrown && composing.text.find(secret) == std::string::npos && size(json(composing.text)) == 2,
          "An exception while composing must reach the host and not the caller");
    host.broken = false;
}

void sensitive_values() {
    Host host;
    // ask() checks every response for the value.
    const auto field = host.call("ui.query", R"({"id":"password"})");
    check(at(field, {"result", "nodes", "0", "withheld"}) == JsonValue{true} &&
              at(field, {"result", "nodes", "0", "value"}) == JsonValue{},
          "A sensitive value must be marked and left out");
    (void)host.call("ui.act", R"({"target":{"id":"password"},"action":"set_value","value":"other"})");
    check(host.password.read().text == "other", "A sensitive field must still be set");
    (void)host.call("ui.act", R"({"target":{"id":"password"},"action":"set_value","value":"hunter2-secret"})");
    (void)host.call("ui.diff", R"({"revision":"1"})");
    (void)host.call("ui.schema");
    (void)host.call("ui.act", R"({"command":"form.throw"})");
    // Nor is it repeated by a message about a message.
    (void)host.ask(std::string(secret));
    (void)host.ask("{\"" + std::string(secret));
}

void pictures() {
    Host host;
    check(at(host.call("agent.capabilities"), {"result", "capture"}) == JsonValue{false}, "Pictures are not offered");
    expect_error(host.call("ui.capture"), -32003, "capture_unavailable");

    CpuFrameCapture frames;
    agent::Session session(host.app, {.exposure = {.access = Access::none}, .frames = &frames});
    const auto ask = [&](std::string_view method, std::string_view params, const Limits& limits = {}) {
        return json(agent_rpc::handle(session,
                                      "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"" + std::string(method) +
                                          "\",\"params\":" + std::string(params) + "}",
                                      limits)
                        .text);
    };
    check(at(ask("agent.capabilities", "{}"), {"result", "capture"}) == JsonValue{true}, "Pictures are offered");
    expect_error(ask("ui.capture", R"({"scale":2})"), -32602, "invalid_params");
    // Everything is hidden, so the picture is an empty frame of the window's size.
    const auto taken = ask("ui.capture", "{}");
    const auto data = string(at(taken, {"result", "image", "data"}));
    check(string(at(taken, {"result", "revision"})) == "1" &&
              at(taken, {"result", "viewport", "width"}) == number(320) &&
              at(taken, {"result", "image", "height"}) == number(320) &&
              string(at(taken, {"result", "image", "mime_type"})) == "image/png" && data.size() % 4 == 0 &&
              data.starts_with("iVBORw0KGgoAAAANSUhEUgAAAUAAAAFA"),
          "The picture differs: " + data.substr(0, 60));

    check(at(host.call("agent.capabilities"), {"result", "record"}) == JsonValue{false}, "Recording is not offered");
    expect_error(host.call("ui.record", R"({"active":true})"), -32003, "recording_unavailable");
    expect_error(host.call("ui.replay", R"({"recording":"not read"})"), -32003, "recording_unavailable");
    expect_error(host.call("ui.record"), -32602, "invalid_params");
    expect_error(host.call("ui.replay"), -32602, "invalid_params");

    Limits small;
    small.max_response_bytes = 400;
    expect_error(ask("ui.capture", "{}", small), -32006, "response_too_large");
}

// Feeds the reader while this thread drains, as a host does.
std::string serve(Host& host, const std::string& input, const Limits& limits = {}, bool drain = true) {
    std::mutex mutex;
    std::condition_variable changed;
    bool posted = false, done = false;
    agent::RequestQueue queue(4, [&] {
        const std::lock_guard lock(mutex);
        posted = true;
        changed.notify_all();
    });
    std::istringstream in(input);
    std::ostringstream out;
    std::jthread reader([&] {
        agent_rpc::serve(queue, in, out, limits);
        const std::lock_guard lock(mutex);
        done = true;
        changed.notify_all();
    });
    std::unique_lock lock(mutex);
    while (!done) {
        changed.wait(lock, [&] { return posted || done; });
        posted = false;
        lock.unlock();
        if (drain) try {
                (void)queue.drain(host.session);
            } catch (const std::runtime_error&) {
            }
        lock.lock();
    }
    lock.unlock();
    reader.join();
    return out.str();
}
std::vector<JsonValue> lines(const std::string& output) {
    std::vector<JsonValue> result;
    std::istringstream in(output);
    for (std::string line; std::getline(in, line);) result.push_back(json(line));
    return result;
}
std::string request(int id, std::string_view method = "agent.capabilities") {
    return "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) + ",\"method\":\"" + std::string(method) + "\"}";
}

// What the host answers itself is listed and called like a method, within the same limits.
void operations() {
    Host host;
    check(size(at(host.call("agent.capabilities"), {"result", "operations"})) == 0, "No operation is offered yet");
    expect_error(host.call("scene.describe"), -32601, "method_not_found");
    std::size_t runs = 0;
    const auto offer = [&](std::string name, bool reads, auto run) {
        const auto errors = host.session.offer({.name = std::move(name),
                                                .description = "A test.",
                                                .input_schema = R"({"type":"object","properties":{"path":{}}})",
                                                .reads = reads,
                                                .run = [&runs, run](const JsonValue::Object& arguments) {
                                                    ++runs;
                                                    return run(arguments);
                                                }});
        check(errors.empty(), "The operation must be taken");
    };
    using Answer = Result<JsonValue::Object>;
    offer("scene.describe", true, [](const JsonValue::Object& arguments) {
        return Answer{JsonValue::Object{{"given", JsonValue{arguments}}, {"count", number(1000000)}}, {}};
    });
    offer("scene.refuse", false, [](const JsonValue::Object&) {
        return Answer{std::nullopt, {{"stale_revision", Severity::error, "/path", "Not there.", {}}}};
    });
    offer("scene.silent", false, [](const JsonValue::Object&) { return Answer{}; });
    offer("scene.throw", false,
          [](const JsonValue::Object&) -> Answer { throw std::runtime_error(std::string(secret)); });
    offer("scene.large", true, [](const JsonValue::Object&) {
        return Answer{JsonValue::Object{{"text", JsonValue{std::string(4000, 'x')}}}, {}};
    });
    offer("scene.write", false, [](const JsonValue::Object&) {
        return Answer{JsonValue::Object{{"text", JsonValue{std::string(4000, 'x')}}}, {}};
    });

    const auto listed = at(host.call("agent.capabilities"), {"result", "operations"});
    check(size(listed) == 6 && at(listed, {"0"}) == json(R"({"name":"scene.describe","title":"scene.describe",
              "description":"A test.","input_schema":{"type":"object","properties":{"path":{}}},"reads":true})") &&
              at(listed, {"2", "reads"}) == JsonValue{false},
          "agent.capabilities must describe the operations");
    const auto told = host.call("scene.describe", R"({"path":"/World"})");
    check(at(told, {"result"}) == json(R"({"given":{"path":"/World"},"count":1000000})") &&
              at(host.call("scene_describe"), {"result", "given"}) == json("{}"),
          "An operation must get its arguments and answer");
    // Its reason is the host's own, and tells nothing about the UI's revision.
    const auto refused = host.call("scene.refuse");
    expect_error(refused, -32003, "stale_revision");
    check(string(at(refused, {"error", "data", "diagnostics", "0", "path"})) == "/path" &&
              string(at(refused, {"error", "message"})) == "The operation was refused",
          "A refusal must keep its diagnostics");
    expect_error(host.call("scene.silent"), -32003, "refused");
    // One that ran and failed is an error of its own, with the whole result.
    offer("scene.fail", true, [](const JsonValue::Object& arguments) {
        return agent::OperationResult::failure({{"given", JsonValue{arguments}}, {"revision", number(12)}});
    });
    const auto failed = host.call("scene.fail", R"({"path":"/World"})");
    expect_error(failed, -32007, "operation_failed");
    check(at(failed, {"error", "data"}) == json(R"({"reason":"operation_failed","retryable":false,
              "result":{"given":{"path":"/World"},"revision":12}})"),
          "A failure must keep its result");
    host.session.withdraw("scene.fail");

    // An exception, and an answer that is not JSON, are the host's to know.
    const auto thrown = [&](std::string_view name) {
        const auto reply = agent_rpc::handle(
            host.session, R"({"jsonrpc":"2.0","id":7,"method":")" + std::string(name) + "\"}", Limits{});
        check(reply.text.find(secret) == std::string::npos, "An exception's text must stay");
        expect_error(json(reply.text), -32603, "internal_error");
        return bool(reply.thrown);
    };
    check(thrown("scene.throw"), "An exception must reach the host");
    JsonValue deep;
    for (int i = 0; i < 300; ++i) deep = JsonValue{JsonValue::Array{deep}};
    for (const auto& [name, value] : std::initializer_list<std::pair<const char*, JsonValue>>{
             {"bad.number", number(std::numeric_limits<double>::infinity())},
             {"bad.text", JsonValue{std::string("\xff")}},
             {"bad.depth", deep}}) {
        offer(name, true, [value](const JsonValue::Object&) {
            return Answer{JsonValue::Object{{"list", JsonValue{JsonValue::Array{value}}}}, {}};
        });
        check(thrown(name), std::string("An answer that is not JSON must reach the host: ") + name);
    }

    offer("fail.large", false, [](const JsonValue::Object&) {
        return agent::OperationResult::failure({{"text", JsonValue{std::string(4000, 'x')}}});
    });
    // The deepest result that is taken is one a client can read.
    offer("fail.deep", false, [](const JsonValue::Object&) {
        JsonValue value;
        for (int i = 0; i < 251; ++i) value = JsonValue{JsonValue::Array{value}};
        return agent::OperationResult::failure({{"list", value}});
    });
    expect_error(host.call("fail.deep"), -32007, "operation_failed");

    // The limit on answers holds, and one that changed something is said to have run.
    for (const auto& [name, ran] :
         {std::pair{"scene.large", false}, std::pair{"scene.write", true}, std::pair{"fail.large", true}}) {
        const auto large =
            host.ask(R"({"jsonrpc":"2.0","id":7,"method":")" + std::string(name) + "\"}", {.max_response_bytes = 1000});
        expect_error(large, -32006, "response_too_large");
        check((string(at(large, {"error", "message"})).find("ran") != std::string::npos) == ran,
              "The refusal must tell whether something may have changed");
    }
    // Batches and notifications are as for any method.
    runs = 0;
    const auto batch = host.ask(R"([{"jsonrpc":"2.0","id":1,"method":"scene.describe"},)"
                                R"({"jsonrpc":"2.0","method":"scene.describe"},)"
                                R"({"jsonrpc":"2.0","id":2,"method":"ui.query","params":{"id":"enabled"}}])");
    check(size(batch) == 2 && at(batch, {"1", "id"}) == number(2) && runs == 1, "A batch with an operation differs");

    // An operation can replace itself while it runs, and hiding the UI does not hide it.
    offer("scene.once", false, [&host](const JsonValue::Object&) {
        host.session.withdraw("scene.once");
        return Answer{JsonValue::Object{}, {}};
    });
    host.session.expose({.access = Access::none});
    const auto exposes_ui = [&] { return at(host.call("agent.capabilities"), {"result", "ui"}) == JsonValue{true}; };
    check(!exposes_ui(), "A hidden UI must be told");
    check(at(host.call("scene.once"), {"result"}) == json("{}"), "It must run without exposure");
    host.session.expose({.access = Access::none, .elements = {{"enabled", Access::read}}});
    check(exposes_ui(), "One element is enough to have a UI");
    host.session.expose({.access = Access::none, .commands = {{"form.fail", Access::operate}}});
    check(exposes_ui(), "So is one command");
    host.session.expose({.access = Access::none, .elements = {{"enabled", Access::none}}});
    check(!exposes_ui(), "Naming what is hidden exposes nothing");
    expect_error(host.call("scene.once"), -32601, "method_not_found");

    // Over a stream they run on the thread that drains, as every method does.
    const auto served = lines(serve(host, R"({"jsonrpc":"2.0","id":3,"method":"scene.describe"})"
                                          "\n"));
    check(served.size() == 1 && at(served[0], {"result", "count"}) == number(1000000), "serve must answer operations");
}

void framing() {
    Host host;
    // Requests sent ahead are answered in order; \r\n, empty lines and an oversized line do not lose the next one.
    std::string input;
    for (int i = 0; i < 200; ++i) input += request(i) + (i % 2 ? "\r\n" : "\n\n");
    input += std::string(5000, 'x') + "\n" + request(200) + "\nbroken\n" + request(201) + "\n";
    input += R"({"jsonrpc":"2.0","method":"ui.query"})"
             "\n";
    // The client disappears within a message, which must not run even though it would be complete.
    input += R"({"jsonrpc":"2.0","id":9,"method":"ui.act","params":{"target":{"id":"enabled"},"action":"activate"}})";
    const auto answers = lines(serve(host, input, {.max_message_bytes = 1000}));
    check(answers.size() == 204 && !host.enabled.read(), "Each complete request must be answered once");
    for (int i = 0; i < 200; ++i) check(at(answers[i], {"id"}) == number(i), "Answers are out of order");
    expect_error(answers[200], -32005, "message_too_large");
    check(at(answers[201], {"id"}) == number(200), "A request after an oversized line is lost");
    expect_error(answers[202], -32700, "parse_error");
    check(at(answers[203], {"id"}) == number(201), "A request after a broken line is lost");

    // A line of exactly the limit passes, whichever end it has.
    const auto exact = request(1);
    for (const auto* end : {"\n", "\r\n"}) {
        check(at(lines(serve(host, exact + end, {.max_message_bytes = exact.size()})).at(0), {"id"}) == number(1),
              "A line of the limit must pass");
        expect_error(lines(serve(host, exact + end, {.max_message_bytes = exact.size() - 1})).at(0), -32005,
                     "message_too_large");
    }
}

// A client that keeps its connection while this thread is the host, so each step is seen on its own.
class Talk final {
public:
    explicit Talk(Host& host, Limits limits = {})
        : host_(host), reader_([this, limits] {
              std::istream in(&in_);
              std::ostream out(&out_);
              agent_rpc::serve(queue, in, out, limits);
          }) {}
    ~Talk() { in_.close(); }
    void send(std::string_view text) { in_.add(std::string(text) + "\n"); }
    void hang_up() {
        in_.close();
        reader_.join();
    }
    // Drains until the next answer comes.
    JsonValue next() {
        for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);;) {
            if (auto line = out_.line()) return json(*line);
            check(std::chrono::steady_clock::now() < until, "No answer came");
            (void)queue.drain(host_.session);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    // Drains until this many waits have begun, and says whether an answer came.
    bool quiet(std::size_t waits) {
        for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
             queue.watching() != waits;) {
            check(std::chrono::steady_clock::now() < until, "A wait did not begin");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        for (int i = 0; i < 20; ++i) {
            (void)queue.drain(host_.session);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return !out_.waiting();
    }
    agent::RequestQueue queue;

private:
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
        bool waiting() {
            const std::lock_guard lock(mutex_);
            return !text_.empty();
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
    Host& host_;
    Pipe in_, out_;
    std::jthread reader_;
};
std::string wait(int id, std::string_view params) {
    return "{\"jsonrpc\":\"2.0\",\"id\":" + std::to_string(id) +
           ",\"method\":\"ui.wait\",\"params\":" + std::string(params) + "}";
}

void waits() {
    Host host;
    const auto toggle = [&] {
        take(host.app.update([&](auto& change) { change.set(host.enabled, !host.enabled.read()); }));
    };
    const auto met = [](const JsonValue& answer, int id) {
        return at(answer, {"id"}) == number(id) && at(answer, {"result", "met"}) == JsonValue{true};
    };
    Talk talk(host);
    // A state that holds already ends the wait at once.
    talk.send(wait(1, R"({"query":{"id":"enabled","selected":false}})"));
    auto answer = talk.next();
    check(met(answer, 1) && size(at(answer, {"result", "nodes"})) == 1 &&
              string(at(answer, {"result", "revision"})) == "1",
          "A state that holds must end the wait: " + detail::write_json_value(answer));
    talk.send(wait(2, R"({"query":{"id":"absent"},"matches":"none"})"));
    check(met(talk.next(), 2), "An entry that is not there must end the wait");

    // A later one ends it when a person's change makes it so, while other requests go on.
    talk.send(wait(3, R"({"query":{"id":"enabled","selected":true}})"));
    talk.send(wait(4, R"({"revision":"1"})"));
    talk.send(wait(5, R"({"query":{"within":"absent"}})"));
    talk.send(request(6));
    check(at(talk.next(), {"id"}) == number(6) && talk.quiet(3), "Requests must be answered while others wait");
    toggle();
    const auto first = talk.next(), second = talk.next();
    check(met(first, 3) && met(second, 4) && string(at(second, {"result", "from"})) == "1" &&
              string(at(second, {"result", "to"})) == "2" &&
              string(at(second, {"result", "diff", "changes", "0", "target", "id"})) == "enabled",
          "A change must end the waits it meets: " + detail::write_json_value(second));

    // Following changes: what came between two waits is in the next answer, merged.
    toggle();
    talk.send(request(7, "ui.query"));
    (void)talk.next();
    toggle();
    take(host.app.update([&](auto& change) { change.focus("fail"); }));
    talk.send(wait(8, R"({"revision":"2"})"));
    answer = talk.next();
    const auto changes = detail::write_json_value(at(answer, {"result", "diff"}));
    check(met(answer, 8) && changes.find("focus_changed") != std::string::npos &&
              changes.find("checked_changed") == std::string::npos,
          "Changes since the last answer must be merged: " + changes);

    // A scope ignores what changes outside it, however much, and answers from the revision it was given.
    const auto from = string(at(answer, {"result", "to"}));
    talk.send(wait(9, "{\"revision\":\"" + from + "\",\"within\":\"password\"}"));
    check(talk.quiet(2), "Nothing in scope changed");
    for (int i = 0; i < 200; ++i) {
        toggle();
        (void)talk.queue.drain(host.session);
    }
    check(talk.quiet(2), "A change outside the scope must not end the wait");
    // A subscriber that fell too far behind is told to read again.
    talk.send(wait(10, "{\"revision\":\"" + from + "\"}"));
    expect_error(talk.next(), -32002, "resync_required");

    // Leaving takes everything back.
    check(talk.queue.watching() == 2, "Two waits must be left");
    talk.hang_up();
    check(talk.queue.watching() == 0 && talk.queue.waiting() == 0, "A client that left must leave nothing behind");
}

void wait_limits() {
    Host host;
    {
        Talk talk(host, {.max_waits = 2, .max_wait = std::chrono::milliseconds(60000)});
        for (const auto params :
             {R"({})", R"({"revision":"1","query":{}})", R"({"query":3})", R"({"query":{"role":"gadget"}})",
              R"({"query":{},"matches":"all"})", R"({"revision":"1","matches":"some"})", R"({"query":{},"within":"a"})",
              R"({"query":{},"timeout_ms":60001})", R"({"query":{},"timeout_ms":-1})", R"({"query":{},"more":1})"}) {
            talk.send(wait(1, params));
            expect_error(talk.next(), -32602, "invalid_params");
        }
        talk.send("[" + wait(1, R"({"query":{}})") + "]");
        expect_error(at(talk.next(), {"0"}), -32003, "wait_unavailable");
        talk.send(wait(1, R"({"revision":"99"})"));
        expect_error(talk.next(), -32003, "unknown_revision");
        talk.send(R"({"jsonrpc":"2.0","method":"ui.wait","params":{"query":{}}})");
        talk.send(wait(2, R"({"query":{"id":"absent"}})"));
        talk.send(wait(3, R"({"query":{"id":"absent"}})"));
        talk.send(wait(4, R"({"query":{"id":"absent"}})"));
        const auto refused = talk.next();
        expect_error(refused, -32004, "busy");
        check(at(refused, {"id"}) == number(4), "Only the wait past the limit must be refused");
        talk.hang_up();
    }
    {
        Talk talk(host);
        talk.send(wait(1, R"({"query":{"id":"absent"},"timeout_ms":60})"));
        talk.send(wait(2, R"({"query":{"id":"absent"},"timeout_ms":10})"));
        auto answer = talk.next();
        check(at(answer, {"id"}) == number(2) && at(answer, {"result", "met"}) == JsonValue{false},
              "The shorter wait must end first");
        check(at(talk.next(), {"id"}) == number(1) && talk.queue.watching() == 0, "Both waits must end");
        // A client can end its wait, which is then answered like one whose time ran out.
        talk.send(wait(5, R"({"query":{"id":"absent"}})"));
        talk.send(R"({"jsonrpc":"2.0","id":6,"method":"ui.cancel","params":{"request":4}})");
        check(at(talk.next(), {"id"}) == number(6) && talk.quiet(1), "Another wait must go on");
        talk.send(R"({"jsonrpc":"2.0","id":7,"method":"ui.cancel","params":{"request":5}})");
        const auto one = talk.next(), other = talk.next();
        const auto& ended = at(one, {"id"}) == number(5) ? one : other;
        check(at(ended, {"id"}) == number(5) && at(ended, {"result", "met"}) == JsonValue{false} &&
                  talk.queue.watching() == 0,
              "A cancelled wait must end");
        for (const auto params : {R"({})", R"({"request":[]})", R"({"request":1,"more":1})"}) {
            talk.send(std::string(R"({"jsonrpc":"2.0","id":8,"method":"ui.cancel","params":)") + params + "}");
            expect_error(talk.next(), -32602, "invalid_params");
        }
        talk.send(R"([{"jsonrpc":"2.0","id":8,"method":"ui.cancel","params":{"request":1}}])");
        expect_error(at(talk.next(), {"0"}), -32003, "wait_unavailable");
        talk.send(wait(3, R"({"query":{"id":"absent"}})"));
        check(talk.quiet(1), "The wait must begin");
        // Closing the queue answers what still waits.
        talk.queue.close();
        expect_error(talk.next(), -32004, "closed");
    }
    // Time also runs out when the host does not drain.
    const auto late = lines(serve(host, wait(1, R"({"query":{},"timeout_ms":20})") + "\n" + request(2) + "\n",
                                  {.timeout = std::chrono::milliseconds(100)}, false));
    check(late.size() == 2 && at(late[0], {"result", "met"}) == JsonValue{false}, "A wait must end without a drain");
    expect_error(late[1], -32004, "timed_out");
}

void ends() {
    Host host;
    const std::string act =
        R"({"jsonrpc":"2.0","id":1,"method":"ui.act","params":{"target":{"id":"enabled"},"action":"activate"}})"
        "\n";
    // A host that does not drain: the request is taken back and says it did not run.
    const auto late = lines(serve(host, act + act, {.timeout = std::chrono::milliseconds(20)}, false));
    check(late.size() == 2 && !host.enabled.read(), "A request in time out must not run");
    expect_error(late[0], -32004, "timed_out");
    // A closed queue answers what it was asked and ends the call.
    agent::RequestQueue closed;
    closed.close();
    std::istringstream in(act + act);
    std::ostringstream out;
    agent_rpc::serve(closed, in, out);
    check(lines(out.str()).size() == 1, "A closed session must end the call");
    expect_error(lines(out.str())[0], -32004, "closed");
    // A client that stopped reading ends the call too.
    std::istringstream more(act + act);
    std::ostringstream broken;
    broken.setstate(std::ios::badbit);
    agent::RequestQueue unused;
    unused.close();
    agent_rpc::serve(unused, more, broken);
    check(broken.str().empty(), "A broken output must end the call");
}
} // namespace

int main() {
    try {
        discover_query_act_diff();
        verification();
        commands_and_schema();
        messages();
        batches_and_limits();
        sensitive_values();
        pictures();
        operations();
        framing();
        waits();
        wait_limits();
        ends();
        std::cout << "Agent RPC tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
