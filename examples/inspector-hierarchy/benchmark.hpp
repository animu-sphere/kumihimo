#pragma once

#include <kumihimo/inspection/profiling.hpp>
#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace inspector_benchmark {

using Counters = std::map<std::string, std::size_t, std::less<>>;

// Measures only the bracketed operation. Setup and observations belong outside it.
struct Sample {
    using Clock = std::chrono::steady_clock;
    Clock::duration elapsed{};
    // With --profile, records the runtime frames that start within the bracketed operation; a workload gives it
    // to the runtime it times.
    kumihimo::FrameProfiler* profiler = nullptr;

    template<class Operation> decltype(auto) time(Operation&& operation) {
        if (profiler) profiler->enable(true);
        const auto start = Clock::now();
        struct Stop {
            Clock::time_point start;
            Clock::duration& elapsed;
            kumihimo::FrameProfiler* profiler;
            ~Stop() {
                elapsed = Clock::now() - start;
                if (profiler) profiler->enable(false);
            }
        } stop{start, elapsed, profiler};
        return std::forward<Operation>(operation)();
    }
};

struct Workload {
    std::string_view name;
    std::string_view description;
    std::function<Counters(Sample&)> run;
    std::string_view backend = "core-only";
    std::string_view glyphs = "none";
};

// Writes a complete JSON report on stdout or a diagnostic on stderr.
int run(std::span<char*> args, std::span<const Workload> workloads);
inline constexpr std::string_view usage =
    "--benchmark [all|<workload>] [--warmup <n>] [--samples <n>] [--machine <label>] [--revision <label>]\n"
    "       [--profile]\n"
    "       kumihimo_inspector_hierarchy --benchmark --list\n";

} // namespace inspector_benchmark
