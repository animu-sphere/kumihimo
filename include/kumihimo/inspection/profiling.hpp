#pragma once

#include <kumihimo/ui/document.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <vector>

namespace kumihimo {

// Bounded CPU frame profiling: wall durations of coarse update stages and deterministic work counters, owned by
// the host, recorded on the thread that owns the profiled runtime, and kept apart from replay and snapshot data.

inline constexpr std::size_t default_profile_history = 600; // About 10 s at 60 updates per second.
inline constexpr std::size_t max_profile_history = 36000;
inline constexpr std::size_t max_profile_depth = 16; // Open stage scopes in one frame.

// Why a duration has or lacks a value. Only `available` carries nanoseconds; a measured zero is available with 0.
enum class SampleStatus : std::uint8_t {
    not_applicable, // Nothing of this kind belongs to the record.
    available,
    pending,     // Measured, but the result has not arrived yet.
    unsupported, // The producer cannot measure it.
    skipped,     // The stage did not run in this frame.
    dropped,     // The measurement was abandoned to keep within a bound.
    failed,      // The producer tried and failed.
};

struct DurationSample {
    SampleStatus status = SampleStatus::not_applicable;
    std::optional<std::uint64_t> nanoseconds; // Present exactly when available.
    static DurationSample measured(std::uint64_t nanoseconds) { return {SampleStatus::available, nanoseconds}; }
    static DurationSample missing(SampleStatus status) { return {status, std::nullopt}; }
    bool operator==(const DurationSample&) const = default;
};

// Coarse CPU stages of one update. A stage scope opened inside another is counted in the outer stage's inclusive
// time and excluded from its exclusive time.
enum class CpuStage : std::uint8_t {
    document_update, // Composition, lowering and validation of the document.
    reactive,        // Evaluation of reactive computations, where a producer separates it.
    commands,        // Application command handlers.
    style,           // Style resolution.
    layout,          // Measurement and placement.
    text,            // Text shaping and measurement, where a producer separates it.
    semantics,       // Semantic projection and inspection capture.
    paint,           // Paint list generation.
    render_prepare,  // Backend resource preparation for a paint list.
    command_record,  // GPU command recording.
    scalar_raster,   // Rasterization by the scalar CPU reference backend.
    count,
};
inline constexpr std::size_t cpu_stage_count = std::size_t(CpuStage::count);

// Deterministic work a frame did. Absent counters were not observed in that frame; a present 0 was.
enum class WorkCounter : std::uint8_t {
    commands,       // Command executions, failed ones included.
    nodes,          // Nodes in the presentation the frame accepted.
    layout_passes,  // Layout computations.
    semantic_nodes, // Semantic entries captured.
    draw_commands,  // Paint commands built.
    // Successful renderer submissions and what they drew, counted only when a submission succeeds.
    submissions,
    draw_calls,    // GPU draw calls recorded.
    primitives,    // GPU primitives recorded.
    upload_bytes,  // Bytes a GPU submission uploads.
    layers,        // Layer surfaces composed.
    render_passes, // GPU render passes the renderer begins; not the host's own.
    raster_pixels, // Target pixels the scalar CPU backend rasterized.
    // Resources held for frames the host has not retired, set at each successful submission.
    pending_uploads,
    retiring_shaders,
    // Intermediate surfaces the renderer holds for layers and backdrop blurs, reusable ones included, set likewise.
    surfaces,
    surface_bytes, // The device memory allocated for them.
    // Distinct glyphs that preparing text asked the host's GlyphCache for: those it held, those it had to rasterize, and
    // the ones it dropped for room.
    glyph_hits,
    glyph_misses,
    glyph_evictions,
    cached_glyphs, // What the cache holds after the preparation, and the bytes of its coverage.
    cached_glyph_bytes,
    // The glyph atlases prepared: distinct glyphs placed, pages, the bytes of their coverage, and the part of these
    // that glyphs and the texels around them take.
    atlas_glyphs,
    atlas_pages,
    atlas_bytes,
    atlas_used_bytes,
    count,
};
inline constexpr std::size_t work_counter_count = std::size_t(WorkCounter::count);

std::string_view to_string(SampleStatus);
std::string_view to_string(CpuStage);
std::string_view to_string(WorkCounter);

// Monotonic nanoseconds. Readings never decrease; a reading below an earlier one counts as no elapsed time.
class ProfileClock {
public:
    virtual ~ProfileClock() = default;
    virtual std::uint64_t now() noexcept = 0;
};
// std::chrono::steady_clock. Wall time, not the thread's CPU time.
ProfileClock& steady_profile_clock() noexcept;

struct ProfilingOptions {
    bool enabled = false;
    std::size_t history_capacity = default_profile_history; // 1 to max_profile_history frames.
    ProfileClock* clock = nullptr;                          // Optional; the steady clock otherwise.
};

enum class FrameOutcome : std::uint8_t {
    accepted,  // A new presentation was accepted.
    unchanged, // Handled without a new presentation.
    rejected,  // The attempt failed; the accepted presentation stayed.
};
std::string_view to_string(FrameOutcome);

struct StageProfile {
    std::uint32_t calls = 0; // Measured scopes; dropped ones are not counted.
    DurationSample inclusive;
    DurationSample exclusive;
    bool operator==(const StageProfile&) const = default;
};

// One update attempt, from begin() to end().
struct FrameProfile {
    std::uint64_t sequence = 0;              // 1 for the session's first frame, then one more per frame.
    std::optional<std::uint64_t> host_frame; // The host's logical frame, when it declared one.
    std::optional<std::uint64_t> generation; // The accepted presentation's generation, when it declared one.
    FrameOutcome outcome = FrameOutcome::unchanged;
    std::optional<std::uint64_t> submission; // The renderer's frame number of the last successful submission.
    // The GPU interval of that submission's UI commands: pending until the renderer reads it after the host retired
    // the frame, and not applicable for a renderer without a GPU.
    DurationSample gpu;
    std::uint64_t gpu_ticket = 0; // Identifies the GPU result this frame waited for; 0 when none was requested.
    std::uint64_t started = 0;    // Nanoseconds from the session's first frame to this one's begin().
    DurationSample total;         // begin() to end().
    std::array<StageProfile, cpu_stage_count> stages{};
    std::array<std::optional<std::uint64_t>, work_counter_count> counters{};
    std::uint32_t dropped_scopes = 0; // Scopes past max_profile_depth, left open at end() or closed out of order.
    const StageProfile& stage(CpuStage s) const { return stages[std::size_t(s)]; }
    std::optional<std::uint64_t> counter(WorkCounter c) const { return counters[std::size_t(c)]; }
    bool operator==(const FrameProfile&) const = default;
};

// Statistics over the available samples of a window; other statuses are counted, never read as zero. Percentiles
// use the nearest rank: the smallest sample with at least that share of the samples at or below it.
struct DurationSummary {
    std::size_t available = 0;
    std::size_t missing = 0; // Pending, unsupported, dropped or failed; skipped and not applicable are neither.
    std::optional<std::uint64_t> min, max, mean, median, p95, p99; // Present when available > 0; mean rounds down.
    bool operator==(const DurationSummary&) const = default;
};

// An owned copy of the history, oldest first, with summaries of its frames.
struct ProfilingSnapshot {
    std::uint64_t session = 0;
    std::size_t capacity = 0;
    std::uint64_t recorded = 0; // Frames ended this session.
    std::uint64_t evicted = 0;  // Frames the history overwrote.
    std::vector<FrameProfile> frames;
    // GPU results whose frame was evicted, or whose submission another one of the same frame replaced.
    std::uint64_t discarded_gpu = 0;
    DurationSummary total;
    DurationSummary gpu;
    std::array<DurationSummary, cpu_stage_count> inclusive{};
    std::array<DurationSummary, cpu_stage_count> exclusive{};
    bool operator==(const ProfilingSnapshot&) const = default;
};

class FrameProfiler;

// Measures one stage from construction to destruction while its frame is open. Inactive, reading no clock, when
// profiling is off, no frame is open or the profiler is absent. Keep scopes local, so they close in reverse order.
class ProfileScope final {
public:
    ProfileScope(const ProfileScope&) = delete;
    ProfileScope& operator=(const ProfileScope&) = delete;
    ~ProfileScope() { close(); }
    void close() noexcept; // Ends the measurement early; later calls and destruction do nothing.

private:
    friend class FrameProfiler;
    friend ProfileScope profile_stage(FrameProfiler*, CpuStage);
    ProfileScope() = default;
    ProfileScope(FrameProfiler* profiler, std::uint64_t token, std::size_t depth)
        : profiler_(profiler), token_(token), depth_(depth) {}
    FrameProfiler* profiler_ = nullptr;
    std::uint64_t token_ = 0;
    std::size_t depth_ = 0;
};

// Records frames into a bounded history the host owns. While disabled it reads no clock and allocates nothing;
// the history is allocated at the first enabled frame. begin() inside an open frame nests: only the outermost
// begin() and end() delimit the frame, so an update that calls another, or a host frame around several updates,
// records one frame. Every end() folds its outcome into the frame: accepted when any part accepted a
// presentation, else rejected when any part was rejected, else unchanged. The frame keeps the last generation an
// end() declared. Do not move a profiler while a frame is open.
class FrameProfiler final {
public:
    static Result<FrameProfiler> create(ProfilingOptions = {});
    FrameProfiler(FrameProfiler&&) noexcept = default;
    FrameProfiler& operator=(FrameProfiler&&) noexcept = default;

    bool enabled() const noexcept { return enabled_; }
    // Takes effect at the next outermost begin(); an open frame completes as it started.
    void enable(bool on) noexcept { enabled_ = on; }

    void begin(std::optional<std::uint64_t> host_frame = std::nullopt);
    ProfileScope stage(CpuStage);
    void count(WorkCounter, std::uint64_t amount = 1) noexcept; // Adds to the open frame's counter.
    void set(WorkCounter, std::uint64_t value) noexcept;        // Replaces the open frame's counter.
    // Records a renderer's successful submission of this frame number in the open frame and counts it.
    void submitted(std::uint64_t frame) noexcept;
    // For a renderer that measures its GPU work, after submitted(). gpu_pending marks that submission's interval as
    // pending and returns the ticket its result needs, or 0 when no frame is recorded; gpu_missing records why there
    // will be none.
    std::uint64_t gpu_pending() noexcept;
    void gpu_missing(SampleStatus) noexcept;
    // Joins a result with the frame that waits for its ticket, open or in the history, in any order and whether or
    // not the profiler is still enabled. Returns false when no frame of this session waits for it.
    bool gpu_result(std::uint64_t ticket, DurationSample) noexcept;
    // Ends the outermost frame and records it; the sequence it recorded, or nothing for an inner or inactive end.
    std::optional<std::uint64_t> end(FrameOutcome, std::optional<std::uint64_t> generation = std::nullopt);
    bool open() const noexcept { return depth_ > 0; }
    bool recording() const noexcept { return depth_ > 0 && active_; } // An open frame of an enabled profiler.

    // The last `window` frames, at most the history's.
    ProfilingSnapshot snapshot(std::size_t window = std::numeric_limits<std::size_t>::max()) const;
    // Drops the history and any open frame, and starts a new session.
    void clear() noexcept;

private:
    friend class ProfileScope;
    struct Open {
        CpuStage stage = CpuStage::document_update;
        std::uint64_t start = 0;
        std::uint64_t children = 0;
        std::uint64_t token = 0;
    };
    explicit FrameProfiler(ProfilingOptions);
    void close(const ProfileScope&) noexcept;
    void drop(CpuStage) noexcept;
    std::uint64_t now() const noexcept;

    ProfileClock* clock_ = nullptr;
    bool enabled_ = false;
    std::size_t capacity_ = default_profile_history;
    std::uint64_t session_ = 1;
    std::uint64_t tokens_ = 0; // Identifies each opened scope, so a stale one closes nothing.
    std::size_t depth_ = 0;    // Nested begin() calls; 0 when no frame is open.
    bool active_ = false;      // Whether the open frame records.
    std::optional<std::uint64_t> origin_;
    FrameProfile frame_;
    std::uint64_t frame_start_ = 0;
    std::array<Open, max_profile_depth> stack_{};
    std::size_t open_ = 0;
    std::array<bool, cpu_stage_count> inclusive_dropped_{};
    std::array<bool, cpu_stage_count> exclusive_dropped_{};
    std::array<std::uint64_t, cpu_stage_count> inclusive_{};
    std::array<std::uint64_t, cpu_stage_count> exclusive_{};
    std::vector<FrameProfile> history_;
    std::size_t next_ = 0; // Where the next frame goes once the history is full.
    std::uint64_t recorded_ = 0;
    std::uint64_t evicted_ = 0;
    std::uint64_t tickets_ = 0;         // Issued GPU tickets; clear() keeps counting, so none repeats.
    std::uint64_t session_tickets_ = 0; // Those issued before this session.
    std::uint64_t discarded_gpu_ = 0;
};

// The stage scope of a profiler that may be absent.
ProfileScope profile_stage(FrameProfiler*, CpuStage);

std::vector<Diagnostic> validate(const ProfilingOptions&);

} // namespace kumihimo
