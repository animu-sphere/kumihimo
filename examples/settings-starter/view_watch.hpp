#pragma once

#include <kumihimo/ui/document_reload.hpp>
#include <kumihimo/ui/runtime.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace settings_watch {
namespace ui = kumihimo::authoring;

// Watches the files of a `.kumihimo` view in one folder: the view's own file and every file it imports, directly or
// through another, as LoadedView::files() lists them. Core opens no file; this host adapter reads the folder, and
// the host decides what to do with what it loads. A change is offered once the watched files have stayed the same
// for the settle interval, so a save written in several steps is read once, and files whose bytes were already
// offered, accepted or not, are not offered again.
class ViewWatch {
public:
    using Clock = std::chrono::steady_clock;
    ViewWatch(std::filesystem::path folder, std::string entry, Clock::duration settle = std::chrono::milliseconds(300))
        : folder_(std::move(folder)), entry_(std::move(entry)), settle_(settle), watched_{entry_} {}

    // A file of the folder by its identity there, such as "field.kumihimo", or nothing when it cannot be read.
    std::optional<std::string> read(std::string_view file) const {
        std::ifstream stream(folder_ / std::filesystem::path(std::string(file)), std::ios::binary);
        if (!stream) return std::nullopt;
        std::ostringstream bytes;
        bytes << stream.rdbuf();
        return bytes.str();
    }
    ui::ViewSources sources() const {
        return [this](std::string_view file) { return read(file); };
    }
    // Loads the view now, as a host does at startup, and watches the files it reads.
    kumihimo::Result<ui::LoadedView> load() {
        auto source = read(entry_);
        if (!source)
            return {std::nullopt,
                    {{"view_watch", kumihimo::Severity::error, {}, "Cannot read " + (folder_ / entry_).string()}}};
        auto loaded = ui::Runtime::load_view(*source, entry_, sources());
        if (loaded)
            watched_ = std::set<std::string, std::less<>>(loaded.value->files().begin(), loaded.value->files().end());
        else
            // A file that stops the load is watched too, so saving its fix loads the view again.
            for (const auto& error : loaded.diagnostics)
                if (error.source && !error.source->location.file.empty()) watched_.insert(error.source->location.file);
        offered_ = contents();
        pending_.reset();
        return loaded;
    }
    // The view loaded again, or the diagnostics that rejected loading it, once the watched files changed and then
    // stayed the same for the settle interval at `now`; nothing otherwise.
    std::optional<kumihimo::Result<ui::LoadedView>> poll(Clock::time_point now) {
        auto current = contents();
        if (current == offered_) {
            pending_.reset();
            return std::nullopt;
        }
        if (!pending_ || *pending_ != current) {
            pending_ = std::move(current);
            seen_ = now;
            return std::nullopt;
        }
        if (now - seen_ < settle_) return std::nullopt;
        return load();
    }
    // Each diagnostic as compilers print it, `file(line,column): code: message`, located in the file it names.
    std::string describe(const std::vector<kumihimo::Diagnostic>& diagnostics) const {
        std::string text;
        for (const auto& error : diagnostics) {
            const auto file = error.source ? error.source->location.file : std::string();
            text += file.empty() ? entry_ : file;
            if (const auto source = file.empty() ? std::nullopt : read(file); source && error.byte_offset)
                if (const auto at = kumihimo::text_position(*source, *error.byte_offset))
                    text += "(" + std::to_string(at->line) + "," + std::to_string(at->column) + ")";
            text += std::string(error.severity == kumihimo::Severity::warning ? ": warning: " : ": ") + error.code +
                    ": " + error.message + "\n";
        }
        return text;
    }
    // The files watched now, by identity.
    const std::set<std::string, std::less<>>& watched() const { return watched_; }

private:
    using Contents = std::map<std::string, std::optional<std::string>, std::less<>>;
    Contents contents() const {
        Contents current;
        for (const auto& file : watched_) current.emplace(file, read(file));
        return current;
    }

    std::filesystem::path folder_;
    std::string entry_;
    Clock::duration settle_;
    std::set<std::string, std::less<>> watched_;
    Contents offered_;
    std::optional<Contents> pending_; // A change not yet offered, and when it was last seen to change.
    Clock::time_point seen_;
};

} // namespace settings_watch
