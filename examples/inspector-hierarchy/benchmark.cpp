#include "benchmark.hpp"
#include "../../tools/snapshot/src/json.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <charconv>
#include <climits>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace inspector_benchmark {
namespace {
using kumihimo::JsonValue;

std::size_t parse_count(std::string_view option, std::string_view source, std::size_t minimum) {
    std::size_t value = 0;
    const auto [end, error] = std::from_chars(source.data(), source.data() + source.size(), value);
    if (error != std::errc{} || end != source.data() + source.size() || value < minimum || value > 1000)
        throw std::runtime_error(std::string(option) + " expects an integer from " + std::to_string(minimum) +
                                 " to 1000");
    return value;
}

double median_of(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    const auto n = values.size();
    return (values[(n - 1) / 2] + values[n / 2]) / 2;
}

// The runtime frames one sample's timed operation recorded: their count and summed work, which must repeat, and
// each stage's summed exclusive time.
struct Profiled {
    Counters work;
    std::array<std::optional<double>, kumihimo::cpu_stage_count> stages{};
};
Profiled profiled(const kumihimo::ProfilingSnapshot& snapshot) {
    using namespace kumihimo;
    Profiled result;
    result.work.emplace("frames", snapshot.frames.size());
    for (const auto& frame : snapshot.frames) {
        if (frame.dropped_scopes > 0) throw std::runtime_error("The profiler dropped a stage scope");
        ++result.work[std::string("outcome_") + (frame.outcome == FrameOutcome::accepted    ? "accepted"
                                                 : frame.outcome == FrameOutcome::unchanged ? "unchanged"
                                                                                            : "rejected")];
        // Node counts describe the accepted presentation rather than work; the workload counters report them.
        for (std::size_t c = 0; c < work_counter_count; ++c)
            if (const auto value = frame.counters[c]; value && WorkCounter(c) != WorkCounter::nodes)
                result.work[std::string(to_string(WorkCounter(c)))] += static_cast<std::size_t>(*value);
        for (std::size_t s = 0; s < cpu_stage_count; ++s) {
            const auto& stage = frame.stages[s];
            result.work[std::string(to_string(CpuStage(s))) + "_calls"] += stage.calls;
            if (stage.exclusive.nanoseconds)
                result.stages[s] = result.stages[s].value_or(0) + static_cast<double>(*stage.exclusive.nanoseconds);
        }
    }
    std::erase_if(result.work, [](const auto& entry) { return entry.second == 0 && entry.first != "frames"; });
    return result;
}

JsonValue measure(const Workload& workload, std::size_t warmup, std::size_t samples, bool profile) {
    Counters counters;
    std::vector<double> times;
    times.reserve(samples);
    JsonValue::Array raw;
    raw.reserve(samples);
    std::optional<kumihimo::FrameProfiler> profiler;
    if (profile) profiler = std::move(*kumihimo::FrameProfiler::create({.history_capacity = 1000}).value);
    Counters work;
    std::array<std::vector<double>, kumihimo::cpu_stage_count> stages;
    for (std::size_t i = 0; i < warmup + samples; ++i) {
        Sample sample;
        sample.profiler = profiler ? &*profiler : nullptr;
        auto observed = workload.run(sample);
        if (i == 0)
            counters = std::move(observed);
        else if (observed != counters)
            throw std::runtime_error(std::string(workload.name) + ": counters varied between iterations");
        if (profiler) {
            auto frames = profiled(profiler->snapshot());
            profiler->clear();
            if (i == 0)
                work = std::move(frames.work);
            else if (frames.work != work)
                throw std::runtime_error(std::string(workload.name) + ": profiled work varied between iterations");
            if (i >= warmup)
                for (std::size_t s = 0; s < kumihimo::cpu_stage_count; ++s)
                    if (frames.stages[s]) stages[s].push_back(*frames.stages[s]);
        }
        if (i < warmup) continue;
        const double ns = std::chrono::duration<double, std::nano>(sample.elapsed).count();
        times.push_back(ns);
        raw.push_back({ns});
    }
    std::sort(times.begin(), times.end());
    const double median = median_of(times);
    JsonValue::Object counts;
    for (const auto& [name, value] : counters) counts.emplace(name, JsonValue{static_cast<double>(value)});
    JsonValue::Object result{
        {"name", {std::string(workload.name)}},
        {"description", {std::string(workload.description)}},
        {"backend", {std::string(workload.backend)}},
        {"glyphs", {std::string(workload.glyphs)}},
        {"counters", {std::move(counts)}},
        {"timing_ns",
         {JsonValue::Object{{"samples", {std::move(raw)}},
                            {"min", {times.front()}},
                            {"median", {median}},
                            {"p95", {times[(95 * samples + 99) / 100 - 1]}},
                            {"max", {times.back()}}}}},
    };
    if (profiler) {
        JsonValue::Object profiled_work;
        for (const auto& [name, value] : work) profiled_work.emplace(name, JsonValue{static_cast<double>(value)});
        // A stage's median over the samples in which it ran; stages that ran in no sample are absent.
        JsonValue::Object stage_medians;
        for (std::size_t s = 0; s < kumihimo::cpu_stage_count; ++s)
            if (!stages[s].empty())
                stage_medians.emplace(std::string(kumihimo::to_string(kumihimo::CpuStage(s))),
                                      JsonValue{median_of(stages[s])});
        result.emplace("profile",
                       JsonValue{JsonValue::Object{{"work", {std::move(profiled_work)}},
                                                   {"stage_exclusive_median_ns", {std::move(stage_medians)}}}});
    }
    return {std::move(result)};
}
} // namespace

int run(std::span<char*> args, std::span<const Workload> workloads) {
    if (args.size() == 1 && std::string_view(args.front()) == "--list") {
        for (const auto& workload : workloads) std::cout << workload.name << '\t' << workload.description << '\n';
        return 0;
    }
    if (args.size() == 1 && std::string_view(args.front()) == "--help") {
        std::cout << "Usage: kumihimo_inspector_hierarchy " << usage;
        return 0;
    }
    std::string_view selected = "all";
    if (!args.empty() && !std::string_view(args.front()).starts_with("--")) {
        selected = args.front();
        args = args.subspan(1);
    }
    std::size_t warmup = 3;
    std::size_t samples = 20;
    std::string machine;
    std::string revision;
    bool profile = false;
    try {
        for (std::size_t i = 0; i < args.size(); ++i) {
            const std::string_view option = args[i];
            if (option == "--profile") {
                profile = true;
                continue;
            }
            if (++i == args.size()) throw std::runtime_error("Missing value for " + std::string(option));
            const std::string_view value = args[i];
            if (option == "--warmup")
                warmup = parse_count(option, value, 0);
            else if (option == "--samples")
                samples = parse_count(option, value, 1);
            else if (option == "--machine" || option == "--revision") {
                if (!kumihimo::snapshot_detail::identity(value))
                    throw std::runtime_error(std::string(option) +
                                             " expects a 1-256 byte UTF-8 label without controls");
                (option == "--machine" ? machine : revision) = value;
            } else
                throw std::runtime_error("Unknown benchmark option " + std::string(option));
        }
        if (selected != "all" && std::none_of(workloads.begin(), workloads.end(),
                                              [&](const Workload& workload) { return workload.name == selected; }))
            throw std::runtime_error("Unknown benchmark workload " + std::string(selected));
    } catch (const std::runtime_error& error) {
        std::cerr << error.what() << "\nUsage: kumihimo_inspector_hierarchy " << usage;
        return 2;
    }

    JsonValue::Array results;
    for (const auto& workload : workloads)
        if (selected == "all" || selected == workload.name)
            results.push_back(measure(workload, warmup, samples, profile));
    const JsonValue report{JsonValue::Object{
        {"version", {1.0}},
        {"configuration", {std::string(KUMIHIMO_BENCHMARK_CONFIG)}},
        {"compiler", {std::string(KUMIHIMO_BENCHMARK_COMPILER)}},
        {"system", {std::string(KUMIHIMO_BENCHMARK_SYSTEM)}},
        {"pointer_bits", {static_cast<double>(sizeof(void*) * CHAR_BIT)}},
        {"logical_processors", {static_cast<double>(std::thread::hardware_concurrency())}},
        {"text_service", {std::string("inspector-cell-text")}},
        {"machine", {std::move(machine)}},
        {"revision", {std::move(revision)}},
        {"warmup", {static_cast<double>(warmup)}},
        {"samples", {static_cast<double>(samples)}},
        {"profiling", {profile}},
        {"workloads", {std::move(results)}},
    }};
    std::cout << kumihimo::snapshot_detail::write_json(report) << '\n';
    return std::cout ? 0 : 1;
}
} // namespace inspector_benchmark
