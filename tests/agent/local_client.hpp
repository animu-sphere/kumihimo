#pragma once

// The client side of a local connection, written against the operating system alone, as another program's would be.
#include "../check.hpp"
#include <chrono>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace kumihimo::test {

class LocalClient final {
public:
    explicit LocalClient(const std::string& address) {
        // The server frees its one place soon after the previous client leaves.
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!open(address)) {
#ifdef _WIN32
            const auto error = std::to_string(GetLastError());
#else
            const auto error = std::to_string(errno);
#endif
            check(std::chrono::steady_clock::now() < until, "Cannot connect to " + address + ": system error " + error);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    ~LocalClient() { close(); }
    LocalClient(const LocalClient&) = delete;
    LocalClient& operator=(const LocalClient&) = delete;

    // False once the server has ended the connection.
    bool send(std::string_view text) {
#ifdef _WIN32
        DWORD count = 0;
        return WriteFile(file_, text.data(), static_cast<DWORD>(text.size()), &count, nullptr) && count == text.size();
#else
        while (!text.empty()) {
#ifdef MSG_NOSIGNAL
            const auto count = ::send(file_, text.data(), text.size(), MSG_NOSIGNAL);
#else
            const auto count = ::send(file_, text.data(), text.size(), 0);
#endif
            if (count <= 0) return false;
            text.remove_prefix(static_cast<std::size_t>(count));
        }
        return true;
#endif
    }
    // The next line without its end; empty once the server has ended the connection.
    std::string line() {
        for (;;) {
            if (const auto end = buffer_.find('\n'); end != std::string::npos) {
                auto result = buffer_.substr(0, end);
                buffer_.erase(0, end + 1);
                return result;
            }
            char data[4096];
#ifdef _WIN32
            DWORD count = 0;
            if (!ReadFile(file_, data, sizeof(data), &count, nullptr) || !count) return {};
#else
            const auto count = recv(file_, data, sizeof(data), 0);
            if (count <= 0) return {};
#endif
            buffer_.append(data, static_cast<std::size_t>(count));
        }
    }
    std::string ask(std::string_view message) { return send(std::string(message) + "\n") ? line() : std::string(); }

#ifdef _WIN32
    // Whether this thread's identity may read.
    static bool reachable(const std::string& address) {
        const auto file = CreateFileA(address.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;
        CloseHandle(file);
        return true;
    }
#endif

private:
#ifdef _WIN32
    bool open(const std::string& address) {
        file_ = CreateFileA(address.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        return file_ != INVALID_HANDLE_VALUE;
    }
    void close() {
        if (file_ != INVALID_HANDLE_VALUE) CloseHandle(std::exchange(file_, INVALID_HANDLE_VALUE));
    }
    HANDLE file_ = INVALID_HANDLE_VALUE;
#else
    bool open(const std::string& address) {
        sockaddr_un name{};
        name.sun_family = AF_UNIX;
        address.copy(name.sun_path, sizeof(name.sun_path) - 1);
        file_ = socket(AF_UNIX, SOCK_STREAM, 0);
        if (connect(file_, reinterpret_cast<const sockaddr*>(&name), sizeof(name)) == 0) return true;
        close();
        return false;
    }
    void close() {
        if (file_ >= 0) ::close(std::exchange(file_, -1));
    }
    int file_ = -1;
#endif
    std::string buffer_;
};

} // namespace kumihimo::test
