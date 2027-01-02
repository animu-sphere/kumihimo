// The Vulkan benchmark: frames of the UI Kit's launch screen, the Inspector, the game UI's HUD with its own shaders and
// the Vulkan menu, whose Slang shaders, layers and backdrop blur the renderer executes, drawn offscreen. It shares the report of the reference applications' benchmark
// mode; with --profile a report also holds each frame's GPU interval and the renderer's work. With --fonts the UI Kit
// and the Inspector draw the pinned real fonts, from a glyph atlas that lasts from frame to frame.
#include "../../../examples/game-ui/game/game.hpp"
#include "../../../examples/inspector-hierarchy/benchmark_fonts.hpp"
#include "../../../examples/inspector-hierarchy/screen.hpp"
#include "../../../examples/ui-kit/screen.hpp"
#include "../../../examples/vulkan-menu/host/menu.hpp"
#include "../../../tools/benchmark/benchmark.hpp"
#include "offscreen_host.hpp"
#include <kumihimo/render/glyph_atlas.hpp>
#include <kumihimo/style/widget_tokens.hpp>
#include <kumihimo/style/shader_set.hpp>
#include <chrono>
#include <cstring>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace kumihimo;
using benchmark::Counters;
using benchmark::Sample;

namespace {
constexpr int frames = 60;
constexpr ImageHandle first_glyph_page{1}; // The screens drawn with real fonts show no other images.
const GlyphAtlasLimits atlas_limits;
bool validating = false;
std::optional<reference_fonts::Fonts> pinned; // Of a --fonts run.
const reference_fonts::Fonts* real_fonts() { return pinned ? &*pinned : nullptr; }

void accepted(const std::vector<Diagnostic>& diagnostics) {
    if (!diagnostics.empty())
        throw std::runtime_error(diagnostics.front().code + " at '" + diagnostics.front().path +
                                 "': " + diagnostics.front().message);
}
bool replaced(const Result<authoring::RuntimeUpdate>& update) {
    if (!update) accepted(update.diagnostics);
    return update.value->replaced;
}
std::string artifact(std::string_view name) {
    auto bytes = shader_reload::read(std::filesystem::path(KUMIHIMO_SHADER_DIR) / name);
    if (!bytes || bytes->empty()) throw std::runtime_error("Cannot read shader " + std::string(name));
    return std::move(*bytes);
}
std::vector<std::uint32_t> spirv(const std::string& name) {
    const auto bytes = artifact(name);
    if (bytes.size() % 4) throw std::runtime_error("Malformed shader " + name);
    std::vector<std::uint32_t> code(bytes.size() / 4);
    std::memcpy(code.data(), bytes.data(), bytes.size());
    return code;
}

// Created with the first workload, so --list and --compare need no GPU.
OffscreenHost& host() {
    static OffscreenHost instance(validating);
    return instance;
}

// A renderer of its own for each sample, so the resources one workload leaves behind do not count in another.
class Screen {
public:
    // With `fonts`, whose rasterizer it borrows, each frame uploads the glyphs that its atlas does not hold yet.
    Screen(FrameProfiler* profiler, Size logical, float scale, const reference_fonts::Fonts* fonts = nullptr)
        : profiler_(profiler), logical_(logical), scale_(scale) {
        if (fonts) atlas_.emplace(glyphs_.emplace(*fonts->rasterizer), first_glyph_page, atlas_limits);
        host().resize(
            {std::uint32_t(std::ceil(logical.width * scale)), std::uint32_t(std::ceil(logical.height * scale))});
        const auto vertex = spirv("primitive.vertex.spv"), fragment = spirv("primitive.fragment.spv"),
                   image = spirv("primitive.image.spv"), batch = spirv("primitive.batch.spv"),
                   backdrop = spirv("primitive.backdrop.spv");
        auto context = host().context();
        context.vertex_spirv = vertex;
        context.fragment_spirv = fragment;
        context.image_spirv = image;
        context.placeholder_text = !fonts;
        context.batch_vertex_spirv = batch;
        context.backdrop_spirv = backdrop;
        renderer.emplace(context);
        renderer->set_profiler(profiler);
    }
    ~Screen() {
        renderer.reset(); // Every frame is retired, and the pages it has bound go next.
        if (glyphs_) host().release_glyphs();
    }
    Screen(const Screen&) = delete;
    Screen& operator=(const Screen&) = delete;
    // Draws one frame that nothing times, so the first timed one creates no surface or query.
    void prepare(const UiDrawList& paint) {
        host().begin(*renderer);
        submit(paint);
        settle();
    }
    // Times `update` and the recording of what `paint` gives after it as one frame, then executes that frame untimed;
    // its GPU interval joins the frame.
    template<class Paint, class Update> void frame(Sample& sample, Paint&& paint, Update&& update) {
        host().begin(*renderer);
        sample.time(
            [&] {
                if (profiler_) profiler_->begin(frame_ + 1);
                const bool changed = update();
                submit(paint());
                if (profiler_) profiler_->end(changed ? FrameOutcome::accepted : FrameOutcome::unchanged);
                changed_ += changed;
            },
            [&] { settle(); });
        ++timed_;
        if (!glyphs_) return;
        sample.host_time("glyph_upload", std::chrono::duration<double, std::nano>(uploading_).count());
        if (copied_) sample.host_time("glyph_copy_gpu", *copied_);
        uploads_ += frame_uploads_;
        uploaded_bytes_ += frame_bytes_;
    }
    Counters counters(std::size_t nodes, const UiDrawList& paint) const {
        const auto stats = renderer->submission_stats();
        Counters counters{{"frames", timed_},
                          {"changed_frames", changed_},
                          {"nodes", nodes},
                          {"draw_commands", paint.commands.size()},
                          {"draw_calls", std::size_t(stats.draw_calls)},
                          {"primitives", std::size_t(stats.primitives)}};
        if (glyphs_) {
            reference_fonts::require_glyphs(paint);
            counters.emplace("glyph_uploads", uploads_);
            counters.emplace("glyph_upload_bytes", uploaded_bytes_);
        }
        return counters;
    }
    Counters counters(const authoring::Runtime& app) const {
        return counters(app.inspection().elements.size(), app.frame());
    }
    std::size_t changed() const { return changed_; }
    std::optional<VulkanRenderer> renderer;

private:
    void submit(const UiDrawList& paint) {
        const FrameInfo frame{++frame_, logical_, scale_};
        if (!glyphs_) return accepted(renderer->submit(frame, paint));
        auto prepared = [&] {
            const auto scope = profile_stage(profiler_, CpuStage::render_prepare);
            return atlas_->prepare(paint, scale_, profiler_);
        }();
        if (!prepared) accepted(prepared.diagnostics);
        const auto& uploads = prepared.value->uploads;
        const auto start = std::chrono::steady_clock::now();
        for (const auto page : host().upload_glyphs(uploads, atlas_limits.page_size))
            accepted(renderer->bind_image(page, host().glyph_view(page), host().glyph_sampler()));
        uploading_ = std::chrono::steady_clock::now() - start;
        frame_uploads_ = uploads.size();
        frame_bytes_ = 0;
        // White texels with the coverage as their alpha.
        for (const auto& upload : uploads) frame_bytes_ += upload.coverage.size() * 4;
        accepted(renderer->submit(frame, prepared.value->draw_list));
        atlas_->submitted(frame_);
    }
    void settle() {
        host().finish();
        renderer->retire(frame_);
        if (!glyphs_) return;
        atlas_->retire(frame_);
        copied_ = host().glyph_copy_time();
        host().release_glyph_staging();
    }
    FrameProfiler* profiler_;
    Size logical_;
    float scale_;
    std::uint64_t frame_ = 0;
    std::size_t timed_ = 0, changed_ = 0;
    std::optional<GlyphCache> glyphs_;
    std::optional<GlyphAtlas> atlas_;
    // The last frame's uploads: how many and their bytes, the CPU time of recording it and the GPU time of the copies.
    std::size_t frame_uploads_ = 0, frame_bytes_ = 0;
    std::chrono::steady_clock::duration uploading_{};
    std::optional<double> copied_;
    std::size_t uploads_ = 0, uploaded_bytes_ = 0; // Of the timed frames together.
};

// The UI Kit's launch screen, whose `update` changes it each frame, or does not.
template<class Update> Counters ui_kit(Sample& sample, bool changes, Update&& update) {
    const reference_fonts::BenchmarkFonts fonts(real_fonts(), sample.profiler);
    examples::UiKitScreen kit(sample.profiler, fonts);
    Screen screen(sample.profiler, kit.app().viewport(), 1, fonts);
    screen.prepare(kit.app().frame());
    const auto paint = [&]() -> const UiDrawList& { return kit.app().frame(); };
    for (int i = 0; i < frames; ++i) screen.frame(sample, paint, [&] { return update(kit, i); });
    if (screen.changed() != (changes ? frames : 0)) throw std::runtime_error("The UI Kit changed in other frames");
    return screen.counters(kit.app());
}
Counters ui_kit_idle(Sample& sample) {
    return ui_kit(sample, false, [](examples::UiKitScreen&, int) { return false; });
}
Counters ui_kit_hover(Sample& sample) {
    return ui_kit(sample, true, [](examples::UiKitScreen& kit, int i) {
        const auto at = kit.center(i % 2 ? "toolbar-add" : "button-cancel");
        return replaced(
            kit.app().dispatch({std::chrono::microseconds(i + 1), PointerMove{{1}, at}}, CommandSource::pointer));
    });
}
Counters ui_kit_theme(Sample& sample) {
    return ui_kit(sample, true, [](examples::UiKitScreen& kit, int i) {
        return replaced(kit.app().update(
            [&](authoring::Change& change) { change.theme(kit.themed(i % 2 ? default_theme() : dark_theme())); }));
    });
}

// The Inspector at 1.5 times its size, whose pointer goes back and forth between two rows of its Hierarchy.
Counters inspector_hover(Sample& sample, bool mixed = false) {
    const reference_fonts::BenchmarkFonts fonts(real_fonts(), sample.profiler);
    examples::InspectorScreen inspector(sample.profiler, fonts, mixed);
    Screen screen(sample.profiler, inspector.viewport(), 1.5f, fonts);
    const auto paint = [&]() -> const UiDrawList& { return inspector.paint(); };
    inspector.hover("hierarchy-item-cube", std::chrono::microseconds(1));
    screen.prepare(paint());
    for (int i = 0; i < frames; ++i) {
        const auto before = paint();
        screen.frame(sample, paint, [&] {
            inspector.hover(i % 2 ? "hierarchy-item-cube" : "hierarchy-item-sphere",
                            std::chrono::microseconds((i + 1) * 1'000'000ll / 60));
            return true;
        });
        if (paint() == before) throw std::runtime_error("The Inspector did not show the pointer's row");
    }
    return screen.counters(inspector.elements(), paint());
}

// One frame of the Inspector that is ready to draw, with an empty glyph cache, so every glyph is rasterized.
Counters inspector_cold(Sample& sample) {
    const reference_fonts::BenchmarkFonts fonts(real_fonts(), sample.profiler);
    examples::InspectorScreen inspector(sample.profiler, fonts, true);
    Screen screen(sample.profiler, inspector.viewport(), 1.5f, fonts);
    screen.prepare({});
    screen.frame(sample, [&]() -> const UiDrawList& { return inspector.paint(); }, [] { return true; });
    return screen.counters(inspector.elements(), inspector.paint());
}

// The game's HUD at 1920x1080 pixels, below its menus, which show nothing: its shaders draw two cooldowns and shake the
// failing readout of health.
Counters hud_active(Sample& sample) {
    std::vector<CompiledShader> compiled;
    ShaderCatalog declared;
    for (const auto& entry : game_ui::take(load_shader_set(artifact(GAME_UI_SHADER_SET))).shaders)
        declare_shader(
            declared, compiled.emplace_back(game_ui::take(load_compiled_shader(
                          entry, [](std::string_view file) -> std::optional<std::string> { return artifact(file); }))));
    game_ui::Game game(game_ui::Source::view, sample.profiler, std::move(declared));
    Screen screen(sample.profiler, game_ui::viewport, 1.5f);
    for (const auto& shader : compiled) accepted(screen.renderer->register_shader(shader));
    game.press(game_ui::Button::a);
    game.advance(14.5); // Health is at 30 and falls on.
    game.hud().settle();
    game.press(game_ui::Button::b);
    game.press(game_ui::Button::up);
    game.advance(1. / 60);
    UiDrawList shown = game.frame();
    screen.prepare(shown);
    for (int i = 0; i < frames; ++i) {
        const auto before = shown;
        screen.frame(
            sample, [&]() -> const UiDrawList& { return shown; },
            [&] {
                game.advance(1. / 60);
                shown = game.frame();
                return true;
            });
        if (shown == before) throw std::runtime_error("The HUD did not follow the world");
    }
    const auto stats = screen.renderer->submission_stats();
    if (stats.procedural_fills != 2 || stats.procedural_fallbacks || stats.layer_effects != 1 ||
        stats.layer_effect_fallbacks)
        throw std::runtime_error("The HUD did not draw its cooldowns and its failing readout with its shaders");
    auto counters =
        screen.counters(game.hud().app().inspection().elements.size() + game.app().inspection().elements.size(), shown);
    counters.emplace("procedural_fills", std::size_t(stats.procedural_fills));
    counters.emplace("layer_effects", std::size_t(stats.layer_effects));
    return counters;
}

// The menu at 1920x1080 pixels with its shaders moving, as its window presents it.
Counters slang_menu(Sample& sample) {
    using vulkan_menu::Menu;
    Menu menu;
    menu.open({}, sample.profiler);
    constexpr Size logical{1280, 720};
    if (!menu.runtime->resize(logical)) throw std::runtime_error("The menu rejected its size");
    Screen screen(sample.profiler, logical, 1.5f);
    auto& renderer = *screen.renderer;
    for (const auto& shader : vulkan_menu::read_shaders(KUMIHIMO_SHADER_DIR))
        accepted(renderer.register_shader(shader));
    std::vector<std::uint8_t> tiles;
    for (const auto& tile : menu.tiles) tiles.insert(tiles.end(), {tile[0], tile[1], tile[2], 255});
    host().upload_texture({Menu::mosaic_cells, Menu::mosaic_cells}, tiles);
    accepted(renderer.bind_image(Menu::mosaic_tiles, host().texture(), host().sampler()));
    screen.prepare(menu.paint());
    const auto paint = [&]() -> const UiDrawList& { return menu.runtime->frame(); };
    for (int i = 0; i < frames; ++i)
        screen.frame(sample, paint, [&] {
            menu.changed = false;
            menu.advance(std::chrono::microseconds((i + 1) * 1'000'000ll / 60));
            return menu.changed;
        });
    const auto stats = renderer.submission_stats();
    if (screen.changed() != frames || stats.procedural_fallbacks || stats.custom_shape_fallbacks ||
        stats.shaped_fills != 1 || stats.backdrop_blurs != 1)
        throw std::runtime_error("The menu did not move or drew a shader's fallback");
    auto counters = screen.counters(*menu.runtime);
    counters.emplace("procedural_fills", std::size_t(stats.procedural_fills));
    return counters;
}

const benchmark::Workload workloads[]{
    {"ui-kit-idle", "60 frames that draw the UI Kit's unchanged launch screen again", ui_kit_idle, "vulkan",
     "placeholder"},
    {"ui-kit-hover", "60 frames in which the pointer moves between two of its buttons", ui_kit_hover, "vulkan",
     "placeholder"},
    {"ui-kit-theme", "60 frames that switch it between the dark and the default theme", ui_kit_theme, "vulkan",
     "placeholder"},
    {"inspector-hover", "60 frames in which the pointer moves between two rows of the Inspector's Hierarchy",
     [](Sample& sample) { return inspector_hover(sample); }, "vulkan", "placeholder"},
    {"game-hud",
     "60 frames of the game's HUD at 1920x1080, with two cooldowns and a failing readout drawn by its shaders",
     hud_active, "vulkan", "placeholder"},
    {"slang-menu", "60 frames of the Vulkan menu's moving Slang shaders, layers and backdrop blur at 1920x1080",
     slang_menu, "vulkan", "placeholder"},
};
// The workloads of a --fonts run: those of the UI Kit and the Inspector, and two with Japanese and Latin text. The game
// and the menu choose their own text service.
std::vector<benchmark::Workload> font_workloads(std::string_view glyphs) {
    std::vector<benchmark::Workload> chosen;
    for (const auto& workload : workloads)
        if (workload.name.starts_with("ui-kit-") || workload.name.starts_with("inspector-")) chosen.push_back(workload);
    chosen.push_back({"inspector-mixed-cold",
                      "The first frame of the Inspector with Japanese and Latin names and notes, with no glyph cached",
                      inspector_cold, "vulkan"});
    chosen.push_back({"inspector-mixed-hover", "The frames of inspector-hover with those names and notes",
                      [](Sample& sample) { return inspector_hover(sample, true); }, "vulkan"});
    for (auto& workload : chosen) workload.glyphs = glyphs;
    return chosen;
}
} // namespace

int main(int argc, char** argv) try {
    std::span<char*> args(argv + 1, std::size_t(argc - 1));
    // Validation costs CPU time, so only the check that runs every workload asks for it.
    if (!args.empty() && std::string_view(args.front()) == "--validate") {
        validating = true;
        args = args.subspan(1);
    }
    if (args.empty() || std::string_view(args.front()) != "--benchmark") {
        std::cerr << "Usage: kumihimo_vulkan_benchmark [--validate] " << benchmark::usage
                  << "A trailing --fonts <builtin | profile> draws the UI Kit and the Inspector with the pinned real "
                     "fonts.\n";
        return 2;
    }
    args = args.subspan(1);
    std::vector<benchmark::Workload> chosen(std::begin(workloads), std::end(workloads));
    std::string service = "placeholder";
    if (args.size() >= 2 && std::string_view(args[args.size() - 2]) == "--fonts") {
        pinned = reference_fonts::load(args.back());
        args = args.first(args.size() - 2);
        chosen = font_workloads(pinned->glyphs);
        service = pinned->backend.name + " " + pinned->backend.version;
    }
    const auto status =
        benchmark::run(args, {"kumihimo_vulkan_benchmark", service, chosen, [] { return host().device_name(); }});
    if (validating && host().validation_errors() > 0) return 1;
    return status;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
