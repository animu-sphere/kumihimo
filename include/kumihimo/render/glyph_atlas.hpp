#pragma once

#include <kumihimo/inspection/profiling.hpp>
#include <kumihimo/render/draw_list.hpp>
#include <kumihimo/text/glyph_cache.hpp>
#include <cstdint>
#include <memory>
#include <vector>

namespace kumihimo {

struct GlyphAtlasLimits {
    std::uint32_t page_size = 256; // Square physical pixels, inclusive [4, 2048].
    std::uint32_t pages = 16;      // Inclusive [1, 64].
    // Maximum glyph occurrences, including whitespace. Glyphs too far outside their clip to show do not count.
    std::size_t glyphs = 4096;
    // Runs whose requested font (GlyphRun::font) is listed stay DrawGlyphRun commands in
    // place, for a backend that draws them itself, such as placeholder text in Vulkan. They
    // request no raster and count against no limit.
    std::vector<FontId> pass_through_fonts;
};

// Immutable after preparation. Upload as white RGB with coverage in straight alpha,
// one mip level, linear filtering and clamp-to-edge. One transparent texel surrounds ink.
struct GlyphAtlasPage {
    ImageHandle image;
    std::uint32_t size = 0;
    std::vector<std::uint8_t> coverage;
    bool operator==(const GlyphAtlasPage&) const = default;
};
struct GlyphAtlasFrame {
    UiDrawList draw_list;
    std::vector<GlyphAtlasPage> pages;
    bool operator==(const GlyphAtlasFrame&) const = default;
};

// Frame-local shelf packing, independent of any backend. Replaces each DrawGlyphRun
// not passed through with DrawImages, preserving order, clips, transforms, baselines and tint. Empty
// bitmaps draw nothing, nor do glyphs outside their clip, so text scrolled out of view takes no room. The host supplies a nonzero consecutive handle range unused
// by the source list and binds/uploads pages before submission. Do not replace faces
// during preparation; reshape old runs after face replacement. No baseline snapping.
// Output owns all bytes and can outlive cache/font services; GPU copies and bindings
// must remain alive through their last referencing frame's completion and retirement.
// A profiler with an open frame counts the glyphs the cache held or rasterized, what it holds, and the atlas.
Result<GlyphAtlasFrame> prepare_glyph_atlas(const UiDrawList&, GlyphCache&, float device_scale, ImageHandle first_image,
                                            GlyphAtlasLimits = {}, FrameProfiler* = nullptr);

// New texels of one page: `width` by `height` bytes of coverage from (x, y), rows from the top and tightly packed.
// They include the transparent texel around each glyph, so a page needs no clearing before its first upload.
struct GlyphAtlasUpload {
    ImageHandle image;
    std::uint32_t x = 0, y = 0, width = 0, height = 0;
    std::vector<std::uint8_t> coverage;
    bool operator==(const GlyphAtlasUpload&) const = default;
};
struct GlyphAtlasUpdate {
    UiDrawList draw_list;
    std::vector<GlyphAtlasUpload> uploads;
    bool operator==(const GlyphAtlasUpdate&) const = default;
};

// A glyph atlas that lasts from frame to frame, so a frame uploads only the glyphs that no page holds yet. Lowers a
// list as prepare_glyph_atlas does, under the same limits and diagnostics. The host makes one image of
// limits.page_size for each handle when an upload first names it, and keeps its contents and its binding.
//
// No upload touches a texel that an unretired frame may read: glyphs are only added to the free room of a page, and a
// page is emptied for new ones only when the prepared list needs none of its glyphs and every frame that used it is
// retired. The least recently used one goes first. A glyph belongs to its face revision, so a replaced face never
// shows an old glyph. Single-threaded; the borrowed cache must outlive it.
class GlyphAtlas {
public:
    explicit GlyphAtlas(GlyphCache&, ImageHandle first_image, GlyphAtlasLimits = {});
    ~GlyphAtlas();
    GlyphAtlas(GlyphAtlas&&) noexcept;
    GlyphAtlas& operator=(GlyphAtlas&&) noexcept;

    // The list to draw and what to upload before it is drawn. The same uploads are returned again until submitted().
    // Fails with glyph_atlas_full when the list does not fit in empty pages, and with glyph_atlas_busy when it does not
    // fit in what unretired frames leave free: retire them and prepare again. A failure returns no list and keeps the
    // pages usable. With a profiler, the atlas counters are what the pages hold afterwards.
    Result<GlyphAtlasUpdate> prepare(const UiDrawList&, float device_scale, FrameProfiler* = nullptr);
    // The last prepare() succeeded and the host submitted its uploads and its list to the GPU as this frame. Frame
    // numbers increase. Leave it out for a frame that is dropped.
    void submitted(std::uint64_t frame);
    void retire(std::uint64_t completed_frame); // Every frame up to this one completed.
    // Forgets every glyph, for a host that destroyed or lost its images. No unretired frame may still read them.
    void reset();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace kumihimo
