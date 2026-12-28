#include "protocol.hpp"
#include "../../src/detail/png_encoder.hpp"
#include "../../src/inspection/command_json.hpp"
#include "../../src/ui/json_detail.hpp"
#include <kumihimo/replay/replay_serialization.hpp>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <memory>
#include <set>
#include <utility>

namespace kumihimo::agent_rpc::detail {
namespace {
using Array = JsonValue::Array;
using Object = JsonValue::Object;

constexpr int parse_error = -32700, invalid_request = -32600, method_not_found = -32601, invalid_params = -32602,
              internal_error = -32603;
constexpr int stale_revision = -32001, resync_required = -32002, refused = -32003, not_run = -32004,
              message_too_large = -32005, response_too_large = -32006;
constexpr std::size_t max_json_values = 100000;
// The largest whole number that every reader of JSON numbers keeps exactly.
constexpr double max_exact = 9007199254740991.;

struct Method {
    std::string_view name;
    Object (*run)(agent::Session&, const Object& params, const Limits&);
};

JsonValue text(std::string_view value) { return JsonValue{std::string(value)}; }
JsonValue number(std::uint64_t value) { return JsonValue{static_cast<double>(value)}; }
JsonValue revision_text(std::uint64_t value) { return text(std::to_string(value)); }

[[noreturn]] void bad_params(std::string path, std::string message) {
    throw Error{invalid_params,
                "invalid_params",
                "Invalid params",
                false,
                {{"invalid_params", Severity::error, std::move(path), std::move(message), {}}},
                {}};
}

Error from_diagnostics(std::vector<Diagnostic> diagnostics, std::optional<std::uint64_t> revision = {}) {
    Error error{refused, "refused", "The request was refused", false, std::move(diagnostics), revision};
    if (!error.diagnostics.empty()) error.reason = error.diagnostics.front().code;
    if (error.reason == "stale_revision") {
        error.code = stale_revision;
        error.message = "The UI has changed since the expected revision";
    } else if (error.reason == "resync_required") {
        error.code = resync_required;
        error.message = "The revision is no longer kept";
    }
    error.retryable = error.reason == "stale_revision" || error.reason == "resync_required" ||
                      error.reason == "unknown_revision" || error.reason == "stale_target";
    return error;
}

// Reads the members of one params object, and refuses the ones nobody read.
class Reader final {
public:
    Reader(const Object& object, std::string path) : object_(object), path_(std::move(path)) {}
    const JsonValue* find(std::string_view name) {
        read_.emplace(name);
        const auto found = object_.find(name);
        return found == object_.end() ? nullptr : &found->second;
    }
    template<class T> std::optional<T> take(std::string_view name, const char* expected) {
        const auto* value = find(name);
        if (!value) return std::nullopt;
        if (const auto* typed = std::get_if<T>(&value->value)) return *typed;
        bad_params(at(name), std::string("Expected ") + expected + ".");
    }
    std::optional<std::string> string(std::string_view name) { return take<std::string>(name, "a string"); }
    std::optional<bool> boolean(std::string_view name) { return take<bool>(name, "true or false"); }
    // A 64-bit number, as a canonical decimal string.
    std::optional<std::uint64_t> integer(std::string_view name) {
        const auto written = string(name);
        if (!written) return std::nullopt;
        std::uint64_t value = 0;
        const auto* end = written->data() + written->size();
        const auto parsed = std::from_chars(written->data(), end, value);
        if (parsed.ec != std::errc{} || parsed.ptr != end || std::to_string(value) != *written)
            bad_params(at(name), "Expected an unsigned decimal number in a string.");
        return value;
    }
    void done() const {
        for (const auto& [name, value] : object_)
            if (!read_.contains(name)) bad_params(at(name), "This member is not known here.");
    }
    std::string at(std::string_view name) const { return path_ + "/" + kumihimo::detail::pointer_token(name); }

private:
    const Object& object_;
    std::string path_;
    std::set<std::string, std::less<>> read_;
};

agent::Action action_named(const std::string& name, const std::string& path) {
    for (const auto& item : agent::action_descriptors())
        if (item.name == name) return item.action;
    bad_params(path, "Use an action that ui.schema lists.");
}
std::string_view action_name(agent::Action action) {
    return agent::action_descriptors()[static_cast<std::size_t>(action)].name;
}
SemanticRole role_named(const std::string& name, const std::string& path) {
    if (const auto role = find_semantic_role(name)) return *role;
    bad_params(path, "Use a declared semantic role name.");
}

// An identity: the entry's place in one generation of the UI.
JsonValue key_json(const SemanticIdentity& identity) {
    return JsonValue{Object{{"generation", revision_text(identity.generation)}, {"node", number(identity.node)}}};
}
SemanticIdentity key(const JsonValue& value, const std::string& path) {
    const auto* object = std::get_if<Object>(&value.value);
    if (!object) bad_params(path, "Expected an object.");
    Reader read(*object, path);
    const auto generation = read.integer("generation");
    const auto node = read.take<double>("node", "a whole number");
    read.done();
    if (!generation || !node) bad_params(path, "Give a key its generation and node.");
    if (*node < 0 || *node > std::numeric_limits<std::uint32_t>::max() || std::floor(*node) != *node)
        bad_params(path + "/node", "Expected a whole number.");
    return {*generation, static_cast<std::uint32_t>(*node)};
}

agent::Target target(const JsonValue& value) {
    const std::string path = "/target";
    const auto* object = std::get_if<Object>(&value.value);
    if (!object) bad_params(path, "Expected an object.");
    Reader read(*object, path);
    const auto id = read.string("id");
    const auto role = read.string("role");
    const auto name = read.string("name");
    const auto* identity = read.find("key");
    read.done();
    if (id && !role && !name && !identity) return AuthorIdTarget{*id};
    if (role && name && !id && !identity) return SemanticTarget{role_named(*role, path + "/role"), *name};
    if (identity && !id && !role && !name) return key(*identity, path + "/key");
    bad_params(path, "Name one entry: by id, by role and name, or by key.");
}

JsonValue entry_json(const agent::Entry& entry) {
    Array actions;
    for (const auto action : entry.actions) actions.push_back(text(action_name(action)));
    Object result{{"key", key_json(entry.identity)},
                  {"role", text(semantic_role_name(entry.role))},
                  {"name", text(entry.name)},
                  {"enabled", JsonValue{entry.enabled}},
                  {"focused", JsonValue{entry.focused}},
                  {"actions", JsonValue{std::move(actions)}}};
    if (entry.parent) result["parent"] = key_json(*entry.parent);
    if (entry.id) result["id"] = text(*entry.id);
    if (entry.selected) result["selected"] = JsonValue{*entry.selected};
    if (entry.expanded) result["expanded"] = JsonValue{*entry.expanded};
    if (entry.value) result["value"] = text(*entry.value);
    if (entry.withheld) result["withheld"] = JsonValue{true};
    if (entry.item_count) result["item_count"] = number(*entry.item_count);
    if (entry.item_position) result["item_position"] = number(*entry.item_position);
    if (entry.multiselectable) result["multiselectable"] = JsonValue{*entry.multiselectable};
    return JsonValue{std::move(result)};
}

JsonValue diagnostics_json(const std::vector<Diagnostic>& diagnostics) {
    Array result;
    for (const auto& item : diagnostics) {
        // An exception's text is the application's own, not written for a caller.
        const auto message = item.code == "host_exception" ? std::string_view("The command threw an exception.")
                                                           : std::string_view(item.message);
        result.push_back(
            JsonValue{Object{{"code", text(item.code)}, {"path", text(item.path)}, {"message", text(message)}}});
    }
    return JsonValue{std::move(result)};
}

// An argument as the schema writes values: a list is an array, a record an object and an object ID its string, which
// the declared type tells from other strings. A value of another shape keeps its own, and the command refuses it.
CommandValue argument(const JsonValue& value, const CommandParameter* parameter, const std::string& path);
CommandArguments arguments(const Object& values, const std::vector<CommandParameter>& parameters,
                           const std::string& path) {
    if (values.size() > max_command_parameters) bad_params(path, "Give at most 64 arguments or fields.");
    CommandArguments result;
    for (const auto& [name, value] : values) {
        const auto found =
            std::find_if(parameters.begin(), parameters.end(),
                         [&, wanted = std::string_view(name)](const auto& item) { return item.name == wanted; });
        result.emplace(name, argument(value, found == parameters.end() ? nullptr : &*found,
                                      path + "/" + kumihimo::detail::pointer_token(name)));
    }
    return result;
}
CommandValue argument(const JsonValue& value, const CommandParameter* parameter, const std::string& path) {
    if (const auto* flag = std::get_if<bool>(&value.value)) return *flag;
    if (const auto* amount = std::get_if<double>(&value.value)) return *amount;
    if (const auto* written = std::get_if<std::string>(&value.value)) {
        if (parameter && parameter->type == CommandParameterType::object_id) return CommandObjectId{*written};
        return *written;
    }
    if (const auto* items = std::get_if<Array>(&value.value)) {
        if (items->size() > max_command_list_items) bad_params(path, "Give at most 256 list items.");
        const auto* item = parameter && parameter->type == CommandParameterType::list && !parameter->fields.empty()
                               ? &parameter->fields.front()
                               : nullptr;
        CommandList list;
        for (std::size_t i = 0; i < items->size(); ++i)
            list.items.push_back(argument((*items)[i], item, path + "/" + std::to_string(i)));
        return list;
    }
    if (const auto* fields = std::get_if<Object>(&value.value)) {
        static const std::vector<CommandParameter> none;
        return CommandRecord{arguments(
            *fields, parameter && parameter->type == CommandParameterType::record ? parameter->fields : none, path)};
    }
    bad_params(path, "Leave an absent argument out instead of null.");
}

JsonValue parsed(const std::string& json) {
    return std::move(
        kumihimo::detail::parse_json(json, max_serialized_semantic_diff_bytes, std::numeric_limits<std::size_t>::max())
            .value.value()
            .root);
}

Object capabilities(agent::Session& session, const Object& params, const Limits& limits);

agent::Query filters(Reader& read, const std::string& path) {
    agent::Query query;
    query.id = read.string("id");
    if (const auto role = read.string("role")) query.role = role_named(*role, path + "/role");
    query.name = read.string("name");
    query.enabled = read.boolean("enabled");
    query.focused = read.boolean("focused");
    query.selected = read.boolean("selected");
    query.expanded = read.boolean("expanded");
    if (const auto action = read.string("action")) query.action = action_named(*action, path + "/action");
    query.within = read.string("within");
    read.done();
    return query;
}
Object entries_json(const agent::Entries& found) {
    Array nodes;
    for (const auto& entry : found.entries) nodes.push_back(entry_json(entry));
    return {{"revision", revision_text(found.revision)}, {"nodes", JsonValue{std::move(nodes)}}};
}

Object query(agent::Session& session, const Object& params, const Limits&) {
    Reader read(params, "");
    const auto found = session.query(filters(read, ""));
    if (!found) throw from_diagnostics(found.diagnostics);
    return entries_json(*found.value);
}

Object schema(agent::Session& session, const Object& params, const Limits&) {
    Reader(params, "").done();
    const auto found = session.schema();
    if (!found) throw from_diagnostics(found.diagnostics);
    return std::get<Object>(parsed(agent::save_schema(*found.value)).value);
}

Object act(agent::Session& session, const Object& params, const Limits&) {
    Reader read(params, "");
    const auto* named = read.find("target");
    const auto action = read.string("action");
    const auto value = read.string("value");
    const auto command = read.string("command");
    const auto given = read.take<Object>("arguments", "an object");
    const auto expected = read.integer("expected_revision");
    read.done();
    agent::Outcome outcome;
    if (named && action && !command && !given) {
        outcome = session.act({target(*named), action_named(*action, "/action"), value, expected});
    } else if (command && !named && !action && !value) {
        CommandArguments values;
        if (given) {
            // Without the command, no argument needs reading: invoke answers the same for a hidden and an unknown one.
            const auto known = session.schema();
            if (!known) throw from_diagnostics(known.diagnostics);
            const auto& commands = known.value->commands;
            const auto found = std::find_if(commands.begin(), commands.end(),
                                            [&](const CommandInfo& item) { return item.descriptor.id == *command; });
            if (found != commands.end()) values = arguments(*given, found->descriptor.parameters, "/arguments");
        }
        outcome = session.invoke(*command, std::move(values), expected);
    } else
        bad_params("", "Give a target and an action, or a command.");
    if (outcome.status == agent::Status::refused)
        throw from_diagnostics(std::move(outcome.diagnostics),
                               outcome.revision ? std::optional(outcome.revision) : std::nullopt);
    Array commands;
    for (const auto& run : outcome.commands) {
        Object results;
        for (const auto& [name, result] : run.results)
            results.emplace(name, kumihimo::detail::write_command_value_json(result));
        const auto status = run.status == CommandOutcomeStatus::success ? "succeeded" : "failed";
        commands.push_back(JsonValue{Object{
            {"command", text(run.command)}, {"status", text(status)}, {"results", JsonValue{std::move(results)}}}});
    }
    return {{"status", text(outcome.status == agent::Status::succeeded ? "succeeded" : "failed")},
            {"revision", revision_text(outcome.revision)},
            {"changed", JsonValue{outcome.changed}},
            {"commands", JsonValue{std::move(commands)}},
            {"diagnostics", diagnostics_json(outcome.diagnostics)}};
}

Object changes_json(std::uint64_t from, const agent::Changes& changes) {
    const auto saved = save_semantic_diff(changes.diff);
    if (!saved) throw from_diagnostics(saved.diagnostics);
    return {{"from", revision_text(from)}, {"to", revision_text(changes.to)}, {"diff", parsed(*saved.value)}};
}

Object diff(agent::Session& session, const Object& params, const Limits&) {
    Reader read(params, "");
    const auto from = read.integer("revision");
    SemanticDiffOptions options;
    options.scope = read.string("within");
    read.done();
    if (!from) bad_params("/revision", "Give the revision to compare from.");
    const auto changes = session.changes_since(*from, options);
    if (!changes) throw from_diagnostics(changes.diagnostics);
    return changes_json(*from, *changes.value);
}

InspectionTarget named_target(const JsonValue& value, const std::string& path) {
    const auto* object = std::get_if<Object>(&value.value);
    if (!object) bad_params(path, "Expected an object.");
    Reader read(*object, path);
    const auto id = read.string("id");
    const auto role = read.string("role");
    const auto name = read.string("name");
    read.done();
    if (id && !role && !name) return AuthorIdTarget{*id};
    if (role && name && !id) return SemanticTarget{role_named(*role, path + "/role"), *name};
    bad_params(path, "Name one element by id, or one entry by role and name.");
}
UiInvariant invariant(const JsonValue& value, const std::string& path) {
    const auto* object = std::get_if<Object>(&value.value);
    if (!object) bad_params(path, "Expected an object.");
    Reader read(*object, path);
    const auto name = read.string("name");
    const auto check = read.string("check");
    const auto* first = read.find("target");
    if (!name || !check || !first) bad_params(path, "Give an invariant its name, check and target.");
    auto target = named_target(*first, path + "/target");
    const auto tolerance = [&] {
        const auto given = read.take<double>("tolerance", "a number").value_or(0);
        if (given < 0 || given > std::numeric_limits<float>::max())
            bad_params(path + "/tolerance", "Expected a number of at least 0.");
        return static_cast<float>(given);
    };
    UiInvariant result{*name, {}, {}};
    if (*check == "visible")
        result.predicate = VisibleInvariant{std::move(target), read.boolean("expected").value_or(true)};
    else if (*check == "enabled")
        result.predicate = EnabledInvariant{std::move(target), read.boolean("expected").value_or(true)};
    else if (*check == "focusable")
        result.predicate = FocusableInvariant{std::move(target), read.boolean("expected").value_or(true)};
    else if (*check == "semantic_name") {
        auto expected = read.string("expected");
        if (!expected) bad_params(path + "/expected", "Give the name to expect.");
        result.predicate = SemanticNameInvariant{std::move(target), std::move(*expected)};
    } else if (*check == "inside_viewport")
        result.predicate = InsideViewportInvariant{std::move(target), tolerance()};
    else if (*check == "no_overlap") {
        const auto* second = read.find("other");
        if (!second) bad_params(path + "/other", "Give the other target.");
        result.predicate = NoOverlapInvariant{std::move(target), named_target(*second, path + "/other"), tolerance()};
    } else
        bad_params(path + "/check", "Use visible, enabled, focusable, semantic_name, inside_viewport or no_overlap.");
    read.done();
    return result;
}
JsonValue size_json(Size size) {
    return JsonValue{Object{{"width", JsonValue{static_cast<double>(size.width)}},
                            {"height", JsonValue{static_cast<double>(size.height)}}}};
}
JsonValue rect_json(const Rect& rect) {
    const auto amount = [](float value) { return JsonValue{static_cast<double>(value)}; };
    return JsonValue{Object{{"x", amount(rect.origin.x)},
                            {"y", amount(rect.origin.y)},
                            {"width", amount(rect.size.width)},
                            {"height", amount(rect.size.height)}}};
}
JsonValue result_json(const InvariantResult& result, std::uint64_t generation) {
    Array observations;
    for (const auto& seen : result.observations) {
        // Without the source location, which holds a path of the host's.
        Object item{{"key", key_json({generation, seen.target.index})}};
        if (seen.state) item["state"] = JsonValue{*seen.state};
        if (seen.semantic_name) item["semantic_name"] = text(*seen.semantic_name);
        if (seen.bounds) item["bounds"] = rect_json(*seen.bounds);
        if (seen.clip) item["clip"] = rect_json(*seen.clip);
        observations.push_back(JsonValue{std::move(item)});
    }
    const auto status = result.status == InvariantStatus::passed   ? "passed"
                        : result.status == InvariantStatus::failed ? "failed"
                                                                   : "error";
    return JsonValue{Object{{"name", text(result.declaration.name)},
                            {"status", text(status)},
                            {"observations", JsonValue{std::move(observations)}},
                            {"diagnostics", diagnostics_json(result.diagnostics)}}};
}

Object verify(agent::Session& session, const Object& params, const Limits&) {
    Reader read(params, "");
    const auto given = read.take<Array>("invariants", "an array");
    read.done();
    if (!given || given->empty() || given->size() > max_ui_invariants)
        bad_params("/invariants", "Give 1 to 256 invariants.");
    std::vector<UiInvariant> invariants;
    for (std::size_t i = 0; i < given->size(); ++i)
        invariants.push_back(invariant((*given)[i], "/invariants/" + std::to_string(i)));
    const auto verified = session.verify(invariants);
    if (!verified) throw from_diagnostics(verified.diagnostics);
    const auto& [revision, generation, report] = *verified.value;
    Array results;
    for (const auto& result : report.results) results.push_back(result_json(result, generation));
    return {{"revision", revision_text(revision)},
            {"passed", JsonValue{report.passed()}},
            {"viewport", size_json(*report.viewport)},
            {"results", JsonValue{std::move(results)}}};
}

std::string base64(std::string_view bytes) {
    constexpr std::string_view digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const auto left = std::min<std::size_t>(3, bytes.size() - i);
        std::uint32_t group = 0;
        for (std::size_t k = 0; k < 3; ++k)
            group = group << 8 | (k < left ? static_cast<unsigned char>(bytes[i + k]) : 0u);
        for (std::size_t k = 0; k < 4; ++k) out += k <= left ? digits[group >> (18 - 6 * k) & 63] : '=';
    }
    return out;
}

JsonValue image_json(const CapturedImage& image) {
    const auto png = kumihimo::detail::encode_png(image);
    if (!png) throw from_diagnostics(png.diagnostics);
    return JsonValue{Object{{"mime_type", text("image/png")},
                            {"width", number(image.extent.width)},
                            {"height", number(image.extent.height)},
                            {"data", text(base64(*png.value))}}};
}

Object capture(agent::Session& session, const Object& params, const Limits&) {
    Reader(params, "").done();
    const auto taken = session.capture();
    if (!taken) throw from_diagnostics(taken.diagnostics);
    const auto& picture = *taken.value;
    return {{"revision", revision_text(picture.revision)},
            {"viewport", size_json(picture.viewport)},
            {"image", image_json(picture.image)}};
}

Object record(agent::Session& session, const Object& params, const Limits&) {
    Reader read(params, "");
    const auto active = read.boolean("active");
    read.done();
    if (!active) bad_params("/active", "Give true to begin a recording and false to end it.");
    if (*active) {
        if (auto errors = session.record(); !errors.empty()) throw from_diagnostics(std::move(errors));
        return {{"active", JsonValue{true}}};
    }
    const auto recording = session.stop_recording();
    if (!recording) throw from_diagnostics(recording.diagnostics);
    // As text, so a client stores and sends back the very bytes, and the tools read them as a file.
    const auto saved = save_replay(*recording.value);
    if (!saved) throw from_diagnostics(saved.diagnostics);
    return {{"active", JsonValue{false}},
            {"steps", number(recording.value->steps.size())},
            {"recording", text(*saved.value)}};
}

Object replay(agent::Session& session, const Object& params, const Limits&) {
    Reader read(params, "");
    const auto given = read.string("recording");
    read.done();
    if (!given) bad_params("/recording", "Give the recording ui.record returned.");
    const auto located = [](std::vector<Diagnostic> diagnostics) {
        for (auto& item : diagnostics) item.path = "/recording" + item.path;
        return from_diagnostics(std::move(diagnostics));
    };
    if (!session.records()) // Before reading the recording, which is not needed to refuse it.
        throw from_diagnostics(
            {{"recording_unavailable", Severity::error, "", "The host lets this session play nothing back.", {}}});
    const auto recording = load_replay(*given);
    if (!recording) throw located(recording.diagnostics);
    const auto played = session.replay(*recording.value);
    if (!played) throw located(played.diagnostics);
    Object result{{"steps", number(played.value->steps)},
                  {"generations", number(played.value->generations)},
                  {"viewport", size_json(played.value->viewport)}};
    if (played.value->image) result["image"] = image_json(*played.value->image);
    return result;
}

// What one ui.wait waits for, read from its params.
class Condition final {
public:
    Condition(const Object& params, const Limits& limits) {
        Reader read(params, "");
        const auto* entries = read.find("query");
        const auto matches = read.string("matches");
        from_ = read.integer("revision");
        options_.scope = read.string("within");
        const auto time = read.take<double>("timeout_ms", "a whole number");
        read.done();
        const auto most = static_cast<double>(limits.max_wait.count());
        if (time && (*time < 0 || *time > most || std::floor(*time) != *time))
            bad_params("/timeout_ms", "Expected a whole number of at most " + std::to_string(limits.max_wait.count()) +
                                          " milliseconds.");
        timeout = std::chrono::milliseconds(static_cast<std::int64_t>(time ? *time : std::min(30000., most)));
        if (bool(entries) == from_.has_value())
            bad_params("", "Wait for a query's entries or for changes since a revision.");
        if (from_) {
            if (matches) bad_params("/matches", "Only a query has matches.");
            return;
        }
        if (options_.scope) bad_params("/within", "Give within as part of the query.");
        const auto* object = std::get_if<Object>(&entries->value);
        if (!object) bad_params("/query", "Expected an object.");
        Reader filter(*object, "/query");
        query_ = filters(filter, "/query");
        if (matches && *matches != "some" && *matches != "none") bad_params("/matches", "Use some or none.");
        some_ = !matches || *matches == "some";
    }
    // The result once it is met.
    std::optional<Object> check(agent::Session& session) {
        if (!from_) {
            const auto found = session.query(query_);
            if (!found) {
                // An element that is not there yet, or no longer, contains nothing.
                const bool absent = query_.within && found.diagnostics.front().code == "target_not_found";
                if (!absent) throw from_diagnostics(found.diagnostics);
                if (some_) return std::nullopt;
                const auto revision = session.revision();
                return entries_json({revision.value.value(), {}});
            }
            if (found.value->entries.empty() == some_) return std::nullopt;
            return entries_json(*found.value);
        }
        if (!seen_) seen_ = from_;
        const auto changes = session.changes_since(*seen_, options_);
        if (!changes) throw from_diagnostics(changes.diagnostics);
        if (!changes.value->diff.empty()) return changes_json(*from_, *changes.value);
        // Nothing in scope differs, so comparing from here is the same, and no old revision needs keeping.
        seen_ = changes.value->to;
        return std::nullopt;
    }
    std::chrono::milliseconds timeout{};

private:
    agent::Query query_;
    bool some_ = true;
    std::optional<std::uint64_t> from_, seen_;
    SemanticDiffOptions options_;
};

Object wait(agent::Session&, const Object& params, const Limits& limits) {
    (void)Condition(params, limits);
    throw Error{refused,
                "wait_unavailable",
                "A wait is a message of its own, over a connection that can answer later",
                false,
                {},
                {}};
}

// The wait a ui.cancel ends, by the ID of its request.
JsonValue cancelled(const Object& params) {
    Reader read(params, "");
    const auto* request = read.find("request");
    read.done();
    if (!request ||
        !(std::holds_alternative<std::string>(request->value) || std::holds_alternative<double>(request->value)))
        bad_params("/request", "Give the id of the ui.wait to end.");
    return *request;
}
Object cancel(agent::Session&, const Object& params, const Limits&) {
    (void)cancelled(params);
    throw Error{refused,
                "wait_unavailable",
                "A wait is ended by a message of its own, over the connection that waits",
                false,
                {},
                {}};
}

constexpr Method methods[]{
    {"agent.capabilities", capabilities},
    {"ui.query", query},
    {"ui.schema", schema},
    {"ui.act", act},
    {"ui.diff", diff},
    {"ui.verify", verify},
    {"ui.capture", capture},
    {"ui.record", record},
    {"ui.replay", replay},
    {"ui.wait", wait},
    {"ui.cancel", cancel},
};

Object capabilities(agent::Session& session, const Object& params, const Limits& limits) {
    Reader(params, "").done();
    const auto& exposure = session.exposure();
    // Whether anything is exposed at least this far.
    const auto exposes = [&](agent::Access least) {
        const auto any = [&](const auto& named) {
            return std::any_of(named.begin(), named.end(), [&](const auto& item) { return item.second >= least; });
        };
        return exposure.access >= least || any(exposure.elements) || any(exposure.commands);
    };
    Array names, actions, operations;
    for (const auto& method : methods) names.push_back(text(method.name));
    for (const auto& action : agent::action_descriptors()) actions.push_back(text(action.name));
    for (const auto& operation : session.operations()) {
        const auto& schema = operation->input_schema;
        operations.push_back(JsonValue{
            Object{{"name", text(operation->name)},
                   {"title", text(operation->title.empty() ? operation->name : operation->title)},
                   {"description", text(operation->description)},
                   {"input_schema",
                    std::move(kumihimo::detail::parse_json(schema, schema.size(), schema.size()).value.value().root)},
                   {"reads", JsonValue{operation->reads}}}});
    }
    return {{"api_version", number(api_version)},
            {"methods", JsonValue{std::move(names)}},
            {"actions", JsonValue{std::move(actions)}},
            {"operations", JsonValue{std::move(operations)}}, // The host's own, which are methods too.
            {"ui", JsonValue{exposes(agent::Access::read)}},  // Whether the host exposes anything of the UI.
            // Whether the host lets this session act on anything; entries list what each accepts.
            {"operate", JsonValue{exposes(agent::Access::operate)}},
            {"capture", JsonValue{session.captures()}}, // Whether the host lets this session take pictures.
            {"record", JsonValue{session.records()}},   // And record and play back.
            {"limits", JsonValue{Object{{"message_bytes", number(limits.max_message_bytes)},
                                        {"response_bytes", number(limits.max_response_bytes)},
                                        {"batch", number(limits.max_batch)},
                                        {"waits", number(limits.max_waits)},
                                        {"wait_ms", number(static_cast<std::uint64_t>(limits.max_wait.count()))}}}}};
}

std::string response(const JsonValue& id, const char* member, JsonValue value) {
    std::string out;
    write(out, JsonValue{Object{{"jsonrpc", text("2.0")}, {"id", id}, {member, std::move(value)}}});
    return out;
}
std::string response(const Call& call, Object result) {
    if (call.format) return call.format->result(call, std::move(result));
    return response(call.id, "result", JsonValue{std::move(result)});
}
std::string response(const Call& call, const Error& error) {
    if (call.format) return call.format->error(call, error);
    return response(call.id, "error",
                    JsonValue{Object{{"code", JsonValue{static_cast<double>(error.code)}},
                                     {"message", text(error.message)},
                                     {"data", JsonValue{error_data(error)}}}});
}

Error failed() {
    return {internal_error, "internal_error", "The application failed while it ran the request", false, {}, {}};
}
Error oversized() {
    return {response_too_large,
            "response_too_large",
            "The response has more bytes than the host allows; ask for less",
            false,
            {},
            {}};
}

Call read_call(JsonValue& value) {
    Call call;
    const auto invalid = [&](std::string message) {
        call.error = Error{invalid_request, "invalid_request", std::move(message), false, {}, {}};
        call.notification = false;
        return call;
    };
    auto* object = std::get_if<Object>(&value.value);
    if (!object) return invalid("A request is an object");
    if (const auto id = object->find("id"); id != object->end()) {
        const auto* whole = std::get_if<double>(&id->second.value);
        if (whole ? std::abs(*whole) > max_exact || std::floor(*whole) != *whole
                  : !std::holds_alternative<std::string>(id->second.value) &&
                        !std::holds_alternative<std::nullptr_t>(id->second.value))
            return invalid("An id is a string, null or a whole number of at most 53 bits");
        call.id = id->second;
    } else
        call.notification = true;
    const auto version = object->find("jsonrpc");
    if (version == object->end() || version->second != JsonValue{std::string("2.0")})
        return invalid("A request has \"jsonrpc\": \"2.0\"");
    const auto method = object->find("method");
    if (method == object->end() || !std::holds_alternative<std::string>(method->second.value))
        return invalid("A request names its method in a string");
    call.method = std::get<std::string>(std::move(method->second.value));
    if (const auto params = object->find("params"); params != object->end()) {
        if (auto* named = std::get_if<Object>(&params->second.value))
            call.params = std::move(*named);
        else if (std::holds_alternative<Array>(params->second.value))
            call.error =
                Error{invalid_params, "invalid_params", "Params are given by name, in an object", false, {}, {}};
        else
            return invalid("Params are an object");
    }
    return call;
}

// Joins the responses of one message.
class Line final {
public:
    Line(bool batch, std::size_t limit) : batch_(batch), limit_(limit) {}
    bool fits(const std::string& response) const { return text_.size() + response.size() + 2 <= limit_; }
    void add(const std::string& response) {
        if (batch_) text_ += text_.empty() ? '[' : ',';
        text_ += response;
    }
    std::string finish() && {
        if (batch_ && !text_.empty()) text_ += ']';
        return std::move(text_);
    }

private:
    bool batch_;
    std::size_t limit_;
    std::string text_;
};
} // namespace

// Like write_json_value, but with every whole number as digits alone, since a client may read an ID or a count into an
// integer and the canonical form of the file formats writes 1000000 as 1e+06.
void write(std::string& out, const JsonValue& value) {
    if (const auto* items = std::get_if<Array>(&value.value)) {
        out += '[';
        for (std::size_t i = 0; i < items->size(); ++i) {
            if (i) out += ',';
            write(out, (*items)[i]);
        }
        out += ']';
    } else if (const auto* object = std::get_if<Object>(&value.value)) {
        out += '{';
        for (bool first = true; const auto& [name, member] : *object) {
            if (!std::exchange(first, false)) out += ',';
            out += kumihimo::detail::write_json_value(text(name)) + ':';
            write(out, member);
        }
        out += '}';
    } else if (const auto* amount = std::get_if<double>(&value.value);
               amount && std::abs(*amount) <= max_exact && std::floor(*amount) == *amount)
        out += std::to_string(static_cast<std::int64_t>(*amount));
    else
        out += kumihimo::detail::write_json_value(value);
}
Object error_data(const Error& error) {
    Object data{{"reason", text(error.reason)}, {"retryable", JsonValue{error.retryable}}};
    if (!error.diagnostics.empty()) data["diagnostics"] = diagnostics_json(error.diagnostics);
    if (error.revision) data["revision"] = revision_text(*error.revision);
    if (error.result) data["result"] = JsonValue{*error.result};
    return data;
}
namespace {
// Whether a reader takes the value as JSON, within the nesting that Kumihimo's own reads around it.
bool writable(const JsonValue& value, std::size_t depth = 4) {
    if (depth > max_json_depth) return false;
    if (const auto* amount = std::get_if<double>(&value.value)) return std::isfinite(*amount);
    if (const auto* string = std::get_if<std::string>(&value.value)) return kumihimo::detail::valid_utf8(*string);
    if (const auto* items = std::get_if<Array>(&value.value))
        return std::all_of(items->begin(), items->end(), [&](const auto& item) { return writable(item, depth + 1); });
    if (const auto* object = std::get_if<Object>(&value.value))
        return std::all_of(object->begin(), object->end(), [&](const auto& member) {
            return kumihimo::detail::valid_utf8(member.first) && writable(member.second, depth + 1);
        });
    return true;
}
Object run_operation(const agent::Operation& operation, const Object& arguments) {
    auto result = operation.run(arguments);
    if (!result) {
        auto error = from_diagnostics(std::move(result.diagnostics));
        // The host's codes are its own, whatever a request of the session means by them.
        error.code = refused;
        error.message = "The operation was refused";
        throw error;
    }
    JsonValue value{std::move(*result.value)};
    // The host's mistake, so it is told as an exception of its own is.
    if (!writable(value))
        throw std::runtime_error("The operation " + operation.name +
                                 " returned a number that is not finite, text that is not UTF-8 or values nested too "
                                 "deeply");
    auto& object = std::get<Object>(value.value);
    // A result has no place for a mark of ours, since every member of it is the host's.
    if (result.failed)
        throw Error{operation_failed, "operation_failed", "The operation ran and failed", false, {}, {},
                    std::move(object)};
    return std::move(object);
}
} // namespace

Object run_method(std::string_view name, agent::Session& session, const Object& params, const Limits& limits) {
    const auto method =
        std::find_if(std::begin(methods), std::end(methods), [&](const Method& item) { return item.name == name; });
    if (method != std::end(methods)) return method->run(session, params, limits);
    // Held here, since it may withdraw itself.
    if (const auto operation = session.operation(name)) return run_operation(*operation, params);
    throw Error{method_not_found, "method_not_found", "agent.capabilities lists the methods", false, {}, {}};
}

Message JsonRpc::read(std::string_view line, const Limits& limits) {
    auto message = parse(line, limits);
    if (message.batch) return message;
    auto& call = message.calls.front();
    if (call.error || call.notification || call.method != "ui.cancel") return message;
    try {
        message.ends = cancelled(call.params);
        message.ready = response(call, Object{});
    } catch (const Error& error) {
        call.error = error;
    }
    return message;
}
Message JsonRpc::refused(Error error) {
    Message message;
    message.calls.emplace_back().error = std::move(error);
    return message;
}

Error too_large(const Limits& limits) {
    return {message_too_large,
            "message_too_large",
            "A message has at most " + std::to_string(limits.max_message_bytes) + " bytes",
            false,
            {},
            {}};
}
Error timed_out() {
    return {not_run, "timed_out", "The host did not take the request in time; it did not run", true, {}, {}};
}
Error busy() { return {not_run, "busy", "Too many requests wait for the host; the request did not run", true, {}, {}}; }
Error closed() { return {not_run, "closed", "The host closed the session; the request did not run", false, {}, {}}; }

Message parse(std::string_view source, const Limits& limits) {
    const auto refuse_all = [](Error error) { return JsonRpc().refused(std::move(error)); };
    if (source.size() > limits.max_message_bytes) return refuse_all(too_large(limits));
    auto json = kumihimo::detail::parse_json(source, limits.max_message_bytes, max_json_values);
    if (!json) {
        // The parser's own code and offset, without the text around it.
        Error error{parse_error, "parse_error", "The message is not JSON this server reads", false, {}, {}};
        for (const auto& item : json.diagnostics)
            error.diagnostics.push_back(
                {item.code, Severity::error, "", "At byte " + std::to_string(item.byte_offset.value_or(0)) + ".", {}});
        return refuse_all(std::move(error));
    }
    Message message;
    if (auto* batch = std::get_if<Array>(&json.value->root.value)) {
        if (batch->empty())
            return refuse_all(
                {invalid_request, "invalid_request", "A batch holds at least one request", false, {}, {}});
        if (batch->size() > limits.max_batch)
            return refuse_all({invalid_request,
                               "batch_too_large",
                               "A batch holds at most " + std::to_string(limits.max_batch) + " requests",
                               false,
                               {},
                               {}});
        message.batch = true;
        for (auto& item : *batch) message.calls.push_back(read_call(item));
    } else
        message.calls.push_back(read_call(json.value->root));
    return message;
}

Reply answer(agent::Session& session, const Message& message, const Limits& limits) {
    Reply reply;
    Line line(message.batch, limits.max_response_bytes);
    for (const auto& call : message.calls) {
        // Nothing could report what a notification did, and none of the methods is only a notice, so it does nothing.
        if (call.notification) continue;
        std::string text_of_response;
        Object result;
        try {
            if (call.error) throw *call.error;
            result = run_method(call.method, session, call.params, limits);
            if (call.shape) result = call.shape(std::move(result));
            text_of_response = response(call, result);
        } catch (const Error& error) {
            text_of_response = response(call, error);
        } catch (...) {
            if (!reply.thrown) reply.thrown = std::current_exception();
            text_of_response = response(call, failed());
        }
        if (!line.fits(text_of_response)) {
            if (call.method == "ui.act" && result.contains("status")) {
                // It ran, so its outcome is told, without the parts that can be long.
                result.erase("commands");
                result.erase("diagnostics");
                result["truncated"] = JsonValue{true};
                text_of_response = response(call, std::move(result));
            } else if (const auto operation = call.error ? nullptr : session.operation(call.method);
                       operation && !operation->reads) {
                auto error = oversized();
                error.message = "The operation ran, but its response has more bytes than the host allows";
                text_of_response = response(call, error);
            } else
                text_of_response = response(call, oversized());
        }
        line.add(text_of_response);
    }
    reply.text = std::move(line).finish();
    return reply;
}

std::optional<Wait> read_wait(const Message& message, const Limits& limits) {
    if (message.batch || message.calls.size() != 1) return std::nullopt;
    const auto& call = message.calls.front();
    if (call.error || call.notification || call.method != "ui.wait") return std::nullopt;
    std::shared_ptr<Condition> condition;
    try {
        condition = std::make_shared<Condition>(call.params, limits);
    } catch (const Error&) {
        return std::nullopt;
    }
    Wait wait;
    wait.timeout = condition->timeout;
    wait.timed_out = response(call, Object{{"met", JsonValue{false}}});
    wait.check = [condition, call, limits](agent::Session& session) -> std::optional<Reply> {
        Reply reply;
        try {
            auto result = condition->check(session);
            if (!result) return std::nullopt;
            result->emplace("met", JsonValue{true});
            reply.text = response(call, std::move(*result));
            if (reply.text.size() > limits.max_response_bytes) throw oversized();
        } catch (const Error& error) {
            reply.text = response(call, error);
        } catch (...) {
            reply.thrown = std::current_exception();
            reply.text = response(call, failed());
        }
        return reply;
    };
    return wait;
}

std::string refuse(const Message& message, const Error& error) {
    Line line(message.batch, 0);
    for (const auto& call : message.calls)
        if (!call.notification) line.add(response(call, call.error ? *call.error : error));
    return std::move(line).finish();
}

} // namespace kumihimo::agent_rpc::detail
