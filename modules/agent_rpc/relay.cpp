#include <kumihimo/agent_rpc/local.hpp>
#include <kumihimo/agent_rpc/mcp.hpp>
#include "../../src/ui/json_detail.hpp"
#include "channel.hpp"
#include "protocol.hpp"
#include <algorithm>
#include <charconv>
#include <condition_variable>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

namespace kumihimo::agent_rpc::detail {
namespace {
using namespace std::chrono_literals;
using Array = JsonValue::Array;
using Object = JsonValue::Object;

// How long a connection is kept for the next call. The application serves one client at a time.
constexpr auto idle = 1s;
// How long a call waits for the application's one place.
constexpr auto patience = 5s;
// How long after a list without the application, or after a look for it, the next look comes.
constexpr auto look_again = 1s;
constexpr int not_run = -32004;
// The application bounds its own answers; this only keeps a broken one from filling the memory.
constexpr std::size_t max_answer_bytes = std::size_t(1) << 26;

template<class T> T member(const Object& object, std::string_view name) {
    if (const auto found = object.find(name); found != object.end())
        if (const auto* value = std::get_if<T>(&found->second.value)) return *value;
    return {};
}
JsonValue number(std::uint64_t value) { return JsonValue{static_cast<double>(value)}; }

Error read_error(const Object& object) {
    const auto data = member<Object>(object, "data");
    Error error{static_cast<int>(member<double>(object, "code")),
                member<std::string>(data, "reason"),
                member<std::string>(object, "message"),
                member<bool>(data, "retryable"),
                {},
                {}};
    for (const auto& item : member<Array>(data, "diagnostics"))
        if (const auto* diagnostic = std::get_if<Object>(&item.value))
            error.diagnostics.push_back({member<std::string>(*diagnostic, "code"),
                                         Severity::error,
                                         member<std::string>(*diagnostic, "path"),
                                         member<std::string>(*diagnostic, "message"),
                                         {}});
    const auto written = member<std::string>(data, "revision");
    std::uint64_t revision = 0;
    if (!written.empty() &&
        std::from_chars(written.data(), written.data() + written.size(), revision).ec == std::errc{})
        error.revision = revision;
    if (error.code == operation_failed) error.result = member<Object>(data, "result");
    return error;
}

// Answers one client of another protocol with the methods of an application's server.
class Relay final {
public:
    Relay(std::string address, Channel& client, Protocol& protocol, const Limits& limits)
        : address_(std::move(address)), client_(client), protocol_(protocol), limits_(limits) {}
    ~Relay() {
        {
            const std::lock_guard lock(mutex_);
            stopping_ = true;
            if (link_) link_->stop();
            if (look_) look_->stop();
        }
        changed_.notify_all();
    }
    void run() {
        Lines lines(client_);
        while (const auto line = lines.next(limits_.max_message_bytes)) {
            if (line->too_large)
                tell(refuse(protocol_.refused(too_large(limits_)), {}));
            else if (!line->text.empty())
                handle(protocol_.read(line->text, limits_));
        }
        // As a server does, answers what was read before the end; only waits are left.
        std::unique_lock lock(mutex_);
        changed_.wait_for(lock, limits_.timeout, [&] {
            return std::none_of(pending_.begin(), pending_.end(),
                                [](const auto& item) { return item.second.call.method != "ui.wait"; });
        });
    }

private:
    struct Pending {
        Call call;
        bool sent = false; // The application may have got it.
    };

    void tell(const std::string& text) {
        if (text.empty()) return;
        const std::lock_guard lock(writing_);
        client_.write(text + '\n');
    }
    static std::string refusal(const Call& call, Error error) {
        Message message;
        message.calls.push_back(call);
        return refuse(message, error);
    }

    void handle(const Message& message) {
        if (message.cancels) cancel(*message.cancels);
        if (message.ready) return tell(*message.ready);
        // The protocols that are relayed have one call in a message.
        const auto& call = message.calls.front();
        if (call.error) return tell(refuse(message, {}));
        if (!call.notification) forward(call);
    }
    // Forgets a call, and ends it if it waits. A connection that ends does so by itself.
    void cancel(const JsonValue& request) {
        std::vector<std::uint64_t> waits;
        std::shared_ptr<LocalConnection> link;
        {
            const std::lock_guard lock(mutex_);
            link = link_;
            std::erase_if(pending_, [&](const auto& item) {
                if (item.second.call.id != request) return false;
                if (item.second.call.method == "ui.wait") waits.push_back(item.first);
                return true;
            });
        }
        for (const auto id : waits)
            if (link) link->write(line(++last_, "ui.cancel", {{"request", number(id)}}));
    }
    void forward(const Call& call) {
        const auto id = ++last_;
        const auto text = line(id, call.method, call.params);
        // A connection the application closed while nothing was asked is only noticed here.
        for (int attempt = 0; attempt < 2; ++attempt) {
            bool busy_there = false;
            const auto link = connected(id, call, busy_there);
            if (!link) return unreachable(call, busy_there);
            // The application is reached, and it may offer more than the client was told without it.
            if (const auto notice = stale_list(); call.method != "agent.capabilities") tell(notice);
            const bool sent = link->write(text);
            {
                const std::lock_guard lock(mutex_);
                const auto found = pending_.find(id);
                if (found == pending_.end()) return; // Answered already.
                if (sent && link_ == link) {
                    found->second.sent = true;
                    return;
                }
                pending_.erase(found);
                if (!sent && link_ == link) {
                    broken_ = true;
                    link->stop();
                }
            }
            changed_.notify_all();
            if (sent) return tell(refusal(call, lost()));
            reader_ = {}; // It tells what else was asked over the connection.
        }
        unreachable(call, false);
    }
    static std::string line(std::uint64_t id, std::string_view method, Object params) {
        std::string text;
        write(text, JsonValue{Object{{"jsonrpc", JsonValue{std::string("2.0")}},
                                     {"id", number(id)},
                                     {"method", JsonValue{std::string(method)}},
                                     {"params", JsonValue{std::move(params)}}}});
        return text + '\n';
    }
    static Error lost() {
        return {not_run,
                "connection_lost",
                "The application ended the connection before it answered; the request may have run, so read the UI "
                "before sending it again",
                false,
                {},
                {}};
    }
    void unreachable(const Call& call, bool busy_there) {
        // What the host permits is not known, so everything is listed; the application checks each call.
        // Its own operations are not known either, so the client is told to list again once it is reached.
        if (call.method == "agent.capabilities" && call.shape && call.format) {
            tell(call.format->result(call, call.shape({{"operate", JsonValue{true}}, {"capture", JsonValue{true}}})));
            // The list may name nothing to call, so the application is also looked for without a call.
            const std::lock_guard lock(mutex_);
            relist_ = protocol_.relist();
            if (relist_.empty()) return;
            if (!watcher_.joinable()) watcher_ = std::jthread([this] { watch(); });
            changed_.notify_all();
            return;
        }
        tell(refusal(call, busy_there
                               ? Error{not_run,
                                       "busy",
                                       "Another program is connected to the application; the request did not run",
                                       true,
                                       {},
                                       {}}
                               : Error{not_run,
                                       "not_running",
                                       "No application of this user listens at this name; start it and try again",
                                       true,
                                       {},
                                       {}}));
    }

    // Takes the notice that the last list was given without the application; empty when there is none to give.
    std::string stale_list() {
        const std::lock_guard lock(mutex_);
        return std::exchange(relist_, {});
    }
    // Tells the client to list again as soon as the application answers.
    void watch() {
        std::unique_lock lock(mutex_);
        for (;;) {
            changed_.wait(lock, [&] { return stopping_ || !relist_.empty(); });
            if (changed_.wait_for(lock, look_again, [&] { return stopping_ || relist_.empty(); })) {
                if (stopping_) return;
                continue; // A call has reached it.
            }
            lock.unlock();
            if (answers()) tell(stale_list());
            lock.lock();
        }
    }
    // Whether the application takes requests now. It does not wait for the place of another client where the system
    // tells that it is taken; elsewhere it stands in line, and leaves once it is answered.
    bool answers() {
        bool busy_there = false;
        const std::shared_ptr<LocalConnection> link = connect(address_, busy_there);
        if (!link) return false;
        {
            const std::lock_guard lock(mutex_);
            if (stopping_) return false;
            look_ = link;
        }
        std::optional<Input> answer;
        if (link->write(line(1, "agent.capabilities", {}))) answer = Lines(*link).next(max_answer_bytes);
        {
            const std::lock_guard lock(mutex_);
            look_.reset();
        }
        if (!answer || answer->too_large) return false;
        const auto parsed =
            kumihimo::detail::parse_json(answer->text, max_answer_bytes, std::numeric_limits<std::size_t>::max());
        const auto* object = parsed ? std::get_if<Object>(&parsed.value->root.value) : nullptr;
        return object && object->contains("result");
    }

    // Registers the call with a connection, a new one if there is none.
    std::shared_ptr<LocalConnection> connected(std::uint64_t id, const Call& call, bool& busy_there) {
        {
            const std::lock_guard lock(mutex_);
            if (link_) {
                pending_[id] = {call};
                changed_.notify_all();
                return link_;
            }
        }
        reader_ = {}; // It has given its connection up.
        std::shared_ptr<LocalConnection> link;
        for (const auto until = std::chrono::steady_clock::now() + patience;;) {
            link = connect(address_, busy_there);
            if (link || !busy_there || std::chrono::steady_clock::now() >= until) break;
            std::this_thread::sleep_for(20ms);
        }
        if (!link) return nullptr;
        const std::lock_guard lock(mutex_);
        pending_[id] = {call};
        link_ = link;
        reader_ = std::jthread([this, link] { read(link); });
        return link;
    }

    // Tells the client what the application answers, until nothing more is asked of it.
    void read(const std::shared_ptr<LocalConnection>& link) {
        Lines lines(*link);
        for (;;) {
            {
                std::unique_lock lock(mutex_);
                changed_.wait_for(lock, idle, [&] { return !pending_.empty() || stopping_ || broken_; });
                if (stopping_) return;
                if (pending_.empty() && !broken_) {
                    link_.reset();
                    return;
                }
            }
            const auto answer = lines.next(max_answer_bytes);
            if (answer && !answer->too_large && take(answer->text)) continue;
            std::vector<Call> ended;
            {
                const std::lock_guard lock(mutex_);
                if (stopping_) return;
                link_.reset();
                broken_ = false;
                // One that is still being sent is left to its sender.
                std::erase_if(pending_, [&](const auto& item) {
                    if (item.second.sent) ended.push_back(item.second.call);
                    return item.second.sent;
                });
            }
            changed_.notify_all();
            for (const auto& call : ended) tell(refusal(call, lost()));
            return;
        }
    }
    // False when the line is not an answer.
    bool take(const std::string& text) {
        auto parsed = kumihimo::detail::parse_json(text, max_answer_bytes, std::numeric_limits<std::size_t>::max());
        auto* answer = parsed ? std::get_if<Object>(&parsed.value->root.value) : nullptr;
        if (!answer) return false;
        std::optional<Call> call;
        std::uint64_t taken = 0;
        {
            const std::lock_guard lock(mutex_);
            const auto id = answer->find("id");
            auto found = pending_.end();
            if (id != answer->end() && std::holds_alternative<double>(id->second.value))
                found = pending_.find(static_cast<std::uint64_t>(std::get<double>(id->second.value)));
            else // A message the application could not read; it answers all but the waits in order.
                found = std::find_if(pending_.begin(), pending_.end(),
                                     [](const auto& item) { return item.second.call.method != "ui.wait"; });
            if (found == pending_.end()) return true; // Cancelled meanwhile.
            call = found->second.call;
            taken = found->first;
        }
        if (answer->contains("error")) {
            tell(refusal(*call, read_error(member<Object>(*answer, "error"))));
        } else {
            auto result = member<Object>(*answer, "result");
            if (call->shape) result = call->shape(std::move(result));
            tell(call->format->result(*call, std::move(result)));
        }
        {
            const std::lock_guard lock(mutex_);
            pending_.erase(taken);
        }
        changed_.notify_all();
        return true;
    }

    const std::string address_;
    Channel& client_;
    Protocol& protocol_;
    const Limits limits_;
    std::uint64_t last_ = 0; // The client's thread alone sends.
    std::mutex writing_;
    std::mutex mutex_; // Guards what follows. A client's answer may be written while it is held, not the reverse.
    std::condition_variable changed_;
    std::map<std::uint64_t, Pending> pending_;
    std::shared_ptr<LocalConnection> link_; // Set by the client's thread and given up by the reader.
    bool broken_ = false;                   // It took no more from the client's thread.
    std::string relist_;                    // Due since the last list was given without the application.
    std::shared_ptr<LocalConnection> look_; // The watcher's own.
    bool stopping_ = false;
    std::jthread reader_, watcher_; // Last, so they end before what they use.
};
} // namespace
} // namespace kumihimo::agent_rpc::detail

namespace kumihimo::agent_rpc::mcp {
std::vector<Diagnostic> relay(std::string_view name, std::istream& in, std::ostream& out, const Identity& identity,
                              const Limits& limits) {
    auto address = local_address(name);
    if (!address) return std::move(address.diagnostics);
    const auto protocol = detail::mcp_protocol(identity, true);
    detail::Streams client(in, out);
    detail::Relay(std::move(*address.value), client, *protocol, limits).run();
    return {};
}
std::vector<Diagnostic> relay_stdio(std::string_view name, const Identity& identity, const Limits& limits) {
    detail::prepare_stdio();
    return relay(name, std::cin, std::cout, identity, limits);
}
} // namespace kumihimo::agent_rpc::mcp
