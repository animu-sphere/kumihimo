#pragma once

// Development tooling above kumihimo::core: snapshot bundle v1 members and a PNG encoder for completed frames.
// Not part of the core API; hosts and the kumihimo_snapshot CLI link it explicitly.
#include <kumihimo/inspection/offscreen_runner.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kumihimo {

// Snapshot bundle versioning is independent of UI document, replay, and semantic versions.
inline constexpr std::uint32_t snapshot_bundle_version = 1;
inline constexpr std::size_t max_snapshot_generations = 256;
// layout.json spellings of SizeSource, in enumerator order.
inline constexpr std::array<std::string_view, 14> layout_size_sources{
    "fixed",    "percent",   "min_content", "max_content", "fit_content", "aspect_ratio", "content",
    "viewport", "stretched", "grown",       "shrunk",      "offsets",     "layer",        "narrowed"};

// Host-declared bundle conditions. Identities are fixture names (1-256 UTF-8 bytes without ASCII controls).
struct SnapshotOptions {
    std::string producer;                // Tool or application that drove the run, e.g. "kumihimo_snapshot".
    std::optional<std::string> scenario; // Named host scenario, when the producer has one.
    // Text service the run actually used. Absent: the recording environment's declaration ("placeholder" or
    // "font-profile:<id>"). A host-local service names itself so consumers can refuse to reproduce it.
    std::optional<std::string> text_service;
    // Libraries that shaped and rasterized the run's text, e.g. BuiltinFontShaper::backend(). Absent for text
    // without font files, and when the host does not know them.
    std::optional<FontBackend> font_backend;
    // Glyph coverage source behind captured frames, e.g. "synthetic-fixture"; required when frames exist.
    std::optional<std::string> glyphs;
    // Replay generations to emit, strictly increasing. Empty: only the last generation.
    std::vector<std::size_t> generations;
    // Warnings that accompanied the run; written to diagnostics.json in order.
    std::vector<Diagnostic> diagnostics;
};

// One bundle member: a relative '/'-separated path and its exact bytes.
struct SnapshotFile {
    std::string path;
    std::string bytes;
    bool operator==(const SnapshotFile&) const = default;
};
// Members in path order. Equal inputs produce equal bundles, byte for byte.
struct SnapshotBundle {
    std::vector<SnapshotFile> files;
    const SnapshotFile* find(std::string_view path) const;
    bool operator==(const SnapshotBundle&) const = default;
};

// Builds manifest.json, recording.json, diagnostics.json and, per selected generation g, g<g>/semantics.json
// (Semantic JSON v1), g<g>/layout.json, g<g>/paint.json, g<g>/tree.txt and g<g>/frame.png when the run
// captured it. `run` must come from run_offscreen(recording). Missing frames are recorded with their reason.
// Option errors are invalid_bundle_option at /options/...; an out-of-range generation is out_of_range at
// /options/generations/<i>.
Result<SnapshotBundle> build_snapshot_bundle(const ReplayRecording& recording, const OffscreenRun& run,
                                             const SnapshotOptions& options);

// Writes every member below `directory`. The directory must be absent, empty, or hold only members of an
// earlier snapshot bundle, which are replaced; anything else is bundle_directory_not_empty and nothing is
// changed. Filesystem failures are bundle_io.
std::vector<Diagnostic> write_snapshot_bundle(const SnapshotBundle&, const std::filesystem::path& directory);

// Deterministic PNG (8-bit RGBA, sRGB chunk, fixed-Huffman deflate) of a completed rgba8_srgb frame.
// Rejects a pixel buffer that disagrees with its extent as capture_mismatch at /pixels.
Result<std::string> encode_png(const CapturedImage&);

inline constexpr std::uint32_t max_png_dimension = 16384;
inline constexpr std::uint64_t max_png_pixel_bytes = std::uint64_t(256) << 20;
// Decodes a non-interlaced 8-bit RGBA PNG (any filter, stored/fixed/dynamic deflate) into rgba8_srgb pixels,
// checking chunk CRCs and the Adler-32. Ancillary chunks are ignored. Anything else, an extent above
// max_png_dimension or more than max_png_pixel_bytes of pixels is invalid_png.
Result<CapturedImage> decode_png(std::string_view);

// Reading bounds. Each member also has its own bound when it is loaded.
inline constexpr std::size_t max_snapshot_entries = 2048;
inline constexpr std::size_t max_snapshot_file_bytes = std::size_t(64) << 20;
inline constexpr std::uint64_t max_snapshot_bundle_bytes = std::uint64_t(1) << 30;

// Reads the regular files of a bundle directory and of its immediate subdirectories, without interpreting them.
// A missing or unreadable directory or file is bundle_io; more than max_snapshot_entries entries, a file above
// max_snapshot_file_bytes or more than max_snapshot_bundle_bytes in all is bundle_limit, and nothing is
// returned. Deeper directories and entries that are not regular files are unlisted_member errors that
// accompany the returned members.
Result<SnapshotBundle> read_snapshot_bundle(const std::filesystem::path& directory);

// One generation of a loaded bundle. JSON members are kept as parsed values after validation.
struct LoadedSnapshotGeneration {
    std::uint64_t generation = 0;
    JsonValue entry;                    // The manifest's generation entry.
    std::optional<JsonValue> semantics; // Semantic JSON v1; absent when the manifest records it unavailable.
    JsonValue layout;
    JsonValue paint;
    std::optional<CapturedImage> frame; // Absent when the manifest records it unavailable.
};
struct LoadedSnapshotBundle {
    JsonValue manifest;
    ReplayRecording recording;
    JsonValue actions;
    JsonValue diagnostics;
    std::vector<LoadedSnapshotGeneration> generations; // In manifest order.
};

// Validates bundle v1 members and returns them loaded. Every problem is reported, and a value is returned only
// when there is none:
// - missing_member / unlisted_member at /<path>: a listed member is absent, or a member is not listed.
// - unsupported_version at the version field: a bundle or member version other than 1 (other replay versions
//   than 1 and 2). An unsupported bundle version stops validation.
// - invalid_member at /<path>[/<pointer>]: unparsable JSON, a schema violation, or a member that disagrees with
//   the manifest or another member (generation, node count, viewport, scale, counts, frame extent).
// - bundle_limit at /<path>: a member above its bound.
// - Diagnostics of load_replay, load_semantics and decode_png, relocated below their member's path.
Result<LoadedSnapshotBundle> load_snapshot_bundle(const SnapshotBundle&);
// read_snapshot_bundle followed by load_snapshot_bundle, with the diagnostics of both.
Result<LoadedSnapshotBundle> verify_snapshot_bundle(const std::filesystem::path& directory);

// Why one node of a loaded bundle has its size, from its layout.json explanation: per axis, what decided the
// size and the available, requested, natural and limit values, then the node's text measurements. `node` is an
// author ID or #<preorder index>; `generation` defaults to the last listed one. An unlisted generation or
// unknown node is not_found at /generation or /node; a display-none node or a bundle captured without
// explanations is unexplained at /node.
Result<std::string> explain_snapshot_layout(const LoadedSnapshotBundle&, std::string_view node,
                                            std::optional<std::uint64_t> generation = std::nullopt);

} // namespace kumihimo
