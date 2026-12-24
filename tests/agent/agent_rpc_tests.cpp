#include <kumihimo/agent_rpc/server.hpp>
#include "../../src/ui/json_detail.hpp"
#include "../check.hpp"
#include <algorithm>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <sstream>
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
              size(at(capabilities, {"result", "methods"})) == 5 &&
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
                  reply.text.find("\"message_bytes\":1048576,") != std::string::npos,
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
        commands_and_schema();
        messages();
        batches_and_limits();
        sensitive_values();
        framing();
        ends();
        std::cout << "Agent RPC tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
