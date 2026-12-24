#include <kumihimo/agent_rpc/local.hpp>
#include "local_client.hpp"
#include <atomic>
#include <iostream>
#ifdef _WIN32
#include <aclapi.h>
#else
#include <sys/stat.h>
#endif

using namespace kumihimo;
using agent_rpc::LocalServer;
using kumihimo::test::check;
using kumihimo::test::has;
using kumihimo::test::LocalClient;
using Clock = std::chrono::steady_clock;

namespace {
template<class T> T take(Result<T> result) {
    if (!result) throw std::runtime_error(result.diagnostics.front().code + ": " + result.diagnostics.front().message);
    return std::move(*result.value);
}
// A name no other run of this test has.
std::string name(std::string_view suffix) {
#ifdef _WIN32
    const auto process = GetCurrentProcessId();
#else
    const auto process = getpid();
#endif
    return "test-" + std::to_string(process) + "." + std::string(suffix);
}

struct Host {
    PlaceholderTextShaper text;
    authoring::Runtime app{{.viewport = {200, 100}, .text = &text}};
    Signal<bool> enabled = app.state("enabled", false);
    agent::Session session{app, {.exposure = {.access = agent::Access::operate}}};
    Host() {
        take(app.mount([this] {
            return authoring::Column({authoring::Checkbox("Enabled", authoring::bind(enabled)).id("enabled")});
        }));
    }
    // Drains on this thread, as a host does, while the client works on another.
    void serve(agent::RequestQueue& queue, const std::function<void()>& client) {
        std::atomic<bool> done = false;
        std::exception_ptr failure;
        std::jthread other([&] {
            try {
                client();
            } catch (...) {
                failure = std::current_exception();
            }
            done = true;
        });
        while (!done) {
            (void)queue.drain(session);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        other.join();
        if (failure) std::rethrow_exception(failure);
    }
};

constexpr std::string_view toggle =
    R"({"jsonrpc":"2.0","id":2,"method":"ui.act","params":{"target":{"id":"enabled"},"action":"activate"}})";
constexpr std::string_view query = R"({"jsonrpc":"2.0","id":1,"method":"ui.query"})";
bool holds(const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; }

void names() {
    for (const auto wrong : {"", ".hidden", "a/b", "a\\b", "a b", "caf\xc3\xa9"})
        check(has(agent_rpc::local_address(wrong).diagnostics, "invalid_name", ""), "A bad name must be refused");
    check(!agent_rpc::local_address(std::string(65, 'a')) && agent_rpc::local_address(std::string(64, 'a')),
          "A name has at most 64 characters");
    agent::RequestQueue queue;
    check(has(LocalServer::listen(queue, "a/b").diagnostics, "invalid_name", ""), "A server must check its name");
    auto first = take(LocalServer::listen(queue, name("taken")));
    check(has(LocalServer::listen(queue, name("taken")).diagnostics, "address_in_use", ""),
          "A name in use must be refused");
    const auto other = take(LocalServer::listen(queue, name("other")));
    check(first->address() != other->address() && first->address() == take(agent_rpc::local_address(name("taken"))),
          "Addresses differ");
    first.reset();
    first = take(LocalServer::listen(queue, name("taken"))); // The name is free once its server ends.
}

// A client loses its connection, in the middle of a message, and continues from the revision it had.
void reconnects() {
    Host host;
    agent::RequestQueue queue;
    const auto server = take(LocalServer::listen(queue, name("reconnect")));
    host.serve(queue, [&] {
        {
            LocalClient client(server->address());
            check(holds(client.ask(query), R"("revision":"1")"), "The first read differs");
            check(client.send(toggle.substr(0, 40)), "The server ended the connection");
        }
        {
            LocalClient client(server->address());
            check(holds(client.ask(toggle), R"("revision":"2")"), "The cut-off message must not run");
        }
        {
            LocalClient client(server->address());
            const auto diff = client.ask(R"({"jsonrpc":"2.0","id":3,"method":"ui.diff","params":{"revision":"1"}})");
            check(holds(diff, R"("to":"2")") && holds(diff, R"("id":"enabled")"),
                  "A new connection must continue from an earlier revision: " + diff);
        }
        // Clients that leave at once do not end the server.
        for (int i = 0; i < 20; ++i) LocalClient gone(server->address());
        LocalClient last(server->address());
        check(holds(last.ask(query), R"("revision":"2")"), "The server must outlive clients that leave at once");
    });
    check(host.enabled.read(), "The action must run once");
}

// A second client waits until the first one leaves.
void one_at_a_time() {
    Host host;
    agent::RequestQueue queue;
    const auto server = take(LocalServer::listen(queue, name("turns")));
    host.serve(queue, [&] {
        auto first = std::make_unique<LocalClient>(server->address());
        check(holds(first->ask(query), "result"), "The first client must be answered");
        std::atomic<bool> answered = false;
        std::jthread second([&] {
            LocalClient client(server->address());
            answered = holds(client.ask(query), "result");
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        check(!answered && holds(first->ask(query), "result"), "The second client must wait");
        first.reset();
        second.join();
        check(answered, "The second client must be served next");
    });
}

// Ending the server never waits for a client or for its own thread to drain the queue.
void ends() {
    Host host;
    const auto quick = [](const std::function<void()>& work) {
        const auto start = Clock::now();
        work();
        check(Clock::now() - start < std::chrono::seconds(3), "Ending the server waited");
    };
    agent::RequestQueue queue;
    auto server = take(LocalServer::listen(queue, name("ends")));
    quick([&] { server.reset(); }); // Nobody is connected.

    server = take(LocalServer::listen(queue, name("ends")));
    LocalClient idle(server->address());
    host.serve(queue, [&] { check(holds(idle.ask(query), "result"), "The client must be connected"); });
    quick([&] { server.reset(); });
    check(idle.line().empty(), "The client must see the end");

    server = take(LocalServer::listen(queue, name("ends")));
    LocalClient waiting(server->address());
    check(waiting.send(std::string(toggle) + "\n"), "The client must be connected");
    while (!queue.waiting()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    quick([&] { server.reset(); });
    check(queue.waiting() == 0 && !host.enabled.read(), "A message that did not start must be taken back");

    // A client that does not read its answers holds the server's thread and nothing else.
    server = take(LocalServer::listen(queue, name("ends")));
    {
        LocalClient deaf(server->address());
        host.serve(queue, [&] {
            std::jthread sender([&] {
                for (int i = 0; i < 300; ++i)
                    if (!deaf.send(R"({"jsonrpc":"2.0","id":1,"method":"ui.schema"})"
                                   "\n"))
                        return;
            });
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            quick([&] { server.reset(); });
        });
    }

    // A closed queue ends each connection, and the server stays until its host ends it.
    queue.close();
    server = take(LocalServer::listen(queue, name("ends")));
    LocalClient late(server->address());
    const auto answer = late.ask(query);
    check(answer.empty() || holds(answer, R"("reason":"closed")"), "A closed session must not answer");
}

void other_users() {
    agent::RequestQueue queue;
    const auto server = take(LocalServer::listen(queue, name("private")));
#ifdef _WIN32
    {
        // The pipe's access list names this process's user and nobody else.
        const auto pipe =
            CreateFileA(server->address().c_str(), READ_CONTROL | GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        check(pipe != INVALID_HANDLE_VALUE, "Cannot open the pipe");
        PACL list = nullptr;
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        const auto read = GetSecurityInfo(pipe, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &list,
                                          nullptr, &descriptor);
        CloseHandle(pipe);
        HANDLE token = nullptr;
        alignas(TOKEN_USER) char user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
        DWORD size = 0;
        check(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) &&
                  GetTokenInformation(token, TokenUser, user, sizeof(user), &size),
              "Cannot read this user's identity");
        CloseHandle(token);
        ACCESS_ALLOWED_ACE* entry = nullptr;
        check(read == ERROR_SUCCESS && list && list->AceCount == 1 &&
                  GetAce(list, 0, reinterpret_cast<void**>(&entry)) &&
                  entry->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
                  EqualSid(&entry->SidStart, reinterpret_cast<TOKEN_USER*>(user)->User.Sid),
              "The pipe must be open to this user alone");
        LocalFree(descriptor);
    }
    // A thread without this user's identity is refused.
    check(ImpersonateAnonymousToken(GetCurrentThread()) != FALSE, "Cannot take another identity");
    SetLastError(0);
    const bool reached = LocalClient::reachable(server->address());
    const auto error = GetLastError();
    RevertToSelf();
    check(!reached && error == ERROR_ACCESS_DENIED, "Another user must be refused");
#else
    struct stat socket{}, directory{};
    const auto& address = server->address();
    check(stat(address.c_str(), &socket) == 0 && (socket.st_mode & 0777) == 0600, "The socket must be private");
    check(stat(address.substr(0, address.rfind('/')).c_str(), &directory) == 0 && (directory.st_mode & 077) == 0,
          "The socket's directory must be private");
    // A socket left by a killed process does not keep the name.
    const auto left = take(agent_rpc::local_address(name("left")));
    sockaddr_un at{};
    at.sun_family = AF_UNIX;
    left.copy(at.sun_path, sizeof(at.sun_path) - 1);
    const int stale = ::socket(AF_UNIX, SOCK_STREAM, 0);
    check(bind(stale, reinterpret_cast<const sockaddr*>(&at), sizeof(at)) == 0, "Cannot leave a socket");
    ::close(stale);
    const auto again = take(LocalServer::listen(queue, name("left")));
    LocalClient client(again->address());
#endif
}
} // namespace

int main() {
    try {
        names();
        reconnects();
        one_at_a_time();
        ends();
        other_users();
        std::cout << "Agent local server tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
