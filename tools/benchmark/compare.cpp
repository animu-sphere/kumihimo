#include "benchmark.hpp"
#include "../snapshot/src/json.hpp"
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace kumihimo::benchmark {
namespace {
// More values than the largest report: 1,000 samples of every workload.
constexpr std::size_t report_values = 10'000'000;
using Object = JsonValue::Object;

const JsonValue& member(const JsonValue& value, std::string_view name) {
    const auto* object = std::get_if<Object>(&value.value);
    if (object)
        if (const auto found = object->find(name); found != object->end()) return found->second;
    throw std::runtime_error("The report has no " + std::string(name));
}
template<class T> const T& get(const JsonValue& value, std::string_view name) {
    if (const auto* found = std::get_if<T>(&member(value, name).value)) return *found;
    throw std::runtime_error("The report's " + std::string(name) + " has another type");
}

JsonValue read_report(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("Cannot read " + path);
    const std::string source{std::istreambuf_iterator<char>(file), {}};
    auto parsed = snapshot_detail::parse_json(source, report_values);
    if (!parsed) throw std::runtime_error(path + ": " + parsed.diagnostics.front().message);
    if (get<double>(*parsed.value, "version") != report_version)
        throw std::runtime_error(path + ": not a report of version " + std::to_string(report_version));
    return std::move(*parsed.value);
}
const JsonValue* workload(const JsonValue& report, const std::string& name) {
    for (const auto& candidate : get<JsonValue::Array>(report, "workloads"))
        if (get<std::string>(candidate, "name") == name) return &candidate;
    return nullptr;
}

std::string change(double before, double after) {
    char text[32];
    if (before == 0) return after == 0 ? "+0.0%" : "new";
    std::snprintf(text, sizeof text, "%+.1f%%", (after / before - 1) * 100);
    return text;
}
std::string microseconds(double nanoseconds) {
    char text[32];
    std::snprintf(text, sizeof text, "%.1f", nanoseconds / 1000);
    return text;
}

// Prints each count that differs, taking one that only a report has as zero, and says whether any did.
bool counts_differ(const JsonValue& before, const JsonValue& after, std::string_view name) {
    auto left = get<Object>(before, name), right = get<Object>(after, name);
    for (const auto& [key, value] : left) right.try_emplace(key, JsonValue{0.});
    bool differ = false;
    for (const auto& [key, value] : right) {
        const auto was = left.try_emplace(key, JsonValue{0.}).first->second;
        if (was == value) continue;
        const auto from = std::get<double>(was.value), to = std::get<double>(value.value);
        std::cout << "  " << key << ": " << snapshot_detail::number(from) << " -> " << snapshot_detail::number(to)
                  << " (" << change(from, to) << ")\n";
        differ = true;
    }
    return differ;
}

// The workload's GPU times, or nothing when none was measured.
const JsonValue* gpu_times(const JsonValue& workload) {
    const auto& object = std::get<Object>(workload.value);
    const auto profile = object.find("profile");
    if (profile == object.end()) return nullptr;
    const auto& profiled = std::get<Object>(profile->second.value);
    const auto gpu = profiled.find("gpu_ns");
    return gpu != profiled.end() && std::get<Object>(gpu->second.value).contains("median") ? &gpu->second : nullptr;
}

// The times of the parts that the workload's host timed itself, or nothing when there are none.
const Object* host_times(const JsonValue& workload) {
    const auto& object = std::get<Object>(workload.value);
    const auto profile = object.find("profile");
    if (profile == object.end()) return nullptr;
    const auto& profiled = std::get<Object>(profile->second.value);
    const auto parts = profiled.find("host_ns");
    return parts != profiled.end() ? &std::get<Object>(parts->second.value) : nullptr;
}

// Whether the workload did other work. Its times are printed only when the runs' conditions match.
bool compare_workload(const JsonValue& before, const JsonValue& after, bool same_build, bool same_conditions) {
    bool differ = counts_differ(before, after, "counters");
    if (const auto from = get<double>(before, "operations"), to = get<double>(after, "operations"); from != to) {
        std::cout << "  operations: " << from << " -> " << to << '\n';
        differ = true;
    }
    if (std::get<Object>(before.value).contains("profile") && std::get<Object>(after.value).contains("profile"))
        differ |= counts_differ(member(before, "profile"), member(after, "profile"), "work");
    const auto &allocated = member(before, "allocations"), &allocates = member(after, "allocations");
    if (same_build && get<bool>(allocated, "repeated") && get<bool>(allocates, "repeated")) {
        const auto from = get<double>(allocated, "sample_count"), to = get<double>(allocates, "sample_count");
        if (from != to) {
            std::cout << "  allocations: " << snapshot_detail::number(from) << " -> " << snapshot_detail::number(to)
                      << " (" << change(from, to) << ")\n";
            differ = true;
        }
    }
    if (!differ) std::cout << "  same work\n";
    if (same_conditions) {
        const auto &timed = member(before, "timing_ns"), &times = member(after, "timing_ns");
        for (const auto* statistic : {"median", "p95", "p99"}) {
            const auto from = get<double>(timed, statistic), to = get<double>(times, statistic);
            std::cout << "  " << statistic << ": " << microseconds(from) << " -> " << microseconds(to) << " us ("
                      << change(from, to) << ")\n";
        }
        const auto *gpu = gpu_times(before), *other = gpu_times(after);
        for (const auto* statistic : {"median", "p95", "p99"}) {
            if (!gpu || !other) break;
            const auto from = get<double>(*gpu, statistic), to = get<double>(*other, statistic);
            std::cout << "  gpu " << statistic << ": " << microseconds(from) << " -> " << microseconds(to) << " us ("
                      << change(from, to) << ")\n";
        }
        if (const auto *parts = host_times(before), *others = host_times(after); parts && others)
            for (const auto& [part, was] : *parts) {
                const auto now = others->find(part);
                if (now == others->end()) continue;
                for (const auto* statistic : {"median", "p95", "p99"}) {
                    const auto from = get<double>(was, statistic), to = get<double>(now->second, statistic);
                    std::cout << "  " << part << ' ' << statistic << ": " << microseconds(from) << " -> "
                              << microseconds(to) << " us (" << change(from, to) << ")\n";
                }
            }
    }
    return differ;
}
} // namespace

int compare(const std::string& before_path, const std::string& after_path) {
    try {
        const auto before = read_report(before_path), after = read_report(after_path);
        if (get<std::string>(before, "program") != get<std::string>(after, "program"))
            throw std::runtime_error("The reports come from different programs");
        const auto same = [&](std::initializer_list<std::string_view> names) {
            bool equal = true;
            for (const auto name : names)
                if (member(before, name) != member(after, name)) {
                    std::cout << "The reports differ in " << name << ".\n";
                    equal = false;
                }
            return equal;
        };
        // A build decides how often the standard library allocates, and profiling allocates nothing.
        const bool same_build = same({"configuration", "compiler", "system", "pointer_bits"});
        // Only a report of a program that draws on a GPU names one.
        const auto device = [](const JsonValue& report) {
            const auto& object = std::get<Object>(report.value);
            const auto found = object.find("device");
            return found == object.end() ? JsonValue{std::string()} : found->second;
        };
        const bool same_device = device(before) == device(after);
        if (!same_device) std::cout << "The reports differ in device.\n";
        const bool same_conditions =
            same({"machine", "logical_processors", "profiling", "text_service"}) && same_device && same_build;
        if (!same_build) std::cout << "Allocations are not compared.\n";
        if (!same_conditions) std::cout << "Times are not compared.\n";
        bool differ = false;
        for (const auto& candidate : get<JsonValue::Array>(before, "workloads")) {
            const auto& name = get<std::string>(candidate, "name");
            std::cout << name << '\n';
            if (const auto* other = workload(after, name))
                differ |= compare_workload(candidate, *other, same_build, same_conditions);
            else {
                std::cout << "  only in the first report\n";
                differ = true;
            }
        }
        for (const auto& candidate : get<JsonValue::Array>(after, "workloads"))
            if (const auto& name = get<std::string>(candidate, "name"); !workload(before, name)) {
                std::cout << name << "\n  only in the second report\n";
                differ = true;
            }
        return differ ? 1 : 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 2;
    }
}
} // namespace kumihimo::benchmark
