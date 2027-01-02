#include <kumihimo/render/glyph_atlas.hpp>
#include "../ui/json_detail.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace kumihimo {
namespace {
Diagnostic error(std::string code, std::string path, std::string message) {
    return {std::move(code), Severity::error, std::move(path), std::move(message), {}};
}
// Where a glyph's raster is and how it lies around its baseline. An empty one is on no page.
struct Placement {
    std::uint32_t width = 0, height = 0;
    std::int32_t left = 0, top = 0;
    ImageHandle image;
    std::uint32_t x = 0, y = 0;
};
Placement measured(const GlyphBitmap& bitmap) { return {bitmap.width, bitmap.height, bitmap.left, bitmap.top, {}}; }
// Shelves of one page: left to right, then downward.
struct Shelves {
    std::uint32_t x = 0, y = 0, row_height = 0;
    // Takes this much room, or nothing when the page has none left.
    std::optional<std::pair<std::uint32_t, std::uint32_t>> take(std::uint32_t width, std::uint32_t height,
                                                                std::uint32_t page_size) {
        auto next = *this;
        if (next.x + width > page_size) next = {0, y + row_height, 0};
        if (next.y + height > page_size) return std::nullopt;
        const std::pair at{next.x, next.y};
        next.x += width;
        next.row_height = std::max(next.row_height, height);
        *this = next;
        return at;
    }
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

bool passed(const GlyphAtlasLimits& limits, const DrawGlyphRun& run) {
    return std::ranges::find(limits.pass_through_fonts, run.run.font) != limits.pass_through_fonts.end();
}
std::uint32_t pixel_size(const DrawGlyphRun& run, float scale) {
    return std::uint32_t(std::round(double(run.run.size) * scale * 64));
}

// What is wrong with a request before any glyph is rasterized.
std::vector<Diagnostic> request_errors(const UiDrawList& list, float scale, ImageHandle first,
                                       const GlyphAtlasLimits& limits) {
    auto diagnostics = validate(list);
    auto fail = [&](std::string code, std::string path, std::string message) {
        diagnostics.push_back(error(std::move(code), std::move(path), std::move(message)));
    };
    if (!std::isfinite(scale) || scale <= 0)
        fail("out_of_range", "/device_scale", "Provide a finite positive physical pixel scale.");
    if (limits.page_size < 4 || limits.page_size > 2048 || !limits.pages || limits.pages > 64 || !limits.glyphs)
        fail("out_of_range", "/limits", "Use page_size 4..2048, pages 1..64 and a positive glyph occurrence limit.");
    if (!first.value || !limits.pages || first.value > UINT64_MAX - (limits.pages - 1))
        fail("invalid_handle", "/first_image", "Reserve a nonzero consecutive image handle range without overflow.");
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
        if (const auto* run = std::get_if<DrawGlyphRun>(&list.commands[i]); run && !passed(limits, *run)) {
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
    return diagnostics;
}

// Asks the cache for a glyph, with its diagnostics at the glyph that `path` names; nothing when it failed.
std::shared_ptr<const GlyphBitmap> rasterized(GlyphCache& cache, const GlyphRasterRequest& request,
                                              const GlyphAtlasLimits& limits, const std::string& path,
                                              std::vector<Diagnostic>& diagnostics) {
    auto raster = cache.get(request);
    for (auto& diagnostic : raster.diagnostics) {
        diagnostic.path = path + diagnostic.path;
        diagnostics.push_back(std::move(diagnostic));
    }
    if (!raster) return nullptr;
    const auto& bitmap = **raster.value;
    if (bitmap.width && (bitmap.width > limits.page_size - 2 || bitmap.height > limits.page_size - 2)) {
        diagnostics.push_back(error("glyph_atlas_size", path,
                                    "Glyph plus transparent gutter exceeds page_size; increase the page size."));
        return nullptr;
    }
    return std::move(*raster.value);
}
Diagnostic full(const std::string& path) {
    return error("glyph_atlas_full", path, "Increase atlas page count/size or reduce the prepared frame.");
}

// Writes the list with an image for each glyph that `place` puts on a page. `place` takes a raster request and a
// function that gives the glyph's path, and returns null after it reported why it failed, which ends the lowering.
template<class Place>
bool lower(const UiDrawList& list, float scale, const GlyphAtlasLimits& limits, Place&& place, UiDrawList& output,
           std::vector<Diagnostic>& diagnostics) {
    Clips clips(2 / double(scale));
    for (std::size_t i = 0; i < list.commands.size(); ++i) {
        clips.apply(list.commands[i]);
        const auto* run = std::get_if<DrawGlyphRun>(&list.commands[i]);
        if (!run || passed(limits, *run)) {
            output.commands.push_back(list.commands[i]);
            continue;
        }
        const auto size = pixel_size(*run, scale);
        for (std::size_t g = 0; g < run->run.glyphs.size(); ++g) {
            const auto& glyph = run->run.glyphs[g];
            if (clips.hides(*run, glyph)) continue;
            const auto path = [&] { return "/commands/" + std::to_string(i) + "/run/glyphs/" + std::to_string(g); };
            const Placement* placement = place(GlyphRasterRequest{glyph.font, glyph.id, size}, path);
            if (!placement) return false;
            const double left = double(run->origin.x) + glyph.position.x + double(placement->left) / scale;
            const double top = double(run->origin.y) + glyph.position.y - double(placement->top) / scale;
            const double width = double(placement->width) / scale, height = double(placement->height) / scale;
            if (!representable(left) || !representable(top) || !representable(width) || !representable(height) ||
                !representable(left + width) || !representable(top + height)) {
                diagnostics.push_back(error("geometry_overflow", path() + "/position",
                                            "Baseline plus raster bearings/extent exceeds representable coordinates."));
                return false;
            }
            if (!placement->width || clips.hides({left, top, left + width, top + height})) continue;
            const float edge = float(limits.page_size);
            output.commands.push_back(DrawImage{
                {{float(left), float(top)}, {float(width), float(height)}},
                placement->image,
                {{placement->x / edge, placement->y / edge}, {placement->width / edge, placement->height / edge}},
                run->color});
        }
    }
    auto errors = validate(output);
    diagnostics.insert(diagnostics.end(), errors.begin(), errors.end());
    return errors.empty();
}

void count_atlas(FrameProfiler* profiler, std::uint64_t glyphs, std::uint64_t pages, std::uint32_t page_size,
                 std::uint64_t used) {
    if (!profiler) return;
    profiler->count(WorkCounter::atlas_glyphs, glyphs);
    profiler->count(WorkCounter::atlas_pages, pages);
    profiler->count(WorkCounter::atlas_bytes, std::uint64_t(page_size) * page_size * pages);
    profiler->count(WorkCounter::atlas_used_bytes, used);
}

struct KeyHash {
    std::size_t operator()(const GlyphRasterRequest& key) const noexcept {
        auto mixed = key.font.value * 0x9e3779b97f4a7c15ull + key.glyph;
        mixed = (mixed ^ (mixed >> 29)) * 0xbf58476d1ce4e5b9ull + key.pixel_size_64;
        mixed = (mixed ^ (mixed >> 32)) * 0x94d049bb133111ebull;
        return std::size_t(mixed ^ (mixed >> 29));
    }
};
} // namespace

Result<GlyphAtlasFrame> prepare_glyph_atlas(const UiDrawList& list, GlyphCache& cache, float scale, ImageHandle first,
                                            GlyphAtlasLimits limits, FrameProfiler* profiler) {
    Result<GlyphAtlasFrame> result;
    result.diagnostics = request_errors(list, scale, first, limits);
    if (!result.diagnostics.empty()) return result;

    const CacheWork work(cache, profiler);
    GlyphAtlasFrame output;
    std::uint64_t placed = 0, used = 0;
    std::unordered_map<GlyphRasterRequest, Placement, KeyHash> placements;
    Shelves shelves;
    const auto place = [&](const GlyphRasterRequest& request, const auto& path) -> const Placement* {
        if (const auto found = placements.find(request); found != placements.end()) return &found->second;
        const auto bitmap = rasterized(cache, request, limits, path(), result.diagnostics);
        if (!bitmap) return nullptr;
        auto placement = measured(*bitmap);
        if (bitmap->width) {
            const auto width = bitmap->width + 2, height = bitmap->height + 2;
            auto at = output.pages.empty() ? std::nullopt : shelves.take(width, height, limits.page_size);
            if (!at) {
                if (output.pages.size() == limits.pages) {
                    result.diagnostics.push_back(full(path()));
                    return nullptr;
                }
                output.pages.push_back(
                    {{first.value + output.pages.size()},
                     limits.page_size,
                     std::vector<std::uint8_t>(std::size_t(limits.page_size) * limits.page_size, 0)});
                shelves = {};
                at = shelves.take(width, height, limits.page_size);
            }
            auto& page = output.pages.back();
            placement.image = page.image;
            placement.x = at->first + 1;
            placement.y = at->second + 1;
            for (std::uint32_t row = 0; row < bitmap->height; ++row)
                std::copy_n(bitmap->coverage.begin() + std::size_t(row) * bitmap->width, bitmap->width,
                            page.coverage.begin() + std::size_t(placement.y + row) * page.size + placement.x);
            ++placed;
            used += std::uint64_t(width) * height;
        }
        return &placements.emplace(request, placement).first->second;
    };
    if (!lower(list, scale, limits, place, output.draw_list, result.diagnostics)) return result;
    count_atlas(profiler, placed, output.pages.size(), limits.page_size, used);
    result.value = std::move(output);
    return result;
}

struct GlyphAtlas::Impl {
    struct Held {
        Placement placement;
        std::uint64_t revision = 0;
        std::vector<Diagnostic> diagnostics; // What its raster reported, without the path of a glyph.
    };
    struct Page {
        Shelves shelves;
        std::unordered_map<GlyphRasterRequest, Held, KeyHash> glyphs;
        std::uint64_t used = 0;     // Texels its glyphs took, with their gutters.
        std::uint64_t prepared = 0; // The last preparation that drew from it.
        std::uint64_t needed = 0;   // The last preparation that found it in its list before emptying a page.
        std::uint64_t frame = 0;    // The last frame submitted with it.
    };
    // New glyphs side by side on one shelf.
    struct Pending {
        std::size_t page = 0;
        std::uint32_t x = 0, y = 0, width = 0, height = 0;
        struct Piece {
            std::uint32_t x = 0;
            std::shared_ptr<const GlyphBitmap> bitmap;
        };
        std::vector<Piece> pieces;
    };

    GlyphCache* cache;
    ImageHandle first;
    GlyphAtlasLimits limits;
    std::vector<Page> pages;
    std::vector<Pending> pending;
    std::uint64_t preparation = 0, retired = 0;

    Impl(GlyphCache& glyphs, ImageHandle image, GlyphAtlasLimits bounds)
        : cache(&glyphs), first(image), limits(std::move(bounds)) {}

    void forget() {
        pages.clear();
        pending.clear();
    }
    bool in_flight(const Page& page) const { return page.frame > retired; }
    Held* find(const GlyphRasterRequest& request, std::uint64_t revision, std::size_t& at) {
        for (at = 0; at < pages.size(); ++at)
            if (const auto found = pages[at].glyphs.find(request);
                found != pages[at].glyphs.end() && found->second.revision == revision)
                return &found->second;
        return nullptr;
    }
    // Marks the pages that hold a glyph of this list.
    void mark(const UiDrawList& list, float scale) {
        Clips clips(2 / double(scale));
        for (const auto& command : list.commands) {
            clips.apply(command);
            const auto* run = std::get_if<DrawGlyphRun>(&command);
            if (!run || passed(limits, *run)) continue;
            const auto size = pixel_size(*run, scale);
            std::size_t at = 0;
            for (const auto& glyph : run->run.glyphs)
                if (!clips.hides(*run, glyph) &&
                    find({glyph.font, glyph.id, size}, cache->face_revision(glyph.font), at))
                    pages[at].needed = preparation;
        }
    }
    // Empties the least recently used page that neither this list nor an unretired frame needs.
    Page* emptied(const UiDrawList& list, float scale, bool& marked) {
        if (!std::exchange(marked, true)) mark(list, scale);
        Page* oldest = nullptr;
        for (auto& page : pages)
            if (page.prepared != preparation && page.needed != preparation && !in_flight(page) &&
                (!oldest || page.prepared < oldest->prepared))
                oldest = &page;
        if (!oldest) return nullptr;
        std::erase_if(pending, [&](const Pending& upload) { return &pages[upload.page] == oldest; });
        *oldest = {};
        return oldest;
    }

    Result<GlyphAtlasUpdate> attempt(const UiDrawList& list, float scale, FrameProfiler* profiler) {
        ++preparation;
        Result<GlyphAtlasUpdate> result;
        GlyphAtlasUpdate output;
        bool marked = false;
        {
            const CacheWork work(*cache, profiler);
            // The glyphs this list already asked for, empty ones included.
            std::unordered_map<GlyphRasterRequest, Placement, KeyHash> placements;
            const auto place = [&](const GlyphRasterRequest& request, const auto& path) -> const Placement* {
                if (const auto found = placements.find(request); found != placements.end()) return &found->second;
                const auto revision = cache->face_revision(request.font);
                std::size_t index = 0;
                if (const auto* held = find(request, revision, index)) {
                    pages[index].prepared = preparation;
                    for (auto diagnostic : held->diagnostics) {
                        diagnostic.path = path() + diagnostic.path;
                        result.diagnostics.push_back(std::move(diagnostic));
                    }
                    return &placements.emplace(request, held->placement).first->second;
                }
                std::vector<Diagnostic> reported;
                auto bitmap = rasterized(*cache, request, limits, {}, reported);
                for (auto diagnostic : reported) {
                    diagnostic.path = path() + diagnostic.path;
                    result.diagnostics.push_back(std::move(diagnostic));
                }
                if (!bitmap) return nullptr;
                auto placement = measured(*bitmap);
                if (bitmap->width) {
                    const auto width = bitmap->width + 2, height = bitmap->height + 2;
                    std::optional<std::pair<std::uint32_t, std::uint32_t>> at;
                    Page* page = nullptr;
                    for (auto& open : pages)
                        if ((at = open.shelves.take(width, height, limits.page_size))) {
                            page = &open;
                            break;
                        }
                    if (!page) {
                        page = pages.size() < limits.pages ? &pages.emplace_back() : emptied(list, scale, marked);
                        if (!page) {
                            result.diagnostics.push_back(full(path()));
                            return nullptr;
                        }
                        at = page->shelves.take(width, height, limits.page_size);
                    }
                    index = std::size_t(page - pages.data());
                    placement.image = {first.value + index};
                    placement.x = at->first + 1;
                    placement.y = at->second + 1;
                    page->prepared = preparation;
                    page->used += std::uint64_t(width) * height;
                    page->glyphs.insert_or_assign(request, Held{placement, revision, std::move(reported)});
                    if (pending.empty() || pending.back().page != index || pending.back().y != at->second ||
                        pending.back().x + pending.back().width != at->first)
                        pending.push_back({index, at->first, at->second, 0, 0, {}});
                    auto& upload = pending.back();
                    upload.pieces.push_back({upload.width, std::move(bitmap)});
                    upload.width += width;
                    upload.height = std::max(upload.height, height);
                }
                return &placements.emplace(request, placement).first->second;
            };
            if (!lower(list, scale, limits, place, output.draw_list, result.diagnostics)) return result;
        }
        for (const auto& upload : pending) {
            auto& written = output.uploads.emplace_back(
                GlyphAtlasUpload{{first.value + upload.page}, upload.x, upload.y, upload.width, upload.height, {}});
            written.coverage.resize(std::size_t(upload.width) * upload.height);
            for (const auto& [x, bitmap] : upload.pieces)
                for (std::uint32_t row = 0; row < bitmap->height; ++row)
                    std::copy_n(bitmap->coverage.begin() + std::size_t(row) * bitmap->width, bitmap->width,
                                written.coverage.begin() + std::size_t(row + 1) * upload.width + x + 1);
        }
        std::uint64_t glyphs = 0, used = 0;
        for (const auto& page : pages) {
            glyphs += page.glyphs.size();
            used += page.used;
        }
        count_atlas(profiler, glyphs, pages.size(), limits.page_size, used);
        result.value = std::move(output);
        return result;
    }
};

GlyphAtlas::GlyphAtlas(GlyphCache& cache, ImageHandle first_image, GlyphAtlasLimits limits)
    : impl_(std::make_unique<Impl>(cache, first_image, std::move(limits))) {}
GlyphAtlas::~GlyphAtlas() = default;
GlyphAtlas::GlyphAtlas(GlyphAtlas&&) noexcept = default;
GlyphAtlas& GlyphAtlas::operator=(GlyphAtlas&&) noexcept = default;

Result<GlyphAtlasUpdate> GlyphAtlas::prepare(const UiDrawList& list, float scale, FrameProfiler* profiler) {
    auto& atlas = *impl_;
    if (auto errors = request_errors(list, scale, atlas.first, atlas.limits); !errors.empty())
        return {std::nullopt, std::move(errors)};
    const bool empty = atlas.pages.empty();
    auto result = atlas.attempt(list, scale, profiler);
    if (result || empty || result.diagnostics.empty() || result.diagnostics.back().code != "glyph_atlas_full")
        return result;
    // Each page still holds a glyph of this list, or of a frame in flight, among others that take its room.
    if (std::ranges::any_of(atlas.pages, [&](const Impl::Page& page) { return atlas.in_flight(page); })) {
        auto& busy = result.diagnostics.back();
        busy.code = "glyph_atlas_busy";
        busy.message = "Unretired frames use the pages this frame needs; retire them and prepare it again.";
        return result;
    }
    atlas.forget();
    return atlas.attempt(list, scale, profiler);
}
void GlyphAtlas::submitted(std::uint64_t frame) {
    for (auto& page : impl_->pages)
        if (page.prepared == impl_->preparation) page.frame = frame;
    // Uploads left from a dropped frame may be for pages that this one draws nothing from.
    for (const auto& upload : impl_->pending) impl_->pages[upload.page].frame = frame;
    impl_->pending.clear();
}
void GlyphAtlas::retire(std::uint64_t completed_frame) { impl_->retired = std::max(impl_->retired, completed_frame); }
void GlyphAtlas::reset() { impl_->forget(); }
} // namespace kumihimo
