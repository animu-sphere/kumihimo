#include "benchmark.hpp"
#include "../../tools/snapshot/src/json.hpp"
#include <algorithm>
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

JsonValue measure(const Workload& workload, std::size_t warmup, std::size_t samples) {
    Counters counters;
    std::vector<double> times;
    times.reserve(samples);
    JsonValue::Array raw;
    raw.reserve(samples);
    for (std::size_t i = 0; i < warmup + samples; ++i) {
        Sample sample;
        auto observed = workload.run(sample);
        if (i == 0)
            counters = std::move(observed);
        else if (observed != counters)
            throw std::runtime_error(std::string(workload.name) + ": counters varied between iterations");
        if (i < warmup) continue;
        const double ns = std::chrono::duration<double, std::nano>(sample.elapsed).count();
        times.push_back(ns);
        raw.push_back({ns});
    }
    std::sort(times.begin(), times.end());
    const double median = (times[(samples - 1) / 2] + times[samples / 2]) / 2;
    JsonValue::Object counts;
    for (const auto& [name, value] : counters) counts.emplace(name, JsonValue{static_cast<double>(value)});
    return {JsonValue::Object{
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
    }};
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
    try {
        for (std::size_t i = 0; i < args.size(); i += 2) {
            const std::string_view option = args[i];
            if (i + 1 == args.size()) throw std::runtime_error("Missing value for " + std::string(option));
            const std::string_view value = args[i + 1];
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
        if (selected == "all" || selected == workload.name) results.push_back(measure(workload, warmup, samples));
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
        {"workloads", {std::move(results)}},
    }};
    std::cout << kumihimo::snapshot_detail::write_json(report) << '\n';
    return std::cout ? 0 : 1;
}
} // namespace inspector_benchmark
