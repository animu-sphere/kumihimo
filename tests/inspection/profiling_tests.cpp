#include <kumihimo/inspection/profiling.hpp>
#include "../check.hpp"
#include <iostream>
#include <memory>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;

namespace {

// A clock that moves only when the test moves it, and counts its readings.
class ManualClock final : public ProfileClock {
public:
    std::uint64_t now() noexcept override {
        ++readings;
        return time;
    }
    std::uint64_t time = 1000;
    std::size_t readings = 0;
};

FrameProfiler profiler(ManualClock& clock, std::size_t capacity = default_profile_history, bool enabled = true) {
    auto created = FrameProfiler::create({enabled, capacity, &clock});
    check(created && created.diagnostics.empty(), "Valid profiling options create a profiler");
    return std::move(*created.value);
}

// Holds a scope so a test can close it out of order.
struct Held {
    ProfileScope scope;
};
std::unique_ptr<Held> hold(FrameProfiler& p, CpuStage stage) { return std::unique_ptr<Held>(new Held{p.stage(stage)}); }

bool available(const DurationSample& sample, std::uint64_t nanoseconds) {
    return sample.status == SampleStatus::available && sample.nanoseconds == nanoseconds;
}
bool status(const DurationSample& sample, SampleStatus expected) {
    return sample.status == expected && !sample.nanoseconds;
}

void disabled_profiling_reads_no_clock() {
    ManualClock clock;
    auto p = profiler(clock, 4, false);
    p.begin(7);
    {
        auto scope = p.stage(CpuStage::layout);
        auto absent = profile_stage(nullptr, CpuStage::paint);
        p.count(WorkCounter::nodes, 3);
    }
    check(!p.end(FrameOutcome::accepted, 1), "A disabled profiler records no frame");
    check(clock.readings == 0, "A disabled profiler reads no clock");
    const auto snapshot = p.snapshot();
    check(snapshot.frames.empty() && snapshot.recorded == 0 && snapshot.total.available == 0,
          "A disabled profiler's history stays empty");

    p.enable(true);
    p.begin();
    p.enable(false); // Takes effect at the next frame; this one completes.
    check(p.end(FrameOutcome::unchanged) == 1, "Enabling takes effect at the next frame");
    p.begin();
    check(!p.end(FrameOutcome::unchanged), "Disabling takes effect at the next frame");
    check(p.snapshot().recorded == 1, "Only the enabled frame is recorded");
}

void nested_scopes_split_inclusive_and_exclusive() {
    ManualClock clock;
    auto p = profiler(clock);
    p.begin(42);
    clock.time += 5;
    {
        auto layout = p.stage(CpuStage::layout);
        clock.time += 20;
        {
            auto text = p.stage(CpuStage::text);
            clock.time += 30;
            {
                auto inner = p.stage(CpuStage::layout); // Recursion counts once inclusively.
                clock.time += 10;
            }
        }
        clock.time += 40;
    }
    clock.time += 5;
    check(p.end(FrameOutcome::accepted, 9) == 1, "The frame records the first sequence");
    const auto snapshot = p.snapshot();
    const auto& frame = snapshot.frames.at(0);
    check(frame.host_frame == 42 && frame.generation == 9 && frame.outcome == FrameOutcome::accepted,
          "A frame keeps its host frame, generation and outcome");
    check(available(frame.total, 110), "The total spans begin to end");
    check(frame.stage(CpuStage::layout).calls == 2 && available(frame.stage(CpuStage::layout).inclusive, 100) &&
              available(frame.stage(CpuStage::layout).exclusive, 70),
          "Layout's inclusive time counts its recursion once; its exclusive time excludes text");
    check(frame.stage(CpuStage::text).calls == 1 && available(frame.stage(CpuStage::text).inclusive, 40) &&
              available(frame.stage(CpuStage::text).exclusive, 30),
          "Text excludes the layout it encloses");
    check(status(frame.stage(CpuStage::paint).inclusive, SampleStatus::skipped) &&
              status(frame.stage(CpuStage::paint).exclusive, SampleStatus::skipped) &&
              frame.stage(CpuStage::paint).calls == 0,
          "A stage that did not run is skipped, not zero");
    check(frame.dropped_scopes == 0, "Balanced scopes drop nothing");
}

void zero_is_measured_and_absence_is_not() {
    ManualClock clock;
    auto p = profiler(clock);
    p.begin();
    {
        auto style = p.stage(CpuStage::style);
    }
    {
        auto style = p.stage(CpuStage::style);
        clock.time += 8;
    }
    p.count(WorkCounter::commands, 0);
    p.count(WorkCounter::draw_commands, 3);
    p.count(WorkCounter::draw_commands, 4);
    p.end(FrameOutcome::unchanged);
    p.begin();
    {
        auto paint = p.stage(CpuStage::paint);
    }
    p.end(FrameOutcome::unchanged);
    const auto snapshot = p.snapshot();
    const auto& first = snapshot.frames.at(0);
    check(first.stage(CpuStage::style).calls == 2 && available(first.stage(CpuStage::style).exclusive, 8),
          "Calls of one stage accumulate");
    check(first.counter(WorkCounter::commands) == 0u, "A counted zero is present");
    check(first.counter(WorkCounter::draw_commands) == 7u, "Counts accumulate within a frame");
    check(!first.counter(WorkCounter::nodes), "An unobserved counter is absent");
    check(available(snapshot.frames.at(1).stage(CpuStage::paint).exclusive, 0), "A measured zero is available");
    const auto& style = snapshot.exclusive[std::size_t(CpuStage::style)];
    check(style.available == 1 && style.missing == 0 && style.min == 8u,
          "Summaries read available samples and leave skipped frames out");
}

void nested_updates_record_one_frame() {
    ManualClock clock;
    auto p = profiler(clock);
    p.begin(1);
    p.begin(2);
    p.count(WorkCounter::nodes, 4);
    p.set(WorkCounter::nodes, 9);
    p.submitted(11);
    p.submitted(12);
    check(!p.end(FrameOutcome::rejected), "An inner end records nothing");
    check(p.open(), "The outer frame stays open");
    p.begin();
    p.end(FrameOutcome::accepted, 5);
    p.begin();
    p.end(FrameOutcome::rejected);
    check(p.end(FrameOutcome::unchanged) == 1, "The outermost end records the frame");
    check(!p.end(FrameOutcome::accepted), "An end without a frame records nothing");
    p.begin();
    p.begin();
    p.end(FrameOutcome::rejected);
    p.end(FrameOutcome::unchanged);
    p.begin();
    p.end(FrameOutcome::unchanged);
    const auto snapshot = p.snapshot();
    check(snapshot.frames.size() == 3 && snapshot.frames[0].host_frame == 1, "Nested updates record one frame");
    check(snapshot.frames[0].outcome == FrameOutcome::accepted && snapshot.frames[0].generation == 5u,
          "A part that accepted makes the frame accepted with its generation");
    check(snapshot.frames[0].counter(WorkCounter::nodes) == 9u, "set replaces a counter");
    check(snapshot.frames[0].submission == 12u && snapshot.frames[0].counter(WorkCounter::submissions) == 2u &&
              !snapshot.frames[1].submission,
          "A frame keeps its last submission and counts every one");
    check(snapshot.frames[1].outcome == FrameOutcome::rejected && !snapshot.frames[1].generation,
          "A rejected part without an accepted one makes the frame rejected, without a generation");
    check(snapshot.frames[2].outcome == FrameOutcome::unchanged, "Unchanged parts leave the frame unchanged");
    const auto readings = clock.readings;
    {
        auto outside = p.stage(CpuStage::layout);
        p.count(WorkCounter::nodes);
    }
    check(clock.readings == readings && p.snapshot().recorded == 3, "Scopes outside a frame are inactive");
}

void history_is_bounded() {
    ManualClock clock;
    auto p = profiler(clock, 3);
    for (int i = 1; i <= 5; ++i) {
        p.begin();
        clock.time += std::uint64_t(i);
        p.end(FrameOutcome::unchanged);
    }
    auto snapshot = p.snapshot();
    check(snapshot.capacity == 3 && snapshot.recorded == 5 && snapshot.evicted == 2, "The ring evicts its oldest");
    check(snapshot.frames.size() == 3 && snapshot.frames[0].sequence == 3 && snapshot.frames[2].sequence == 5,
          "A snapshot lists the kept frames oldest first");
    check(available(snapshot.frames[0].total, 3), "Kept frames keep their samples");
    snapshot = p.snapshot(2);
    check(snapshot.frames.size() == 2 && snapshot.frames[0].sequence == 4 && snapshot.total.available == 2 &&
              snapshot.total.min == 4u,
          "A window takes the newest frames and summarizes only them");
    check(p.snapshot(0).frames.empty() && !p.snapshot(0).total.min, "An empty window has no statistics");
}

void bounded_depth_drops_scopes() {
    ManualClock clock;
    auto p = profiler(clock);
    p.begin();
    {
        std::vector<std::unique_ptr<Held>> scopes;
        for (std::size_t i = 0; i < max_profile_depth; ++i) scopes.push_back(hold(p, CpuStage::layout));
        auto past = p.stage(CpuStage::paint); // One past the bound.
        clock.time += 10;
        while (!scopes.empty()) scopes.pop_back();
    }
    p.end(FrameOutcome::unchanged);
    const auto snapshot = p.snapshot();
    const auto& frame = snapshot.frames.at(0);
    check(frame.dropped_scopes == 1, "A scope past the depth bound is dropped");
    check(status(frame.stage(CpuStage::paint).inclusive, SampleStatus::dropped) &&
              status(frame.stage(CpuStage::paint).exclusive, SampleStatus::dropped),
          "The dropped stage is missing, not zero");
    check(available(frame.stage(CpuStage::layout).inclusive, 10) &&
              status(frame.stage(CpuStage::layout).exclusive, SampleStatus::dropped),
          "Enclosing stages keep inclusive time but cannot attribute exclusive time");
    check(frame.stage(CpuStage::layout).calls == max_profile_depth, "Measured scopes are counted");
}

void unbalanced_scopes_are_dropped() {
    ManualClock clock;
    auto p = profiler(clock);
    p.begin();
    auto outer = hold(p, CpuStage::style);
    auto inner = hold(p, CpuStage::layout);
    clock.time += 10;
    outer.reset(); // Out of order: style and the layout above it are dropped.
    inner.reset(); // Already dropped; closes nothing.
    {
        auto paint = p.stage(CpuStage::paint);
        clock.time += 4;
    }
    auto leaked = hold(p, CpuStage::semantics); // Left open past end().
    p.end(FrameOutcome::unchanged);
    p.begin();
    {
        auto reused = p.stage(CpuStage::style); // Reuses the leaked scope's depth.
        leaked.reset();                         // A scope of an earlier frame closes nothing.
        clock.time += 6;
    }
    p.end(FrameOutcome::unchanged);
    const auto snapshot = p.snapshot();
    const auto& first = snapshot.frames.at(0);
    check(first.dropped_scopes == 3, "Out-of-order and leaked scopes are dropped");
    check(status(first.stage(CpuStage::style).exclusive, SampleStatus::dropped) &&
              status(first.stage(CpuStage::layout).exclusive, SampleStatus::dropped) &&
              status(first.stage(CpuStage::semantics).exclusive, SampleStatus::dropped),
          "Dropped stages report dropped");
    check(available(first.stage(CpuStage::paint).exclusive, 4), "A balanced scope after the drop still measures");
    const auto& second = snapshot.frames.at(1);
    check(second.dropped_scopes == 0 && available(second.stage(CpuStage::style).exclusive, 6),
          "A stale scope does not close a later frame's scope");
}

void summaries_use_nearest_rank() {
    ManualClock clock;
    auto p = profiler(clock, 200);
    for (std::uint64_t i = 1; i <= 100; ++i) {
        p.begin();
        if (i % 2 == 0) {
            auto layout = p.stage(CpuStage::layout);
            clock.time += i;
        } else {
            clock.time += i;
        }
        p.end(FrameOutcome::unchanged);
    }
    const auto snapshot = p.snapshot();
    check(snapshot.total.available == 100 && snapshot.total.missing == 0, "Every total is available");
    check(snapshot.total.min == 1u && snapshot.total.max == 100u && snapshot.total.mean == 50u &&
              snapshot.total.median == 50u && snapshot.total.p95 == 95u && snapshot.total.p99 == 99u,
          "Nearest-rank statistics over 1..100");
    const auto& layout = snapshot.inclusive[std::size_t(CpuStage::layout)];
    check(layout.available == 50 && layout.min == 2u && layout.median == 50u && layout.p99 == 100u,
          "Stage summaries skip frames where the stage did not run");
}

void options_are_validated() {
    check(has(validate(ProfilingOptions{true, 0, nullptr}), "invalid_profiling_option", "/history_capacity"),
          "An empty history is rejected");
    check(has(validate(ProfilingOptions{true, max_profile_history + 1, nullptr}), "invalid_profiling_option",
              "/history_capacity"),
          "A history past the bound is rejected");
    check(!FrameProfiler::create({true, 0, nullptr}), "create rejects invalid options");
    check(validate(ProfilingOptions{}).empty() && FrameProfiler::create(), "Default options are valid");
    auto steady = FrameProfiler::create({true, 2, nullptr});
    steady.value->begin();
    steady.value->end(FrameOutcome::unchanged);
    check(steady.value->snapshot().total.available == 1, "The steady clock measures by default");
}

void clear_starts_a_new_session() {
    ManualClock clock;
    auto p = profiler(clock, 2);
    for (int i = 0; i < 3; ++i) {
        p.begin();
        p.end(FrameOutcome::unchanged);
    }
    p.begin();
    auto open = hold(p, CpuStage::layout);
    const auto session = p.snapshot().session;
    p.clear();
    check(!p.open(), "Clearing discards an open frame");
    open.reset();
    check(!p.end(FrameOutcome::accepted), "The discarded frame's end records nothing");
    auto snapshot = p.snapshot();
    check(snapshot.session == session + 1 && snapshot.recorded == 0 && snapshot.evicted == 0 && snapshot.frames.empty(),
          "Clearing starts an empty session");
    clock.time += 50;
    p.begin();
    p.end(FrameOutcome::unchanged);
    snapshot = p.snapshot();
    check(snapshot.frames.at(0).sequence == 1 && snapshot.frames.at(0).started == 0,
          "A new session numbers and times frames from its first");
}

} // namespace

int main() {
    try {
        disabled_profiling_reads_no_clock();
        nested_scopes_split_inclusive_and_exclusive();
        zero_is_measured_and_absence_is_not();
        nested_updates_record_one_frame();
        history_is_bounded();
        bounded_depth_drops_scopes();
        unbalanced_scopes_are_dropped();
        summaries_use_nearest_rank();
        options_are_validated();
        clear_starts_a_new_session();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "Profiling checks passed.\n";
    return 0;
}
