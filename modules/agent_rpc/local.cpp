#include <kumihimo/agent_rpc/local.hpp>
#include "channel.hpp"
#include <algorithm>
#include <stdexcept>
#include <thread>
#include <utility>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#ifdef _MSC_VER
#pragma comment(lib, "advapi32.lib")
#endif
#else
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace kumihimo::agent_rpc {
namespace {
struct Failure {
    std::string code;
    std::string message;
};
[[noreturn]] void fail(std::string message) { throw Failure{"listen_failed", std::move(message)}; }
[[noreturn]] void taken() { throw Failure{"address_in_use", "Another process listens at this name."}; }

#ifdef _WIN32
class Handle final {
public:
    explicit Handle(HANDLE handle = nullptr) : handle_(handle == INVALID_HANDLE_VALUE ? nullptr : handle) {}
    ~Handle() {
        if (handle_) CloseHandle(handle_);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HANDLE get() const { return handle_; }
    HANDLE* out() { return &handle_; }

private:
    HANDLE handle_;
};

class ThisUser final {
public:
    ThisUser() {
        Handle token;
        DWORD size = 0;
        known_ = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, token.out()) &&
                 GetTokenInformation(token.get(), TokenUser, buffer_, sizeof(buffer_), &size);
    }
    PSID sid() { return known_ ? reinterpret_cast<TOKEN_USER*>(buffer_)->User.Sid : nullptr; }

private:
    alignas(TOKEN_USER) char buffer_[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    bool known_ = false;
};

// Full access for this process's user and nobody else.
class OnlyThisUser final {
public:
    OnlyThisUser() {
        ThisUser user;
        LPWSTR sid = nullptr;
        if (!user.sid() || !ConvertSidToStringSidW(user.sid(), &sid)) fail("Cannot read this user's identity.");
        const auto list = L"D:P(A;;GA;;;" + std::wstring(sid) + L")";
        LocalFree(sid);
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(list.c_str(), SDDL_REVISION_1, &descriptor_, nullptr))
            fail("Cannot restrict the pipe to this user.");
        attributes_ = {sizeof(attributes_), descriptor_, FALSE};
    }
    ~OnlyThisUser() { LocalFree(descriptor_); }
    OnlyThisUser(const OnlyThisUser&) = delete;
    OnlyThisUser& operator=(const OnlyThisUser&) = delete;
    SECURITY_ATTRIBUTES* get() { return &attributes_; }

private:
    PSECURITY_DESCRIPTOR descriptor_ = nullptr;
    SECURITY_ATTRIBUTES attributes_{};
};

// Either end of a pipe. Every wait also ends when stopped.
class Connection : public detail::LocalConnection {
public:
    explicit Connection(HANDLE pipe)
        : pipe_(pipe), stopped_(CreateEventW(nullptr, TRUE, FALSE, nullptr)),
          read_(CreateEventW(nullptr, TRUE, FALSE, nullptr)), written_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
        if (!stopped_.get() || !read_.get() || !written_.get()) fail("Cannot create an event.");
    }
    void stop() override { SetEvent(stopped_.get()); }

    std::size_t read(char* data, std::size_t size) override {
        OVERLAPPED work{};
        work.hEvent = read_.get();
        DWORD count = 0;
        if (!ReadFile(pipe_.get(), data, static_cast<DWORD>(size), nullptr, &work) &&
            GetLastError() != ERROR_IO_PENDING)
            return 0;
        return finish(work, count) ? count : 0;
    }
    bool write(std::string_view text) override {
        while (!text.empty()) {
            OVERLAPPED work{};
            work.hEvent = written_.get();
            const auto part = static_cast<DWORD>(std::min<std::size_t>(text.size(), std::size_t(1) << 20));
            DWORD count = 0;
            if (!WriteFile(pipe_.get(), text.data(), part, nullptr, &work) && GetLastError() != ERROR_IO_PENDING)
                return false;
            if (!finish(work, count) || !count) return false;
            text.remove_prefix(count);
        }
        return true;
    }

protected:
    bool finish(OVERLAPPED& work, DWORD& count) {
        const HANDLE events[]{stopped_.get(), work.hEvent};
        const bool stop = WaitForMultipleObjects(2, events, FALSE, INFINITE) == WAIT_OBJECT_0;
        if (stop) CancelIoEx(pipe_.get(), &work);
        // The operation no longer uses its buffer once this returns.
        return GetOverlappedResult(pipe_.get(), &work, &count, TRUE) && !stop;
    }
    Handle pipe_, stopped_, read_, written_;
};

// The one instance of the pipe, which keeps the name between connections.
class Endpoint final : public Connection {
public:
    explicit Endpoint(const std::string& address) : Connection(create(address)) {}
    bool accept() {
        for (;;) {
            OVERLAPPED work{};
            work.hEvent = read_.get();
            if (ConnectNamedPipe(pipe_.get(), &work)) return true;
            const auto error = GetLastError();
            if (error == ERROR_PIPE_CONNECTED) return true;
            DWORD count = 0;
            if (error == ERROR_IO_PENDING && finish(work, count)) return true;
            // A client that left at once, or a failure that may pass.
            DisconnectNamedPipe(pipe_.get());
            if (WaitForSingleObject(stopped_.get(), error == ERROR_NO_DATA ? 0 : 100) == WAIT_OBJECT_0) return false;
        }
    }
    // Drops what the client did not read yet.
    void disconnect() { DisconnectNamedPipe(pipe_.get()); }

private:
    static HANDLE create(const std::string& address) {
        OnlyThisUser user;
        const auto pipe = CreateNamedPipeW(std::wstring(address.begin(), address.end()).c_str(),
                                           PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                           PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                                           1, 65536, 65536, 0, user.get());
        if (pipe != INVALID_HANDLE_VALUE) return pipe;
        const auto error = GetLastError();
        if (error == ERROR_ACCESS_DENIED || error == ERROR_PIPE_BUSY) taken();
        fail("Cannot create the pipe: system error " + std::to_string(error) + ".");
    }
};
#else
class File final {
public:
    explicit File(int file = -1) : file_(file) {
        if (file_ >= 0) fcntl(file_, F_SETFD, FD_CLOEXEC);
    }
    ~File() { reset(); }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    int get() const { return file_; }
    void reset(int file = -1) {
        if (file_ >= 0) ::close(file_);
        file_ = file;
        if (file_ >= 0) fcntl(file_, F_SETFD, FD_CLOEXEC);
    }

private:
    int file_;
};

bool same_user(int connection) {
#ifdef __linux__
    ucred peer{};
    socklen_t size = sizeof(peer);
    return getsockopt(connection, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 && peer.uid == geteuid();
#else
    uid_t user = 0;
    gid_t group = 0;
    return getpeereid(connection, &user, &group) == 0 && user == geteuid();
#endif
}

// Either end of a socket. Every wait also ends when stopped.
class Connection : public detail::LocalConnection {
public:
    explicit Connection(int file = -1) {
        use(file);
        int pipe[2];
        if (::pipe(pipe) != 0) fail("Cannot create a pipe.");
        stopped_.reset(pipe[0]);
        stop_.reset(pipe[1]);
    }
    void stop() override {
        const char byte = 0;
        while (::write(stop_.get(), &byte, 1) < 0 && errno == EINTR) {
        }
    }
    int file() const { return connection_.get(); }

    std::size_t read(char* data, std::size_t size) override {
        while (ready(connection_.get(), POLLIN)) {
            const auto count = recv(connection_.get(), data, size, 0);
            if (count >= 0) return static_cast<std::size_t>(count);
            if (errno != EINTR && errno != EAGAIN) break;
        }
        return 0;
    }
    bool write(std::string_view text) override {
#ifdef MSG_NOSIGNAL
        constexpr int flags = MSG_NOSIGNAL;
#else
        constexpr int flags = 0;
#endif
        while (!text.empty()) {
            if (!ready(connection_.get(), POLLOUT)) return false;
            const auto count = send(connection_.get(), text.data(), text.size(), flags);
            if (count >= 0)
                text.remove_prefix(static_cast<std::size_t>(count));
            else if (errno != EINTR && errno != EAGAIN)
                return false;
        }
        return true;
    }

protected:
    void use(int file) {
        connection_.reset(file);
        if (file < 0) return;
        fcntl(file, F_SETFL, O_NONBLOCK);
#ifdef SO_NOSIGPIPE
        const int on = 1;
        setsockopt(file, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
    }
    // Waits until the file can be used; false once stopped.
    bool ready(int file, short events) {
        pollfd waiting[]{{stopped_.get(), POLLIN, 0}, {file, events, 0}};
        while (poll(waiting, 2, -1) < 0)
            if (errno != EINTR) return false;
        return waiting[0].revents == 0;
    }
    File stopped_, stop_, connection_;
};

// A socket in a directory only this user can enter.
class Endpoint final : public Connection {
public:
    explicit Endpoint(const std::string& address) : address_(address) {
        sockaddr_un name{};
        if (address.size() >= sizeof(name.sun_path)) fail("The socket's path is too long.");
        const auto directory = address.substr(0, address.rfind('/'));
        if (mkdir(directory.c_str(), 0700) != 0 && errno != EEXIST) fail("Cannot create the socket's directory.");
        struct stat found{};
        if (lstat(directory.c_str(), &found) != 0 || !S_ISDIR(found.st_mode) || found.st_uid != geteuid() ||
            (found.st_mode & 077) != 0)
            fail("The socket's directory must belong to this user alone.");
        // A socket stays behind when its process is killed. Whoever holds the lock may replace it.
        lock_.reset(open((address + ".lock").c_str(), O_CREAT | O_RDWR | O_NOFOLLOW, 0600));
        if (lock_.get() < 0) fail("Cannot create the socket's lock.");
        if (flock(lock_.get(), LOCK_EX | LOCK_NB) != 0) taken();
        name.sun_family = AF_UNIX;
        address.copy(name.sun_path, address.size());
        listener_.reset(socket(AF_UNIX, SOCK_STREAM, 0));
        unlink(address.c_str());
        if (listener_.get() < 0 || bind(listener_.get(), reinterpret_cast<sockaddr*>(&name), sizeof(name)) != 0)
            fail("Cannot create the socket.");
        if (chmod(address.c_str(), 0600) != 0 || ::listen(listener_.get(), 8) != 0) {
            unlink(address.c_str());
            fail("Cannot listen at the socket.");
        }
    }
    ~Endpoint() override { unlink(address_.c_str()); }
    bool accept() {
        while (ready(listener_.get(), POLLIN)) {
            use(::accept(listener_.get(), nullptr, nullptr));
            if (connection_.get() < 0) {
                // A client that left at once, or a failure that may pass, such as too many open files.
                pollfd stopped{stopped_.get(), POLLIN, 0};
                if (errno != EINTR && errno != ECONNABORTED && poll(&stopped, 1, 100) > 0) return false;
                continue;
            }
            if (same_user(connection_.get())) return true;
        }
        return false;
    }
    void disconnect() { connection_.reset(); }

private:
    std::string address_;
    File lock_, listener_;
};
#endif
// Empty when the system has no resources for it.
template<class File> std::unique_ptr<Connection> attach(File file) {
    try {
        return std::make_unique<Connection>(file);
    } catch (const Failure&) {
        return nullptr;
    }
}
} // namespace

Result<std::string> local_address(std::string_view name) {
    const auto allowed = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
               c == '.';
    };
    if (name.empty() || name.size() > 64 || name.front() == '.' || !std::all_of(name.begin(), name.end(), allowed))
        return {std::nullopt,
                {{"invalid_name",
                  Severity::error,
                  {},
                  "Use 1 to 64 letters, digits, '_', '-' and '.', not starting with '.'.",
                  {}}}};
#ifdef _WIN32
    return {"\\\\.\\pipe\\kumihimo." + std::string(name), {}};
#else
    const auto* runtime = std::getenv("XDG_RUNTIME_DIR");
    const auto directory =
        runtime && *runtime == '/' ? std::string(runtime) : "/tmp/kumihimo-" + std::to_string(geteuid());
    return {directory + "/kumihimo." + std::string(name) + ".sock", {}};
#endif
}

std::unique_ptr<detail::LocalConnection> detail::connect(const std::string& address, bool& busy) {
    busy = false;
#ifdef _WIN32
    // The server may learn who connects but not act as this user.
    const auto pipe =
        CreateFileW(std::wstring(address.begin(), address.end()).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                    OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) {
        busy = GetLastError() == ERROR_PIPE_BUSY;
        return nullptr;
    }
    auto connection = attach(pipe);
    if (!connection) return nullptr;
    // Any user can create a pipe of any name. What an administrator's process creates can belong to their group.
    ThisUser user;
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const bool read = GetSecurityInfo(pipe, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner, nullptr, nullptr,
                                      nullptr, &descriptor) == ERROR_SUCCESS;
    const bool ours = read && owner && user.sid() &&
                      (EqualSid(owner, user.sid()) || IsWellKnownSid(owner, WinBuiltinAdministratorsSid));
    LocalFree(descriptor);
    if (!ours) return nullptr;
#else
    sockaddr_un name{};
    if (address.size() >= sizeof(name.sun_path)) return nullptr;
    name.sun_family = AF_UNIX;
    address.copy(name.sun_path, address.size());
    auto connection = attach(socket(AF_UNIX, SOCK_STREAM, 0));
    const int file = connection ? connection->file() : -1;
    if (file < 0) return nullptr;
    if (::connect(file, reinterpret_cast<const sockaddr*>(&name), sizeof(name)) != 0) {
        busy = errno == EAGAIN; // As many clients wait as the server lets.
        return nullptr;
    }
    if (!same_user(file)) return nullptr;
#endif
    return connection;
}

struct LocalServer::State {
    explicit State(std::string at) : address(std::move(at)), endpoint(address) {}
    std::string address;
    Endpoint endpoint;
    std::jthread thread; // Last, so it ends before what it uses.
};

LocalServer::LocalServer(std::unique_ptr<State> state) : state_(std::move(state)) {}
LocalServer::~LocalServer() = default;
const std::string& LocalServer::address() const noexcept { return state_->address; }

Result<std::unique_ptr<LocalServer>> LocalServer::listen(agent::RequestQueue& queue, std::string_view name,
                                                         const Limits& limits) {
    using Made = Result<std::unique_ptr<LocalServer>>;
    auto address = local_address(name);
    if (!address) return {std::nullopt, std::move(address.diagnostics)};
    try {
        auto state = std::make_unique<State>(std::move(*address.value));
        state->thread = std::jthread([&queue, &endpoint = state->endpoint, limits](std::stop_token stop) {
            const std::stop_callback stopping(stop, [&] { endpoint.stop(); });
            while (!stop.stop_requested() && endpoint.accept()) {
                detail::JsonRpc protocol;
                detail::serve(queue, endpoint, protocol, limits, stop);
                endpoint.disconnect();
            }
        });
        return Made{std::unique_ptr<LocalServer>(new LocalServer(std::move(state))), {}};
    } catch (const Failure& failure) {
        return {std::nullopt, {{failure.code, Severity::error, {}, failure.message, {}}}};
    }
}

} // namespace kumihimo::agent_rpc
