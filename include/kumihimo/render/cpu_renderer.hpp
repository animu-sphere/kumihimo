#pragma once

#include <kumihimo/inspection/profiling.hpp>
#include <kumihimo/render/capture.hpp>
#include <kumihimo/render/glyph_atlas.hpp>
#include <kumihimo/render/renderer.hpp>
#include <map>
#include <span>

namespace kumihimo {
inline constexpr std::size_t max_cpu_pixel_bytes = std::size_t(256) << 20;
inline constexpr std::size_t max_cpu_images = 64;
enum class CpuImageEncoding : std::uint8_t { rgba8_srgb, rgba8_unorm };
struct CpuImage {
    CaptureExtent extent;
    std::span<const std::uint8_t> pixels;
    CpuImageEncoding encoding = CpuImageEncoding::rgba8_srgb;
    ImageAlpha alpha = ImageAlpha::straight;
};
struct CpuTarget {
    CaptureExtent extent;
    std::span<std::uint8_t> pixels; // Borrowed top-down, tightly packed RGBA8 sRGB.
};

// Scalar, synchronous reference implementation. No SDK, window, or external IO.
// Successful submit composites over existing target bytes; the host clears them.
class CpuRenderer final : public UiRenderer {
public:
    void set_target(CpuTarget target) { target_ = target; }
    // Optional and host-owned. Each submit is timed as scalar_raster in the profiler's open frame; a successful
    // one also records its frame number, its target pixels and its layers there. A rejected one records only time.
    void set_profiler(FrameProfiler* profiler) { profiler_ = profiler; }
    // Copies image bytes. Replacement/removal requires retirement, even if clipped.
    std::vector<Diagnostic> bind_image(ImageHandle, CpuImage);
    std::vector<Diagnostic> unbind_image(ImageHandle);
    std::vector<Diagnostic> submit(const FrameInfo&, const UiDrawList&) override;
    void retire(std::uint64_t completed_frame) override;
    // Procedural fill commands in the last successful submission. This reference backend executes no
    // shaders: each drew its declared color/gradient fallback, or nothing for a transparent one.
    std::uint64_t procedural_fallbacks() const { return procedural_fallbacks_; }
    // Custom-shape commands in the last successful submission, each drawn with its built-in
    // `shape`/`corner_radius` fallback because this backend executes no distance shaders.
    std::uint64_t custom_shape_fallbacks() const { return custom_shape_fallbacks_; }
    // Likewise for layer effects: their layers compose as they were painted.
    std::uint64_t layer_effect_fallbacks() const { return layer_effect_fallbacks_; }
    // PushLayer commands in the last successful submission. Each opens a transparent surface of
    // premultiplied linear float color over the pixels of its clip, which its PopLayer composes once;
    // open surfaces (16 bytes per pixel) must fit max_cpu_pixel_bytes together.
    std::uint64_t layers() const { return layers_; }

private:
    friend class CpuFrameCapture;
    struct Image {
        CaptureExtent extent;
        std::vector<std::uint8_t> pixels;
        CpuImageEncoding encoding;
        ImageAlpha alpha;
        std::uint64_t last_frame = 0;
    };
    CpuTarget target_;
    FrameProfiler* profiler_ = nullptr;
    std::map<std::uint64_t, Image> images_;
    std::uint64_t submitted_ = 0, retired_ = 0, procedural_fallbacks_ = 0, custom_shape_fallbacks_ = 0, layers_ = 0,
                  layer_effect_fallbacks_ = 0;
};

// Owns a transparent target per call and returns completed, owned bytes. Optional
// cache is borrowed for this adapter's lifetime; glyphs use ordinary atlas lowering.
class CpuFrameCapture final : public FrameCapture {
public:
    explicit CpuFrameCapture(GlyphCache* glyphs = nullptr) : glyphs_(glyphs) {}
    CaptureBackend backend() const override { return {"cpu-scalar", "scalar-rgba8"}; }
    std::vector<Diagnostic> bind_image(ImageHandle, CpuImage);
    std::vector<Diagnostic> unbind_image(ImageHandle);
    Result<CapturedImage> capture(const CaptureRequest&) override;
    // As CpuRenderer's, and counts the glyph cache and atlas work of each capture.
    void set_profiler(FrameProfiler* profiler) {
        profiler_ = profiler;
        renderer_.set_profiler(profiler);
    }

private:
    CpuRenderer renderer_;
    GlyphCache* glyphs_;
    FrameProfiler* profiler_ = nullptr;
    bool capturing_ = false;
};
} // namespace kumihimo
