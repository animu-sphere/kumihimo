#pragma once

// Development-only hot reload for the example hosts, the menu and the game UI: observations of its shader sources and view, and the shader build it
// starts. kumihimo::VulkanShaderReloader replaces the artifacts that build writes; reading and publishing a view
// stay in the host, which decides when a frame may change.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace shader_reload {

using Clock = std::chrono::steady_clock;

// What a poll can see of a file without reading it: whether it exists, its write time and its size.
struct Stamp {
    bool exists = false;
    std::filesystem::file_time_type time{};
    std::uintmax_t size = 0;
    bool operator==(const Stamp&) const = default;
};
inline Stamp stamp(const std::filesystem::path& path) {
    std::error_code error;
    Stamp result;
    result.time = std::filesystem::last_write_time(path, error);
    if (error) return {};
    result.size = std::filesystem::file_size(path, error);
    if (error) return {};
    result.exists = true;
    return result;
}

// The whole file, or no value when it cannot be opened or read.
inline std::optional<std::string> read(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return std::nullopt;
    std::string bytes{std::istreambuf_iterator<char>(file), {}};
    if (file.bad()) return std::nullopt;
    return bytes;
}

// Observed stamps of a set of files. A change is reported only after the set has looked the same for `settle`, so
// that a reader does not take files while a writer is still between two of them.
class Settling {
public:
    explicit Settling(Clock::duration settle) : settle_(settle) {}
    // Starts from `current` as already handled.
    void reset(std::map<std::filesystem::path, Stamp> current) {
        handled_ = current;
        seen_ = std::move(current);
        pending_ = false;
    }
    // True once when `current` differs from the last handled set and has not changed for the settle interval.
    bool settled(std::map<std::filesystem::path, Stamp> current, Clock::time_point now) {
        if (current != seen_) {
            seen_ = std::move(current);
            seen_at_ = now;
            pending_ = seen_ != handled_;
            return false;
        }
        if (!pending_ || now - seen_at_ < settle_) return false;
        handled_ = seen_;
        pending_ = false;
        return true;
    }

private:
    Clock::duration settle_;
    std::map<std::filesystem::path, Stamp> handled_, seen_;
    Clock::time_point seen_at_{};
    bool pending_ = false;
};

// A fixed list of files, such as the menu's view.
class FileSet {
public:
    FileSet(std::vector<std::filesystem::path> files, Clock::duration settle)
        : files_(std::move(files)), settling_(settle) {
        settling_.reset(stamps());
    }
    const std::vector<std::filesystem::path>& files() const { return files_; }
    bool settled(Clock::time_point now) { return settling_.settled(stamps(), now); }

private:
    std::map<std::filesystem::path, Stamp> stamps() const {
        std::map<std::filesystem::path, Stamp> result;
        for (const auto& file : files_) result.emplace(file, stamp(file));
        return result;
    }
    std::vector<std::filesystem::path> files_;
    Settling settling_;
};

// Files whose names end with one of the given suffixes, such as ".slang" or ".editor.json", directly inside each
// directory, including ones added or removed later.
class DirectoryWatch {
public:
    DirectoryWatch(std::vector<std::filesystem::path> directories, std::vector<std::string> suffixes,
                   Clock::duration settle)
        : directories_(std::move(directories)), suffixes_(std::move(suffixes)), settling_(settle) {
        settling_.reset(stamps());
    }
    bool settled(Clock::time_point now) { return settling_.settled(stamps(), now); }

private:
    std::map<std::filesystem::path, Stamp> stamps() const {
        std::map<std::filesystem::path, Stamp> result;
        for (const auto& directory : directories_) {
            std::error_code error;
            for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end;
                 it.increment(error)) {
                const auto name = it->path().filename().string();
                if (std::any_of(suffixes_.begin(), suffixes_.end(),
                                [&](const std::string& suffix) { return name.ends_with(suffix); }))
                    result.emplace(it->path(), stamp(it->path()));
            }
        }
        return result;
    }
    std::vector<std::filesystem::path> directories_;
    std::vector<std::string> suffixes_;
    Settling settling_;
};

// One build process at a time, writing to the host's console. A host that exits while it runs leaves it to finish.
class Build {
public:
    Build() = default;
    Build(const Build&) = delete;
    Build& operator=(const Build&) = delete;
    ~Build() { close(); }
    bool running() const { return process_ != nullptr; }
    // Starts `command_line`; false when the process could not be created.
    bool start(std::wstring command_line) {
        if (running()) return false;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION created{};
        if (!CreateProcessW(nullptr, command_line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup,
                            &created))
            return false;
        CloseHandle(created.hThread);
        process_ = created.hProcess;
        return true;
    }
    // The exit code once the process has ended, otherwise no value.
    std::optional<DWORD> finished() {
        if (!running() || WaitForSingleObject(process_, 0) != WAIT_OBJECT_0) return std::nullopt;
        DWORD code = 1;
        GetExitCodeProcess(process_, &code);
        close();
        return code;
    }

private:
    void close() {
        if (process_) CloseHandle(process_);
        process_ = nullptr;
    }
    HANDLE process_ = nullptr;
};

// Rebuilds one CMake target, a host's shaders alone, whenever a shader source or editor metadata file in the watched
// directories is saved.
class SourceBuild {
public:
    struct Tree {
        std::filesystem::path cmake, directory;
        std::string configuration;
    };
    SourceBuild(std::vector<std::filesystem::path> directories, const Tree& tree, std::string target,
                Clock::duration settle)
        : sources_(std::move(directories), {".slang", ".editor.json"}, settle), target_(std::move(target)),
          command_(L'"' + tree.cmake.wstring() + L"\" --build \"" + tree.directory.wstring() + L"\" --config " +
                   std::filesystem::path(tree.configuration).wstring() + L" --target " +
                   std::filesystem::path(target_).wstring()) {}
    // While it runs, the build may be writing the artifacts.
    bool running() const { return build_.running(); }
    // Call every so often. A change during a build starts one more after it.
    void poll(Clock::time_point now) {
        if (const auto code = build_.finished()) {
            std::cout << (*code ? "Shader build failed; the current shaders stay.\n" : "Shader build finished.\n");
            if (std::exchange(again_, false)) start();
        }
        if (!sources_.settled(now)) return;
        if (running())
            again_ = true;
        else
            start();
    }

private:
    void start() {
        std::cout << "Shader sources changed; building " << target_ << ".\n";
        if (!build_.start(command_)) std::cerr << "Cannot start the shader build (" << GetLastError() << ").\n";
    }
    DirectoryWatch sources_;
    Build build_;
    std::string target_;
    std::wstring command_;
    bool again_ = false; // Sources changed while the build ran.
};

} // namespace shader_reload
