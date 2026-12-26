// The Vulkan benchmark: frames of the UI Kit's launch screen and of the Vulkan menu, whose Slang shaders, layers and
// backdrop blur the renderer executes, drawn offscreen. It shares the report of the reference applications' benchmark
// mode; with --profile a report also holds each frame's GPU interval and the renderer's work.
#include "../../../examples/ui-kit/screen.hpp"
#include "../../../examples/vulkan-menu/host/menu.hpp"
#include "../../../tools/benchmark/benchmark.hpp"
#include "offscreen_host.hpp"
#include <kumihimo/style/widget_tokens.hpp>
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
bool validating = false;

void accepted(const std::vector<Diagnostic>& diagnostics) {
    if (!diagnostics.empty())
        throw std::runtime_error(diagnostics.front().code + " at '" + diagnostics.front().path +
                                 "': " + diagnostics.front().message);
}
bool replaced(const Result<authoring::RuntimeUpdate>& update) {
    if (!update) accepted(update.diagnostics);
    return update.value->replaced;
}
std::string artifact(const std::string& name) {
    auto bytes = shader_reload::read(std::filesystem::path(KUMIHIMO_SHADER_DIR) / name);
    if (!bytes || bytes->empty() || bytes->size() % 4) throw std::runtime_error("Cannot read shader " + name);
    return std::move(*bytes);
}
std::vector<std::uint32_t> spirv(const std::string& name) {
    const auto bytes = artifact(name);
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
    Screen(FrameProfiler* profiler, Size logical, float scale) : profiler_(profiler), logical_(logical), scale_(scale) {
        host().resize(
            {std::uint32_t(std::ceil(logical.width * scale)), std::uint32_t(std::ceil(logical.height * scale))});
        const auto vertex = spirv("primitive.vertex.spv"), fragment = spirv("primitive.fragment.spv"),
                   image = spirv("primitive.image.spv"), batch = spirv("primitive.batch.spv"),
                   backdrop = spirv("primitive.backdrop.spv");
        auto context = host().context();
        context.vertex_spirv = vertex;
        context.fragment_spirv = fragment;
        context.image_spirv = image;
        context.placeholder_text = true;
        context.batch_vertex_spirv = batch;
        context.backdrop_spirv = backdrop;
        renderer.emplace(context);
        renderer->set_profiler(profiler);
    }
    // Draws one frame that nothing times, so the first timed one creates no surface or query.
    void prepare(const UiDrawList& paint) {
        host().begin(*renderer);
        accepted(renderer->submit({++frame_, logical_, scale_}, paint));
        settle();
    }
    // Times `update` and the recording of the paint it leaves as one frame, then executes that frame untimed; its
    // GPU interval joins the frame.
    template<class Update> void frame(Sample& sample, const authoring::Runtime& app, Update&& update) {
        host().begin(*renderer);
        sample.time(
            [&] {
                if (profiler_) profiler_->begin(frame_ + 1);
                const bool changed = update();
                accepted(renderer->submit({++frame_, logical_, scale_}, app.frame()));
                if (profiler_) profiler_->end(changed ? FrameOutcome::accepted : FrameOutcome::unchanged);
                changed_ += changed;
            },
            [&] { settle(); });
    }
    Counters counters(const authoring::Runtime& app) const {
        const auto stats = renderer->submission_stats();
        return {{"frames", frames},
                {"changed_frames", changed_},
                {"nodes", app.inspection().elements.size()},
                {"draw_commands", app.frame().commands.size()},
                {"draw_calls", std::size_t(stats.draw_calls)},
                {"primitives", std::size_t(stats.primitives)}};
    }
    std::size_t changed() const { return changed_; }
    std::optional<VulkanRenderer> renderer;

private:
    void settle() {
        host().finish();
        renderer->retire(frame_);
    }
    FrameProfiler* profiler_;
    Size logical_;
    float scale_;
    std::uint64_t frame_ = 0;
    std::size_t changed_ = 0;
};

// The UI Kit's launch screen, whose `update` changes it each frame, or does not.
template<class Update> Counters ui_kit(Sample& sample, bool changes, Update&& update) {
    examples::UiKitScreen kit(sample.profiler);
    Screen screen(sample.profiler, kit.app().viewport(), 1);
    screen.prepare(kit.app().frame());
    for (int i = 0; i < frames; ++i) screen.frame(sample, kit.app(), [&] { return update(kit, i); });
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
        return replaced(
            kit.app().update([&](authoring::Change& change) { change.theme(i % 2 ? default_theme() : dark_theme()); }));
    });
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
    const auto manifest = [&](const char* name) { return menu.manifests.at(std::string(name) + ".parameters.json"); };
    accepted(renderer.register_procedural_fill(
        {Menu::aurora, spirv("procedural.aurora.spv"), manifest("procedural.aurora")}));
    accepted(renderer.register_procedural_fill(
        {Menu::mosaic, spirv("procedural.mosaic.spv"), manifest("procedural.mosaic")}));
    accepted(renderer.register_custom_shape({Menu::blob, spirv("shape.blob.spv"), manifest("shape.blob")}));
    accepted(
        renderer.register_shaped_fill({Menu::blob, Menu::aurora, spirv("shaped.blob-aurora.spv"),
                                       manifest("shaped.blob-aurora.shape"), manifest("shaped.blob-aurora.fill")}));
    std::vector<std::uint8_t> tiles;
    for (const auto& tile : menu.tiles) tiles.insert(tiles.end(), {tile[0], tile[1], tile[2], 255});
    host().upload_texture({Menu::mosaic_cells, Menu::mosaic_cells}, tiles);
    accepted(renderer.bind_image(Menu::mosaic_tiles, host().texture(), host().sampler()));
    screen.prepare(menu.paint());
    for (int i = 0; i < frames; ++i)
        screen.frame(sample, *menu.runtime, [&] {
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
    {"slang-menu", "60 frames of the Vulkan menu's moving Slang shaders, layers and backdrop blur at 1920x1080",
     slang_menu, "vulkan", "placeholder"},
};
} // namespace

int main(int argc, char** argv) try {
    std::span<char*> args(argv + 1, std::size_t(argc - 1));
    // Validation costs CPU time, so only the check that runs every workload asks for it.
    if (!args.empty() && std::string_view(args.front()) == "--validate") {
        validating = true;
        args = args.subspan(1);
    }
    if (args.empty() || std::string_view(args.front()) != "--benchmark") {
        std::cerr << "Usage: kumihimo_vulkan_benchmark [--validate] " << benchmark::usage;
        return 2;
    }
    const auto status = benchmark::run(
        args.subspan(1), {"kumihimo_vulkan_benchmark", "placeholder", workloads, [] { return host().device_name(); }});
    if (validating && host().validation_errors() > 0) return 1;
    return status;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
