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
#include <sstream>
#include <stdexcept>
#include <thread>

#define CHECK(condition)                                                                                               \
    kumihimo::test::check(static_cast<bool>(condition), "line " + std::to_string(__LINE__) + ": " #condition)

using namespace kumihimo;
using benchmark::Counters;
using benchmark::Sample;

namespace {
std::string directory;

int run(std::vector<std::string> args, std::span<const benchmark::Workload> workloads,
        std::function<std::string()> device = {}) {
    std::vector<char*> pointers;
    for (auto& arg : args) pointers.push_back(arg.data());
    return benchmark::run(pointers, {"benchmark_tests", "none", workloads, std::move(device)});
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

// Four operations whose GPU interval arrives after the timed work, as after waiting for a GPU: 1000, 2000 and 3000 ns,
// and one that fails. Each holds 64 bytes of surfaces after the frame, and settling is slow and allocates.
benchmark::Workload gpu_frames() {
    return {"gpu", "Four GPU frames", [](Sample& sample) {
                std::unique_ptr<int> kept;
                for (std::uint64_t frame = 1; frame <= 4; ++frame) {
                    std::uint64_t ticket = 0;
                    const auto work = [&] {
                        if (!sample.profiler) return;
                        sample.profiler->begin(frame);
                        sample.profiler->submitted(frame);
                        sample.profiler->count(WorkCounter::render_passes, 2);
                        sample.profiler->set(WorkCounter::surface_bytes, 64);
                        ticket = sample.profiler->gpu_pending();
                        sample.profiler->end(FrameOutcome::accepted);
                    };
                    const auto settle = [&] {
                        std::this_thread::sleep_for(std::chrono::milliseconds(20));
                        kept = std::make_unique<int>(0);
                        if (sample.profiler)
                            (void)sample.profiler->gpu_result(ticket,
                                                              frame == 4 ? DurationSample::missing(SampleStatus::failed)
                                                                         : DurationSample::measured(frame * 1000));
                    };
                    sample.time(work, settle);
                    if (frame > 1) sample.host_time("copy", static_cast<double>(frame * 10));
                }
                return Counters{};
            }};
}
// Measures, then shapes, one text inside a frame, as a host with real fonts times them.
benchmark::Workload timed_text() {
    return {"text", "One text", [](Sample& sample) {
                PlaceholderTextShaper cells;
                std::optional<benchmark::TimedText> timed;
                if (sample.profiler) timed.emplace(cells, *sample.profiler);
                TextShaper& text = timed ? static_cast<TextShaper&>(*timed) : cells;
                CHECK(text.shaping_revision() == cells.shaping_revision());
                sample.time([&] {
                    if (sample.profiler) sample.profiler->begin();
                    CHECK(text.measure("ab", {}).value == cells.measure("ab", {}).value);
                    CHECK(text.shape("ab", {}).value == cells.shape("ab", {}).value);
                    if (sample.profiler) sample.profiler->end(FrameOutcome::accepted);
                });
                return Counters{};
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

    // Text work is a stage of its own.
    const std::array text{timed_text()};
    CHECK(measured(path("text"), text) == 0);
    const auto texts = report(path("text"));
    const auto& text_profile = at(std::get<JsonValue::Array>(at(texts, "workloads").value).front(), "profile");
    CHECK(number(at(text_profile, "work"), "text_calls") == 2);
    CHECK(number(at(at(text_profile, "stage_exclusive_ns"), "text"), "operations") == 1);

    // Two runs of the same work are equal whatever their times; other work or allocations are not.
    CHECK(benchmark::compare(path("few"), path("again")) == 0);
    CHECK(benchmark::compare(path("few"), path("many")) == 1);
    CHECK(benchmark::compare(path("few"), path("more")) == 1);
    CHECK(run({"--compare", path("few"), path("again")}, few) == 0);
    CHECK(benchmark::compare(path("few"), path("missing")) == 2);
    std::ofstream(path("old"), std::ios::binary) << R"({"version": 1})";
    CHECK(benchmark::compare(path("few"), path("old")) == 2);

    // A GPU interval that arrives while settling belongs to its operation, whose time and allocations exclude the
    // settling. A failed one is missing rather than zero, and held resources are a level rather than a sum.
    const std::array drawn{gpu_frames()};
    const auto on_gpu = [&](const char* file, const char* device) {
        return run({"gpu", "--warmup", "0", "--samples", "2", "--profile", "--out", path(file)}, drawn,
                   [device] { return std::string(device); });
    };
    CHECK(on_gpu("gpu", "GPU A") == 0 && on_gpu("other-gpu", "GPU B") == 0);
    const auto drew = report(path("gpu"));
    CHECK(std::get<std::string>(at(drew, "device").value) == "GPU A");
    // A part the host timed covers the operations that had one: 20, 30 and 40 ns.
    const auto& copied =
        at(at(at(std::get<JsonValue::Array>(at(drew, "workloads").value).front(), "profile"), "host_ns"), "copy");
    CHECK(number(copied, "operations") == 3 && number(copied, "median") == 30 && number(copied, "p99") == 40);
    const auto& draws = std::get<JsonValue::Array>(at(drew, "workloads").value).front();
    const auto& gpu = at(at(draws, "profile"), "gpu_ns");
    CHECK(number(gpu, "median") == 2000 && number(gpu, "p99") == 3000);
    CHECK(number(gpu, "measured") == 6 && number(gpu, "missing") == 2);
    CHECK(number(at(draws, "timing_ns"), "median") < 20e6 && number(at(at(draws, "allocations"), "count"), "p99") == 0);
    const auto& drew_work = at(at(draws, "profile"), "work");
    CHECK(number(drew_work, "render_passes") == 8 && number(drew_work, "surface_bytes") == 64);
    CHECK(!std::get<JsonValue::Object>(profile.value).contains("gpu_ns"));
    CHECK(!std::get<JsonValue::Object>(written.value).contains("device"));
    // Another GPU is another machine: its times are not compared, and its work still is.
    const auto compared = [](const std::string& before, const std::string& after) {
        std::ostringstream text;
        auto* const output = std::cout.rdbuf(text.rdbuf());
        const auto status = benchmark::compare(before, after);
        std::cout.rdbuf(output);
        return std::pair{status, text.str()};
    };
    const auto [same, same_text] = compared(path("gpu"), path("gpu"));
    CHECK(same == 0 && same_text.find("gpu median: ") != std::string::npos);
    const auto [other, other_text] = compared(path("gpu"), path("other-gpu"));
    CHECK(other == 0 && other_text.find("differ in device") != std::string::npos &&
          other_text.find("median: ") == std::string::npos);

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
