#pragma once

#include <kumihimo/inspection/profiling.hpp>
#include <kumihimo/render/draw_list.hpp>
#include <kumihimo/text/glyph_cache.hpp>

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

} // namespace kumihimo
