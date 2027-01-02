#include <kumihimo/render/glyph_atlas.hpp>
#include "../ui/json_detail.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <tuple>
#include <vector>

namespace kumihimo {
namespace {
Diagnostic error(std::string code, std::string path, std::string message) {
    return {std::move(code), Severity::error, std::move(path), std::move(message), {}};
}
struct Placement {
    std::shared_ptr<const GlyphBitmap> bitmap;
    std::size_t page = 0;
    std::uint32_t x = 0, y = 0;
};
// Counts the cache work of one preparation, whichever way it ends.
class CacheWork {
public:
    CacheWork(const GlyphCache& cache, FrameProfiler* profiler)
        : cache_(cache), profiler_(profiler), before_(cache.activity()) {}
    CacheWork(const CacheWork&) = delete;
    CacheWork& operator=(const CacheWork&) = delete;
    ~CacheWork() {
        if (!profiler_) return;
        const auto after = cache_.activity();
        profiler_->count(WorkCounter::glyph_hits, after.hits - before_.hits);
        profiler_->count(WorkCounter::glyph_misses, after.misses - before_.misses);
        profiler_->count(WorkCounter::glyph_evictions, after.evictions - before_.evictions);
        profiler_->set(WorkCounter::cached_glyphs, cache_.usage().entries);
        profiler_->set(WorkCounter::cached_glyph_bytes, cache_.usage().bytes);
    }

private:
    const GlyphCache& cache_;
    FrameProfiler* profiler_;
    GlyphCacheActivity before_;
};
bool representable(double value) {
    return std::isfinite(value) && std::abs(value) <= std::numeric_limits<float>::max();
}

struct Bounds {
    double left = 0, top = 0, right = 0, bottom = 0;
};

// How far, in ems, a glyph's ink is taken to reach from its pen position before its raster says. Generous, since a
// glyph beyond this reach of its clip is never rasterized: a ligature can be many ems wide.
constexpr double reach_across = 16, reach_along = 4;

// The clip and transform in force at each command of a list, to tell which glyphs cannot show.
class Clips {
public:
    // A hidden glyph has to miss its clip by `margin`: two pixels, since a clip that meets a border can move by more
    // than one.
    explicit Clips(double margin) : margin_(margin) {}

    void apply(const DrawCommand& command) {
        if (const auto* push = std::get_if<PushTransform>(&command)) {
            const auto& at = transform();
            const auto& t = push->transform;
            transforms_.push_back({at.a * t.a + at.c * t.b, at.b * t.a + at.d * t.b, at.a * t.c + at.c * t.d,
                                   at.b * t.c + at.d * t.d, at.a * t.tx + at.c * t.ty + at.tx,
                                   at.b * t.tx + at.d * t.ty + at.ty});
        } else if (const auto* clip = std::get_if<PushClip>(&command)) {
            const auto& [origin, size] = clip->rect;
            auto area = map({origin.x, origin.y, double(origin.x) + size.width, double(origin.y) + size.height});
            if (!clips_.empty()) {
                const auto& outer = clips_.back();
                area = {std::max(area.left, outer.left), std::max(area.top, outer.top),
                        std::min(area.right, outer.right), std::min(area.bottom, outer.bottom)};
            }
            clips_.push_back(area);
        } else if (std::holds_alternative<PopTransform>(command)) {
            if (!transforms_.empty()) transforms_.pop_back();
        } else if (std::holds_alternative<PopClip>(command)) {
            if (!clips_.empty()) clips_.pop_back();
        }
    }
    // Whether what these bounds hold lies wholly outside the clip.
    bool hides(const Bounds& bounds) const {
        if (clips_.empty()) return false;
        const auto& clip = clips_.back();
        const auto at = map(bounds);
        return clip.left >= clip.right || clip.top >= clip.bottom || at.right < clip.left - margin_ ||
               at.left > clip.right + margin_ || at.bottom < clip.top - margin_ || at.top > clip.bottom + margin_;
    }
    // Whether a glyph is too far outside the clip for any of its ink to show. A position that overflows is left to
    // be reported.
    bool hides(const DrawGlyphRun& run, const Glyph& glyph) const {
        if (clips_.empty()) return false;
        const double x = double(run.origin.x) + glyph.position.x, y = double(run.origin.y) + glyph.position.y;
        if (!representable(x) || !representable(y)) return false;
        const double across = reach_across * run.run.size, along = reach_along * run.run.size;
        return hides({x - across, y - along, x + across, y + along});
    }

private:
    struct Transform {
        double a = 1, b = 0, c = 0, d = 1, tx = 0, ty = 0;
    };
    const Transform& transform() const {
        static constexpr Transform identity;
        return transforms_.empty() ? identity : transforms_.back();
    }
    // The smallest upright rectangle around the mapped one.
    Bounds map(const Bounds& r) const {
        const auto& t = transform();
        const auto [ax, bx] = std::minmax({t.a * r.left, t.a * r.right});
        const auto [cx, dx] = std::minmax({t.c * r.top, t.c * r.bottom});
        const auto [ay, by] = std::minmax({t.b * r.left, t.b * r.right});
        const auto [cy, dy] = std::minmax({t.d * r.top, t.d * r.bottom});
        return {ax + cx + t.tx, ay + cy + t.ty, bx + dx + t.tx, by + dy + t.ty};
    }

    double margin_;
    std::vector<Transform> transforms_;
    std::vector<Bounds> clips_; // Each within the ones around it, in the list's own coordinates.
};
}

Result<GlyphAtlasFrame> prepare_glyph_atlas(const UiDrawList& list, GlyphCache& cache, float scale, ImageHandle first,
                                            GlyphAtlasLimits limits, FrameProfiler* profiler) {
    Result<GlyphAtlasFrame> result;
    result.diagnostics = validate(list);
    auto fail = [&](std::string code, std::string path, std::string message) {
        result.diagnostics.push_back(error(std::move(code), std::move(path), std::move(message)));
    };
    if (!std::isfinite(scale) || scale <= 0)
        fail("out_of_range", "/device_scale", "Provide a finite positive physical pixel scale.");
    if (limits.page_size < 4 || limits.page_size > 2048 || !limits.pages || limits.pages > 64 || !limits.glyphs)
        fail("out_of_range", "/limits", "Use page_size 4..2048, pages 1..64 and a positive glyph occurrence limit.");
    if (!first.value || !limits.pages || first.value > UINT64_MAX - (limits.pages - 1))
        fail("invalid_handle", "/first_image", "Reserve a nonzero consecutive image handle range without overflow.");
    const auto passed = [&](const DrawGlyphRun& run) {
        return std::ranges::find(limits.pass_through_fonts, run.run.font) != limits.pass_through_fonts.end();
    };
    std::size_t occurrences = 0;
    Clips counted(2 / double(scale));
    for (std::size_t i = 0; i < list.commands.size(); ++i) {
        counted.apply(list.commands[i]);
        const auto path = "/commands/" + std::to_string(i);
        const auto reserved = [&](ImageHandle handle) {
            return handle.value >= first.value && handle.value - first.value < limits.pages;
        };
        if (const auto* image = std::get_if<DrawImage>(&list.commands[i])) {
            if (reserved(image->image))
                fail("image_collision", path + "/image",
                     "Reserve atlas handles outside the source list's image handles.");
        }
        if (const auto* rect = std::get_if<DrawRect>(&list.commands[i]); rect && rect->procedural) {
            const auto report_collision = [&](std::string key) {
                fail("image_collision", path + "/procedural/parameters/" + key,
                     "Reserve atlas handles outside the source list's procedural textures.");
            };
            const auto& fill = *rect->procedural;
            const auto& parameters = fill.parameters;
            for (std::size_t j = 0; j < parameters.size(); ++j)
                if (const auto* texture = std::get_if<ImageHandle>(&parameters[j]); texture && reserved(*texture))
                    report_collision(std::to_string(j));
            if (fill.named_parameters)
                for (const auto& [name, value] : *fill.named_parameters)
                    if (const auto* texture = std::get_if<ImageHandle>(&value); texture && reserved(*texture))
                        report_collision(detail::pointer_token(name));
        }
        if (const auto* run = std::get_if<DrawGlyphRun>(&list.commands[i]); run && !passed(*run)) {
            const auto near = static_cast<std::size_t>(std::ranges::count_if(
                run->run.glyphs, [&](const Glyph& glyph) { return !counted.hides(*run, glyph); }));
            if (near > limits.glyphs - std::min(occurrences, limits.glyphs))
                fail("glyph_limit", path + "/run/glyphs", "Reduce glyph occurrences or increase the declared limit.");
            else
                occurrences += near;
            const double size = double(run->run.size) * scale * 64;
            if (!std::isfinite(size) || size < 64 || size > 32768)
                fail("out_of_range", path + "/run/size",
                     "Logical font size times scale must be 1..512 physical pixels per em.");
        }
    }
    if (!result.diagnostics.empty()) return result;

    const CacheWork work(cache, profiler);
    GlyphAtlasFrame output;
    std::uint64_t placed = 0, used = 0;
    using Key = std::tuple<std::uint64_t, std::uint32_t, std::uint32_t>;
    std::map<Key, Placement> placements;
    std::uint32_t x = 0, y = 0, row_height = 0;
    Clips clips(2 / double(scale));
    for (std::size_t i = 0; i < list.commands.size(); ++i) {
        clips.apply(list.commands[i]);
        const auto* run = std::get_if<DrawGlyphRun>(&list.commands[i]);
        if (!run || passed(*run)) {
            output.draw_list.commands.push_back(list.commands[i]);
            continue;
        }
        const auto pixel_size = std::uint32_t(std::round(double(run->run.size) * scale * 64));
        for (std::size_t g = 0; g < run->run.glyphs.size(); ++g) {
            const auto& glyph = run->run.glyphs[g];
            if (clips.hides(*run, glyph)) continue;
            const auto path = "/commands/" + std::to_string(i) + "/run/glyphs/" + std::to_string(g);
            const Key key{glyph.font.value, glyph.id, pixel_size};
            auto found = placements.find(key);
            if (found == placements.end()) {
                auto raster = cache.get({glyph.font, glyph.id, pixel_size});
                for (auto diagnostic : raster.diagnostics) {
                    diagnostic.path = path + diagnostic.path;
                    result.diagnostics.push_back(std::move(diagnostic));
                }
                if (!raster) return result;
                Placement placement;
                placement.bitmap = *raster.value;
                const auto& bitmap = *placement.bitmap;
                if (bitmap.width) {
                    if (bitmap.width > limits.page_size - 2 || bitmap.height > limits.page_size - 2) {
                        fail("glyph_atlas_size", path,
                             "Glyph plus transparent gutter exceeds page_size; increase the page size.");
                        return result;
                    }
                    const auto width = bitmap.width + 2, height = bitmap.height + 2;
                    if (x + width > limits.page_size) {
                        x = 0;
                        y += row_height;
                        row_height = 0;
                    }
                    if (output.pages.empty() || y + height > limits.page_size) {
                        if (output.pages.size() == limits.pages) {
                            fail("glyph_atlas_full", path,
                                 "Increase atlas page count/size or reduce the prepared frame.");
                            return result;
                        }
                        output.pages.push_back(
                            {{first.value + output.pages.size()},
                             limits.page_size,
                             std::vector<std::uint8_t>(std::size_t(limits.page_size) * limits.page_size, 0)});
                        x = y = row_height = 0;
                    }
                    placement.page = output.pages.size() - 1;
                    placement.x = x + 1;
                    placement.y = y + 1;
                    auto& page = output.pages.back();
                    for (std::uint32_t row = 0; row < bitmap.height; ++row)
                        std::copy_n(bitmap.coverage.begin() + std::size_t(row) * bitmap.width, bitmap.width,
                                    page.coverage.begin() + std::size_t(placement.y + row) * page.size + placement.x);
                    ++placed;
                    used += std::uint64_t(width) * height;
                    x += width;
                    row_height = std::max(row_height, height);
                }
                found = placements.emplace(key, std::move(placement)).first;
            }
            const auto& placement = found->second;
            const auto& bitmap = *placement.bitmap;
            const double left = double(run->origin.x) + glyph.position.x + double(bitmap.left) / scale;
            const double top = double(run->origin.y) + glyph.position.y - double(bitmap.top) / scale;
            const double width = double(bitmap.width) / scale, height = double(bitmap.height) / scale;
            if (!representable(left) || !representable(top) || !representable(width) || !representable(height) ||
                !representable(left + width) || !representable(top + height)) {
                fail("geometry_overflow", path + "/position",
                     "Baseline plus raster bearings/extent exceeds representable coordinates.");
                return result;
            }
            if (!bitmap.width || clips.hides({left, top, left + width, top + height})) continue;
            const auto& page = output.pages[placement.page];
            const float edge = float(page.size);
            output.draw_list.commands.push_back(
                DrawImage{{{float(left), float(top)}, {float(width), float(height)}},
                          page.image,
                          {{placement.x / edge, placement.y / edge}, {bitmap.width / edge, bitmap.height / edge}},
                          run->color});
        }
    }
    auto diagnostics = validate(output.draw_list);
    result.diagnostics.insert(result.diagnostics.end(), diagnostics.begin(), diagnostics.end());
    if (!diagnostics.empty()) return result;
    if (profiler) {
        profiler->count(WorkCounter::atlas_glyphs, placed);
        profiler->count(WorkCounter::atlas_pages, output.pages.size());
        profiler->count(WorkCounter::atlas_bytes,
                        std::uint64_t(limits.page_size) * limits.page_size * output.pages.size());
        profiler->count(WorkCounter::atlas_used_bytes, used);
    }
    result.value = std::move(output);
    return result;
}
} // namespace kumihimo
