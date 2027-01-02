#include <kumihimo/inspection/profiling.hpp>
#include <algorithm>
#include <chrono>

namespace kumihimo {
namespace {

class SteadyClock final : public ProfileClock {
public:
    std::uint64_t now() noexcept override {
        return std::uint64_t(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());
    }
};

std::uint64_t elapsed(std::uint64_t from, std::uint64_t to) noexcept { return to > from ? to - from : 0; }

std::uint64_t saturating_add(std::uint64_t a, std::uint64_t b) noexcept {
    return b > std::numeric_limits<std::uint64_t>::max() - a ? std::numeric_limits<std::uint64_t>::max() : a + b;
}

bool missing(SampleStatus status) {
    return status == SampleStatus::pending || status == SampleStatus::unsupported || status == SampleStatus::dropped ||
           status == SampleStatus::failed;
}

// Nearest rank of a share in percent among n sorted samples.
std::uint64_t rank(const std::vector<std::uint64_t>& sorted, std::size_t percent) {
    const auto n = sorted.size();
    const auto r = (percent * n + 99) / 100;
    return sorted[std::max<std::size_t>(r, 1) - 1];
}

template<class Read> DurationSummary summarize(const std::vector<FrameProfile>& frames, Read read) {
    DurationSummary summary;
    std::vector<std::uint64_t> values;
    values.reserve(frames.size());
    for (const auto& frame : frames) {
        const DurationSample& sample = read(frame);
        if (sample.status == SampleStatus::available && sample.nanoseconds)
            values.push_back(*sample.nanoseconds);
        else if (missing(sample.status))
            ++summary.missing;
    }
    summary.available = values.size();
    if (values.empty()) return summary;
    std::sort(values.begin(), values.end());
    long double sum = 0;
    for (auto v : values) sum += static_cast<long double>(v);
    summary.min = values.front();
    summary.max = values.back();
    summary.mean = std::min<std::uint64_t>(std::uint64_t(sum / static_cast<long double>(values.size())), values.back());
    summary.median = rank(values, 50);
    summary.p95 = rank(values, 95);
    summary.p99 = rank(values, 99);
    return summary;
}

} // namespace

std::string_view to_string(SampleStatus status) {
    switch (status) {
        case SampleStatus::not_applicable:
            return "not_applicable";
        case SampleStatus::available:
            return "available";
        case SampleStatus::pending:
            return "pending";
        case SampleStatus::unsupported:
            return "unsupported";
        case SampleStatus::skipped:
            return "skipped";
        case SampleStatus::dropped:
            return "dropped";
        case SampleStatus::failed:
            return "failed";
    }
    return "unknown";
}

std::string_view to_string(FrameOutcome outcome) {
    switch (outcome) {
        case FrameOutcome::accepted:
            return "accepted";
        case FrameOutcome::unchanged:
            return "unchanged";
        case FrameOutcome::rejected:
            return "rejected";
    }
    return "unknown";
}

std::string_view to_string(CpuStage stage) {
    switch (stage) {
        case CpuStage::document_update:
            return "document_update";
        case CpuStage::reactive:
            return "reactive";
        case CpuStage::commands:
            return "commands";
        case CpuStage::style:
            return "style";
        case CpuStage::layout:
            return "layout";
        case CpuStage::text:
            return "text";
        case CpuStage::semantics:
            return "semantics";
        case CpuStage::paint:
            return "paint";
        case CpuStage::render_prepare:
            return "render_prepare";
        case CpuStage::command_record:
            return "command_record";
        case CpuStage::scalar_raster:
            return "scalar_raster";
        case CpuStage::count:
            break;
    }
    return "unknown";
}

std::string_view to_string(WorkCounter counter) {
    switch (counter) {
        case WorkCounter::commands:
            return "commands";
        case WorkCounter::nodes:
            return "nodes";
        case WorkCounter::layout_passes:
            return "layout_passes";
        case WorkCounter::semantic_nodes:
            return "semantic_nodes";
        case WorkCounter::draw_commands:
            return "draw_commands";
        case WorkCounter::submissions:
            return "submissions";
        case WorkCounter::draw_calls:
            return "draw_calls";
        case WorkCounter::primitives:
            return "primitives";
        case WorkCounter::upload_bytes:
            return "upload_bytes";
        case WorkCounter::layers:
            return "layers";
        case WorkCounter::render_passes:
            return "render_passes";
        case WorkCounter::raster_pixels:
            return "raster_pixels";
        case WorkCounter::pending_uploads:
            return "pending_uploads";
        case WorkCounter::retiring_shaders:
            return "retiring_shaders";
        case WorkCounter::surfaces:
            return "surfaces";
        case WorkCounter::surface_bytes:
            return "surface_bytes";
        case WorkCounter::glyph_hits:
            return "glyph_hits";
        case WorkCounter::glyph_misses:
            return "glyph_misses";
        case WorkCounter::glyph_evictions:
            return "glyph_evictions";
        case WorkCounter::cached_glyphs:
            return "cached_glyphs";
        case WorkCounter::cached_glyph_bytes:
            return "cached_glyph_bytes";
        case WorkCounter::atlas_glyphs:
            return "atlas_glyphs";
        case WorkCounter::atlas_pages:
            return "atlas_pages";
        case WorkCounter::atlas_bytes:
            return "atlas_bytes";
        case WorkCounter::atlas_used_bytes:
            return "atlas_used_bytes";
        case WorkCounter::count:
            break;
    }
    return "unknown";
}

ProfileClock& steady_profile_clock() noexcept {
    static SteadyClock clock;
    return clock;
}

std::vector<Diagnostic> validate(const ProfilingOptions& options) {
    std::vector<Diagnostic> diagnostics;
    if (options.history_capacity == 0 || options.history_capacity > max_profile_history)
        diagnostics.push_back({"invalid_profiling_option", Severity::error, "/history_capacity",
                               "The profile history holds 1 to " + std::to_string(max_profile_history) + " frames."});
    return diagnostics;
}

Result<FrameProfiler> FrameProfiler::create(ProfilingOptions options) {
    Result<FrameProfiler> result;
    result.diagnostics = validate(options);
    if (result.diagnostics.empty()) result.value.emplace(FrameProfiler(options));
    return result;
}

FrameProfiler::FrameProfiler(ProfilingOptions options)
    : clock_(options.clock ? options.clock : &steady_profile_clock()), enabled_(options.enabled),
      capacity_(options.history_capacity) {}

std::uint64_t FrameProfiler::now() const noexcept { return clock_->now(); }

void FrameProfiler::begin(std::optional<std::uint64_t> host_frame) {
    if (depth_++ > 0) return;
    active_ = enabled_;
    if (!active_) return;
    if (history_.capacity() < capacity_) history_.reserve(capacity_);
    frame_start_ = now();
    if (!origin_) origin_ = frame_start_;
    frame_ = {};
    frame_.host_frame = host_frame;
    frame_.started = elapsed(*origin_, frame_start_);
    open_ = 0;
    inclusive_dropped_ = {};
    exclusive_dropped_ = {};
    inclusive_ = {};
    exclusive_ = {};
}

ProfileScope FrameProfiler::stage(CpuStage stage) {
    if (depth_ == 0 || !active_) return ProfileScope{};
    if (open_ == max_profile_depth) {
        drop(stage);
        return ProfileScope{};
    }
    stack_[open_] = {stage, now(), 0, ++tokens_};
    return ProfileScope(this, tokens_, open_++);
}

void FrameProfiler::drop(CpuStage stage) noexcept {
    ++frame_.dropped_scopes;
    bool enclosing = false;
    for (std::size_t i = 0; i < open_; ++i) {
        exclusive_dropped_[std::size_t(stack_[i].stage)] = true;
        enclosing = enclosing || stack_[i].stage == stage;
    }
    exclusive_dropped_[std::size_t(stage)] = true;
    if (!enclosing) inclusive_dropped_[std::size_t(stage)] = true;
}

void FrameProfiler::close(const ProfileScope& scope) noexcept {
    if (!active_ || scope.depth_ >= open_ || stack_[scope.depth_].token != scope.token_) return;
    if (scope.depth_ + 1 != open_) {
        // Closed out of order: the scopes above it can no longer be attributed, so drop them with it.
        while (open_ > scope.depth_) {
            --open_;
            drop(stack_[open_].stage);
        }
        return;
    }
    const auto end = now();
    const Open top = stack_[--open_];
    const auto span = elapsed(top.start, end);
    const auto s = std::size_t(top.stage);
    auto& stage = frame_.stages[s];
    ++stage.calls;
    exclusive_[s] = saturating_add(exclusive_[s], span - std::min(top.children, span));
    const bool recursive = std::any_of(stack_.begin(), stack_.begin() + std::ptrdiff_t(open_),
                                       [&](const Open& o) { return o.stage == top.stage; });
    if (!recursive) inclusive_[s] = saturating_add(inclusive_[s], span);
    if (open_ > 0) stack_[open_ - 1].children = saturating_add(stack_[open_ - 1].children, span);
}

void FrameProfiler::count(WorkCounter counter, std::uint64_t amount) noexcept {
    if (depth_ == 0 || !active_) return;
    auto& value = frame_.counters[std::size_t(counter)];
    value = saturating_add(value.value_or(0), amount);
}

void FrameProfiler::set(WorkCounter counter, std::uint64_t value) noexcept {
    if (depth_ == 0 || !active_) return;
    frame_.counters[std::size_t(counter)] = value;
}

void FrameProfiler::submitted(std::uint64_t frame) noexcept {
    if (depth_ == 0 || !active_) return;
    frame_.submission = frame;
    frame_.gpu = {};
    frame_.gpu_ticket = 0;
    count(WorkCounter::submissions);
}

std::uint64_t FrameProfiler::gpu_pending() noexcept {
    if (!recording()) return 0;
    frame_.gpu = DurationSample::missing(SampleStatus::pending);
    return frame_.gpu_ticket = ++tickets_;
}

void FrameProfiler::gpu_missing(SampleStatus status) noexcept {
    if (recording()) frame_.gpu = DurationSample::missing(status);
}

bool FrameProfiler::gpu_result(std::uint64_t ticket, DurationSample sample) noexcept {
    if (ticket <= session_tickets_ || ticket > tickets_) return false;
    const auto join = [&](FrameProfile& frame) {
        if (frame.gpu_ticket != ticket || frame.gpu.status != SampleStatus::pending) return false;
        frame.gpu = sample;
        return true;
    };
    if (recording() && join(frame_)) return true;
    // Newest first: results arrive within a few frames, and tickets grow with the history.
    const auto n = history_.size();
    const auto oldest = n < capacity_ ? 0 : next_;
    for (std::size_t i = n; i-- > 0;) {
        auto& frame = history_[(oldest + i) % n];
        if (join(frame)) return true;
        if (frame.gpu_ticket != 0 && frame.gpu_ticket <= ticket) break;
    }
    ++discarded_gpu_;
    return false;
}

std::optional<std::uint64_t> FrameProfiler::end(FrameOutcome outcome, std::optional<std::uint64_t> generation) {
    if (depth_ == 0) return std::nullopt;
    if (active_) {
        if (outcome == FrameOutcome::accepted || frame_.outcome == FrameOutcome::accepted)
            frame_.outcome = FrameOutcome::accepted;
        else if (outcome == FrameOutcome::rejected)
            frame_.outcome = FrameOutcome::rejected;
        if (generation) frame_.generation = generation;
    }
    if (--depth_ > 0 || !active_) return std::nullopt;
    active_ = false;
    const auto end = now();
    while (open_ > 0) {
        --open_;
        drop(stack_[open_].stage);
    }
    frame_.total = DurationSample::measured(elapsed(frame_start_, end));
    for (std::size_t s = 0; s < cpu_stage_count; ++s) {
        auto& stage = frame_.stages[s];
        const auto sample = [&](bool dropped, std::uint64_t value) {
            if (dropped) return DurationSample::missing(SampleStatus::dropped);
            if (stage.calls == 0) return DurationSample::missing(SampleStatus::skipped);
            return DurationSample::measured(value);
        };
        stage.inclusive = sample(inclusive_dropped_[s], inclusive_[s]);
        stage.exclusive = sample(exclusive_dropped_[s], exclusive_[s]);
    }
    frame_.sequence = ++recorded_;
    if (history_.size() < capacity_) {
        history_.push_back(frame_);
    } else {
        history_[next_] = frame_;
        next_ = (next_ + 1) % capacity_;
        ++evicted_;
    }
    return frame_.sequence;
}

ProfilingSnapshot FrameProfiler::snapshot(std::size_t window) const {
    ProfilingSnapshot snapshot;
    snapshot.session = session_;
    snapshot.capacity = capacity_;
    snapshot.recorded = recorded_;
    snapshot.evicted = evicted_;
    snapshot.discarded_gpu = discarded_gpu_;
    const auto n = std::min(window, history_.size());
    snapshot.frames.reserve(n);
    const auto oldest = history_.size() < capacity_ ? 0 : next_;
    for (std::size_t i = history_.size() - n; i < history_.size(); ++i)
        snapshot.frames.push_back(history_[(oldest + i) % history_.size()]);
    snapshot.total = summarize(snapshot.frames, [](const FrameProfile& f) -> const DurationSample& { return f.total; });
    snapshot.gpu = summarize(snapshot.frames, [](const FrameProfile& f) -> const DurationSample& { return f.gpu; });
    for (std::size_t s = 0; s < cpu_stage_count; ++s) {
        snapshot.inclusive[s] = summarize(
            snapshot.frames, [s](const FrameProfile& f) -> const DurationSample& { return f.stages[s].inclusive; });
        snapshot.exclusive[s] = summarize(
            snapshot.frames, [s](const FrameProfile& f) -> const DurationSample& { return f.stages[s].exclusive; });
    }
    return snapshot;
}

void FrameProfiler::clear() noexcept {
    history_.clear();
    next_ = 0;
    recorded_ = 0;
    evicted_ = 0;
    session_tickets_ = tickets_;
    discarded_gpu_ = 0;
    origin_.reset();
    ++session_;
    depth_ = 0;
    active_ = false;
    open_ = 0;
}

void ProfileScope::close() noexcept {
    if (profiler_) profiler_->close(*this);
    profiler_ = nullptr;
}

ProfileScope profile_stage(FrameProfiler* profiler, CpuStage stage) {
    if (!profiler) return ProfileScope{};
    return profiler->stage(stage);
}

} // namespace kumihimo
