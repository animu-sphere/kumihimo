#include <kumihimo/layout/layout_box.hpp>
#include <kumihimo/render/glyph_atlas.hpp>
#include <kumihimo/render/paint.hpp>
#include "../check.hpp"
#include <cmath>
#include <iostream>
#include <limits>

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
}
int main() {
    try {
        preparation_is_counted();
        packing_and_lifetime();
        pass_through();
        scrolled_text();
        clipped_glyphs();
        failures();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
