#pragma once

// The benchmark mode of the reference applications: repeats their workloads and writes one JSON report.
#include <kumihimo/inspection/profiling.hpp>
#include <kumihimo/text/text.hpp>
#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kumihimo::benchmark {

using Counters = std::map<std::string, std::size_t, std::less<>>;

// What the calling thread requested from operator new, which the benchmark library replaces to count it.
struct Allocations {
    std::size_t count = 0;
    std::size_t bytes = 0;
};
Allocations allocations() noexcept;

// One timed operation, such as an input or a frame.
struct Operation {
    std::chrono::steady_clock::duration elapsed{};
    Allocations allocated;
    ProfilingSnapshot profile;                          // The runtime frames it recorded, with --profile.
    std::map<std::string, double, std::less<>> host_ns; // What Sample::host_time() added.
};

// One run of a workload from a state of its own. Measures only the bracketed operations; setup and observations
// belong outside them. A workload that times a sequence of frames calls time() once for each.
class Sample {
public:
    using Clock = std::chrono::steady_clock;
    // With --profile, records the runtime frames that start within the bracketed operations; a workload gives it
    // to the runtime it times.
    FrameProfiler* profiler = nullptr;
    std::vector<Operation> operations;

    template<class Work> decltype(auto) time(Work&& work) {
        operations.emplace_back();
        if (profiler) profiler->enable(true);
        const Stop stop{*this, allocations(), Clock::now()};
        return std::forward<Work>(work)();
    }
    // Also runs `settle` untimed before it takes the operation's profile, for a result that arrives after the work,
    // such as waiting for the GPU.
    template<class Work, class Settle> void time(Work&& work, Settle&& settle) {
        operations.emplace_back();
        if (profiler) profiler->enable(true);
        {
            const Stop stop{*this, allocations(), Clock::now(), false};
            std::forward<Work>(work)();
        }
        if (profiler) profiler->enable(false);
        std::forward<Settle>(settle)();
        take_profile();
    }

    // With --profile, reports a part of the last operation that the host timed itself, such as an upload or its time on
    // a GPU. Call it outside the bracketed work, since it allocates.
    void host_time(std::string_view part, double nanoseconds) {
        if (profiler) operations.back().host_ns[std::string(part)] += nanoseconds;
    }

private:
    struct Stop {
        Sample& sample;
        Allocations before;
        Clock::time_point start;
        bool complete = true; // The operation's profile holds every result already.
        ~Stop() {
            const auto elapsed = Clock::now() - start;
            const auto after = allocations();
            auto& operation = sample.operations.back();
            operation.elapsed = elapsed;
            operation.allocated = {after.count - before.count, after.bytes - before.bytes};
            if (complete) sample.take_profile();
        }
    };
    void take_profile() {
        if (!profiler) return;
        profiler->enable(false);
        operations.back().profile = profiler->snapshot();
        profiler->clear();
    }
};

// A text service that times each measurement and shaping as the profiler's text stage, which the stages around it then
// exclude. Borrows both.
class TimedText final : public TextShaper {
public:
    TimedText(TextShaper& text, FrameProfiler& profiler) : text_(text), profiler_(profiler) {}
    Result<TextMetrics> measure(std::string_view utf8, const TextStyle& style,
                                const TextConstraints& constraints = {}) override {
        const auto scope = profiler_.stage(CpuStage::text);
        return text_.measure(utf8, style, constraints);
    }
    Result<GlyphRun> shape(std::string_view utf8, const TextStyle& style,
                           const TextConstraints& constraints = {}) override {
        const auto scope = profiler_.stage(CpuStage::text);
        return text_.shape(utf8, style, constraints);
    }
    std::optional<std::uint64_t> shaping_revision() const override { return text_.shaping_revision(); }
    std::vector<FontId> face_stack(const TextStyle& style) const override { return text_.face_stack(style); }

private:
    TextShaper& text_;
    FrameProfiler& profiler_;
};

struct Workload {
    std::string_view name;
    std::string_view description;
    std::function<Counters(Sample&)> run;
    std::string_view backend = "core-only";
    std::string_view glyphs = "none";
};

// The application a report comes from.
struct Suite {
    std::string_view program;
    std::string_view text_service;
    std::span<const Workload> workloads;
    std::function<std::string()> device; // The GPU that drew, asked for after the workloads ran.
};

inline constexpr int report_version = 2;
// Runs the arguments after --benchmark. Writes a complete JSON report on stdout, or in the file --out names, or a
// diagnostic on stderr.
int run(std::span<char*> args, const Suite&);
// Compares two reports of one program and prints what differs: work and allocations always decide the status, 0 when
// they are the same and 1 when not, and times never do. 2 means that a report cannot be read.
int compare(const std::string& before, const std::string& after);
inline constexpr std::string_view usage =
    "--benchmark [all|<workload>] [--warmup <n>] [--samples <n>] [--machine <label>] [--revision <label>]\n"
    "           [--profile] [--out <report.json>]\n"
    "       --benchmark --compare <before.json> <after.json>\n"
    "       --benchmark --list\n";

} // namespace kumihimo::benchmark
