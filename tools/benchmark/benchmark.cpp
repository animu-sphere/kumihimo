#include "benchmark.hpp"
#include "../snapshot/src/json.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <climits>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <new>
#include <optional>
#include <stdexcept>
#include <thread>

namespace {
thread_local kumihimo::benchmark::Allocations requested;
}
// The array and nothrow forms call these; aligned allocations keep the standard ones and are not counted.
void* operator new(std::size_t size) {
    ++requested.count;
    requested.bytes += size;
    if (auto* memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

namespace kumihimo::benchmark {
Allocations allocations() noexcept { return requested; }

namespace {
// Far more runtime frames than one operation makes.
constexpr std::size_t frames_per_operation = 64;
using Stages = std::array<std::optional<double>, cpu_stage_count>;

std::size_t parse_count(std::string_view option, std::string_view source, std::size_t minimum) {
    std::size_t value = 0;
    const auto [end, error] = std::from_chars(source.data(), source.data() + source.size(), value);
    if (error != std::errc{} || end != source.data() + source.size() || value < minimum || value > 1000)
        throw std::runtime_error(std::string(option) + " expects an integer from " + std::to_string(minimum) +
                                 " to 1000");
    return value;
}

JsonValue json(std::size_t value) { return {static_cast<double>(value)}; }
JsonValue json(const Counters& counters) {
    JsonValue::Object object;
    for (const auto& [name, value] : counters) object.emplace(name, json(value));
    return {std::move(object)};
}

double median_of(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    const auto n = values.size();
    return (values[(n - 1) / 2] + values[n / 2]) / 2;
}
// The median and the nearest-rank percentiles.
JsonValue::Object summary(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    const auto rank = [&](std::size_t percent) { return values[(percent * values.size() + 99) / 100 - 1]; };
    return {{"median", {median_of(values)}}, {"p95", {rank(95)}}, {"p99", {rank(99)}}};
}

bool held(WorkCounter counter) {
    return counter == WorkCounter::pending_uploads || counter == WorkCounter::retiring_shaders ||
           counter == WorkCounter::surfaces || counter == WorkCounter::surface_bytes ||
           counter == WorkCounter::cached_glyphs || counter == WorkCounter::cached_glyph_bytes;
}

// The GPU time of the frames one operation recorded, or why it is incomplete.
struct Gpu {
    bool used = false;
    bool missing = false; // A frame submitted work whose interval has no value.
    double nanoseconds = 0;
};
Gpu gpu_of(const ProfilingSnapshot& snapshot) {
    Gpu gpu;
    for (const auto& frame : snapshot.frames) {
        if (frame.gpu.status == SampleStatus::not_applicable) continue;
        gpu.used = true;
        if (frame.gpu.nanoseconds)
            gpu.nanoseconds += static_cast<double>(*frame.gpu.nanoseconds);
        else
            gpu.missing = true;
    }
    return gpu;
}

// Adds the runtime frames one operation recorded to the sample's work and returns each stage's exclusive time.
Stages profiled(const ProfilingSnapshot& snapshot, Counters& work) {
    if (snapshot.evicted > 0) throw std::runtime_error("The profiler dropped a frame");
    Stages stages{};
    const auto add = [&](std::string name, std::size_t value) {
        if (value > 0) work[std::move(name)] += value;
    };
    work["frames"] += snapshot.frames.size();
    for (const auto& frame : snapshot.frames) {
        if (frame.dropped_scopes > 0) throw std::runtime_error("The profiler dropped a stage scope");
        add("outcome_" + std::string(to_string(frame.outcome)), 1);
        // Node counts describe the accepted presentation rather than work; the workload counters report them.
        for (std::size_t c = 0; c < work_counter_count; ++c)
            if (const auto value = frame.counters[c]; value && WorkCounter(c) != WorkCounter::nodes) {
                const auto name = std::string(to_string(WorkCounter(c)));
                // What a renderer or a glyph cache holds after a frame is a level, so a sample reports its highest.
                if (held(WorkCounter(c))) {
                    if (*value > 0) work[name] = std::max(work[name], static_cast<std::size_t>(*value));
                } else
                    add(name, static_cast<std::size_t>(*value));
            }
        for (std::size_t s = 0; s < cpu_stage_count; ++s) {
            const auto& stage = frame.stages[s];
            add(std::string(to_string(CpuStage(s))) + "_calls", stage.calls);
            if (stage.exclusive.nanoseconds)
                stages[s] = stages[s].value_or(0) + static_cast<double>(*stage.exclusive.nanoseconds);
        }
    }
    return stages;
}

FrameProfiler ready_profiler() {
    auto profiler = std::move(*FrameProfiler::create({.history_capacity = frames_per_operation}).value);
    // The first frame allocates the history, which no operation should pay for.
    profiler.enable(true);
    profiler.begin();
    profiler.end(FrameOutcome::unchanged);
    profiler.enable(false);
    profiler.clear();
    return profiler;
}

JsonValue measure(const Workload& workload, std::size_t warmup, std::size_t samples, bool profile) {
    const auto varied = [&](const char* what) {
        throw std::runtime_error(std::string(workload.name) + ": " + what + " varied between iterations");
    };
    std::optional<FrameProfiler> profiler;
    if (profile) profiler = ready_profiler();
    Counters counters, work;
    std::size_t operations = 0;
    std::vector<double> times;                 // Every recorded operation, in order.
    std::vector<double> counts, bytes, totals; // Allocations per operation, and per sample.
    std::array<std::vector<double>, cpu_stage_count> stages;
    std::vector<double> gpu_times;
    std::size_t gpu_missing = 0;
    std::map<std::string, std::vector<double>> host_times;
    for (std::size_t i = 0; i < warmup + samples; ++i) {
        Sample sample;
        sample.profiler = profiler ? &*profiler : nullptr;
        auto observed = workload.run(sample);
        if (sample.operations.empty()) throw std::runtime_error(std::string(workload.name) + ": timed nothing");
        Counters sample_work;
        std::vector<Stages> sample_stages;
        if (profiler)
            for (const auto& operation : sample.operations)
                sample_stages.push_back(profiled(operation.profile, sample_work));
        if (i == 0) {
            counters = std::move(observed);
            work = std::move(sample_work);
            operations = sample.operations.size();
        } else {
            if (observed != counters) varied("counters");
            if (sample_work != work) varied("profiled work");
            if (sample.operations.size() != operations) varied("the number of operations");
        }
        if (i < warmup) continue;
        double total = 0;
        for (const auto& operation : sample.operations) {
            times.push_back(std::chrono::duration<double, std::nano>(operation.elapsed).count());
            counts.push_back(static_cast<double>(operation.allocated.count));
            bytes.push_back(static_cast<double>(operation.allocated.bytes));
            total += counts.back();
        }
        totals.push_back(total);
        for (const auto& operation : sample.operations)
            for (const auto& [part, time] : operation.host_ns) host_times[part].push_back(time);
        for (const auto& operation : sample.operations)
            if (const auto gpu = gpu_of(operation.profile); gpu.missing)
                ++gpu_missing;
            else if (gpu.used)
                gpu_times.push_back(gpu.nanoseconds);
        for (const auto& operation : sample_stages)
            for (std::size_t s = 0; s < cpu_stage_count; ++s)
                if (operation[s]) stages[s].push_back(*operation[s]);
    }
    JsonValue::Array raw;
    raw.reserve(times.size());
    for (const auto time : times) raw.push_back({time});
    auto timing = summary(times);
    timing.emplace("samples", JsonValue{std::move(raw)});
    timing.emplace("min", JsonValue{*std::ranges::min_element(times)});
    timing.emplace("max", JsonValue{*std::ranges::max_element(times)});
    if (operations > 1) {
        // The operation that is slow every time, unlike a maximum that the machine caused once.
        std::size_t slowest = 0;
        double slowest_median = 0;
        for (std::size_t o = 0; o < operations; ++o) {
            std::vector<double> repeated;
            for (std::size_t i = o; i < times.size(); i += operations) repeated.push_back(times[i]);
            if (const auto median = median_of(std::move(repeated)); median > slowest_median) {
                slowest = o;
                slowest_median = median;
            }
        }
        timing.emplace("slowest_operation",
                       JsonValue{JsonValue::Object{{"index", json(slowest)}, {"median", {slowest_median}}}});
    }
    JsonValue::Object result{
        {"name", {std::string(workload.name)}},
        {"description", {std::string(workload.description)}},
        {"backend", {std::string(workload.backend)}},
        {"glyphs", {std::string(workload.glyphs)}},
        {"operations", json(operations)},
        {"counters", json(counters)},
        {"allocations",
         {JsonValue::Object{{"sample_count", {median_of(totals)}},
                            {"repeated", {std::ranges::all_of(totals, [&](double t) { return t == totals.front(); })}},
                            {"count", {summary(std::move(counts))}},
                            {"bytes", {summary(std::move(bytes))}}}}},
        {"timing_ns", {std::move(timing)}},
    };
    if (profiler) {
        // A stage's distribution covers the operations in which it ran; stages that ran in none are absent.
        JsonValue::Object stage_times;
        for (std::size_t s = 0; s < cpu_stage_count; ++s) {
            if (stages[s].empty()) continue;
            const auto ran = stages[s].size() / samples;
            auto times_of_stage = summary(std::move(stages[s]));
            times_of_stage.emplace("operations", json(ran));
            stage_times.emplace(std::string(to_string(CpuStage(s))), JsonValue{std::move(times_of_stage)});
        }
        JsonValue::Object profile_result{{"work", json(work)}, {"stage_exclusive_ns", {std::move(stage_times)}}};
        // Absent without a GPU. Both counts cover every sample; an operation whose interval did not arrive is counted, never timed as zero.
        if (!gpu_times.empty() || gpu_missing > 0) {
            const auto measured = gpu_times.size();
            auto gpu = gpu_times.empty() ? JsonValue::Object{} : summary(std::move(gpu_times));
            gpu.emplace("measured", json(measured));
            gpu.emplace("missing", json(gpu_missing));
            profile_result.emplace("gpu_ns", JsonValue{std::move(gpu)});
        }
        // Absent unless the host timed parts of its own; each covers the operations that had it.
        if (!host_times.empty()) {
            JsonValue::Object parts;
            for (auto& [part, values] : host_times) {
                const auto had = values.size() / samples;
                auto part_times = summary(std::move(values));
                part_times.emplace("operations", json(had));
                parts.emplace(part, JsonValue{std::move(part_times)});
            }
            profile_result.emplace("host_ns", JsonValue{std::move(parts)});
        }
        result.emplace("profile", JsonValue{std::move(profile_result)});
    }
    return {std::move(result)};
}
} // namespace

int run(std::span<char*> args, const Suite& suite) {
    const auto workloads = suite.workloads;
    if (args.size() == 1 && std::string_view(args.front()) == "--list") {
        for (const auto& workload : workloads) std::cout << workload.name << '\t' << workload.description << '\n';
        return 0;
    }
    if (args.size() == 1 && std::string_view(args.front()) == "--help") {
        std::cout << "Usage: " << suite.program << ' ' << usage;
        return 0;
    }
    if (args.size() == 3 && std::string_view(args.front()) == "--compare") return compare(args[1], args[2]);
    std::string_view selected = "all";
    if (!args.empty() && !std::string_view(args.front()).starts_with("--")) {
        selected = args.front();
        args = args.subspan(1);
    }
    std::size_t warmup = 3;
    std::size_t samples = 20;
    std::string machine;
    std::string revision;
    std::string out;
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
            else if (option == "--out")
                out = value;
            else if (option == "--machine" || option == "--revision") {
                if (!snapshot_detail::identity(value))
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
        std::cerr << error.what() << "\nUsage: " << suite.program << ' ' << usage;
        return 2;
    }

    JsonValue::Array results;
    for (const auto& workload : workloads)
        if (selected == "all" || selected == workload.name)
            results.push_back(measure(workload, warmup, samples, profile));
    JsonValue report{JsonValue::Object{
        {"version", {static_cast<double>(report_version)}},
        {"program", {std::string(suite.program)}},
        {"configuration", {std::string(KUMIHIMO_BENCHMARK_CONFIG)}},
        {"compiler", {std::string(KUMIHIMO_BENCHMARK_COMPILER)}},
        {"system", {std::string(KUMIHIMO_BENCHMARK_SYSTEM)}},
        {"pointer_bits", {static_cast<double>(sizeof(void*) * CHAR_BIT)}},
        {"logical_processors", {static_cast<double>(std::thread::hardware_concurrency())}},
        {"text_service", {std::string(suite.text_service)}},
        {"machine", {std::move(machine)}},
        {"revision", {std::move(revision)}},
        {"warmup", {static_cast<double>(warmup)}},
        {"samples", {static_cast<double>(samples)}},
        {"profiling", {profile}},
        {"workloads", {std::move(results)}},
    }};
    if (suite.device) std::get<JsonValue::Object>(report.value).emplace("device", JsonValue{suite.device()});
    if (out.empty()) {
        std::cout << snapshot_detail::write_json(report) << '\n';
        return std::cout ? 0 : 1;
    }
    std::ofstream file(out, std::ios::binary);
    file << snapshot_detail::write_json(report) << '\n';
    file.close();
    if (!file) std::cerr << "Cannot write " << out << '\n';
    return file ? 0 : 1;
}
} // namespace kumihimo::benchmark
