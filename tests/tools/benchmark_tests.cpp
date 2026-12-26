// The benchmark mode's own contract on workloads of known work: what it times, counts and refuses, and how two
// reports compare.
#include "../../tools/benchmark/benchmark.hpp"
#include "../../tools/snapshot/src/json.hpp"
#include "../check.hpp"
#include <array>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <thread>

#define CHECK(condition)                                                                                               \
    kumihimo::test::check(static_cast<bool>(condition), "line " + std::to_string(__LINE__) + ": " #condition)

using namespace kumihimo;
using benchmark::Counters;
using benchmark::Sample;

namespace {
std::string directory;

int run(std::vector<std::string> args, std::span<const benchmark::Workload> workloads) {
    std::vector<char*> pointers;
    for (auto& arg : args) pointers.push_back(arg.data());
    return benchmark::run(pointers, {"benchmark_tests", "none", workloads});
}
std::string path(const char* name) { return directory + "/benchmark-tests-" + name + ".json"; }
JsonValue report(const std::string& file) {
    std::ifstream input(file, std::ios::binary);
    const std::string source{std::istreambuf_iterator<char>(input), {}};
    auto parsed = snapshot_detail::parse_json(source, 100000);
    CHECK(parsed);
    return std::move(*parsed.value);
}
const JsonValue& at(const JsonValue& value, std::string_view name) {
    return std::get<JsonValue::Object>(value.value).find(name)->second;
}
double number(const JsonValue& value, std::string_view name) { return std::get<double>(at(value, name).value); }

// Ten operations: each allocates `blocks` times and opens one runtime frame, and the fourth is slow.
benchmark::Workload frames(int blocks, std::size_t items = 5) {
    return {"frames", "Ten frames", [=](Sample& sample) {
                std::vector<std::unique_ptr<int>> kept;
                kept.reserve(static_cast<std::size_t>(blocks) * 10);
                for (int frame = 0; frame < 10; ++frame) {
                    sample.time([&] {
                        if (sample.profiler) sample.profiler->begin();
                        if (const auto paint = profile_stage(sample.profiler, CpuStage::paint); frame % 2 == 0) {
                            for (int i = 0; i < blocks; ++i) kept.push_back(std::make_unique<int>(i));
                        }
                        if (frame == 3) std::this_thread::sleep_for(std::chrono::milliseconds(5));
                        if (sample.profiler) sample.profiler->end(FrameOutcome::accepted);
                    });
                    kept.push_back(std::make_unique<int>(frame)); // Outside the timed operation.
                }
                return Counters{{"items", items}};
            }};
}
} // namespace

int main(int argc, char** argv) try {
    CHECK(argc == 2);
    directory = argv[1];
    const std::array few{frames(3)}, many{frames(4)}, more{frames(3, 6)};
    const auto measured = [](const std::string& file, std::span<const benchmark::Workload> workloads) {
        return run({"all", "--warmup", "1", "--samples", "3", "--profile", "--out", file}, workloads);
    };
    CHECK(measured(path("few"), few) == 0 && measured(path("again"), few) == 0);
    CHECK(measured(path("many"), many) == 0 && measured(path("more"), more) == 0);

    const auto written = report(path("few"));
    const auto& workload = std::get<JsonValue::Array>(at(written, "workloads").value).front();
    CHECK(number(workload, "operations") == 10 && number(at(workload, "counters"), "items") == 5);
    const auto& timing = at(workload, "timing_ns");
    CHECK(std::get<JsonValue::Array>(at(timing, "samples").value).size() == 30);
    CHECK(number(timing, "min") <= number(timing, "median") && number(timing, "median") <= number(timing, "p95") &&
          number(timing, "p95") <= number(timing, "p99") && number(timing, "p99") <= number(timing, "max"));
    CHECK(number(at(timing, "slowest_operation"), "index") == 3 &&
          number(at(timing, "slowest_operation"), "median") >= 5e6);
    // Five operations of three blocks each; what the workload keeps between them is not counted.
    const auto& allocated = at(workload, "allocations");
    CHECK(number(allocated, "sample_count") == 15 && std::get<bool>(at(allocated, "repeated").value));
    CHECK(number(at(allocated, "count"), "p99") == 3 && number(at(allocated, "bytes"), "p99") == 3 * sizeof(int));
    const auto& profile = at(workload, "profile");
    CHECK(number(at(profile, "work"), "frames") == 10 && number(at(profile, "work"), "outcome_accepted") == 10);
    CHECK(number(at(at(profile, "stage_exclusive_ns"), "paint"), "operations") == 10);

    // Two runs of the same work are equal whatever their times; other work or allocations are not.
    CHECK(benchmark::compare(path("few"), path("again")) == 0);
    CHECK(benchmark::compare(path("few"), path("many")) == 1);
    CHECK(benchmark::compare(path("few"), path("more")) == 1);
    CHECK(run({"--compare", path("few"), path("again")}, few) == 0);
    CHECK(benchmark::compare(path("few"), path("missing")) == 2);
    std::ofstream(path("old"), std::ios::binary) << R"({"version": 1})";
    CHECK(benchmark::compare(path("few"), path("old")) == 2);

    // Work that varies between samples and a workload that times nothing are failures, not reports.
    const auto fails = [](std::function<Counters(Sample&)> work) {
        const std::array workloads{benchmark::Workload{"failing", "Fails", std::move(work)}};
        try {
            (void)run({"all", "--samples", "2", "--out", path("failing")}, workloads);
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    CHECK(fails([](Sample&) { return Counters{}; }));
    CHECK(fails([n = std::size_t{0}](Sample& sample) mutable {
        sample.time([] {});
        return Counters{{"runs", ++n}};
    }));
    CHECK(run({"missing"}, few) == 2 && run({"--samples", "0"}, few) == 2 && run({"--out"}, few) == 2);
    std::cout << "Benchmark reports count, repeat and compare the same work.\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
