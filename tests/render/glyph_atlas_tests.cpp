#include <kumihimo/layout/layout_box.hpp>
#include <kumihimo/render/glyph_atlas.hpp>
#include <kumihimo/render/paint.hpp>
#include "../check.hpp"
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <random>

using namespace kumihimo;
using kumihimo::test::check;
using kumihimo::test::has;
namespace {
struct Rasterizer : GlyphRasterizer {
    unsigned calls = 0;
    std::uint64_t revision = 1;
    std::uint64_t face_revision(FontId) const override { return revision; }
    Result<GlyphBitmap> rasterize(const GlyphRasterRequest& request) override {
        ++calls;
        if (request.glyph == 99) return {{}, {{"fixture_failure", Severity::error, "/glyph", "Injected failure", {}}}};
        if (request.glyph == 0) return {GlyphBitmap{}, {}};
        return {GlyphBitmap{2, 2, -1, 3, {std::uint8_t(revision), 64, 128, 255}}, {}};
    }
};
UiDrawList source() {
    GlyphRun run{
        {0}, 20, {{1, 0, {2, 10}, {0}}, {0, 1, {6, 10}, {0}}, {1, 2, {8, 10}, {0}}, {1, 3, {12, 10}, {1}}}, {}};
    return {{PushClip{{{0, 0}, {40, 40}}}, PushTransform{{1, 0, 0, 1, 1, 2}},
             DrawGlyphRun{{3, 4}, run, {0.5f, 1, 1, 0.25f}}, PopTransform{}, PopClip{},
             DrawImage{{{0, 0}, {1, 1}}, {7}}}};
}
void preparation_is_counted() {
    Rasterizer rasterizer;
    GlyphCache cache(rasterizer);
    auto profiler = std::move(*FrameProfiler::create({.enabled = true}).value);
    const auto prepare = [&](const UiDrawList& list) {
        profiler.begin();
        const bool prepared = bool(prepare_glyph_atlas(list, cache, 1.25f, {10}, {8, 2, 16}, &profiler));
        (void)profiler.end(FrameOutcome::accepted);
        return prepared;
    };
    const auto counted = [&](std::initializer_list<std::optional<std::uint64_t>> expected) {
        const auto frame = profiler.snapshot(1).frames.back();
        auto counter = std::size_t(WorkCounter::glyph_hits);
        for (const auto& value : expected)
            if (frame.counters[counter++] != value) return false;
        return counter == work_counter_count;
    };
    // Three distinct glyphs, one of them empty: two take 4x4 texels with their gutter on one 8x8 page.
    check(prepare(source()) && counted({0, 3, 0, 3, 8, 2, 1, 64, 32}), "A cold preparation rasterizes its glyphs");
    check(prepare(source()) && counted({3, 0, 0, 3, 8, 2, 1, 64, 32}), "A warm one finds them in the cache");
    auto failing = source();
    std::get<DrawGlyphRun>(failing.commands[2]).run.glyphs[2].id = 99;
    check(!prepare(failing) && counted({2, 1, 0, 3, 8, {}, {}, {}, {}}),
          "A failed preparation counts its cache work but no atlas");
}
void packing_and_lifetime() {
    Rasterizer rasterizer;
    GlyphCache cache(rasterizer, {0, 0}); // Even without cache storage, placements deduplicate.
    const auto list = source();
    const auto prepared = prepare_glyph_atlas(list, cache, 1.25f, {10}, {8, 2, 16});
    check(prepared && prepared.diagnostics.empty(), "Atlas preparation failed");
    check(rasterizer.calls == 3, "Atlas failed to deduplicate font/glyph/size keys or empty glyphs");
    const auto saved = *prepared.value;
    check(saved.pages.size() == 1 && saved.pages[0].image.value == 10, "Unexpected page assignment");
    check(saved.draw_list.commands.size() == 8 && saved.draw_list.commands[0] == list.commands[0] &&
              saved.draw_list.commands[1] == list.commands[1] &&
              saved.draw_list.commands.back() == list.commands.back(),
          "Ordering/stacks/images changed");
    const auto& a = std::get<DrawImage>(saved.draw_list.commands[2]);
    const auto& b = std::get<DrawImage>(saved.draw_list.commands[3]);
    const auto& c = std::get<DrawImage>(saved.draw_list.commands[4]);
    check(std::abs(a.rect.origin.x - 4.2f) < 1e-6f && std::abs(a.rect.origin.y - 11.6f) < 1e-6f &&
              a.rect.size == Size{1.6f, 1.6f},
          "Bearings/baseline/fractional scale disagree");
    check(a.source == b.source && c.source != a.source && a.tint == Color{0.5f, 1, 1, 0.25f},
          "Dedup/font identity/tint lost");
    const auto& pixels = saved.pages[0].coverage;
    check(pixels.size() == 64 && pixels[9] == 1 && pixels[10] == 64 && pixels[17] == 128 && pixels[18] == 255,
          "Coverage bytes changed during packing");
    for (unsigned y = 0; y < 8; ++y)
        for (unsigned x = 0; x < 8; ++x)
            if (!((y == 1 || y == 2) && ((x == 1 || x == 2) || (x == 5 || x == 6))))
                check(pixels[y * 8 + x] == 0, "Transparent gutter or unused area contains ink");
    check(*prepare_glyph_atlas(list, cache, 1.25f, {10}, {8, 2, 16}).value == saved, "Atlas nondeterministic");
    rasterizer.revision = 2;
    cache.clear();
    const auto replacement = prepare_glyph_atlas(list, cache, 1.25f, {20}, {4, 2, 16});
    check(replacement && replacement.value->pages.size() == 2 && replacement.value->pages[0].coverage[5] == 2 &&
              saved.pages[0].coverage[9] == 1,
          "Replacement altered retained frame or page overflow failed");
}
void pass_through() {
    Rasterizer rasterizer;
    GlyphCache cache(rasterizer);
    auto list = source();
    // A placeholder run of face 5 the backend draws itself, with a size no raster accepts.
    GlyphRun placeholder{{5}, 0.5f, {{65, 0, {0, 0}, {5}}, {66, 1, {4, 0}, {5}}, {67, 2, {8, 0}, {5}}}, {}};
    const DrawGlyphRun kept{{1, 2}, placeholder, {1, 1, 1, 1}};
    list.commands.insert(list.commands.begin() + 2, kept);
    list.commands.push_back(kept);
    GlyphAtlasLimits limits{8, 2, 4};
    check(has(prepare_glyph_atlas(list, cache, 1, {10}, limits).diagnostics, "out_of_range", "/commands/2/run/size"),
          "Unlisted face passed through");
    check(rasterizer.calls == 0, "Rejected list called rasterizer");
    limits.pass_through_fonts = {{5}};
    const auto prepared = prepare_glyph_atlas(list, cache, 1.25f, {10}, limits);
    check(prepared && prepared.diagnostics.empty(), "Pass-through preparation failed");
    check(rasterizer.calls == 3, "Pass-through run requested rasters");
    const auto& commands = prepared.value->draw_list.commands;
    check(commands.size() == 10 && commands[2] == list.commands[2] && commands.back() == list.commands.back() &&
              std::holds_alternative<DrawImage>(commands[3]) && std::holds_alternative<PopTransform>(commands[6]),
          "Pass-through run moved or lowered real-face runs out of order");
    auto lowered = *prepare_glyph_atlas(source(), cache, 1.25f, {10}, {8, 2, 4}).value;
    lowered.draw_list.commands.insert(lowered.draw_list.commands.begin() + 2, kept);
    lowered.draw_list.commands.push_back(kept);
    check(lowered == *prepared.value, "Pass-through changed the lowered runs or pages");
}
// The scroll box of 200 rows of issue #621 prepares what its 5 rows in view hold.
void scrolled_text() {
    UiDocument document;
    document.root.children.resize(200);
    for (auto& row : document.root.children) {
        row.kind = NodeKind::text;
        row.properties["text"] = std::string(30, 'a');
    }
    const auto tree = std::move(*UiTree::create(document).value);
    std::vector<ResolvedStyle> styles(tree->size());
    std::vector<Point> offsets(tree->size());
    styles[0].width = Dimension::points(400);
    styles[0].height = Dimension::points(50);
    styles[0].overflow = Overflow::scroll;
    for (std::size_t i = 1; i < styles.size(); ++i) styles[i].height = Dimension::points(10);
    PlaceholderTextShaper text;
    for (const float offset : {0.f, 755.f, 1950.f}) {
        offsets[0] = {0, offset};
        const auto layout = std::move(*compute_layout({tree.get(), styles, {400, 50}, &text, offsets}).value);
        const auto list = std::move(*build_paint_list({tree.get(), styles, &layout, &text}).value);
        Rasterizer rasterizer;
        GlyphCache cache(rasterizer);
        const auto prepared = prepare_glyph_atlas(list, cache, 1, {1});
        check(prepared && prepared.diagnostics.empty(), "Text out of view must not count against the glyph limit");
        const auto images = std::ranges::count_if(prepared.value->draw_list.commands, [](const DrawCommand& command) {
            return std::holds_alternative<DrawImage>(command);
        });
        check(images >= 120 && images <= 180,
              "Only rows whose ink meets the viewport must draw: " + std::to_string(images));
        // What was left out changes no list whose clip shows everything.
        auto open = list;
        std::erase_if(open.commands, [](const DrawCommand& command) {
            return std::holds_alternative<PushClip>(command) || std::holds_alternative<PopClip>(command);
        });
        check(has(prepare_glyph_atlas(open, cache, 1, {1}).diagnostics, "glyph_limit", "/commands/136/run/glyphs"),
              "Text without a clip must count");
    }
}
void clipped_glyphs() {
    Rasterizer rasterizer;
    GlyphCache cache(rasterizer);
    // Images left of one glyph whose pen is at `pen` of a 10-unit font, under the commands before it.
    const auto drawn = [&](std::vector<DrawCommand> before, Point pen, std::vector<DrawCommand> after) {
        UiDrawList list{std::move(before)};
        list.commands.push_back(DrawGlyphRun{{0, 0}, {{0}, 10, {{1, 0, pen, {0}}}, {}}, {1, 1, 1, 1}});
        std::ranges::move(after, std::back_inserter(list.commands));
        const auto prepared = prepare_glyph_atlas(list, cache, 1, {1}, {8, 2, 1});
        check(prepared && prepared.diagnostics.empty(), "A clipped glyph must prepare");
        return prepared.value->draw_list.commands.size() == list.commands.size();
    };
    const PushClip clip{{{0, 0}, {40, 40}}};
    // The fixture's ink spans x-1 to x+1 and y-3 to y-1.
    check(drawn({clip}, {20, 20}, {PopClip{}}) && drawn({clip}, {40, 20}, {PopClip{}}) &&
              drawn({clip}, {20, 42}, {PopClip{}}) && drawn({clip}, {-.5f, 20}, {PopClip{}}),
          "Ink that reaches into the clip must draw");
    check(!drawn({clip}, {20, 50}, {PopClip{}}) && !drawn({clip}, {20, -3}, {PopClip{}}) &&
              !drawn({clip}, {50, 20}, {PopClip{}}) && !drawn({clip}, {-900, 20}, {PopClip{}}),
          "Ink outside the clip must not draw");
    check(drawn({clip, PopClip{}}, {20, 900}, {}), "A clip must end where it is popped");
    check(!drawn({clip, PushClip{{{60, 0}, {40, 40}}}}, {70, 20}, {PopClip{}, PopClip{}}),
          "Nested clips must intersect");
    const PushTransform down{{1, 0, 0, 1, 0, 500}}, turned{{0, 1, -1, 0, 30, 0}};
    check(!drawn({clip, down}, {20, 20}, {PopTransform{}, PopClip{}}) &&
              drawn({clip, down}, {20, -480}, {PopTransform{}, PopClip{}}) &&
              drawn({clip, down, PopTransform{}}, {20, 20}, {PopClip{}}) &&
              drawn({down, clip}, {20, 20}, {PopClip{}, PopTransform{}}),
          "Clips and glyphs must each follow the transforms around them");
    check(drawn({clip, turned}, {20, 10}, {PopTransform{}, PopClip{}}) &&
              !drawn({clip, turned}, {20, 80}, {PopTransform{}, PopClip{}}),
          "A rotated glyph must follow its transform");
    // Beyond reach, a glyph is not rasterized and counts nothing; near it, the raster decides.
    GlyphRun far{{0}, 10, {{99, 0, {20, 400}, {0}}, {99, 1, {20, 400}, {0}}, {1, 2, {20, 20}, {0}}}, {}};
    const auto prepared =
        prepare_glyph_atlas({{clip, DrawGlyphRun{{0, 0}, far, {1, 1, 1, 1}}, PopClip{}}}, cache, 1, {1}, {8, 1, 1});
    check(prepared && prepared.value->draw_list.commands.size() == 3, "A glyph out of reach must request no raster");
}
void failures() {
    Rasterizer rasterizer;
    GlyphCache cache(rasterizer);
    auto list = source();
    check(has(prepare_glyph_atlas(list, cache, 0, {10}).diagnostics, "out_of_range", "/device_scale"),
          "Invalid scale accepted");
    check(has(prepare_glyph_atlas(list, cache, 1, {0}).diagnostics, "invalid_handle", "/first_image"),
          "Zero handle accepted");
    check(has(prepare_glyph_atlas(list, cache, 1, {UINT64_MAX}).diagnostics, "invalid_handle", "/first_image"),
          "Handle overflow accepted");
    check(has(prepare_glyph_atlas(list, cache, 1, {7}).diagnostics, "image_collision", "/commands/5/image"),
          "Source image collision accepted");
    auto textured = list;
    DrawRect fill{{{0, 0}, {4, 4}}, {1, 1, 1, 1}};
    fill.procedural = ProceduralFill{"example.texture", {1.f, ImageHandle{11}}};
    textured.commands.push_back(fill);
    check(has(prepare_glyph_atlas(textured, cache, 1, {10}, {256, 2, 4096}).diagnostics, "image_collision",
              "/commands/" + std::to_string(list.commands.size()) + "/procedural/parameters/1"),
          "Atlas handles must avoid procedural textures");
    auto& named = *std::get<DrawRect>(textured.commands.back()).procedural;
    named.parameters.clear();
    named.named_parameters = NamedShaderParameters{{"tiles", ImageHandle{11}}};
    check(has(prepare_glyph_atlas(textured, cache, 1, {10}, {256, 2, 4096}).diagnostics, "image_collision",
              "/commands/" + std::to_string(list.commands.size()) + "/procedural/parameters/tiles"),
          "Atlas collisions with named textures must report the parameter name");
    check(has(prepare_glyph_atlas(list, cache, 1, {10}, {3, 1, 16}).diagnostics, "out_of_range", "/limits"),
          "Invalid page size accepted");
    check(
        has(prepare_glyph_atlas(list, cache, 1, {10}, {8, 1, 3}).diagnostics, "glyph_limit", "/commands/2/run/glyphs"),
        "Occurrence limit ignored");
    check(rasterizer.calls == 0, "Invalid input called rasterizer");
    auto full = prepare_glyph_atlas(list, cache, 1, {10}, {4, 1, 16});
    check(!full && has(full.diagnostics, "glyph_atlas_full", "/commands/2/run/glyphs/3"),
          "Partial atlas returned after exhaustion");
    auto& run = std::get<DrawGlyphRun>(list.commands[2]);
    run.run.glyphs[1].id = 99;
    auto bad = prepare_glyph_atlas(list, cache, 1, {10});
    check(!bad && has(bad.diagnostics, "fixture_failure", "/commands/2/run/glyphs/1/glyph"),
          "Raster failure lost source location");
    run.run.size = 0.9f;
    check(has(prepare_glyph_atlas(list, cache, 1, {10}).diagnostics, "out_of_range", "/commands/2/run/size"),
          "Subpixel em size accepted");
    run.run.size = 513;
    check(has(prepare_glyph_atlas(list, cache, 1, {10}).diagnostics, "out_of_range", "/commands/2/run/size"),
          "Oversize em accepted");
    check(prepare_glyph_atlas({}, cache, 1, {10}).value->pages.empty(), "Empty list allocated a page");
    run.run.size = 20;
    run.run.glyphs.resize(1);
    run.run.glyphs[0].id = 0;
    check(prepare_glyph_atlas(list, cache, 1, {10}).value->pages.empty(), "Whitespace allocated atlas storage");
    run.run.glyphs[0].id = 1;
    run.origin.x = std::numeric_limits<float>::max();
    run.run.glyphs[0].position.x = std::numeric_limits<float>::max();
    const auto overflow = prepare_glyph_atlas(list, cache, 1, {10});
    check(!overflow && has(overflow.diagnostics, "geometry_overflow", "/commands/2/run/glyphs/0/position"),
          "Overflowing baseline accepted");
    struct WideRasterizer : Rasterizer {
        Result<GlyphBitmap> rasterize(const GlyphRasterRequest&) override {
            return {GlyphBitmap{3, 1, 0, 0, {1, 2, 3}}, {}};
        }
    } wide;
    GlyphCache wide_cache(wide);
    const auto oversize = prepare_glyph_atlas(source(), wide_cache, 1, {10}, {4, 1, 16});
    check(!oversize && has(oversize.diagnostics, "glyph_atlas_size", "/commands/2/run/glyphs/0"),
          "Oversize bitmap accepted");
}
// A rasterizer whose glyphs differ in size and in every revision.
struct Varied : GlyphRasterizer {
    std::uint64_t revision = 1;
    unsigned calls = 0;
    std::uint64_t face_revision(FontId) const override { return revision; }
    Result<GlyphBitmap> rasterize(const GlyphRasterRequest& request) override {
        ++calls;
        if (request.glyph == 0) return {GlyphBitmap{}, {}};
        GlyphBitmap bitmap{1 + request.glyph % 5, 1 + request.glyph % 7, 0, 0, {}};
        for (std::uint32_t i = 0; i < bitmap.width * bitmap.height; ++i)
            bitmap.coverage.push_back(std::uint8_t(1 + (request.glyph * 31 + i * 7 + revision * 101) % 255));
        return {std::move(bitmap), {}};
    }
};
UiDrawList text_of(const std::vector<std::uint32_t>& glyphs) {
    GlyphRun run{{0}, 20, {}, {}};
    for (const auto glyph : glyphs)
        run.glyphs.push_back({glyph, std::uint32_t(run.glyphs.size()), {float(run.glyphs.size()) * 8, 10}, {0}});
    return {{DrawGlyphRun{{0, 0}, run, {1, 1, 1, 1}}}};
}
// A host's images, and the texels that each of its unretired frames reads.
struct Host {
    std::uint32_t size;
    std::map<std::uint64_t, std::vector<std::uint8_t>> images;
    struct Read {
        std::uint64_t frame, image;
        std::uint32_t x, y, width, height;
    };
    std::vector<Read> reads;
    std::uint64_t frame = 0;

    void upload(const GlyphAtlasUpload& upload) {
        check(upload.coverage.size() == std::size_t(upload.width) * upload.height && upload.x + upload.width <= size &&
                  upload.y + upload.height <= size,
              "An upload must lie on its page");
        for (const auto& read : reads)
            check(read.image != upload.image.value || read.x >= upload.x + upload.width ||
                      upload.x >= read.x + read.width || read.y >= upload.y + upload.height ||
                      upload.y >= read.y + read.height,
                  "An upload must not touch texels that an unretired frame reads");
        // New images hold anything, so what is drawn must have been uploaded.
        auto& image = images.try_emplace(upload.image.value, std::size_t(size) * size, std::uint8_t(77)).first->second;
        for (std::uint32_t row = 0; row < upload.height; ++row)
            std::copy_n(upload.coverage.begin() + std::size_t(row) * upload.width, upload.width,
                        image.begin() + std::size_t(upload.y + row) * size + upload.x);
    }
    // The texels an image samples with linear filtering, whose ink begins one texel in.
    std::vector<std::uint8_t> sampled(const DrawImage& draw, bool live) {
        const auto texel = [&](float at) { return std::uint32_t(std::lround(at * float(size))); };
        const std::uint32_t x = texel(draw.source.origin.x) - 1, y = texel(draw.source.origin.y) - 1,
                            width = texel(draw.source.size.width) + 2, height = texel(draw.source.size.height) + 2;
        if (live) reads.push_back({frame, draw.image.value, x, y, width, height});
        std::vector<std::uint8_t> texels;
        for (std::uint32_t row = 0; row < height; ++row)
            texels.insert(texels.end(), images.at(draw.image.value).begin() + std::size_t(y + row) * size + x,
                          images.at(draw.image.value).begin() + std::size_t(y + row) * size + x + width);
        return texels;
    }
    // Draws one frame and compares it with the frame-local atlas of the same list.
    void draw(const GlyphAtlasUpdate& update, const UiDrawList& list, GlyphCache& cache) {
        ++frame;
        for (const auto& item : update.uploads) upload(item);
        const auto expected = std::move(*prepare_glyph_atlas(list, cache, 1, {1}, {size, 64, 4096}).value);
        Host local{size, {}, {}};
        for (const auto& page : expected.pages) local.images[page.image.value] = page.coverage;
        check(update.draw_list.commands.size() == expected.draw_list.commands.size(), "Every glyph must be drawn");
        for (std::size_t i = 0; i < expected.draw_list.commands.size(); ++i) {
            const auto& mine = std::get<DrawImage>(update.draw_list.commands[i]);
            const auto& theirs = std::get<DrawImage>(expected.draw_list.commands[i]);
            check(mine.rect == theirs.rect && mine.tint == theirs.tint &&
                      sampled(mine, true) == local.sampled(theirs, false),
                  "A glyph must look as in an atlas of its own frame");
        }
    }
    void retire(std::uint64_t completed) {
        std::erase_if(reads, [&](const Read& read) { return read.frame <= completed; });
    }
};
void kept_pages() {
    Varied rasterizer;
    GlyphCache cache(rasterizer);
    GlyphAtlas atlas(cache, {10}, {16, 2, 64});
    Host host{16, {}, {}};
    const auto first = text_of({1, 2, 0, 1});
    const auto cold = std::move(*atlas.prepare(first, 1).value);
    check(cold.uploads.size() == 1 && cold.uploads[0].image.value == 10 && cold.uploads[0].width == 4 + 5 &&
              cold.uploads[0].height == 5,
          "Glyphs side by side must be one upload");
    check(*atlas.prepare(first, 1).value == cold, "What was not submitted must be uploaded again");
    host.draw(cold, first, cache);
    atlas.submitted(host.frame);

    auto profiler = std::move(*FrameProfiler::create({.enabled = true}).value);
    profiler.begin();
    const auto warm = std::move(*atlas.prepare(first, 1, &profiler).value);
    (void)profiler.end(FrameOutcome::accepted);
    check(warm.uploads.empty() && warm.draw_list == cold.draw_list, "A warm frame must upload nothing");
    const auto counted = profiler.snapshot(1).frames.back();
    check(counted.counter(WorkCounter::glyph_misses) == 0 && counted.counter(WorkCounter::atlas_glyphs) == 2 &&
              counted.counter(WorkCounter::atlas_pages) == 1 && counted.counter(WorkCounter::atlas_bytes) == 256 &&
              counted.counter(WorkCounter::atlas_used_bytes) == 4 * 4 + 5 * 5,
          "The counters must tell what the pages hold");
    host.draw(warm, first, cache);
    atlas.submitted(host.frame);

    const auto more = text_of({2, 3});
    const auto added = std::move(*atlas.prepare(more, 1).value);
    check(added.uploads.size() == 1 && added.uploads[0].width == 6, "Only the new glyph must be uploaded");
    host.draw(added, more, cache);
    atlas.submitted(host.frame);

    // A replaced face uploads its glyphs elsewhere while the old ones are still drawn.
    rasterizer.revision = 2;
    const auto replaced = std::move(*atlas.prepare(first, 1).value);
    check(!replaced.uploads.empty(), "A replaced face must upload its glyphs again");
    host.draw(replaced, first, cache);
    atlas.submitted(host.frame);

    atlas.reset();
    host = Host{16, {}, {}};
    const auto again = std::move(*atlas.prepare(first, 1).value);
    check(!again.uploads.empty() && again.uploads[0].image.value == 10, "After a reset every glyph is new");
    host.draw(again, first, cache);
}
void emptied_pages() {
    Varied rasterizer;
    GlyphCache cache(rasterizer);
    // Glyph 19 takes 7x8 texels with its gutter: two fill the upper half of a 16x16 page, and four the whole of it.
    const auto big = [](std::uint32_t n) { return 19 + n * 35; };
    GlyphAtlas atlas(cache, {1}, {16, 1, 64});
    const auto one = text_of({big(0), big(1)}), two = text_of({big(2), big(3)}), three = text_of({big(4), big(5)});
    check(bool(atlas.prepare(one, 1)), "The first glyphs must fit");
    atlas.submitted(1);
    check(bool(atlas.prepare(two, 1)), "The next glyphs must fit beside them");
    atlas.submitted(2);
    check(has(atlas.prepare(three, 1).diagnostics, "glyph_atlas_busy", "/commands/0/run/glyphs/0"),
          "A page that unretired frames read must not be emptied");
    atlas.retire(1);
    check(has(atlas.prepare(three, 1).diagnostics, "glyph_atlas_busy", "/commands/0/run/glyphs/0"),
          "Every frame that used the page must retire");
    atlas.retire(2);
    const auto reused = atlas.prepare(three, 1);
    check(reused && reused.value->uploads.size() == 1 && reused.value->uploads[0].x == 0 &&
              reused.value->uploads[0].y == 0,
          "A retired page must be used again from its start");
    atlas.submitted(3);
    atlas.retire(3);
    // The page holds glyphs this list needs and some it does not, so all of them are placed anew.
    const auto mixed = text_of({big(4), big(0), big(1), big(2)});
    const auto placed = atlas.prepare(mixed, 1);
    check(placed && placed.value->draw_list.commands.size() == 4, "A list that fits an empty atlas must prepare");
    const auto five = text_of({big(0), big(1), big(2), big(3), big(4)});
    check(has(atlas.prepare(five, 1).diagnostics, "glyph_atlas_full", "/commands/0/run/glyphs/4"),
          "A list that fits no empty atlas must say so");
    check(bool(atlas.prepare(mixed, 1)), "A failure must leave the atlas usable");

    GlyphAtlas pages(cache, {1}, {16, 2, 64});
    const auto full = text_of({big(0), big(1), big(2), big(3)}), other = text_of({big(4), big(5), big(6), big(7)});
    (void)*pages.prepare(full, 1).value;
    pages.submitted(1);
    (void)*pages.prepare(other, 1).value;
    pages.submitted(2);
    (void)*pages.prepare(full, 1).value;
    pages.submitted(3);
    pages.retire(3);
    const auto next = pages.prepare(text_of({big(8)}), 1);
    check(next && next.value->uploads.size() == 1 && next.value->uploads[0].image.value == 2,
          "The least recently used page must go first");
}
// Frames of changing text, two or three in flight, with faces replaced and frames dropped, in a small atlas.
void frames_in_flight() {
    Varied rasterizer;
    GlyphCache cache(rasterizer, {512, 32});
    GlyphAtlas atlas(cache, {1}, {32, 3, 256});
    Host host{32, {}, {}};
    std::mt19937 random(7);
    std::size_t busy = 0, warm = 0, drawn = 0;
    for (int step = 0; step < 3000; ++step) {
        if (step % 97 == 0) ++rasterizer.revision;
        // A window of glyph IDs that drifts, so most of a frame is what the last one had.
        std::vector<std::uint32_t> glyphs;
        for (std::uint32_t i = 0; i < 20; ++i) glyphs.push_back(std::uint32_t(step) / 20 + random() % 24);
        const auto list = text_of(glyphs);
        auto update = atlas.prepare(list, 1);
        if (!update) {
            check(has(update.diagnostics, "glyph_atlas_busy", update.diagnostics.back().path), "Only frames may block");
            ++busy;
            host.retire(host.frame);
            atlas.retire(host.frame);
            update = atlas.prepare(list, 1);
            check(bool(update), "A list that fits must prepare once its frames retired");
        }
        if (random() % 8 == 0) continue; // The host drops the frame.
        host.draw(*update.value, list, cache);
        atlas.submitted(host.frame);
        ++drawn;
        warm += update.value->uploads.empty();
        if (const auto behind = 1 + random() % 2; host.frame > behind) {
            host.retire(host.frame - behind);
            atlas.retire(host.frame - behind);
        }
    }
    check(busy > 0 && warm > drawn / 4, "The frames must meet a full atlas and reuse a warm one");
}
}
int main() {
    try {
        preparation_is_counted();
        packing_and_lifetime();
        pass_through();
        scrolled_text();
        clipped_glyphs();
        failures();
        kept_pages();
        emptied_pages();
        frames_in_flight();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
