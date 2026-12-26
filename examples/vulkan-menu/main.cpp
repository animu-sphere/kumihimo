// Win32 + Vulkan native menu host. The host owns the window, OS input normalization, DPI, the
// Vulkan instance/device/queue/surface/swapchain, synchronization, presentation and retirement.
// Kumihimo's runtime facade receives the menu's `.kumihimo` view, the host's style sheet, logical pointer/scroll
// events, focus commands and host time, and the renderer a recording command buffer only. Gamepad polling and its
// dead-zone/repeat policy also stay in the host.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#include <wtsapi32.h>
#include <Xinput.h>
#define VK_USE_PLATFORM_WIN32_KHR
#include <kumihimo/vulkan/renderer.hpp>
#include <kumihimo/render/glyph_atlas.hpp>
#include <kumihimo/replay/replay_serialization.hpp>
#ifdef KUMIHIMO_MENU_FONTS
#include <kumihimo/fonts/font_shaper.hpp>
#endif
#include <kumihimo/style/style_sheet.hpp>
#include <kumihimo/ui/document_reload.hpp>
#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/ui/serialization.hpp>
#include <kumihimo/ui/view_source.hpp>
#include "host/gamepad.hpp"
#include "host/directinput.hpp"
#include "host/window_visibility.hpp"
#include "host/shader_reload.hpp"
#ifdef KUMIHIMO_MENU_PERFORMANCE
#include "host/performance_view.hpp"
#endif
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr std::uint32_t frames_in_flight = 2;
constexpr std::uint32_t atlas_pages_per_slot = 16;
// Handles past the menu's atlas pages and its tile image, for the performance view's text.
constexpr std::uint32_t view_pages_per_slot = 16;
constexpr std::uint32_t first_view_page = atlas_pages_per_slot * frames_in_flight + 2;
constexpr kumihimo::PointerId mouse{1};
constexpr float base_dpi = 96;
constexpr UINT_PTR restore_timer = 2; // Smoke-only: shows the window again after a hidden interval.
// How often a shown window checks whether it became cloaked or covered, and a hidden one whether it no longer is.
constexpr std::chrono::milliseconds visibility_poll{100};
// Hot reload checks file stamps this often, and takes a changed set of files once it has stayed the same this long.
// The same interval and settling apply to the menu's view.
constexpr std::chrono::milliseconds shader_poll{100}, shader_settle{300};
constexpr float wheel_step = 40; // Logical units per WHEEL_DELTA; partial deltas scroll proportionally.
// The menu's view, read at startup and, with hot reload, again whenever it is saved, and the tile image it imports,
// which the host reads once.
constexpr const char* menu_view = KUMIHIMO_MENU_SOURCE_DIR "/menu.kumihimo";
constexpr const char* menu_tiles = KUMIHIMO_MENU_SOURCE_DIR "/images/tiles.ppm";
constexpr const char* buttons[]{"start", "quit", "credits"};

void require(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw std::runtime_error(std::string(operation) + ": " + std::to_string(result));
}
void print(const std::vector<kumihimo::Diagnostic>& diagnostics) {
    for (const auto& d : diagnostics) std::cerr << d.code << " at '" << d.path << "': " << d.message << '\n';
}
std::string path_text(const std::filesystem::path& path) {
    const auto utf8 = path.u8string();
    return {utf8.begin(), utf8.end()};
}
// Diagnostics of a rejected view, each led by the file, line and column its source location names, as compilers
// print them so that editors and terminals can link to the place. Locations name the file by its identity in
// `folder`, the view's own folder.
void print(const std::vector<kumihimo::Diagnostic>& diagnostics, std::string_view source,
           const std::filesystem::path& folder) {
    for (const auto& d : diagnostics) {
        std::optional<kumihimo::TextPosition> at;
        if (d.source) at = kumihimo::text_position(source, d.source->location.span.begin);
        if (at)
            std::cerr << path_text((folder / std::filesystem::path(d.source->location.file)).make_preferred()) << '('
                      << at->line << ',' << at->column << "): ";
        std::cerr << "error " << d.code << " at '" << d.path << "': " << d.message << '\n';
    }
}
template<class T> T take(kumihimo::Result<T> result, const char* operation) {
    if (!result) {
        print(result.diagnostics);
        throw std::runtime_error(operation);
    }
    return std::move(*result.value);
}
constexpr kumihimo::Color rgb(int r, int g, int b) { return {r / 255.0f, g / 255.0f, b / 255.0f, 1}; }
std::vector<std::uint32_t> shader(const char* name) {
    std::ifstream file(std::filesystem::path(KUMIHIMO_SHADER_DIR) / name, std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error(std::string("Cannot open compiled shader ") + name);
    const auto bytes = file.tellg();
    if (bytes <= 0 || bytes % 4) throw std::runtime_error(std::string("Malformed shader artifact ") + name);
    std::vector<std::uint32_t> code(std::size_t(bytes) / 4);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), bytes);
    return code;
}
// A parameter manifest the build reflected from an artifact's Parameters struct.
kumihimo::ShaderParameters parse_manifest(std::string_view json, const std::string& name) {
    auto loaded = kumihimo::load_shader_parameters(json);
    if (!loaded)
        throw std::runtime_error("Invalid shader parameter manifest " + name + ": " + loaded.diagnostics.front().code +
                                 " at '" + loaded.diagnostics.front().path +
                                 "': " + loaded.diagnostics.front().message);
    return std::move(*loaded.value);
}
kumihimo::ShaderParameters read_manifest(const std::filesystem::path& directory, const char* name) {
    const auto json = shader_reload::read(directory / name);
    if (!json) throw std::runtime_error(std::string("Cannot open shader parameter manifest ") + name);
    return parse_manifest(*json, name);
}

// The menu's parameter manifests by file name. Shader requests take their parameters from these declarations.
using Manifests = std::map<std::string, kumihimo::ShaderParameters, std::less<>>;
constexpr const char* menu_manifests[]{"procedural.aurora.parameters.json", "shape.blob.parameters.json",
                                       "shaped.blob-aurora.shape.parameters.json",
                                       "shaped.blob-aurora.fill.parameters.json", "procedural.mosaic.parameters.json"};
Manifests load_manifests(const std::filesystem::path& directory) {
    Manifests manifests;
    for (const char* name : menu_manifests) manifests.emplace(name, read_manifest(directory, name));
    return manifests;
}
// The texels of a plain (P3) PPM image of `cells` × `cells` 8-bit sRGB pixels, in rows from the top. Throws when
// the bytes are another image.
std::vector<std::array<std::uint8_t, 3>> read_tiles(std::string_view bytes, std::uint32_t cells) {
    std::size_t at = 0;
    // The next whitespace-separated token; `#` starts a comment to the end of its line.
    const auto token = [&]() -> std::string_view {
        while (at < bytes.size()) {
            if (bytes[at] == '#')
                while (at < bytes.size() && bytes[at] != '\n') ++at;
            else if (std::isspace(static_cast<unsigned char>(bytes[at])))
                ++at;
            else
                break;
        }
        const auto begin = at;
        while (at < bytes.size() && !std::isspace(static_cast<unsigned char>(bytes[at])) && bytes[at] != '#') ++at;
        return bytes.substr(begin, at - begin);
    };
    const auto number = [&](unsigned maximum) {
        const auto text = token();
        unsigned value = 0;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (text.empty() || error != std::errc{} || end != text.data() + text.size() || value > maximum)
            throw std::runtime_error("The menu's tile image must be a plain PPM of numbers up to its maximum");
        return value;
    };
    if (token() != "P3") throw std::runtime_error("The menu's tile image must be a plain (P3) PPM");
    if (number(cells) != cells || number(cells) != cells || number(255) != 255)
        throw std::runtime_error("The menu's tile image must be " + std::to_string(cells) + " by " +
                                 std::to_string(cells) + " pixels with a maximum of 255");
    std::vector<std::array<std::uint8_t, 3>> texels(std::size_t(cells) * cells);
    for (auto& texel : texels)
        for (auto& channel : texel) channel = static_cast<std::uint8_t>(number(255));
    if (!token().empty()) throw std::runtime_error("The menu's tile image has more than its pixels");
    return texels;
}

std::atomic<unsigned> validation_errors = 0;
VKAPI_ATTR VkBool32 VKAPI_CALL debug(VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT,
                                     const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) ++validation_errors;
    std::cerr << "Vulkan validation: " << data->pMessage << '\n';
    return VK_FALSE;
}

// Monotonic host clock for InputEvent timestamps and the animation clock's source.
std::chrono::microseconds now() {
    static const LONGLONG frequency = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return f.QuadPart;
    }();
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return std::chrono::microseconds(counter.QuadPart / frequency * 1'000'000 +
                                     counter.QuadPart % frequency * 1'000'000 / frequency);
}
// Largest float logical length whose ceil(length * scale) equals the physical extent, as the
// renderer computes it in double. Exact division is not representable for every scale.
float logical_length(std::uint32_t pixels, float scale) {
    float value = float(double(pixels) / scale);
    while (std::ceil(double(value) * scale) > pixels) value = std::nextafter(value, 0.0f);
    while (std::ceil(double(value) * scale) < pixels)
        value = std::nextafter(value, std::numeric_limits<float>::infinity());
    return value;
}
// Shown time for procedural motion, read from a monotonic source. Pausing freezes it, so
// motion resumes where it stopped instead of jumping by the hidden interval. It starts paused at 0.
struct AnimationClock {
    std::chrono::microseconds origin{0}, paused_at{0};
    bool running = false;
    void pause(std::chrono::microseconds source) {
        if (running) paused_at = source;
        running = false;
    }
    void resume(std::chrono::microseconds source) {
        if (!running) origin += source - paused_at;
        running = true;
    }
    std::chrono::microseconds elapsed(std::chrono::microseconds source) const {
        return (running ? source : paused_at) - origin;
    }
};
// Client pixel (x, y) covers [x, x+1) x [y, y+1); its center is the rasterizer's coverage and
// scissor sample, so a pixel painted by a half-open border box inside a clip is also a hit on it.
kumihimo::Point logical_point(int x, int y, float scale) {
    return {float((x + 0.5) / scale), float((y + 0.5) / scale)};
}
kumihimo::Point logical_point(LPARAM lparam, float scale) {
    return logical_point(GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam), scale);
}
gamepad::Sample sample(const XINPUT_GAMEPAD& pad) {
    constexpr std::pair<WORD, gamepad::Button> mapping[]{{XINPUT_GAMEPAD_DPAD_UP, gamepad::dpad_up},
                                                         {XINPUT_GAMEPAD_DPAD_DOWN, gamepad::dpad_down},
                                                         {XINPUT_GAMEPAD_DPAD_LEFT, gamepad::dpad_left},
                                                         {XINPUT_GAMEPAD_DPAD_RIGHT, gamepad::dpad_right},
                                                         {XINPUT_GAMEPAD_A, gamepad::accept},
                                                         {XINPUT_GAMEPAD_B, gamepad::back}};
    std::uint16_t held = 0;
    for (const auto& [xinput, button] : mapping)
        if (pad.wButtons & xinput) held |= button;
    return {held, pad.sThumbLX, pad.sThumbLY};
}
kumihimo::Modifiers modifiers(WPARAM wparam) {
    return {(wparam & MK_SHIFT) != 0, (wparam & MK_CONTROL) != 0, GetKeyState(VK_MENU) < 0,
            GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0};
}

// The menu's view, look and text. The runtime facade composes the view with the menu's commands, interaction
// state, scroll offsets, styles, layout and paint; the menu keeps what the host owns: the view's file, what its
// imports resolve to, the host's style sheet, the text service and the animation clock's value.
struct Menu {
    // The menu's commands, each requested by the view's button of its ID; `action` names it to the host.
    struct Action {
        const char* command;
        const char* label;
        const char* action;
    };
    static constexpr Action menu_actions[]{{"menu.start_game", "Start", "start-game"},
                                           {"menu.quit_game", "Quit", "quit-game"},
                                           {"menu.show_credits", "Credits", "show-credits"}};
    // The values menu.kumihimo writes, which the smoke checks the presented styles, paint and pixels against.
    static constexpr kumihimo::Color screen = rgb(18, 20, 26), panel = rgb(34, 39, 52), label = rgb(255, 255, 255);
    static constexpr kumihimo::Color idle = rgb(47, 74, 128), pressed = rgb(32, 50, 88);
    static constexpr kumihimo::Color focus_ring = rgb(255, 214, 102);
    // Backdrop drawn by aurora.slang; `screen` stays the declared fallback without that shader. The
    // wave drifts at `aurora_rate` shader seconds (radians of wave phase) per host second.
    static constexpr const char* aurora = "kumihimo.example.aurora";
    static constexpr kumihimo::Color aurora_bottom = rgb(34, 24, 58), aurora_glow{.25f, .78f, .67f, .55f};
    static constexpr float aurora_cycles = 1.5f, aurora_phase = 0.75f, aurora_rate = 0.8f;
    static constexpr kumihimo::Point aurora_band{.32f, .2f}; // Center and thickness, height fractions.
    // The title badge uses one shaped fill with a contour stroke and glow. The rim's lobes travel
    // in and out as the amplitude changes. The aurora wave travels at `badge_rate` radians per host second.
    static constexpr const char* blob = "kumihimo.example.blob";
    static constexpr kumihimo::Color blob_core = rgb(255, 214, 102), blob_rim = rgb(214, 84, 120);
    static constexpr float blob_lobes = 5, blob_amplitude = .14f, blob_peak_amplitude = .34f, blob_phase = .5f;
    static constexpr kumihimo::Point blob_center{.38f, .34f}; // Radial gradient center, box fractions.
    static constexpr kumihimo::SdfStroke blob_stroke{1.5f, {1, .83f, .55f, .92f}};
    static constexpr kumihimo::SdfGlow blob_glow{6, {1, .37f, .58f, .63f}};
    static constexpr kumihimo::Color badge_glow{1, 1, 1, .6f}, badge_dim_glow{1, 1, 1, .25f};
    static constexpr float badge_period = 6;
    static constexpr float badge_cycles = 1, badge_phase = 0, badge_rate = 2.4f;
    static constexpr kumihimo::Point badge_band{.5f, .3f};
    // A caption pill in the panel's top padding, dimmed as one offscreen layer: its border covers its fill
    // and its label covers both before the group fades, instead of each showing through the others.
    static constexpr kumihimo::Color preview_fill = rgb(214, 84, 120), preview_edge = rgb(255, 214, 102);
    static constexpr float preview_opacity = .7f;
    static constexpr kumihimo::Size blob_radius{.75f, .75f};
    // Corner emblem drawn by mosaic.slang (fill-texture-v1) from the view's imported tiles.ppm, which the host binds
    // as `mosaic_tiles` with one sRGB texel per kumihimo; its grout-colored background is the declared fallback.
    // The theme's `grout` variable supplies the shader's grout parameter and that fallback through the view's token.
    // A glint sweeps the tiles at `mosaic_rate` radians per host second.
    static constexpr const char* mosaic = "kumihimo.example.mosaic";
    static constexpr kumihimo::ImageHandle mosaic_tiles{atlas_pages_per_slot * frames_in_flight + 1};
    static constexpr std::uint32_t mosaic_cells = 8;
    static constexpr kumihimo::Color grout = rgb(28, 30, 38), glint{1, .95f, .8f, .6f};
    static constexpr float mosaic_phase = 0, mosaic_rate = 1.7f;
    std::vector<std::array<std::uint8_t, 3>> tiles; // tiles.ppm's texels, in rows from the top.
    // sRGB bytes of tile (x, y).
    const std::array<std::uint8_t, 3>& mosaic_tile(std::uint32_t x, std::uint32_t y) const {
        return tiles.at(std::size_t(y) * mosaic_cells + x);
    }
    kumihimo::StyleSheet sheet; // The host's sheet, borrowed by the runtime; the view's styles resolve after it.
    // Borrowed by the runtime. With real fonts, the view's `list_height` token grows to keep two-line labels' third
    // button partly clipped.
    kumihimo::Theme theme{{{"grout", kumihimo::ThemeValue{grout}}}};
    // The declarations the view's shader imports resolve to, which every composition reads.
    Manifests manifests;
    kumihimo::ShaderCatalog catalog; // `manifests` by shader identity, which the runtime checks requests against.
    std::unique_ptr<kumihimo::TextShaper> text;
    // The borrowed rasterizer in the cache is the real shaper; destroy the cache first.
    std::unique_ptr<kumihimo::GlyphCache> glyph_cache;
    kumihimo::FontId menu_font;
    std::filesystem::path view_path = menu_view;
    std::string source;                         // The accepted view's bytes.
    std::chrono::microseconds animation_time{}; // Animation clock value of the runtime's paint.
    bool changed = true;                        // The runtime's paint differs from the last presented frame.
    bool laid_out = false;                      // The first swapchain sized the viewport; input waits for it.
    // Host work for an accepted command's action, which runs after the runtime accepts its replacement.
    std::function<void(const char* action)> on_action;
    // Declared last, so it is destroyed before the text service and sheet it borrows.
    std::unique_ptr<kumihimo::authoring::Runtime> runtime;

    Menu() = default;
    Menu(const Menu&) = delete;
    Menu& operator=(const Menu&) = delete;

    // Reads the fonts, manifests, tile image and view and mounts the menu. Throws, printing located diagnostics, when
    // the view cannot be read or is rejected.
    void open(const std::vector<std::filesystem::path>& fonts, kumihimo::FrameProfiler* profiler = nullptr) {
        text = std::make_unique<kumihimo::PlaceholderTextShaper>();
        if (!fonts.empty()) {
#ifdef KUMIHIMO_MENU_FONTS
            const auto bytes = [](const std::filesystem::path& path) {
                std::ifstream file(path, std::ios::binary | std::ios::ate);
                if (!file) throw std::runtime_error("Cannot open font asset: " + path_text(path));
                const auto size = file.tellg();
                if (size <= 0 || size > 64 * 1024 * 1024)
                    throw std::runtime_error("Font asset must be nonempty and at most 64 MiB: " + path_text(path));
                std::vector<std::byte> data(static_cast<std::size_t>(size));
                file.seekg(0);
                file.read(reinterpret_cast<char*>(data.data()), size);
                if (!file) throw std::runtime_error("Cannot read font asset: " + path_text(path));
                return data;
            };
            auto real = std::make_unique<kumihimo::FontShaper>();
            for (std::uint32_t i = 0; i < 2; ++i) {
                const auto diagnostics = real->set_face({i}, bytes(fonts.at(i)));
                if (!diagnostics.empty()) {
                    print(diagnostics);
                    throw std::runtime_error("Font asset rejected: " + path_text(fonts[i]));
                }
            }
            for (const auto& diagnostics :
                 {real->set_family("menu-latin", {{{0}, 400}}), real->set_family("menu-cjk", {{{1}, 400}})}) {
                if (!diagnostics.empty()) {
                    print(diagnostics);
                    throw std::runtime_error("Menu family rejected");
                }
            }
            const auto diagnostics = real->set_alias({2}, "ui-sans", {"menu-latin", "menu-cjk"});
            if (!diagnostics.empty()) {
                print(diagnostics);
                throw std::runtime_error("Menu font alias rejected");
            }
            menu_font = *real->find_alias("ui-sans");
            theme.variables.push_back({"list_height", kumihimo::ThemeValue{kumihimo::Dimension::points(171.3f)}});
            glyph_cache = std::make_unique<kumihimo::GlyphCache>(*real);
            text = std::move(real);
#else
            throw std::runtime_error("--fonts requires a build with KUMIHIMO_BUILD_FONTS=ON");
#endif
        }
        manifests = load_manifests(KUMIHIMO_SHADER_DIR);
        sheet = host_sheet();
        catalog = catalog_for(manifests);
        const auto image = shader_reload::read(menu_tiles);
        if (!image) throw std::runtime_error(std::string("Cannot read the menu's tile image ") + menu_tiles);
        tiles = read_tiles(*image, mosaic_cells);
        auto bytes = shader_reload::read(view_path);
        if (!bytes) throw std::runtime_error("Cannot read the menu view " + path_text(view_path));
        auto loaded = parse(*bytes);
        if (!loaded) {
            print(loaded.diagnostics, *bytes, view_path.parent_path());
            throw std::runtime_error("Menu view rejected");
        }
        // The first viewport is the window's default; the first swapchain resizes it.
        runtime =
            std::make_unique<kumihimo::authoring::Runtime>(kumihimo::authoring::RuntimeOptions{.viewport = {480, 360},
                                                                                               .text = text.get(),
                                                                                               .sheet = &sheet,
                                                                                               .theme = &theme,
                                                                                               .shaders = &catalog,
                                                                                               .transitions = true,
                                                                                               .profiler = profiler});
        // Every composition resolves the view's imports again, so a reloaded manifest checks the next one.
        runtime->view_shaders([this](std::string_view file) { return shader_of(file); });
        runtime->view_images([](std::string_view file) -> std::optional<kumihimo::ImageHandle> {
            if (file == "images/tiles.ppm") return mosaic_tiles;
            return std::nullopt;
        });
        for (const auto& [command, name, action] : menu_actions)
            (void)runtime->command(kumihimo::authoring::Command(command, name)
                                       .action(action)
                                       .run([this, action](kumihimo::authoring::Change& change) {
                                           change.on_accept([this, action] {
                                               if (on_action) on_action(action);
                                           });
                                       }));
        auto mounted = runtime->mount(*loaded.value);
        if (!mounted) {
            print(mounted.diagnostics, *bytes, view_path.parent_path());
            throw std::runtime_error("Menu view rejected");
        }
        source = std::move(*bytes);
    }
    // The shader a file the view imports names: its identity and the manifest the renderer registered it with.
    std::optional<kumihimo::authoring::ViewShader> shader_of(std::string_view file) const {
        static constexpr std::array<std::array<const char*, 3>, 3> imports{
            {{"shaders/aurora.slang", aurora, "procedural.aurora.parameters.json"},
             {"shaders/blob.slang", blob, "shape.blob.parameters.json"},
             {"shaders/mosaic.slang", mosaic, "procedural.mosaic.parameters.json"}}};
        for (const auto& [name, identity, manifest] : imports)
            if (file == name) return kumihimo::authoring::ViewShader{identity, manifests.at(manifest)};
        return std::nullopt;
    }
    // The view `bytes` parsed, with the labels it reads bound. The real-text fixture names each button in both
    // scripts, Start's on two lines.
    kumihimo::Result<kumihimo::authoring::LoadedView> parse(std::string_view bytes) const {
        auto loaded = kumihimo::authoring::Runtime::load_view(bytes, path_text(view_path.filename()));
        if (loaded) {
            const bool both = glyph_cache != nullptr;
            loaded.value->value("start_label", std::string(both ? "Start\nスタート" : "Start"))
                .value("quit_label", std::string(both ? "Quit 終了" : "Quit"))
                .value("credits_label", std::string(both ? "Credits クレジット" : "Credits"));
        }
        return loaded;
    }
    // What rejected a view: its source, or the presentation composed from it.
    struct Rejection {
        std::string stage;
        std::vector<kumihimo::Diagnostic> diagnostics;
    };
    // One view transaction. The bytes must parse, and the runtime must accept the replacement composed from them
    // through every stage at the current viewport and host time; otherwise the menu keeps its view, presentation,
    // focus, press and scroll offsets. The runtime carries focus, a held press and requested scroll offsets to the
    // nodes that keep their author IDs.
    std::optional<Rejection> offer(std::string bytes) {
        auto loaded = parse(bytes);
        if (!loaded) return Rejection{"the view", std::move(loaded.diagnostics)};
        auto replaced = runtime->reload(*loaded.value);
        if (!replaced) return Rejection{"the presentation", std::move(replaced.diagnostics)};
        source = std::move(bytes);
        changed = true;
        return std::nullopt;
    }
    // Reads and accepts the view at `path`, which later reloads read again. Throws, printing located diagnostics,
    // when it cannot be read or is rejected.
    void load_view(std::filesystem::path path) {
        view_path = std::move(path);
        auto bytes = shader_reload::read(view_path);
        if (!bytes) throw std::runtime_error("Cannot read the menu view " + path_text(view_path));
        if (auto rejected = offer(*bytes)) {
            print(rejected->diagnostics, *bytes, view_path.parent_path());
            throw std::runtime_error("Menu view rejected by " + rejected->stage);
        }
    }
    // The `declared` manifests in the identity spaces the renderer registers them in.
    static kumihimo::ShaderCatalog catalog_for(const Manifests& declared) {
        const auto manifest = [&](const char* name) {
            const auto found = declared.find(name);
            if (found == declared.end()) throw std::logic_error("Menu manifest missing: " + std::string(name));
            return found->second;
        };
        kumihimo::ShaderCatalog catalog;
        catalog.fills.emplace(aurora, manifest("procedural.aurora.parameters.json"));
        catalog.fills.emplace(mosaic, manifest("procedural.mosaic.parameters.json"));
        catalog.shapes.emplace(blob, manifest("shape.blob.parameters.json"));
        catalog.shaped_fills.emplace(
            std::pair<std::string, std::string>(blob, aurora),
            kumihimo::ShapedFillDeclaration{manifest("shaped.blob-aurora.shape.parameters.json"),
                                            manifest("shaped.blob-aurora.fill.parameters.json")});
        return catalog;
    }
    // The host's rule, for the font the view cannot name without real fonts: with them, the screen's text takes the
    // menu's alias. The view's styles resolve after it and declare every other field.
    kumihimo::StyleSheet host_sheet() const {
        kumihimo::StyleSheet rules;
        if (glyph_cache) {
            kumihimo::StyleDeclarations screen;
            screen.text.font = menu_font;
            rules.rules.push_back({kumihimo::StyleSelector::of_id("screen"), screen});
        }
        return rules;
    }
    // Replaces the shader declarations with `declared`'s: the runtime composes the view again, whose shader imports
    // now resolve to them, checks its instances and requests against them and resolves, lays out and paints the menu
    // at the current host time, or keeps the current declarations and presentation. Returns the rejection's
    // diagnostics.
    std::vector<kumihimo::Diagnostic> use(Manifests declared) {
        auto shaders = catalog_for(declared);
        auto previous = std::exchange(manifests, std::move(declared));
        auto replaced = runtime->update([&](kumihimo::authoring::Change& change) { change.shaders(shaders); });
        if (!replaced) {
            manifests = std::move(previous);
            return std::move(replaced.diagnostics);
        }
        // The runtime keeps its own copy now, so the borrowed one may change.
        catalog = std::move(shaders);
        changed = true;
        return {};
    }
    // Checks the menu against new manifests. Throws, printing any diagnostics, when the view rejects them.
    void declare(Manifests next) {
        if (const auto errors = use(std::move(next)); !errors.empty()) {
            print(errors);
            throw std::runtime_error("The menu's view rejected the registered manifests");
        }
    }
    // Update point for host time: motion is paint-only, so styles and layout stay as they are.
    void advance(std::chrono::microseconds time) {
        if (time == animation_time) return;
        animation_time = time;
        if (take(runtime->advance(std::chrono::duration<double>(time).count()), "Menu paint rejected").replaced)
            changed = true;
    }
    // Takes a runtime update: a rejection prints its diagnostics and counts as an error.
    bool took(const kumihimo::Result<kumihimo::authoring::RuntimeUpdate>& update, unsigned& errors) {
        if (!update) {
            print(update.diagnostics);
            ++errors;
            return false;
        }
        if (update.value->replaced) changed = true;
        return true;
    }
    // ---- Observations of the accepted presentation ----
    const kumihimo::UiDrawList& paint() const { return runtime->frame(); }
    kumihimo::Size viewport() const { return runtime->viewport(); }
    double host_time() const { return runtime->time(); }
    std::uint64_t generation() const { return runtime->inspection().generation; }
    // Preorder index of the node with this author ID; absent when the view presents none.
    std::optional<std::size_t> index(std::string_view id) const {
        const auto& elements = runtime->inspection().elements;
        for (std::size_t i = 0; i < elements.size(); ++i)
            if (elements[i].id == id) return i;
        return std::nullopt;
    }
    const kumihimo::InspectionElement& element(std::string_view id) const {
        const auto found = index(id);
        if (!found) throw std::logic_error("Menu node missing: " + std::string(id));
        return runtime->inspection().elements[*found];
    }
    const kumihimo::ResolvedStyle& style(std::string_view id) const { return element(id).style; }
    const kumihimo::GeometryObservation& box(std::string_view id) const {
        const auto& geometry = element(id).geometry;
        if (!geometry) throw std::logic_error("Displayed box missing");
        return *geometry;
    }
    // The label Text a view's Button composes as its only child, which has no author ID of its own.
    const kumihimo::InspectionElement& label_of(std::string_view button) const {
        const auto& children = element(button).children;
        const auto& elements = runtime->inspection().elements;
        if (children.size() != 1 || elements.at(children[0]).kind != kumihimo::NodeKind::text)
            throw std::logic_error("Menu button label missing: " + std::string(button));
        return elements[children[0]];
    }
    const kumihimo::Property& text_of(const kumihimo::InspectionElement& element) const {
        for (const auto& property : element.properties)
            if (property.name == "text" && property.value) return *property.value;
        throw std::logic_error("Menu text missing");
    }
    // The author IDs of the presented elements in preorder, an empty string for an element without one.
    std::vector<std::string> ids() const {
        std::vector<std::string> ids;
        for (const auto& element : runtime->inspection().elements) ids.push_back(element.id.value_or(""));
        return ids;
    }
    // How far the scroll box with this author ID can scroll.
    kumihimo::Point scroll_limit(std::string_view id) const {
        const auto scroll = runtime->scroll(id);
        if (!scroll) return {};
        return {scroll->geometry.extent.width - scroll->viewport.width,
                scroll->geometry.extent.height - scroll->viewport.height};
    }
    // Shader time of the aurora in the current paint.
    float aurora_time() const {
        for (const auto& command : paint().commands)
            if (const auto* rect = std::get_if<kumihimo::DrawRect>(&command);
                rect && rect->procedural && rect->procedural->shader == aurora && !rect->custom_shape)
                return rect->procedural->time;
        throw std::logic_error("Aurora backdrop missing from paint");
    }
    // Shader time of the emblem in the current paint.
    float mosaic_time() const {
        for (const auto& command : paint().commands)
            if (const auto* rect = std::get_if<kumihimo::DrawRect>(&command);
                rect && rect->procedural && rect->procedural->shader == mosaic)
                return rect->procedural->time;
        throw std::logic_error("Mosaic emblem missing from paint");
    }
    const kumihimo::DrawRect& badge_draw() const {
        for (const auto& command : paint().commands)
            if (const auto* rect = std::get_if<kumihimo::DrawRect>(&command);
                rect && rect->custom_shape && rect->custom_shape->shader == blob)
                return *rect;
        throw std::logic_error("Blob badge missing from paint");
    }
};

// Capture the animated scene from its first presented view. Resize, DPI and paint time are
// sampled at presentation; button interaction and scrolling are outside this fixture.
class ClockRecording {
public:
    explicit ClockRecording(std::filesystem::path path, bool smoke) : path_(std::move(path)), smoke_(smoke) {}

    void presented(const Menu& menu, const kumihimo::FrameInfo& frame) {
        if (full_) return;
        if (recording_.steps.empty()) {
            recording_.viewport = viewport_ = frame.logical_size;
            recording_.environment.scale = scale_ = frame.device_scale;
            recording_.environment.animation = kumihimo::ReplayAnimation::clock;
            // The runtime's own recording starts from the presentation it accepted: the document it composed from
            // the view, the styles it resolved for each of its nodes in preorder and the actions it declares. This
            // recording takes those and adds the host's presented frames, so the runtime stops its own at once.
            if (const auto errors = menu.runtime->record(recording_.environment); !errors.empty()) {
                print(errors);
                throw std::runtime_error("The runtime could not record the menu");
            }
            auto presented = take(menu.runtime->stop_recording(), "The runtime's recording failed");
            recording_.context = std::move(presented.context);
            recording_.document = std::move(presented.document);
            recording_.styles = std::move(presented.styles);
        }
        const bool resized = viewport_ != frame.logical_size;
        const bool scaled = scale_ != frame.device_scale;
        if (recording_.steps.size() + resized + scaled + 1 > kumihimo::max_replay_steps) {
            full_ = true;
            std::cout
                << "Animation clock recording reached the Replay step limit; saving its captured frames on exit.\n";
            return;
        }
        if (resized) {
            viewport_ = frame.logical_size;
            recording_.steps.emplace_back(kumihimo::ReplayResize{viewport_});
        }
        if (scaled) {
            scale_ = frame.device_scale;
            recording_.steps.emplace_back(kumihimo::ReplayScale{scale_});
        }
        recording_.steps.emplace_back(kumihimo::ReplayTick{menu.animation_time});
        if (smoke_) expected_.push_back({viewport_, scale_, menu.animation_time, animated_rects(menu.paint())});
    }

    void save(kumihimo::TextShaper& text) const {
        if (recording_.steps.empty()) throw std::runtime_error("No presented frames to record");
        const auto json = take(kumihimo::save_replay(recording_), "Clock recording serialization failed");
        if (smoke_) verify(json, text);
        write(json);
        std::cout << "Saved animation clock recording to " << path_text(path_) << '\n';
    }

private:
    struct FrameSample {
        kumihimo::Size viewport;
        float scale;
        std::chrono::microseconds time;
        std::vector<kumihimo::DrawRect> paint;
    };

    static std::vector<kumihimo::DrawRect> animated_rects(const kumihimo::UiDrawList& paint) {
        std::vector<kumihimo::DrawRect> rects;
        for (const auto& command : paint.commands)
            if (const auto* rect = std::get_if<kumihimo::DrawRect>(&command);
                rect && (rect->procedural || rect->custom_shape))
                rects.push_back(*rect);
        return rects;
    }

    void verify(std::string_view json, kumihimo::TextShaper& text) const {
        const auto loaded = take(kumihimo::load_replay(json), "Clock recording could not be loaded");
        if (loaded != recording_) throw std::runtime_error("Clock recording changed on JSON round trip");
        const auto replayed = take(kumihimo::play_replay(loaded, text), "Clock recording playback failed");
        std::size_t index = 0;
        for (const auto& generation : replayed.generations) {
            if (!generation.step || !std::holds_alternative<kumihimo::ReplayTick>(loaded.steps[*generation.step]))
                continue;
            const auto& expected = expected_.at(index++);
            if (generation.animation_time != expected.time || generation.viewport != expected.viewport ||
                generation.device_scale != expected.scale || expected.paint.size() != 3 ||
                animated_rects(generation.paint) != expected.paint)
                throw std::runtime_error("Clock recording did not reproduce animated paint at frame " +
                                         std::to_string(index));
        }
        if (index != expected_.size()) throw std::runtime_error("Clock recording lost a presented frame");
        std::cout << "Clock replay matched animated paint at " << index << " presented frames.\n";
    }

    void write(std::string_view json) const {
        // Stage beside the destination so a failed write leaves any earlier recording intact.
        const auto destination = std::filesystem::absolute(path_);
        wchar_t temporary[MAX_PATH];
        if (!GetTempFileNameW(destination.parent_path().c_str(), L"kum", 0, temporary))
            throw std::runtime_error("Cannot stage clock recording in the output directory");
        std::ofstream file(std::filesystem::path{temporary}, std::ios::binary);
        file.write(json.data(), static_cast<std::streamsize>(json.size()));
        file.close();
        if (!file || !MoveFileExW(temporary, destination.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DeleteFileW(temporary);
            throw std::runtime_error("Cannot write clock recording to the output path");
        }
    }

    std::filesystem::path path_;
    bool smoke_;
    bool full_ = false;
    kumihimo::ReplayRecording recording_;
    kumihimo::Size viewport_;
    float scale_ = 1;
    std::vector<FrameSample> expected_;
};

struct SwapchainImage {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkSemaphore rendered = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE; // Borrowed from the frame slot last rendering this image.
    std::uint64_t frame = 0;
};
struct FrameSlot {
    VkCommandBuffer commands = VK_NULL_HANDLE;
    // Recorded outside any render pass and submitted first: glyph uploads, then the renderer's layer passes.
    VkCommandBuffer layers = VK_NULL_HANDLE;
    VkSemaphore acquired = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    std::uint64_t frame = 0; // Last successful renderer frame covered by this slot's fence.
    struct AtlasImage {
        kumihimo::ImageHandle handle;
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkBuffer staging = VK_NULL_HANDLE;
        VkDeviceMemory staging_memory = VK_NULL_HANDLE;
        bool bound = false;
    };
    std::vector<AtlasImage> atlas; // Images and upload buffers live through this slot's fence.
};

struct App {
    bool smoke = false;
    HWND window = nullptr;
    float scale = 1;
    bool minimized = false, resizing = false, swapchain_dirty = true, quit = false;
    // Visibility: nothing is presented and the clock pauses while the window is hidden. It starts hidden until shown.
    bool shown = false, hidden = true;
    bool obscured = false;    // Cloaked, or covered by other windows or off every monitor; polled.
    bool locked = false;      // The session is locked (WM_WTSSESSION_CHANGE).
    bool display_off = false; // The session's display is off (WM_POWERBROADCAST).
    std::chrono::steady_clock::time_point next_visibility_poll{};
    bool session_notifications = false;
    HPOWERNOTIFY display_notifications = nullptr;
    bool exposed = true; // The presented image needs a frame even if paint is unchanged.
    AnimationClock clock;
    std::optional<ClockRecording> clock_recording;
    // The menu's compiled artifacts and their reflected manifests, read from `shader_dir`. Each registers on its own,
    // and a failed registration leaves its requests' declared fallback.
    enum class ShaderKind : std::uint8_t { fill, shape, pair };
    struct HostShader {
        const char* name; // For messages.
        ShaderKind kind;
        const char* identity; // The shape's identity for a pair, whose fill is the aurora.
        const char* artifact; // File names in shader_dir: the artifact, then its manifests.
        std::vector<const char*> manifests;
        bool registered = false;
        std::vector<std::string> offered;              // File bytes last offered to the renderer.
        std::optional<shader_reload::FileSet> watched; // With hot reload.
    };
    std::array<HostShader, 4> shaders{{
        {"aurora backdrop",
         ShaderKind::fill,
         Menu::aurora,
         "procedural.aurora.spv",
         {"procedural.aurora.parameters.json"}},
        {"blob shape", ShaderKind::shape, Menu::blob, "shape.blob.spv", {"shape.blob.parameters.json"}},
        {"blob-aurora badge",
         ShaderKind::pair,
         Menu::blob,
         "shaped.blob-aurora.spv",
         {"shaped.blob-aurora.shape.parameters.json", "shaped.blob-aurora.fill.parameters.json"}},
        {"mosaic emblem",
         ShaderKind::fill,
         Menu::mosaic,
         "procedural.mosaic.spv",
         {"procedural.mosaic.parameters.json"}},
    }};
    std::filesystem::path shader_dir = KUMIHIMO_SHADER_DIR;
    // Development-only hot reload: changed artifacts replace registered ones between frames; with `sources`, edited
    // shader sources first rebuild the artifacts.
    bool hot_reload = false;
    std::optional<shader_reload::DirectoryWatch> sources;
    shader_reload::Build build;
    bool rebuild = false; // Sources changed while the build ran.
    shader_reload::Clock::time_point next_shader_poll{};
    unsigned shader_reloads = 0, shader_rejections = 0;
    bool hot_reload_smoke = false;
    std::optional<std::string> flat_digest; // Smoke-only: the artifact digest the flat variant's manifest records.
    // Development-only UI reload: with hot reload, a saved menu view replaces the tree between frames.
    std::optional<shader_reload::FileSet> view_watch;
    std::string view_offered; // Bytes last offered as a candidate; the same bytes are not offered again.
    unsigned view_reloads = 0, view_rejections = 0;
    std::vector<kumihimo::Diagnostic> view_diagnostics; // Of the last rejected candidate.
    bool ui_reload_smoke = false;
    std::string ui_original, written_view;    // Smoke-only: the copied view and the last file written.
    std::vector<std::string> ui_ids;          // Smoke-only: the author IDs the copied view presents, in preorder.
    std::uint64_t tree_identity = 0;          // Smoke-only: the tree shown when the last file was written.
    kumihimo::Point scrolled;                 // Smoke-only: the list offset each reload keeps.
    std::chrono::microseconds smoke_clock{0}; // Smoke-only scripted source: 60 Hz frames plus 1 s per step.
    // With --performance, records the menu's frames and shows them beside it. The menu's runtime and the renderer
    // borrow the profiler, so it is declared before both.
    std::optional<kumihimo::FrameProfiler> profiler;
#ifdef KUMIHIMO_MENU_PERFORMANCE
    std::optional<PerformanceView> performance;
#endif
    bool performance_smoke = false;
    std::uint64_t view_recorded = 0; // Smoke-only: the recorded frames when capture stopped.
    bool keys_to_view = false;       // The last press was in the performance view, so it takes the keyboard.
    bool pointer_in_view = false;    // The performance view takes the pointer; a held press keeps it.
    // Its runtime keeps the pointer and focus state: a reloaded view is hit-tested again, and focus and a held
    // press follow their author IDs.
    Menu menu;
    std::vector<std::string> actions;
    gamepad::Navigator navigator;
    std::optional<DWORD> pad_slot;
    gamepad::DualSenseInput dualsense;
    gamepad::JoyConPairInput joycons;
    bool joycon_pair = false;
    std::string gamepad_source;
    std::chrono::microseconds next_pad_scan{0};
    std::optional<gamepad::Sample> scripted_pad; // Smoke-only replacement for the controller.
    float wheeled_from = 0;                      // Smoke-only list offset before the scripted wheel.
    unsigned buttons = 0;
    bool releasing_capture = false, tracking_leave = false;
    std::string failure;
    unsigned submit_errors = 0, input_errors = 0;

    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    std::uint32_t family = 0;
    VkSurfaceFormatKHR format{};
    VkRenderPass present_pass = VK_NULL_HANDLE, capture_pass = VK_NULL_HANDLE;
    // The same passes loading the image, which the renderer begins again after copying the glass's backdrop.
    VkRenderPass present_resume = VK_NULL_HANDLE, capture_resume = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    std::array<FrameSlot, frames_in_flight> slots{};
    std::uint32_t slot_index = 0;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkExtent2D extent{};
    std::vector<SwapchainImage> images;
    std::unique_ptr<kumihimo::VulkanRenderer> renderer;
    std::uint64_t last_frame = 0, presented = 0;
    VkSampler glyph_sampler = VK_NULL_HANDLE;
    // The emblem's tile image: uploaded once, recorded into the first frame's transfer buffer, and bound to the
    // renderer as Menu::mosaic_tiles for the renderer's lifetime.
    struct MosaicImage {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkBuffer staging = VK_NULL_HANDLE; // Kept until shutdown; the first frame's fence covers its copy.
        VkDeviceMemory staging_memory = VK_NULL_HANDLE;
        VkSampler sampler = VK_NULL_HANDLE;
        bool recorded = false;
    } mosaic;

    // Smoke-only presentation readback.
    VkBuffer readback = VK_NULL_HANDLE;
    VkDeviceMemory readback_memory = VK_NULL_HANDLE;
    VkDeviceSize readback_size = 0;
    bool capture_next = false;
    unsigned captures = 0;
    unsigned step = 0;
    std::uint64_t step_ready = 1;
    std::optional<float> captured_aurora_time;    // Shader time of the previous verified capture.
    std::optional<float> captured_blob_amplitude; // Badge rim amplitude of the previous verified capture.
    std::optional<float> captured_mosaic_time;    // Emblem glint time of the previous verified capture.
    std::uint64_t hidden_from = 0;                // Presentations when the smoke hid the window.
    std::chrono::microseconds hidden_clock{};     // Animation clock when the smoke hid the window.
    enum class Hiding : std::uint8_t { minimize, cover, cloak, session } hiding = Hiding::minimize;
    HWND cover = nullptr; // Smoke-only topmost window over the client area.

    void fail(std::string message) {
        if (failure.empty()) failure = std::move(message);
        quit = true;
    }

    // ---- Vulkan ownership ----------------------------------------------------------------
    void initialize_vulkan() {
        std::uint32_t count = 0;
        require(vkEnumerateInstanceLayerProperties(&count, nullptr), "enumerate layers");
        std::vector<VkLayerProperties> layers(count);
        require(vkEnumerateInstanceLayerProperties(&count, layers.data()), "enumerate layers");
        bool validation = false;
        for (const auto& layer : layers)
            if (std::strcmp(layer.layerName, "VK_LAYER_KHRONOS_validation") == 0) validation = true;
        if (smoke && !validation) throw std::runtime_error("The smoke host requires VK_LAYER_KHRONOS_validation");
        if (!validation) std::cout << "Khronos validation layer not found; running without validation.\n";
        const char* layer = "VK_LAYER_KHRONOS_validation";
        std::vector<const char*> extensions{VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
        const VkValidationFeatureEnableEXT feature = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
        VkValidationFeaturesEXT features{};
        features.sType = VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT;
        features.enabledValidationFeatureCount = 1;
        features.pEnabledValidationFeatures = &feature;
        VkDebugUtilsMessengerCreateInfoEXT debug_info{};
        debug_info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        debug_info.messageSeverity =
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        debug_info.messageType =
            VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        debug_info.pfnUserCallback = debug;
        debug_info.pNext = &features;
        if (validation) {
            extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            extensions.push_back(VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME);
        }
        VkApplicationInfo app{};
        app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app.apiVersion = VK_API_VERSION_1_1;
        app.pApplicationName = "kumihimo_vulkan_menu";
        VkInstanceCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        info.pApplicationInfo = &app;
        info.enabledExtensionCount = std::uint32_t(extensions.size());
        info.ppEnabledExtensionNames = extensions.data();
        if (validation) {
            info.enabledLayerCount = 1;
            info.ppEnabledLayerNames = &layer;
            info.pNext = &debug_info;
        }
        require(vkCreateInstance(&info, nullptr, &instance), "create instance");
        if (validation) {
            debug_info.pNext = nullptr;
            auto create_debug = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
            require(create_debug(instance, &debug_info, nullptr, &messenger), "create debug messenger");
        }
        VkWin32SurfaceCreateInfoKHR surface_info{};
        surface_info.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
        surface_info.hinstance = GetModuleHandleW(nullptr);
        surface_info.hwnd = window;
        require(vkCreateWin32SurfaceKHR(instance, &surface_info, nullptr, &surface), "create Win32 surface");
        select_device();
        create_device();
    }
    void select_device() {
        std::uint32_t count = 0;
        require(vkEnumeratePhysicalDevices(instance, &count, nullptr), "enumerate GPUs");
        std::vector<VkPhysicalDevice> devices(count);
        require(vkEnumeratePhysicalDevices(instance, &count, devices.data()), "enumerate GPUs");
        for (auto candidate : devices) {
            VkPhysicalDeviceProperties properties;
            vkGetPhysicalDeviceProperties(candidate, &properties);
            if (properties.apiVersion < VK_API_VERSION_1_1) continue;
            require(vkEnumerateDeviceExtensionProperties(candidate, nullptr, &count, nullptr),
                    "enumerate device extensions");
            std::vector<VkExtensionProperties> extensions(count);
            require(vkEnumerateDeviceExtensionProperties(candidate, nullptr, &count, extensions.data()),
                    "enumerate device extensions");
            if (std::none_of(extensions.begin(), extensions.end(), [](const auto& e) {
                    return std::strcmp(e.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0;
                }))
                continue;
            // One graphics family that also presents; separate present queues are not handled.
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, nullptr);
            std::vector<VkQueueFamilyProperties> families(count);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, families.data());
            std::optional<std::uint32_t> chosen;
            for (std::uint32_t i = 0; i < count && !chosen; ++i) {
                VkBool32 present = VK_FALSE;
                require(vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &present), "query present support");
                if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) chosen = i;
            }
            if (!chosen) continue;
            require(vkGetPhysicalDeviceSurfaceFormatsKHR(candidate, surface, &count, nullptr), "query surface formats");
            std::vector<VkSurfaceFormatKHR> formats(count);
            require(vkGetPhysicalDeviceSurfaceFormatsKHR(candidate, surface, &count, formats.data()),
                    "query surface formats");
            std::optional<VkSurfaceFormatKHR> selected;
            for (const VkFormat wanted : {VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB}) {
                VkFormatProperties support;
                vkGetPhysicalDeviceFormatProperties(candidate, wanted, &support);
                constexpr VkFormatFeatureFlags needed =
                    VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT;
                if ((support.optimalTilingFeatures & needed) != needed) continue;
                for (const auto& f : formats)
                    if (!selected && f.format == wanted && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
                        selected = f;
            }
            if (!selected) continue;
            VkSurfaceCapabilitiesKHR capabilities;
            require(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(candidate, surface, &capabilities),
                    "query surface capabilities");
            // The glass's backdrop blur copies swapchain pixels, as the smoke's captures do.
            if (!(capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) continue;
            physical = candidate;
            family = *chosen;
            format = *selected;
            std::cout << "GPU: " << properties.deviceName << ", vendor=0x" << std::hex << properties.vendorID
                      << ", device=0x" << properties.deviceID << std::dec << ", driver=" << properties.driverVersion
                      << ", Vulkan=" << VK_VERSION_MAJOR(properties.apiVersion) << '.'
                      << VK_VERSION_MINOR(properties.apiVersion) << '.' << VK_VERSION_PATCH(properties.apiVersion)
                      << ", swapchain format="
                      << (format.format == VK_FORMAT_B8G8R8A8_SRGB ? "B8G8R8A8_SRGB" : "R8G8B8A8_SRGB") << '\n';
            return;
        }
        throw std::runtime_error(
            "No Vulkan 1.1 device presents an sRGB swapchain to this window from a graphics queue");
    }
    // `resume` loads the color attachment from VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL instead of clearing it.
    VkRenderPass make_pass(VkImageLayout final_layout, bool resume = false) {
        VkAttachmentDescription attachment{};
        attachment.format = format.format;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = resume ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = resume ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = final_layout;
        VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &reference;
        // The acquire semaphore is waited at color output, so the load/clear is ordered after it.
        // Compatible passes may differ only in layouts/load/store, so all carry the transfer dependency used by
        // capture and by the glass's backdrop copy; presentation is ordered by the rendered semaphore.
        VkSubpassDependency dependencies[2]{};
        dependencies[0] = {VK_SUBPASS_EXTERNAL,
                           0,
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                           0,
                           VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                           0};
        dependencies[1] = {0,
                           VK_SUBPASS_EXTERNAL,
                           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                           VK_ACCESS_TRANSFER_READ_BIT,
                           0};
        VkRenderPassCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        info.attachmentCount = 1;
        info.pAttachments = &attachment;
        info.subpassCount = 1;
        info.pSubpasses = &subpass;
        info.dependencyCount = 2;
        info.pDependencies = dependencies;
        VkRenderPass pass;
        require(vkCreateRenderPass(device, &info, nullptr, &pass), "create render pass");
        return pass;
    }
    void create_device() {
        const float priority = 1;
        VkDeviceQueueCreateInfo queue_info{};
        queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queue_info.queueFamilyIndex = family;
        queue_info.queueCount = 1;
        queue_info.pQueuePriorities = &priority;
        const char* extension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        VkDeviceCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        info.queueCreateInfoCount = 1;
        info.pQueueCreateInfos = &queue_info;
        info.enabledExtensionCount = 1;
        info.ppEnabledExtensionNames = &extension;
        require(vkCreateDevice(physical, &info, nullptr, &device), "create device");
        vkGetDeviceQueue(device, family, 0, &queue);
        // Render-pass compatibility ignores final layouts, so one renderer serves both passes.
        present_pass = make_pass(VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        capture_pass = make_pass(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        present_resume = make_pass(VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, true);
        capture_resume = make_pass(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, true);
        VkCommandPoolCreateInfo pool_info{};
        pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pool_info.queueFamilyIndex = family;
        pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        require(vkCreateCommandPool(device, &pool_info, nullptr, &pool), "create command pool");
        for (auto& slot : slots) {
            VkCommandBufferAllocateInfo command_info{};
            command_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            command_info.commandPool = pool;
            command_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            command_info.commandBufferCount = 1;
            require(vkAllocateCommandBuffers(device, &command_info, &slot.commands), "allocate command buffer");
            require(vkAllocateCommandBuffers(device, &command_info, &slot.layers), "allocate layer command buffer");
            VkSemaphoreCreateInfo semaphore{};
            semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            require(vkCreateSemaphore(device, &semaphore, nullptr, &slot.acquired), "create semaphore");
            VkFenceCreateInfo fence{};
            fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
            require(vkCreateFence(device, &fence, nullptr, &slot.fence), "create fence");
        }
        const auto vertex = shader("primitive.vertex.spv"), fragment = shader("primitive.fragment.spv"),
                   image = shader("primitive.image.spv");
        const auto batch = shader("primitive.batch.spv"), backdrop = shader("primitive.backdrop.spv");
        // Real runs are explicitly lowered to images; direct glyph submission stays disabled.
        renderer = std::make_unique<kumihimo::VulkanRenderer>(kumihimo::VulkanContext{
            physical, device, present_pass, format.format, vertex, fragment, image,
            first_view_page - 1 + (profiler ? view_pages_per_slot * frames_in_flight : 0), !menu.glyph_cache, batch,
            backdrop, profiler ? std::optional(family) : std::nullopt});
        renderer->set_profiler(profiler ? &*profiler : nullptr);
        // Build-time Slang artifacts and their reflected manifests: the aurora's top, bottom, glow, cycles and band;
        // the blob's lobes and amplitude; both for the badge pair; the mosaic's tiles, grout, joint and glint.
        for (auto& shader : shaders) {
            if (hot_reload)
                shader.watched.emplace(shader_files(shader), shader_settle); // Before reading, so no change is missed.
            auto bytes = read_shader(shader);
            if (!bytes) throw std::runtime_error(std::string("Cannot read compiled shader ") + shader.artifact);
            const auto errors = register_shader(shader, *bytes);
            shader.registered = errors.empty();
            shader.offered = std::move(*bytes);
            if (!errors.empty()) {
                print(errors);
                if (smoke) throw std::runtime_error(std::string("Menu ") + shader.name + " registration failed");
            }
        }
        if (smoke) {
            // Each manifest records its own artifact's digest; the reflected parameters must agree.
            const auto reflected = [](std::optional<kumihimo::ShaderParameters> declaration) {
                if (declaration) declaration->artifact_sha256.reset();
                return declaration;
            };
            const auto declaration = renderer->shaped_fill_parameters(Menu::blob, Menu::aurora);
            if (!declaration ||
                reflected(renderer->custom_shape_parameters(Menu::blob)) != reflected(declaration->shape) ||
                reflected(renderer->procedural_fill_parameters(Menu::aurora)) != reflected(declaration->fill))
                throw std::runtime_error("The badge manifests differ from their standalone declarations");
        }
        // The view's shader imports resolve to the registered manifests, which the menu read from the build output at
        // construction.
        if (auto registered = offered_manifests(); registered != menu.manifests) menu.declare(std::move(registered));
        create_mosaic();
        if (menu.glyph_cache || profiler) {
            VkFormatProperties properties;
            vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_R8G8B8A8_UNORM, &properties);
            constexpr auto features = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                      VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                      VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
            if ((properties.optimalTilingFeatures & features) != features)
                throw std::runtime_error("Menu glyph pages require linearly sampled RGBA8 UNORM transfer destinations");
            VkSamplerCreateInfo sampler{};
            sampler.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
            sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
            sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
            sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            require(vkCreateSampler(device, &sampler, nullptr, &glyph_sampler), "create glyph sampler");
        }
    }
    // ---- Shader artifacts and hot reload --------------------------------------------------
    std::vector<std::filesystem::path> shader_files(const HostShader& shader) const {
        std::vector<std::filesystem::path> files{shader_dir / shader.artifact};
        for (const char* manifest : shader.manifests) files.push_back(shader_dir / manifest);
        return files;
    }
    // The artifact's bytes, then each manifest's, or no value when one cannot be read.
    std::optional<std::vector<std::string>> read_shader(const HostShader& shader) const {
        std::vector<std::string> bytes;
        for (const auto& file : shader_files(shader)) {
            auto read = shader_reload::read(file);
            if (!read) return std::nullopt;
            bytes.push_back(std::move(*read));
        }
        return bytes;
    }
    Manifests offered_manifests() const {
        Manifests manifests;
        for (const auto& shader : shaders)
            for (std::size_t i = 0; i < shader.manifests.size(); ++i)
                manifests.emplace(shader.manifests[i], parse_manifest(shader.offered.at(i + 1), shader.manifests[i]));
        return manifests;
    }
    // Registers, or replaces, one artifact from its file bytes. Throws for an artifact that is not whole 32-bit
    // words or a manifest that does not load; the renderer's own checks return diagnostics.
    std::vector<kumihimo::Diagnostic> register_shader(const HostShader& shader, const std::vector<std::string>& bytes) {
        const auto& artifact = bytes.at(0);
        if (artifact.empty() || artifact.size() % 4)
            throw std::runtime_error(std::string("Malformed shader artifact ") + shader.artifact);
        std::vector<std::uint32_t> code(artifact.size() / 4);
        std::memcpy(code.data(), artifact.data(), artifact.size());
        std::vector<kumihimo::ShaderParameters> declared;
        for (std::size_t i = 0; i < shader.manifests.size(); ++i)
            declared.push_back(parse_manifest(bytes.at(i + 1), shader.manifests[i]));
        switch (shader.kind) {
            case ShaderKind::fill:
                return renderer->register_procedural_fill({shader.identity, code, declared[0]});
            case ShaderKind::shape:
                return renderer->register_custom_shape({shader.identity, code, declared[0]});
            case ShaderKind::pair:
                return renderer->register_shaped_fill({shader.identity, Menu::aurora, code, declared[0], declared[1]});
        }
        throw std::logic_error("Unknown menu shader kind");
    }
    // Hot reload update point, between frames while the window is shown. A saved menu view is reloaded. Edited
    // shader sources start the shader build; artifacts that changed and then settled are reloaded, except while that
    // build may still be writing them.
    void poll_reload() {
        if (!hot_reload) return;
        const auto time = shader_reload::Clock::now();
        if (time < next_shader_poll) return;
        next_shader_poll = time + shader_poll;
        if (view_watch && view_watch->settled(time)) reload_view();
        if (sources) {
            if (const auto code = build.finished()) {
                std::cout << (*code ? "Shader build failed; the menu keeps its current shaders.\n"
                                    : "Shader build finished.\n");
                if (std::exchange(rebuild, false)) start_build();
            }
            if (sources->settled(time)) {
                if (build.running())
                    rebuild = true;
                else
                    start_build();
            }
            if (build.running()) return;
        }
        for (auto& shader : shaders)
            if (shader.watched && shader.watched->settled(time)) reload(shader);
    }
    // Builds only the menu's shader artifacts, so the running executable is not relinked.
    void start_build() {
        const auto command = L'"' + std::filesystem::path(KUMIHIMO_CMAKE_COMMAND).wstring() + L"\" --build \"" +
                             std::filesystem::path(KUMIHIMO_BUILD_DIR).wstring() + L"\" --config " +
                             std::filesystem::path(KUMIHIMO_BUILD_CONFIG).wstring() +
                             L" --target kumihimo_vulkan_menu_shaders";
        std::cout << "Shader sources changed; building kumihimo_vulkan_menu_shaders.\n";
        if (!build.start(command)) std::cerr << "Cannot start the shader build (" << GetLastError() << ").\n";
    }
    // One reload transaction. The candidate's manifests must load, the runtime must accept the menu's view composed
    // against them, and the renderer must accept the artifact; otherwise the menu keeps its current shader and
    // declarations. The runtime takes the new declarations first, and takes the previous ones back if the renderer
    // then refuses the artifact; no frame is presented in between. The renderer keeps the replaced pipelines for the
    // frames in flight until they retire, so the device keeps running.
    void reload(HostShader& shader) {
        auto bytes = read_shader(shader);
        if (!bytes) {
            ++shader_rejections;
            std::cerr << "Shader reload of the " << shader.name << " skipped: cannot read " << shader.artifact
                      << " and its manifests.\n";
            return;
        }
        if (*bytes == shader.offered) return;
        shader.offered = *bytes; // A rejected candidate is offered again only after its files change.
        auto next = menu.manifests;
        try {
            for (std::size_t i = 0; i < shader.manifests.size(); ++i)
                next[shader.manifests[i]] = parse_manifest(bytes->at(i + 1), shader.manifests[i]);
            if (bytes->front().empty() || bytes->front().size() % 4)
                throw std::runtime_error(std::string(shader.artifact) + " is not a whole number of 32-bit words");
        } catch (const std::exception& error) {
            ++shader_rejections;
            std::cerr << "Shader reload of the " << shader.name << " rejected: " << error.what() << '\n';
            return;
        }
        auto previous = menu.manifests;
        if (const auto errors = menu.use(std::move(next)); !errors.empty()) {
            ++shader_rejections;
            std::cerr << "Shader reload of the " << shader.name << " rejected by the menu's view:\n";
            print(errors, menu.source, menu.view_path.parent_path());
            return;
        }
        // The runtime presents the requests of the new manifests now; the renderer must take their artifact.
        const auto refuse = [&](const char* why, const std::vector<kumihimo::Diagnostic>& errors) {
            ++shader_rejections;
            std::cerr << "Shader reload of the " << shader.name << ' ' << why << '\n';
            print(errors);
            if (const auto restored = menu.use(std::move(previous)); !restored.empty()) {
                print(restored);
                fail("The menu could not take its previous shader declarations back");
            }
        };
        std::vector<kumihimo::Diagnostic> errors;
        try {
            errors = register_shader(shader, *bytes);
        } catch (const std::exception& error) { // Pipeline creation; the renderer keeps the current shader.
            return refuse((std::string("failed: ") + error.what()).c_str(), {});
        }
        if (!errors.empty()) return refuse("rejected by the renderer:", errors);
        shader.registered = true;
        ++shader_reloads;
        std::cout << "Reloaded the " << shader.name << ".\n";
    }
    // One UI reload transaction (Menu::offer). A rejected view keeps the current one, and the host prints where the
    // source is wrong. An accepted one replaces the presentation at once: GPU work in flight holds only its own
    // paint.
    void reload_view() {
        auto bytes = shader_reload::read(menu.view_path);
        if (!bytes) {
            ++view_rejections;
            view_diagnostics.clear();
            std::cerr << "UI reload skipped: cannot read " << path_text(menu.view_path) << ".\n";
            return;
        }
        if (*bytes == view_offered) return;
        view_offered = *bytes;
        if (auto rejected = menu.offer(*bytes)) {
            ++view_rejections;
            std::cerr << "UI reload rejected by " << rejected->stage << "; the menu keeps its current view:\n";
            print(rejected->diagnostics, *bytes, menu.view_path.parent_path());
            view_diagnostics = std::move(rejected->diagnostics);
            return;
        }
        ++view_reloads;
        std::cout << "Reloaded the menu view (" << menu.runtime->inspection().elements.size() << " nodes).\n";
    }
    std::uint32_t memory_type(std::uint32_t bits, VkMemoryPropertyFlags flags) const {
        VkPhysicalDeviceMemoryProperties properties;
        vkGetPhysicalDeviceMemoryProperties(physical, &properties);
        for (std::uint32_t i = 0; i < properties.memoryTypeCount; ++i)
            if ((bits & (1u << i)) && (properties.memoryTypes[i].propertyFlags & flags) == flags) return i;
        throw std::runtime_error("No memory type for menu glyph upload");
    }
    // Creates and binds the emblem's tile image; its upload is recorded with the first frame (upload_mosaic).
    void create_mosaic() {
        VkFormatProperties properties;
        vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_R8G8B8A8_SRGB, &properties);
        constexpr auto features = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
        if ((properties.optimalTilingFeatures & features) != features)
            throw std::runtime_error("The mosaic emblem requires sampled RGBA8 sRGB transfer destinations");
        constexpr auto cells = Menu::mosaic_cells;
        VkBufferCreateInfo buffer{};
        buffer.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        buffer.size = VkDeviceSize(cells) * cells * 4;
        buffer.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        require(vkCreateBuffer(device, &buffer, nullptr, &mosaic.staging), "create mosaic staging");
        VkMemoryRequirements requirements;
        vkGetBufferMemoryRequirements(device, mosaic.staging, &requirements);
        VkMemoryAllocateInfo allocation{};
        allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = memory_type(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                                                  VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        require(vkAllocateMemory(device, &allocation, nullptr, &mosaic.staging_memory), "allocate mosaic staging");
        require(vkBindBufferMemory(device, mosaic.staging, mosaic.staging_memory, 0), "bind mosaic staging");
        void* mapped;
        require(vkMapMemory(device, mosaic.staging_memory, 0, buffer.size, 0, &mapped), "map mosaic staging");
        auto* texels = static_cast<std::uint8_t*>(mapped);
        for (std::uint32_t y = 0; y < cells; ++y)
            for (std::uint32_t x = 0; x < cells; ++x) {
                const auto& tile = menu.mosaic_tile(x, y);
                std::copy(tile.begin(), tile.end(), texels + (y * cells + x) * 4);
                texels[(y * cells + x) * 4 + 3] = 255;
            }
        vkUnmapMemory(device, mosaic.staging_memory);
        VkImageCreateInfo image{};
        image.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        image.imageType = VK_IMAGE_TYPE_2D;
        image.format = VK_FORMAT_R8G8B8A8_SRGB;
        image.extent = {cells, cells, 1};
        image.mipLevels = image.arrayLayers = 1;
        image.samples = VK_SAMPLE_COUNT_1_BIT;
        image.tiling = VK_IMAGE_TILING_OPTIMAL;
        image.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        require(vkCreateImage(device, &image, nullptr, &mosaic.image), "create mosaic image");
        vkGetImageMemoryRequirements(device, mosaic.image, &requirements);
        allocation.allocationSize = requirements.size;
        allocation.memoryTypeIndex = memory_type(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        require(vkAllocateMemory(device, &allocation, nullptr, &mosaic.memory), "allocate mosaic image");
        require(vkBindImageMemory(device, mosaic.image, mosaic.memory, 0), "bind mosaic image memory");
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = mosaic.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = image.format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        require(vkCreateImageView(device, &view, nullptr, &mosaic.view), "create mosaic view");
        // The fill samples texel centers, so nearest and linear filtering agree.
        VkSamplerCreateInfo sampler{};
        sampler.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        sampler.magFilter = sampler.minFilter = VK_FILTER_NEAREST;
        sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        require(vkCreateSampler(device, &sampler, nullptr, &mosaic.sampler), "create mosaic sampler");
        const auto diagnostics = renderer->bind_image(Menu::mosaic_tiles, mosaic.view, mosaic.sampler);
        if (!diagnostics.empty()) {
            print(diagnostics);
            throw std::runtime_error("Mosaic tile image binding rejected");
        }
    }
    // Records the tile upload before the first frame's render pass, in the buffer submitted ahead of it.
    void upload_mosaic(VkCommandBuffer commands) {
        if (mosaic.recorded) return;
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.image = mosaic.image;
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                             0, nullptr, 1, &barrier);
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {Menu::mosaic_cells, Menu::mosaic_cells, 1};
        vkCmdCopyBufferToImage(commands, mosaic.staging, mosaic.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        barrier.oldLayout = barrier.newLayout;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                             nullptr, 0, nullptr, 1, &barrier);
        mosaic.recorded = true;
    }
    void clear_atlas(FrameSlot& slot, bool unbind = true) {
        for (auto& page : slot.atlas) {
            if (unbind && page.bound) {
                const auto diagnostics = renderer->unbind_image(page.handle);
                if (!diagnostics.empty()) {
                    print(diagnostics);
                    throw std::runtime_error("Menu glyph image retirement rejected");
                }
            }
            if (page.view) vkDestroyImageView(device, page.view, nullptr);
            if (page.image) vkDestroyImage(device, page.image, nullptr);
            if (page.memory) vkFreeMemory(device, page.memory, nullptr);
            if (page.staging) vkDestroyBuffer(device, page.staging, nullptr);
            if (page.staging_memory) vkFreeMemory(device, page.staging_memory, nullptr);
            page = {}; // Partial cleanup remains safe if a later binding rejects retirement.
        }
        slot.atlas.clear();
    }
    // Record host transfers before the render pass on the same queue. No queue idle/upload
    // helper submission: retain staging and sampled images with the frame that consumes them.
    void upload_atlas(FrameSlot& slot, const kumihimo::GlyphAtlasFrame& atlas) {
        const auto first = slot.atlas.size();
        slot.atlas.resize(first + atlas.pages.size());
        for (std::size_t i = 0; i < atlas.pages.size(); ++i) {
            const auto& source = atlas.pages[i];
            auto& page = slot.atlas[first + i];
            page.handle = source.image;
            VkBufferCreateInfo buffer{};
            buffer.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            buffer.size = VkDeviceSize(source.coverage.size()) * 4;
            buffer.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            require(vkCreateBuffer(device, &buffer, nullptr, &page.staging), "create glyph staging");
            VkMemoryRequirements requirements;
            vkGetBufferMemoryRequirements(device, page.staging, &requirements);
            VkMemoryAllocateInfo allocation{};
            allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            allocation.allocationSize = requirements.size;
            allocation.memoryTypeIndex =
                memory_type(requirements.memoryTypeBits,
                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            require(vkAllocateMemory(device, &allocation, nullptr, &page.staging_memory), "allocate glyph staging");
            require(vkBindBufferMemory(device, page.staging, page.staging_memory, 0), "bind glyph staging");
            void* mapped;
            require(vkMapMemory(device, page.staging_memory, 0, buffer.size, 0, &mapped), "map glyph staging");
            auto* pixels = static_cast<std::uint8_t*>(mapped);
            for (std::size_t j = 0; j < source.coverage.size(); ++j) {
                pixels[j * 4] = pixels[j * 4 + 1] = pixels[j * 4 + 2] = 255;
                pixels[j * 4 + 3] = source.coverage[j];
            }
            vkUnmapMemory(device, page.staging_memory);
            VkImageCreateInfo image{};
            image.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            image.imageType = VK_IMAGE_TYPE_2D;
            image.format = VK_FORMAT_R8G8B8A8_UNORM;
            image.extent = {source.size, source.size, 1};
            image.mipLevels = image.arrayLayers = 1;
            image.samples = VK_SAMPLE_COUNT_1_BIT;
            image.tiling = VK_IMAGE_TILING_OPTIMAL;
            image.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            require(vkCreateImage(device, &image, nullptr, &page.image), "create glyph image");
            vkGetImageMemoryRequirements(device, page.image, &requirements);
            allocation.allocationSize = requirements.size;
            allocation.memoryTypeIndex = memory_type(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            require(vkAllocateMemory(device, &allocation, nullptr, &page.memory), "allocate glyph image");
            require(vkBindImageMemory(device, page.image, page.memory, 0), "bind glyph image memory");
            VkImageViewCreateInfo view{};
            view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            view.image = page.image;
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = image.format;
            view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            require(vkCreateImageView(device, &view, nullptr, &page.view), "create glyph view");
            VkImageMemoryBarrier barrier{};
            barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.image = page.image;
            barrier.subresourceRange = view.subresourceRange;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(slot.layers, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                 nullptr, 0, nullptr, 1, &barrier);
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = image.extent;
            vkCmdCopyBufferToImage(slot.layers, page.staging, page.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                   &copy);
            barrier.oldLayout = barrier.newLayout;
            barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(slot.layers, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                                 0, nullptr, 0, nullptr, 1, &barrier);
            const auto diagnostics = renderer->bind_image(page.handle, page.view, glyph_sampler);
            if (!diagnostics.empty()) {
                print(diagnostics);
                throw std::runtime_error("Menu glyph image binding rejected");
            }
            page.bound = true;
        }
    }
    void destroy_images() {
        for (auto& image : images) {
            if (image.framebuffer) vkDestroyFramebuffer(device, image.framebuffer, nullptr);
            if (image.view) vkDestroyImageView(device, image.view, nullptr);
            if (image.rendered) vkDestroySemaphore(device, image.rendered, nullptr);
        }
        images.clear();
    }
    // Resize/DPI update point: idle the queue, retire, recreate, then lay out at the new size.
    void recreate_swapchain() {
        require(vkDeviceWaitIdle(device), "wait idle before swapchain recreation");
        renderer->retire(last_frame);
        for (auto& slot : slots) clear_atlas(slot);
        VkSurfaceCapabilitiesKHR capabilities;
        require(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &capabilities),
                "query surface capabilities");
        VkExtent2D size = capabilities.currentExtent;
        if (size.width == UINT32_MAX) {
            RECT client;
            GetClientRect(window, &client);
            size = {std::clamp(std::uint32_t(client.right), capabilities.minImageExtent.width,
                               capabilities.maxImageExtent.width),
                    std::clamp(std::uint32_t(client.bottom), capabilities.minImageExtent.height,
                               capabilities.maxImageExtent.height)};
        }
        if (!size.width || !size.height) {
            minimized = true; // A zero extent shows nothing, as minimizing does; the next WM_SIZE ends it.
            update_visibility();
            return;
        }
        destroy_images();
        std::uint32_t count = capabilities.minImageCount + 1;
        if (capabilities.maxImageCount) count = std::min(count, capabilities.maxImageCount);
        VkSwapchainCreateInfoKHR info{};
        info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        info.surface = surface;
        info.minImageCount = count;
        info.imageFormat = format.format;
        info.imageColorSpace = format.colorSpace;
        info.imageExtent = size;
        info.imageArrayLayers = 1;
        info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        info.preTransform = capabilities.currentTransform;
        info.compositeAlpha = (capabilities.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
                                  ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                                  : VkCompositeAlphaFlagBitsKHR(capabilities.supportedCompositeAlpha &
                                                                ~(capabilities.supportedCompositeAlpha - 1));
        info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        info.clipped = VK_TRUE;
        info.oldSwapchain = swapchain;
        VkSwapchainKHR replacement;
        require(vkCreateSwapchainKHR(device, &info, nullptr, &replacement), "create swapchain");
        if (swapchain) vkDestroySwapchainKHR(device, swapchain, nullptr);
        swapchain = replacement;
        extent = size;
        require(vkGetSwapchainImagesKHR(device, swapchain, &count, nullptr), "get swapchain images");
        std::vector<VkImage> handles(count);
        require(vkGetSwapchainImagesKHR(device, swapchain, &count, handles.data()), "get swapchain images");
        images.resize(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            auto& image = images[i];
            image.image = handles[i];
            VkImageViewCreateInfo view{};
            view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            view.image = image.image;
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = format.format;
            view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            require(vkCreateImageView(device, &view, nullptr, &image.view), "create swapchain view");
            VkFramebufferCreateInfo framebuffer{};
            framebuffer.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            framebuffer.renderPass = present_pass;
            framebuffer.attachmentCount = 1;
            framebuffer.pAttachments = &image.view;
            framebuffer.width = extent.width;
            framebuffer.height = extent.height;
            framebuffer.layers = 1;
            require(vkCreateFramebuffer(device, &framebuffer, nullptr, &image.framebuffer), "create framebuffer");
            VkSemaphoreCreateInfo semaphore{};
            semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            require(vkCreateSemaphore(device, &semaphore, nullptr, &image.rendered), "create semaphore");
        }
        swapchain_dirty = false;
        exposed = true;
        const kumihimo::Size logical{logical_length(extent.width, scale), logical_length(extent.height, scale)};
        std::cout << "Swapchain " << extent.width << 'x' << extent.height << " at scale " << scale << " -> logical "
                  << logical.width << 'x' << logical.height << '\n';
        // The runtime's reveal policy: focus in view before the resize is revealed again if the new layout hides it;
        // focus the user scrolled away from stays where it is.
        auto menu_size = logical;
#ifdef KUMIHIMO_MENU_PERFORMANCE
        if (performance) {
            menu_size.width = std::max(logical.width - PerformanceView::width, logical.width / 2);
            performance->place(logical, menu_size.width);
        }
#endif
        take(menu.runtime->resize(menu_size), "Menu layout rejected");
        menu.changed = menu.laid_out = true;
    }
    void shutdown_vulkan() {
        if (device) {
            vkDeviceWaitIdle(device);
            if (renderer) {
                renderer->retire(last_frame);
                renderer.reset();
            }
            for (auto& slot : slots) clear_atlas(slot, false);
            if (glyph_sampler) vkDestroySampler(device, glyph_sampler, nullptr);
            if (mosaic.sampler) vkDestroySampler(device, mosaic.sampler, nullptr);
            if (mosaic.view) vkDestroyImageView(device, mosaic.view, nullptr);
            if (mosaic.image) vkDestroyImage(device, mosaic.image, nullptr);
            if (mosaic.memory) vkFreeMemory(device, mosaic.memory, nullptr);
            if (mosaic.staging) vkDestroyBuffer(device, mosaic.staging, nullptr);
            if (mosaic.staging_memory) vkFreeMemory(device, mosaic.staging_memory, nullptr);
            destroy_images();
            if (swapchain) vkDestroySwapchainKHR(device, swapchain, nullptr);
            if (readback) vkDestroyBuffer(device, readback, nullptr);
            if (readback_memory) vkFreeMemory(device, readback_memory, nullptr);
            for (auto& slot : slots) {
                if (slot.fence) vkDestroyFence(device, slot.fence, nullptr);
                if (slot.acquired) vkDestroySemaphore(device, slot.acquired, nullptr);
            }
            if (pool) vkDestroyCommandPool(device, pool, nullptr);
            for (auto pass : {capture_resume, present_resume, capture_pass, present_pass})
                if (pass) vkDestroyRenderPass(device, pass, nullptr);
            vkDestroyDevice(device, nullptr);
        }
        if (surface) vkDestroySurfaceKHR(instance, surface, nullptr);
        if (messenger) {
            auto destroy_debug = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
            destroy_debug(instance, messenger, nullptr);
        }
        if (instance) vkDestroyInstance(instance, nullptr);
        device = VK_NULL_HANDLE;
        surface = VK_NULL_HANDLE;
        messenger = VK_NULL_HANDLE;
        instance = VK_NULL_HANDLE;
    }

    // ---- Frame scheduling ----------------------------------------------------------------
    std::chrono::microseconds clock_source() const { return smoke ? smoke_clock : now(); }
    // A hidden window shows nothing: before it is first shown and while it is minimized, cloaked, covered by
    // other windows, on a locked session or on a display that is off. Its clock pauses and nothing is presented;
    // when it shows again the clock resumes where it paused and one frame replaces the stale image.
    void update_visibility() {
        const bool now_hidden = !shown || minimized || obscured || locked || display_off;
        if (now_hidden == hidden) return;
        if (now_hidden)
            clock.pause(clock_source());
        else
            clock.resume(clock_source());
        hidden = now_hidden;
        if (!hidden) exposed = true;
    }
    // Cloaking and covering send this window no message, so they are polled: at most every visibility_poll
    // unless forced.
    void poll_visibility(bool force = false) {
        const auto now = std::chrono::steady_clock::now();
        if (!force && now < next_visibility_poll) return;
        next_visibility_poll = now + visibility_poll;
        obscured = shown && !minimized && (window_visibility::cloaked(window) || window_visibility::covered(window));
        update_visibility();
    }
    // Whether showing again needs a poll; minimizing, locking and the display end with a message.
    bool polled_hidden() const { return hidden && obscured && !minimized && !locked && !display_off; }
    // Motion needs frames only while shown, while the backend executes a moving fill or shape (the declared
    // static fallbacks of unregistered shaders would present identical frames) and while that motion reaches
    // the viewport.
    bool moving() const {
        return !hidden &&
               (menu.runtime->transitioning() ||
                (std::any_of(shaders.begin(), shaders.end(), [](const auto& shader) { return shader.registered; }) &&
                 kumihimo::time_dependent(menu.paint(), {{0, 0}, menu.viewport()})));
    }
    // Shows the profiler's newest frames in the performance view when they are due. Returns whether the view differs
    // from the last presented frame.
    bool refresh_view() {
#ifdef KUMIHIMO_MENU_PERFORMANCE
        if (performance && performance->placed()) {
            performance->refresh(std::chrono::duration<double>(clock_source()).count());
            return performance->changed;
        }
#endif
        return false;
    }
    // Presents a frame only for visible change: motion, new paint, a new swapchain or exposure.
    // Returns whether one was presented; otherwise the caller waits for messages.
    bool frame() {
        if (hidden) return false;
        const bool motion = moving();
        const bool menu_frame = motion || menu.changed || exposed || swapchain_dirty || capture_next;
        if (!menu_frame && !refresh_view()) return false;
        const auto before = presented;
        render(motion, menu_frame);
        return presented != before;
    }

    // ---- Frame ---------------------------------------------------------------------------
    // `motion` advances the menu to the current host time first. `menu_frame` is false when only the performance
    // view changed: the menu's unchanged paint is then submitted again without recording a frame, so showing the
    // figures adds none.
    void render(bool motion, bool menu_frame) {
        if (hidden || quit || !device) return;
        if (swapchain_dirty) {
            recreate_swapchain();
            if (swapchain_dirty || minimized) return;
        }
        auto& slot = slots[slot_index];
        require(vkWaitForFences(device, 1, &slot.fence, VK_TRUE, UINT64_MAX), "wait frame fence");
        // A fence signal covers earlier submissions on this queue, so every frame <= slot.frame completed.
        renderer->retire(slot.frame);
        clear_atlas(slot);
        std::uint32_t index = 0;
        const auto acquired =
            vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, slot.acquired, VK_NULL_HANDLE, &index);
        if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
            swapchain_dirty = true;
            return;
        }
        if (acquired != VK_SUBOPTIMAL_KHR) require(acquired, "acquire swapchain image");
        auto& target = images[index];
        if (target.fence && target.fence != slot.fence) {
            require(vkWaitForFences(device, 1, &target.fence, VK_TRUE, UINT64_MAX), "wait image fence");
            renderer->retire(target.frame);
        }
        target.fence = slot.fence;
        require(vkResetFences(device, 1, &slot.fence), "reset fence");
        // The recorded frame starts after the waits for the GPU and the swapchain, which are not the menu's work.
        const bool profiled = profiler && menu_frame;
        if (profiled) profiler->begin(presented + 1);
        if (motion) menu.advance(clock.elapsed(clock_source()));
        // Captures compare pixels with the target styles, so they wait for button colors to settle.
        const bool capture = smoke && capture_next && !menu.runtime->transitioning();
        require(vkResetCommandBuffer(slot.commands, 0), "reset commands");
        require(vkResetCommandBuffer(slot.layers, 0), "reset layer commands");
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        require(vkBeginCommandBuffer(slot.commands, &begin), "begin commands");
        require(vkBeginCommandBuffer(slot.layers, &begin), "begin layer commands");
        upload_mosaic(slot.layers);
        std::optional<kumihimo::GlyphAtlasFrame> atlas;
        if (menu.glyph_cache) {
            const auto stage =
                kumihimo::profile_stage(profiler ? &*profiler : nullptr, kumihimo::CpuStage::render_prepare);
            atlas = take(kumihimo::prepare_glyph_atlas(menu.paint(), *menu.glyph_cache, scale,
                                                       {1 + slot_index * atlas_pages_per_slot},
                                                       {256, atlas_pages_per_slot, 4096}),
                         "Menu glyph preparation rejected");
            upload_atlas(slot, *atlas);
            atlas->pages.clear(); // GPU copies own coverage now; CPU page lifetime cannot affect presentation.
        }
        VkClearValue clear{};
        clear.color.float32[3] = 1;
        VkRenderPassBeginInfo pass{};
        pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        pass.renderPass = capture ? capture_pass : present_pass;
        pass.framebuffer = target.framebuffer;
        pass.renderArea = {{0, 0}, extent};
        pass.clearValueCount = 1;
        pass.pClearValues = &clear;
        vkCmdBeginRenderPass(slot.commands, &pass, VK_SUBPASS_CONTENTS_INLINE);
        renderer->set_target({slot.commands,
                              extent,
                              slot.layers,
                              {target.image, target.framebuffer, capture ? capture_resume : present_resume,
                               capture ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR}});
        // The target is the whole window, which the menu shares with the performance view when there is one.
        const kumihimo::FrameInfo frame{last_frame + 1, window_size(), scale};
        const auto diagnostics = renderer->submit(frame, atlas ? atlas->draw_list : menu.paint());
        if (profiled)
            profiler->end(diagnostics.empty() ? kumihimo::FrameOutcome::unchanged : kumihimo::FrameOutcome::rejected);
        if (smoke && diagnostics.empty()) {
            const auto stats = renderer->submission_stats();
            // Placeholder: the procedural backdrop, two solid batches, the shaped-fill badge, the preview
            // pill's composition, the textured emblem, then the glass's horizontal pass and composition; the pill's
            // and the glass's layer passes draw one more solid batch each. Real glyphs alternate solid/image
            // batches. After an alignment of at most 256 bytes, uploads add 32-byte records: three for the five
            // backdrop parameters, three for the badge's shape header, two parameters and two effect colors, three
            // for its aurora, two for the four emblem parameters and three for the glass's blur. A reloaded
            // backdrop takes one record per two parameters of its manifest.
            const auto vertices = stats.primitives * 112;
            const auto backdrop = menu.manifests.at("procedural.aurora.parameters.json").parameters.size();
            const std::uint64_t fill_data = ((backdrop + 1) / 2 + 11) * 32;
            if ((!atlas && stats.draw_calls != 10) || stats.primitives <= stats.draw_calls ||
                stats.upload_bytes < vertices + fill_data || stats.upload_bytes >= vertices + fill_data + 256 ||
                renderer->pending_uploads() > frames_in_flight * (profiler ? 2 : 1))
                fail("Menu adjacent batching or upload retirement counters disagree");
            if (stats.procedural_fills != 3 || stats.procedural_fallbacks != 0)
                fail("Menu aurora backdrop, badge and mosaic emblem did not execute their registered procedural fills");
            // The emblem's texture is referenced by this frame, so it stays bound until the frame retires.
            const auto in_use = [](const auto& errors) {
                return errors.size() == 1 && errors[0].code == "resource_in_use";
            };
            if (!in_use(renderer->unbind_image(Menu::mosaic_tiles)) ||
                !in_use(renderer->bind_image(Menu::mosaic_tiles, mosaic.view, mosaic.sampler)))
                fail("Live mosaic texture was not protected through completion");
            if (stats.custom_shapes != 1 || stats.custom_shape_fallbacks != 0 || stats.shaped_fills != 1)
                fail("Menu badge did not execute its registered shaped fill");
            if (stats.layers != 2 || stats.backdrop_blurs != 1)
                fail("Menu preview pill and glass did not record their layer passes and blurred backdrop");
            for (const auto& page : slot.atlas) {
                const auto unbound = renderer->unbind_image(page.handle);
                const auto rebound = renderer->bind_image(page.handle, page.view, glyph_sampler);
                const auto live = [](const auto& errors) {
                    return errors.size() == 1 && errors[0].code == "resource_in_use";
                };
                if (!live(unbound) || !live(rebound))
                    fail("Live menu glyph image was not protected through completion");
            }
            if (last_frame == 0)
                std::cout << "Menu batching: " << stats.primitives << " primitives, " << stats.draw_calls << " draw, "
                          << stats.upload_bytes << " upload bytes per frame.\n";
        }
        if (diagnostics.empty())
            last_frame = frame.frame;
        else {
            print(diagnostics);
            ++submit_errors;
        }
        submit_view(slot);
        vkCmdEndRenderPass(slot.commands);
        if (capture) record_capture(slot.commands, target.image);
        require(vkEndCommandBuffer(slot.commands), "end commands");
        require(vkEndCommandBuffer(slot.layers), "end layer commands");
        // Uploads and layer passes need no swapchain image, so only the main pass waits for acquisition.
        const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo submits[2]{};
        submits[0].sType = submits[1].sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submits[0].commandBufferCount = 1;
        submits[0].pCommandBuffers = &slot.layers;
        auto& submit = submits[1];
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &slot.acquired;
        submit.pWaitDstStageMask = &wait_stage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &slot.commands;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &target.rendered;
        require(vkQueueSubmit(queue, 2, submits, slot.fence), "submit queue");
        slot.frame = target.frame = last_frame;
        VkPresentInfoKHR present{};
        present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &target.rendered;
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain;
        present.pImageIndices = &index;
        const auto presented_result = vkQueuePresentKHR(queue, &present);
        if (presented_result == VK_ERROR_OUT_OF_DATE_KHR || presented_result == VK_SUBOPTIMAL_KHR)
            swapchain_dirty = true;
        else
            require(presented_result, "present");
        slot_index = (slot_index + 1) % frames_in_flight;
        ++presented;
        menu.changed = exposed = false;
        if (clock_recording && diagnostics.empty() && presented_result != VK_ERROR_OUT_OF_DATE_KHR)
            clock_recording->presented(menu, frame);
        if (capture) {
            require(vkWaitForFences(device, 1, &slot.fence, VK_TRUE, UINT64_MAX), "wait capture fence");
            renderer->retire(slot.frame);
            verify_capture();
        }
    }
    // The logical size of the presented window.
    kumihimo::Size window_size() const {
#ifdef KUMIHIMO_MENU_PERFORMANCE
        if (performance) return performance->runtime().viewport();
#endif
        return menu.viewport();
    }
    // Draws the performance view over its part of the window as a second submission. No profiler frame is open, so
    // neither its CPU nor its GPU time joins the menu's: it follows the menu's commands, after their last timestamp.
    void submit_view(FrameSlot& slot) {
#ifdef KUMIHIMO_MENU_PERFORMANCE
        if (!performance) return;
        refresh_view();
        auto atlas = take(kumihimo::prepare_glyph_atlas(performance->runtime().frame(), performance->glyphs(), scale,
                                                        {first_view_page + slot_index * view_pages_per_slot},
                                                        {512, view_pages_per_slot, 8192}),
                          "Performance view glyph preparation rejected");
        upload_atlas(slot, atlas);
        const auto diagnostics = renderer->submit({last_frame + 1, window_size(), scale}, atlas.draw_list);
        if (diagnostics.empty())
            ++last_frame;
        else {
            print(diagnostics);
            ++submit_errors;
        }
        performance->changed = false;
#else
        (void)slot;
#endif
    }
    void record_capture(VkCommandBuffer commands, VkImage image) {
        const VkDeviceSize size = VkDeviceSize(extent.width) * extent.height * 4;
        if (size != readback_size) {
            if (readback) vkDestroyBuffer(device, readback, nullptr);
            if (readback_memory) vkFreeMemory(device, readback_memory, nullptr);
            VkBufferCreateInfo info{};
            info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            info.size = size;
            info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            require(vkCreateBuffer(device, &info, nullptr, &readback), "create readback");
            VkMemoryRequirements requirements;
            vkGetBufferMemoryRequirements(device, readback, &requirements);
            VkPhysicalDeviceMemoryProperties memory;
            vkGetPhysicalDeviceMemoryProperties(physical, &memory);
            constexpr VkMemoryPropertyFlags flags =
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            std::uint32_t type = UINT32_MAX;
            for (std::uint32_t i = 0; i < memory.memoryTypeCount && type == UINT32_MAX; ++i)
                if ((requirements.memoryTypeBits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & flags) == flags)
                    type = i;
            if (type == UINT32_MAX) throw std::runtime_error("No coherent readback memory");
            VkMemoryAllocateInfo allocation{};
            allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            allocation.allocationSize = requirements.size;
            allocation.memoryTypeIndex = type;
            require(vkAllocateMemory(device, &allocation, nullptr, &readback_memory), "allocate readback");
            require(vkBindBufferMemory(device, readback, readback_memory, 0), "bind readback");
            readback_size = size;
        }
        VkBufferImageCopy copy{};
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        copy.imageExtent = {extent.width, extent.height, 1};
        vkCmdCopyImageToBuffer(commands, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &copy);
        VkImageMemoryBarrier to_present{};
        to_present.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        to_present.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        to_present.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        to_present.srcQueueFamilyIndex = to_present.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_present.image = image;
        to_present.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkBufferMemoryBarrier to_host{};
        to_host.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        to_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        to_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        to_host.srcQueueFamilyIndex = to_host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_host.buffer = readback;
        to_host.size = VK_WHOLE_SIZE;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 1,
                             &to_host, 1, &to_present);
    }
    // Small native glyph oracle: sample the original rasters at continuous baselines over
    // each label's flat button background. It reads no atlas coordinates or DrawImages and
    // handles only the menu's untransformed label interiors, not general primitive rendering.
    void verify_real_labels(const std::vector<std::uint8_t>& pixels, const std::string& name) {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(physical, &properties);
        const double precision = std::ldexp(1.0, int(properties.limits.subPixelPrecisionBits));
        const auto linear = [](double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
        const auto encode = [](double c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055; };
        const auto inside = [&](const kumihimo::Rect& rect, unsigned x, unsigned y) {
            return x + 0.5 >= double(rect.origin.x) * scale && y + 0.5 >= double(rect.origin.y) * scale &&
                   x + 0.5 < (double(rect.origin.x) + rect.size.width) * scale &&
                   y + 0.5 < (double(rect.origin.y) + rect.size.height) * scale;
        };
        double maximum_error = 0;
        std::array<std::size_t, 2> ink{};
        for (const char* id : ::buttons) {
            const auto& label = menu.label_of(id);
            if (!label.geometry) return fail("Real label box missing in " + name);
            const auto& box = *label.geometry;
            const auto content = box.content_box;
            const kumihimo::DrawGlyphRun* run = nullptr;
            for (const auto& command : menu.paint().commands)
                if (const auto* candidate = std::get_if<kumihimo::DrawGlyphRun>(&command);
                    candidate && candidate->origin == content.origin)
                    run = candidate;
            if (!run) return fail("Real label paint missing in " + name);
            const auto measured = take(
                menu.text->measure(std::get<std::string>(menu.text_of(label)), label.style.text, {content.size.width}),
                "Native label measurement failed");
            if (measured != run->run.metrics || std::abs(measured.size.height - content.size.height) > 0.001f ||
                (std::string_view(id) == "start" && measured.lines != 2))
                return fail("Native label layout/paint metrics differ in " + name);
            struct Raster {
                const kumihimo::Glyph* glyph;
                std::shared_ptr<const kumihimo::GlyphBitmap> bitmap;
            };
            std::vector<Raster> rasters;
            std::array<bool, 2> faces{};
            for (const auto& glyph : run->run.glyphs) {
                if (!glyph.id || glyph.font.value > 1)
                    return fail("Missing or unexpected native glyph face in " + name);
                faces[glyph.font.value] = true;
                rasters.push_back({&glyph, take(menu.glyph_cache->get(
                                                    {glyph.font, glyph.id,
                                                     std::uint32_t(std::round(double(run->run.size) * scale * 64))}),
                                                "Native reference raster failed")});
            }
            if (!faces[0] || !faces[1]) return fail("Native mixed-script fallback missing in " + name);
            const auto background = menu.style(id).background;
            for (unsigned y = 0; y < extent.height; ++y)
                for (unsigned x = 0; x < extent.width; ++x) {
                    if (!inside(content, x, y) || (box.clip && !inside(*box.clip, x, y))) continue;
                    std::array<double, 3> expected{linear(background.r), linear(background.g), linear(background.b)};
                    for (const auto& raster : rasters) {
                        const auto& bitmap = *raster.bitmap;
                        if (!bitmap.width) continue;
                        const double left = (double(run->origin.x) + raster.glyph->position.x) * scale + bitmap.left;
                        const double top = (double(run->origin.y) + raster.glyph->position.y) * scale - bitmap.top;
                        const auto edge = [&](double v) { return std::round(v * precision) / precision; };
                        const double px = x + 0.5, py = y + 0.5;
                        if (px < edge(left) || px >= edge(left + bitmap.width) || py < edge(top) ||
                            py >= edge(top + bitmap.height))
                            continue;
                        const auto coverage = [&](int cx, int cy) {
                            return cx < 0 || cy < 0 || cx >= int(bitmap.width) || cy >= int(bitmap.height)
                                       ? 0.0
                                       : double(bitmap.coverage[std::size_t(cy) * bitmap.width + cx]) / 255;
                        };
                        const double sx = px - left - 0.5, sy = py - top - 0.5;
                        const int ix = int(std::floor(sx)), iy = int(std::floor(sy));
                        const double fx = sx - ix, fy = sy - iy;
                        const double alpha = ((1 - fy) * ((1 - fx) * coverage(ix, iy) + fx * coverage(ix + 1, iy)) +
                                              fy * ((1 - fx) * coverage(ix, iy + 1) + fx * coverage(ix + 1, iy + 1))) *
                                             run->color.a;
                        if (alpha > 0.1) ++ink[raster.glyph->font.value];
                        const std::array<double, 3> tint{linear(run->color.r), linear(run->color.g),
                                                         linear(run->color.b)};
                        for (unsigned c = 0; c < 3; ++c) expected[c] = tint[c] * alpha + expected[c] * (1 - alpha);
                    }
                    const auto at = (std::size_t(y) * extent.width + x) * 4;
                    for (unsigned c = 0; c < 3; ++c) {
                        const double error = std::abs(linear(double(pixels[at + c]) / 255) - expected[c]);
                        maximum_error = std::max(maximum_error, error);
                        // Within 2/255 in linear light, or within 2 of the capture's 8-bit sRGB codes: one code of a
                        // bright channel is wider than 2/255 in linear light, so that alone fails a rounded pixel.
                        if (error > 2.0 / 255 && std::abs(double(pixels[at + c]) - encode(expected[c]) * 255) > 2)
                            return fail("Native glyph sampling mismatch in " + name + " at " + std::to_string(x) + ',' +
                                        std::to_string(y));
                    }
                }
        }
        if (!ink[0] || !ink[1]) return fail("Native capture has no visible Latin/Japanese ink in " + name);
        std::cout << "Native glyph scale=" << scale << " max linear error=" << maximum_error
                  << "; Latin/Japanese ink samples=" << ink[0] << '/' << ink[1] << '\n';
    }
    // Independent double-precision evaluation of aurora.slang at backdrop pixel centers outside the
    // panel, at the shader time this frame's paint evaluated from the host clock. Fallback would show
    // the flat screen color, so the glow band must differ from it; motion must also make the frame
    // distinguishable from the previous capture's time.
    // Linear-light channel `c` of aurora.slang with these parameters at box fractions (u, v) and shader time t.
    static double aurora_channel(kumihimo::Color top, kumihimo::Color bottom, kumihimo::Color glow, double cycles,
                                 kumihimo::Point band, double u, double v, double t, int c) {
        const auto linear = [](double value) {
            return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
        };
        const double center = band.x + band.y * .5 * std::sin(6.283185307 * u * cycles + t);
        const double d = (v - center) / band.y;
        const double intensity = std::exp(-d * d) * glow.a;
        const float channel[3][3]{{top.r, bottom.r, glow.r}, {top.g, bottom.g, glow.g}, {top.b, bottom.b, glow.b}};
        const auto& k = channel[c];
        return linear(k[0]) + (linear(k[1]) - linear(k[0])) * v + linear(k[2]) * intensity;
    }
    void verify_aurora(const std::vector<std::uint8_t>& pixels, const std::string& name, kumihimo::Rect panel) {
        const auto encode = [](double c) {
            c = std::clamp(c, 0.0, 1.0);
            return c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055;
        };
        const auto size = menu.viewport();
        const double time = menu.aurora_time();
        if (time != float(Menu::aurora_phase + double(Menu::aurora_rate) * menu.host_time()))
            return fail("Aurora time in " + name + " is not phase + rate * host time");
        const auto shade = [&](double u, double v, double t, int c) {
            return int(std::lround(encode(aurora_channel(Menu::screen, Menu::aurora_bottom, Menu::aurora_glow,
                                                         Menu::aurora_cycles, Menu::aurora_band, u, v, t, c)) *
                                   255));
        };
        double farthest = 0;
        int moved = 0;
        for (const double fx : {.01, .5})
            for (const double fy : {.01, .2, .3, .36, .45, .8, .99}) {
                const auto px = unsigned(panel.origin.x * fx * scale), py = unsigned(size.height * fy * scale);
                if (px >= extent.width || py >= extent.height) continue;
                const double u = (px + .5) / scale / size.width, v = (py + .5) / scale / size.height;
                const auto at = (std::size_t(py) * extent.width + px) * 4;
                const float flat[3]{Menu::screen.r, Menu::screen.g, Menu::screen.b};
                for (int c = 0; c < 3; ++c) {
                    const auto want = shade(u, v, time, c);
                    if (std::abs(int(pixels[at + c]) - want) > 3)
                        return fail("Aurora backdrop mismatch in " + name + " at pixel " + std::to_string(px) + ',' +
                                    std::to_string(py) + " channel " + std::to_string(c) + ": got " +
                                    std::to_string(pixels[at + c]) + " expected " + std::to_string(want));
                    farthest = std::max(farthest, std::abs(double(pixels[at + c]) - flat[c] * 255));
                    if (captured_aurora_time)
                        moved = std::max(moved, std::abs(int(pixels[at + c]) - shade(u, v, *captured_aurora_time, c)));
                }
            }
        if (farthest < 20) fail("Aurora backdrop is indistinguishable from its solid fallback in " + name);
        if (captured_aurora_time && (time <= *captured_aurora_time || moved <= 6))
            fail("Aurora backdrop in " + name + " did not move since the previous capture");
        std::cout << "Aurora " << name << " host time=" << menu.host_time() << " s shader time=" << time << '\n';
        captured_aurora_time = float(time);
    }
    // The hot reload smoke's flat variant paints the whole backdrop with the `bottom` color the view gives it. The
    // request carries it as an sRGB Color, the shader receives and returns it in linear light, and the attachment
    // encodes it again.
    void verify_flat(const std::vector<std::uint8_t>& pixels, const std::string& name, kumihimo::Rect panel) {
        const auto tint = Menu::aurora_bottom;
        const auto encode = [](float c) { return int(std::lround(std::clamp(c, 0.0f, 1.0f) * 255)); };
        const int want[3]{encode(tint.r), encode(tint.g), encode(tint.b)};
        for (const double fx : {.01, .5})
            for (const double fy : {.01, .3, .8, .99}) {
                const auto px = unsigned(panel.origin.x * fx * scale),
                           py = unsigned(menu.viewport().height * fy * scale);
                if (px >= extent.width || py >= extent.height) continue;
                const auto at = (std::size_t(py) * extent.width + px) * 4;
                for (int c = 0; c < 3; ++c)
                    if (std::abs(int(pixels[at + c]) - want[c]) > 2)
                        return fail("Reloaded flat backdrop mismatch in " + name + " at pixel " + std::to_string(px) +
                                    ',' + std::to_string(py) + " channel " + std::to_string(c) + ": got " +
                                    std::to_string(pixels[at + c]) + " expected " + std::to_string(want[c]));
            }
        std::cout << "Flat backdrop " << name << " matches its reloaded bottom color\n";
    }
    // Independently compose the aurora, stroke and glow over the panel at each sample, then resolve
    // the pixel. The scan includes the glow outside the badge box.
    void verify_blob(const std::vector<std::uint8_t>& pixels, const std::string& name) {
        const auto linear = [](double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
        const auto encode = [](double c) {
            c = std::clamp(c, 0.0, 1.0);
            return int(std::lround((c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055) * 255));
        };
        const auto box = menu.box("badge").border_box;
        const auto& draw = menu.badge_draw();
        if (!draw.procedural) return fail("Badge fill missing from paint");
        const double fill_time = draw.procedural->time;
        if (fill_time != float(Menu::badge_phase + double(Menu::badge_rate) * menu.host_time()))
            return fail("Badge fill time in " + name + " is not phase + rate * host time");
        const double cycle = std::fmod(menu.host_time(), Menu::badge_period) / Menu::badge_period;
        const double weight = 1 - std::abs(2 * cycle - 1);
        const float amplitude =
            float(std::lerp(double(Menu::blob_amplitude), double(Menu::blob_peak_amplitude), weight));
        auto fill_glow = Menu::badge_glow;
        fill_glow.a = float(std::lerp(double(Menu::badge_glow.a), double(Menu::badge_dim_glow.a), weight));
        const float sampled_amplitude = std::get<float>(draw.custom_shape->named_parameters->at("amplitude"));
        const auto sampled_glow = std::get<kumihimo::Color>(draw.procedural->named_parameters->at("glow"));
        if (draw.custom_shape->time != Menu::blob_phase || !draw.parameter_animation_active ||
            std::abs(sampled_amplitude - amplitude) > 1e-6f || std::abs(sampled_glow.a - fill_glow.a) > 1e-6f)
            return fail("Badge shader parameters in " + name + " do not match the keyframes");
        const double w = box.size.width, h = box.size.height;
        const auto distance = [&](double x, double y, double a) {
            const double dx = x - w * .5, dy = y - h * .5;
            const double base = std::min(w, h) * .5 / (1 + a);
            return std::hypot(dx, dy) -
                   base * (1 + a * std::sin(Menu::blob_lobes * std::atan2(dy, dx) + Menu::blob_phase));
        };
        const double radius = Menu::blob_glow.radius, half = Menu::blob_stroke.width * .5;
        const auto channels = [&](kumihimo::Color color) {
            return std::array{linear(color.r), linear(color.g), linear(color.b)};
        };
        const auto panel = channels(Menu::panel), edge = channels(Menu::blob_stroke.color),
                   glow = channels(Menu::blob_glow.color), core = channels(Menu::blob_core),
                   rim = channels(Menu::blob_rim);
        int inside = 0, stroked = 0, outside_glow = 0, unlike_fallback = 0, unlike_gradient = 0, moved = 0;
        for (auto py = unsigned(std::floor((box.origin.y - radius) * scale));
             py < unsigned(std::ceil((box.origin.y + h + radius) * scale)); ++py)
            for (auto px = unsigned(std::floor((box.origin.x - radius) * scale));
                 px < unsigned(std::ceil((box.origin.x + w + radius) * scale)); ++px) {
                const double x = (px + .5) / scale - box.origin.x, y = (py + .5) / scale - box.origin.y;
                const double d = distance(x, y, amplitude);
                std::array<double, 3> fill{}, average{};
                for (int c = 0; c < 3; ++c)
                    fill[c] = std::clamp(aurora_channel(Menu::blob_core, Menu::blob_rim, fill_glow, Menu::badge_cycles,
                                                        Menu::badge_band, x / w, y / h, fill_time, c),
                                         0.0, 1.0);
                int fills = 0, strokes = 0, glows = 0;
                bool stable = true;
                for (double dy : {-.375, -.125, .125, .375})
                    for (double dx : {-.375, -.125, .125, .375}) {
                        const double sx = x + dx / scale, sy = y + dy / scale, sd = distance(sx, sy, amplitude);
                        stable &= std::abs(sd) > .0001 && std::abs(std::abs(sd) - half) > .0001;
                        const bool covered = sd <= 0 && sx >= 0 && sx < w && sy >= 0 && sy < h;
                        const double stroke = std::abs(sd) <= half ? Menu::blob_stroke.color.a : 0;
                        const double halo = sd > 0 && sd < radius ? Menu::blob_glow.color.a * (1 - sd / radius) : 0;
                        fills += covered;
                        strokes += stroke > 0;
                        glows += halo > 0;
                        for (int c = 0; c < 3; ++c) {
                            const double under = covered ? fill[c] : std::lerp(panel[c], glow[c], halo);
                            average[c] += std::lerp(under, edge[c], stroke) / 16;
                        }
                    }
                if (!stable) continue;
                const auto at = (std::size_t(py) * extent.width + px) * 4;
                for (int c = 0; c < 3; ++c) {
                    const int want = encode(average[c]);
                    if (std::abs(int(pixels[at + c]) - want) > 3)
                        return fail("Blob badge mismatch in " + name + " at pixel " + std::to_string(px) + ',' +
                                    std::to_string(py) + " channel " + std::to_string(c) + ": got " +
                                    std::to_string(pixels[at + c]) + " expected " + std::to_string(want));
                }
                if (fills == 16 && strokes == 0) {
                    ++inside;
                    const double u = (x / w - Menu::blob_center.x) / Menu::blob_radius.width,
                                 v = (y / h - Menu::blob_center.y) / Menu::blob_radius.height;
                    const double t = std::min(1.0, std::hypot(u, v));
                    for (int c = 0; c < 3; ++c)
                        unlike_gradient += std::abs(encode(fill[c]) - encode(std::lerp(core[c], rim[c], t))) > 12;
                }
                stroked += strokes == 16;
                outside_glow += (x < 0 || x >= w || y < 0 || y >= h) && glows == 16 && strokes == 0;
                const bool ellipse = std::hypot(2 * x / w - 1, 2 * y / h - 1) <= 1;
                unlike_fallback += ellipse && fills == 0 && strokes == 0;
                if (captured_blob_amplitude) moved += (d < 0) != (distance(x, y, *captured_blob_amplitude) < 0);
            }
        if (inside == 0 || unlike_fallback == 0)
            fail("Blob badge is indistinguishable from its ellipse fallback in " + name);
        if (stroked == 0 || outside_glow == 0) fail("Badge stroke or glow is missing in " + name);
        if (unlike_gradient == 0)
            fail("Badge aurora is indistinguishable from its radial gradient fallback in " + name);
        if (captured_blob_amplitude && moved == 0)
            fail("Blob badge in " + name + " did not move since the previous capture");
        std::cout << "Blob " << name << " amplitude=" << amplitude << " fill time=" << fill_time << " inside=" << inside
                  << " stroked=" << stroked << " outside glow=" << outside_glow << " moved=" << moved << '\n';
        captured_blob_amplitude = amplitude;
    }
    // Independent double-precision evaluation of mosaic.slang at the pixel nearest each tile center and at the
    // joint between the middle columns, at the shader time this frame's paint evaluated. Every tile must show its
    // own texel of the host image plus the glint, unlike the grout-colored fallback, and the glint must move
    // between captures. Tiles behind the glass must instead lose at least half of the contrast between neighbors.
    void verify_mosaic(const std::vector<std::uint8_t>& pixels, const std::string& name) {
        const auto linear = [](double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
        const auto encode = [](double c) {
            c = std::clamp(c, 0.0, 1.0);
            return int(std::lround((c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055) * 255));
        };
        const auto box = menu.box("emblem").border_box;
        const double time = menu.mosaic_time();
        if (time != float(Menu::mosaic_phase + double(Menu::mosaic_rate) * menu.host_time()))
            return fail("Mosaic time in " + name + " is not phase + rate * host time");
        constexpr auto cells = Menu::mosaic_cells;
        const double cell = box.size.width / cells;
        const auto tile = [&](std::uint32_t x, std::uint32_t y, double t) {
            const double u = (x + .5) / cells, v = (y + .5) / cells;
            const double sweep = std::pow(std::clamp(std::sin(3.14159265 * (u + v) - t), 0.0, 1.0), 8);
            const auto& texel = menu.mosaic_tile(x, y);
            const float glint[3]{Menu::glint.r, Menu::glint.g, Menu::glint.b};
            std::array<int, 3> want;
            for (int c = 0; c < 3; ++c)
                want[c] = encode(linear(texel[c] / 255.0) + linear(glint[c]) * Menu::glint.a * sweep);
            return want;
        };
        const auto at = [&](double x, double y) {
            return (std::size_t(y * scale) * extent.width + std::size_t(x * scale)) * 4;
        };
        const auto glass = menu.box("glass").border_box;
        const auto behind_glass = [&](double x, double y) {
            return x > glass.origin.x && x < glass.origin.x + glass.size.width && y > glass.origin.y &&
                   y < glass.origin.y + glass.size.height;
        };
        int moved = 0, sharp = 0, seen = 0;
        for (std::uint32_t y = 0; y < cells; ++y)
            for (std::uint32_t x = 0; x < cells; ++x) {
                const double cx = box.origin.x + (x + .5) * cell, cy = box.origin.y + (y + .5) * cell;
                const auto pixel = at(cx, cy);
                const auto want = tile(x, y, time);
                if (behind_glass(cx, cy)) {
                    if (!behind_glass(cx + cell, cy)) continue;
                    const auto next = at(cx + cell, cy);
                    const auto next_want = tile(x + 1, y, time);
                    for (int c = 0; c < 3; ++c) {
                        sharp = std::max(sharp, std::abs(want[c] - next_want[c]));
                        seen = std::max(seen, std::abs(int(pixels[pixel + c]) - int(pixels[next + c])));
                    }
                    continue;
                }
                for (int c = 0; c < 3; ++c) {
                    if (std::abs(int(pixels[pixel + c]) - want[c]) > 3)
                        return fail("Mosaic emblem mismatch in " + name + " at tile " + std::to_string(x) + ',' +
                                    std::to_string(y) + " channel " + std::to_string(c) + ": got " +
                                    std::to_string(pixels[pixel + c]) + " expected " + std::to_string(want[c]));
                    if (captured_mosaic_time)
                        moved =
                            std::max(moved, std::abs(int(pixels[pixel + c]) - tile(x, y, *captured_mosaic_time)[c]));
                }
            }
        const float grout[3]{Menu::grout.r, Menu::grout.g, Menu::grout.b};
        for (std::uint32_t y = 0; y < cells; ++y) {
            const double jx = box.origin.x + cells / 2 * cell, jy = box.origin.y + (y + .5) * cell;
            if (behind_glass(jx, jy)) continue;
            const auto pixel = at(jx, jy);
            for (int c = 0; c < 3; ++c)
                if (std::abs(int(pixels[pixel + c]) - int(std::lround(grout[c] * 255))) > 3)
                    return fail("Mosaic joint is not grout in " + name + " at row " + std::to_string(y));
        }
        if (captured_mosaic_time && (time <= *captured_mosaic_time || moved <= 6))
            fail("Mosaic glint in " + name + " did not move since the previous capture");
        if (sharp < 64 || seen * 2 > sharp)
            fail("Glass in " + name + " did not blur the tiles behind it: neighbor contrast " + std::to_string(seen) +
                 " of " + std::to_string(sharp));
        std::cout << "Mosaic " << name << " shader time=" << time << " moved=" << moved << " glass contrast=" << seen
                  << '/' << sharp << '\n';
        captured_mosaic_time = float(time);
    }
    // Checks presented pixels against the styles that produced this frame's paint.
    void verify_capture() {
        capture_next = false;
        std::vector<std::uint8_t> pixels(readback_size);
        void* mapped;
        require(vkMapMemory(device, readback_memory, 0, readback_size, 0, &mapped), "map readback");
        std::memcpy(pixels.data(), mapped, pixels.size());
        vkUnmapMemory(device, readback_memory);
        if (format.format == VK_FORMAT_B8G8R8A8_SRGB)
            for (std::size_t i = 0; i < pixels.size(); i += 4) std::swap(pixels[i], pixels[i + 2]);
        const auto name = std::string(performance_smoke  ? "vulkan-menu-performance-"
                                      : menu.glyph_cache ? "vulkan-menu-real-"
                                                         : "vulkan-menu-") +
                          std::to_string(++captures) + ".ppm";
        wchar_t* output = nullptr;
        std::size_t length = 0;
        if (_wdupenv_s(&output, &length, L"KUMIHIMO_GPU_OUTPUT") != 0)
            throw std::runtime_error("Cannot read KUMIHIMO_GPU_OUTPUT");
        const std::unique_ptr<wchar_t, decltype(&std::free)> owner(output, &std::free);
        const auto directory =
            output && *output ? std::filesystem::path(output) : std::filesystem::path(KUMIHIMO_GPU_ARTIFACT_DIR);
        std::filesystem::create_directories(directory);
        std::ofstream file(directory / name, std::ios::binary);
        file << "P6\n" << extent.width << ' ' << extent.height << "\n255\n";
        for (std::size_t i = 0; i < pixels.size(); i += 4)
            file.write(reinterpret_cast<const char*>(pixels.data() + i), 3);
        if (!file) return fail("Cannot write " + name);
        const auto matches = [&](unsigned x, unsigned y, kumihimo::Color c) {
            const auto at = (std::size_t(y) * extent.width + x) * 4;
            const float expected[3]{c.r, c.g, c.b};
            for (int i = 0; i < 3; ++i)
                if (std::abs(int(pixels[at + i]) - int(std::lround(expected[i] * 255))) > 2) return false;
            return true;
        };
        const auto pixel = [&](float logical) { return unsigned(logical * scale); };
        const auto expect = [&](float x, float y, kumihimo::Color c, const char* what) {
            if (!matches(pixel(x), pixel(y), c))
                fail(std::string(what) + " pixel mismatch in " + name + " at logical " + std::to_string(x) + ',' +
                     std::to_string(y));
        };
        const auto panel = menu.box("panel").border_box;
        if (flat_backdrop())
            verify_flat(pixels, name, panel);
        else
            verify_aurora(pixels, name, panel);
        verify_blob(pixels, name);
        verify_mosaic(pixels, name);
        // The preview pill composes once over the flat panel: its opaque border hides its fill, so a border
        // pixel is the border color at the pill's opacity, as an interior pixel is the fill's. Per-command alpha
        // would blend the faded border over the faded fill instead.
        {
            const auto srgb = [](double c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - .055; };
            const auto decode = [](double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4); };
            const auto over_panel = [&](kumihimo::Color c) {
                const double o = Menu::preview_opacity;
                return kumihimo::Color{float(srgb(decode(c.r) * o + decode(Menu::panel.r) * (1 - o))),
                                       float(srgb(decode(c.g) * o + decode(Menu::panel.g) * (1 - o))),
                                       float(srgb(decode(c.b) * o + decode(Menu::panel.b) * (1 - o))), 1};
            };
            const auto pill = menu.box("preview").border_box;
            const auto middle = pixel(pill.origin.y + pill.size.height / 2);
            const auto border_x = unsigned(std::ceil(double(pill.origin.x) * scale - 0.5));
            if (!matches(border_x, middle, over_panel(Menu::preview_edge)) ||
                !matches(pixel(pill.origin.x + 3.5f), middle, over_panel(Menu::preview_fill)))
                fail("Preview pill did not compose as one layer in " + name);
            const auto stacked = [&] {
                const double o = Menu::preview_opacity;
                kumihimo::Color c{};
                for (auto [out, edge, fill, back] :
                     {std::tuple{&c.r, Menu::preview_edge.r, Menu::preview_fill.r, Menu::panel.r},
                      std::tuple{&c.g, Menu::preview_edge.g, Menu::preview_fill.g, Menu::panel.g},
                      std::tuple{&c.b, Menu::preview_edge.b, Menu::preview_fill.b, Menu::panel.b}})
                    *out = float(srgb(decode(edge) * o + (decode(fill) * o + decode(back) * (1 - o)) * (1 - o)));
                return c;
            }();
            if (matches(border_x, middle, stacked))
                fail("Preview pill border is indistinguishable from per-command alpha in " + name);
        }
        expect(panel.origin.x + 6, panel.origin.y + panel.size.height / 2, Menu::panel, "Panel padding");
        for (const char* id : {"start", "quit"}) {
            const auto button = menu.box(id).border_box;
            expect(button.origin.x + 6, button.origin.y + button.size.height / 2, menu.style(id).background,
                   "Button padding");
            // First pixel whose center lies in the 1-unit left border; its color shows focus.
            const auto border_x = unsigned(std::ceil(double(button.origin.x) * scale - 0.5));
            if (!matches(border_x, pixel(button.origin.y + button.size.height / 2), menu.style(id).border_color))
                fail(std::string("Button border pixel mismatch for ") + id + " in " + name);
            if (menu.glyph_cache) continue;
            const auto label = menu.label_of(id).geometry.value().content_box;
            bool glyph = false;
            for (auto y = pixel(label.origin.y); y < pixel(label.origin.y + label.size.height) && !glyph; ++y)
                for (auto x = pixel(label.origin.x); x < pixel(label.origin.x + label.size.width) && !glyph; ++x)
                    glyph = matches(x, y, Menu::label);
            if (!glyph) fail(std::string("No placeholder label pixels for ") + id + " in " + name);
        }
        if (menu.glyph_cache) verify_real_labels(pixels, name);
        // Clip agreement: near a list clip edge, a pixel shows the straddling button exactly when a press at its
        // pixel-center pointer position would press that button.
        const auto agree = [&](const char* id, float logical_edge) {
            const auto& straddling = menu.box(id);
            const auto edge = pixel(logical_edge);
            const kumihimo::Color shown[]{menu.style(id).background, menu.style(id).border_color, Menu::label};
            unsigned painted = 0, clipped = 0;
            for (auto y = edge - 3; y <= edge + 3; ++y) {
                for (auto x = pixel(straddling.border_box.origin.x) - 2;
                     x < pixel(straddling.border_box.origin.x + straddling.border_box.size.width) + 2; ++x) {
                    // Real glyph coverage blends continuously with the button. In this
                    // fixture the unclipped backdrop is flat panel color at both list edges.
                    const bool paints = menu.glyph_cache
                                            ? !matches(x, y, Menu::panel)
                                            : std::any_of(std::begin(shown), std::end(shown),
                                                          [&](kumihimo::Color c) { return matches(x, y, c); });
                    const bool targets = menu.runtime->press_target(logical_point(int(x), int(y), scale)) == id;
                    if (paints != targets) {
                        fail("Clip edge paint/hit disagreement for " + std::string(id) + " in " + name + " at pixel " +
                             std::to_string(x) + ',' + std::to_string(y));
                        return false;
                    }
                    ++(targets ? painted : clipped);
                }
            }
            if (!painted || !clipped) {
                fail("Clip agreement scan did not straddle the list clip for " + std::string(id) + " in " + name);
                return false;
            }
            return true;
        };
        // Credits straddles the bottom edge at every offset the smoke uses; Start the top edge once scrolled.
        const auto& clip = *menu.box("credits").clip;
        if (!agree("credits", clip.origin.y + clip.size.height)) return;
        if (menu.box("list").scroll->offset.y > 0 && !agree("start", clip.origin.y)) return;
        std::cout << "Captured " << name << " (" << extent.width << 'x' << extent.height << ")\n";
    }

    // ---- Input normalization -------------------------------------------------------------
    // Host work for a command the runtime accepted; it runs after dispatch has returned.
    void act(const char* action) {
        actions.push_back(action);
        std::cout << "Host action: " << action << '\n';
        if (action == std::string_view("start-game"))
            SetWindowTextW(window, L"Kumihimo Vulkan menu - started");
        else if (action == std::string_view("quit-game"))
            quit = true;
        else if (action == std::string_view("show-credits"))
            SetWindowTextW(window, L"Kumihimo Vulkan menu - credits");
    }
    bool focused_on(std::string_view id) const { return menu.runtime->focused() == id; }
    // Pointer input against the accepted presentation. The runtime's press policy: a primary press on a button
    // also focuses it, so keyboard navigation continues from the button the mouse last pressed, and the command a
    // click requests keeps the scroll offsets, so a click never moves its button out from under the cursor.
    void pointer(const kumihimo::InputEvent& event) {
        if (!menu.laid_out) return; // Nothing is presented before the first swapchain.
        if (route_to_view(event)) return;
        (void)menu.took(menu.runtime->dispatch(event, kumihimo::CommandSource::pointer), input_errors);
    }
    // Gives pointer input to the runtime under the pointer: a press keeps its runtime until every button is up, and
    // a runtime the pointer left is told so. Returns whether the performance view took the event.
    bool route_to_view(const kumihimo::InputEvent& event) {
#ifdef KUMIHIMO_MENU_PERFORMANCE
        if (!performance) return false;
        const auto position = std::visit(
            [](const auto& data) -> std::optional<kumihimo::Point> {
                if constexpr (requires { data.position; })
                    return data.position;
                else
                    return std::nullopt;
            },
            event.data);
        const bool pressing = std::holds_alternative<kumihimo::PointerDown>(event.data);
        const bool held = (buttons & (buttons - 1)) != 0 || (buttons && !pressing);
        if (position && !held) {
            const bool inside = position->x >= performance->left();
            if (inside != pointer_in_view) {
                const kumihimo::InputEvent leave{event.timestamp, kumihimo::PointerCancel{mouse}};
                if (pointer_in_view)
                    view_input(leave, kumihimo::CommandSource::pointer);
                else
                    (void)menu.took(menu.runtime->dispatch(leave, kumihimo::CommandSource::pointer), input_errors);
                pointer_in_view = inside;
            }
        }
        if (pressing) keys_to_view = pointer_in_view;
        if (pointer_in_view) view_input(event, kumihimo::CommandSource::pointer);
        return pointer_in_view;
#else
        (void)event;
        return false;
#endif
    }
    void view_input(const kumihimo::InputEvent& event, kumihimo::CommandSource source) {
#ifdef KUMIHIMO_MENU_PERFORMANCE
        if (performance && !performance->dispatch(event, source)) ++input_errors;
#else
        (void)event;
        (void)source;
#endif
    }
    // Logical focus input. The runtime's focus policy: focus moved by a logical command scrolls into view.
    void command(const kumihimo::InputEvent& event,
                 kumihimo::CommandSource source = kumihimo::CommandSource::keyboard) {
        if (!menu.laid_out) return;
        if (keys_to_view && source == kumihimo::CommandSource::keyboard) return view_input(event, source);
        (void)menu.took(menu.runtime->dispatch(event, source), input_errors);
    }
    // Wheel policy: WHEEL_DELTA scrolls wheel_step logical units. A forward vertical wheel reveals content
    // above, and a right horizontal tilt content to the right. Message positions are screen pixels. The runtime
    // scrolls the boxes under the pointer and leaves focus where it is.
    void wheel(WPARAM wparam, LPARAM lparam, bool horizontal) {
        if (!menu.laid_out) return;
        POINT p{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        ScreenToClient(window, &p);
        const float amount = float(GET_WHEEL_DELTA_WPARAM(wparam)) / WHEEL_DELTA * wheel_step;
        const kumihimo::Scroll scroll{logical_point(p.x, p.y, scale),
                                      horizontal ? kumihimo::Point{amount, 0} : kumihimo::Point{0, -amount},
                                      modifiers(GET_KEYSTATE_WPARAM(wparam))};
        pointer({now(), scroll});
    }
    // Keyboard policy: each handled key press becomes one logical command and never also a
    // KeyDown. Navigation repeats with the OS auto-repeat; Activate/Cancel fire once per press.
    // Keys with Ctrl/Alt and unmapped keys are left to the system.
    bool keyboard(WPARAM key, LPARAM lparam) {
        const bool repeat = (lparam & (1 << 30)) != 0;
        if (GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_MENU) < 0) return false;
        const auto navigate = [&](kumihimo::Direction direction) {
            command({now(), kumihimo::Navigate{direction, repeat}});
        };
        switch (key) {
            case VK_TAB:
                if (GetKeyState(VK_SHIFT) < 0)
                    command({now(), kumihimo::FocusPrevious{}});
                else
                    command({now(), kumihimo::FocusNext{}});
                return true;
            case VK_UP:
                navigate(kumihimo::Direction::up);
                return true;
            case VK_DOWN:
                navigate(kumihimo::Direction::down);
                return true;
            case VK_LEFT:
                navigate(kumihimo::Direction::left);
                return true;
            case VK_RIGHT:
                navigate(kumihimo::Direction::right);
                return true;
            case VK_RETURN:
            case VK_SPACE:
                if (!repeat) command({now(), kumihimo::Activate{}});
                return true;
            case VK_ESCAPE:
                if (!repeat) command({now(), kumihimo::Cancel{}});
                return true;
            default:
                return false;
        }
    }
    // Gamepad: the first connected XInput slot, read only while this window is in the foreground.
    // Polling empty slots is costly, so they are rescanned at most once per second. The smoke
    // supplies scripted samples instead, so a physical controller cannot perturb it.
    std::optional<gamepad::Sample> read_gamepad(std::chrono::microseconds time) {
        if (smoke) return scripted_pad;
        if (joycon_pair) {
            gamepad_source = "DirectInput Joy-Con L/R";
            return joycons.read(window, time);
        }
        if (GetForegroundWindow() != window) return std::nullopt;
        XINPUT_STATE state{};
        if (!pad_slot && time >= next_pad_scan) {
            next_pad_scan = time + std::chrono::seconds(1);
            for (DWORD slot = 0; slot < XUSER_MAX_COUNT && !pad_slot; ++slot)
                if (XInputGetState(slot, &state) == ERROR_SUCCESS) pad_slot = slot;
        }
        if (!pad_slot) {
            auto dualsense_state = dualsense.read(window, time);
            if (dualsense_state && gamepad_source != "DirectInput DualSense") {
                navigator = {};
                gamepad_source = "DirectInput DualSense";
            }
            return dualsense_state;
        }
        if (XInputGetState(*pad_slot, &state) != ERROR_SUCCESS) {
            pad_slot.reset();
            return std::nullopt;
        }
        const auto source = "XInput slot=" + std::to_string(*pad_slot);
        if (gamepad_source != source) {
            navigator = {};
            gamepad_source = source;
        }
        return sample(state.Gamepad);
    }
    void poll_gamepad() {
        const auto time = now();
        const auto state = read_gamepad(time);
        for (const auto& event : navigator.update(state, time)) {
            if (!smoke) {
                std::cout << "Physical " << gamepad_source << " buttons=" << state->buttons
                          << " stick=" << state->stick_x << ',' << state->stick_y << " command=";
                if (const auto* navigate = std::get_if<kumihimo::Navigate>(&event.data)) {
                    const char* names[]{"up", "down", "left", "right"};
                    std::cout << names[static_cast<unsigned>(navigate->direction)] << " repeat=" << navigate->repeat;
                } else
                    std::cout << (std::holds_alternative<kumihimo::Activate>(event.data) ? "activate" : "cancel");
                std::cout << '\n';
            }
            command(event, kumihimo::CommandSource::gamepad);
            if (!smoke) std::cout << "Gamepad focus=" << menu.runtime->focused().value_or("<none>") << std::endl;
        }
    }
    bool pressed() const { return menu.runtime->pressed(mouse).has_value(); }
    void cancel(const char* reason) {
        if (pressed()) std::cout << "Host cancelled pointer press: " << reason << '\n';
        buttons = 0;
        if (GetCapture() == window) {
            releasing_capture = true;
            ReleaseCapture();
            releasing_capture = false;
        }
        pointer({now(), kumihimo::PointerCancel{mouse}});
    }
    void button(LPARAM lparam, WPARAM wparam, kumihimo::PointerButton which, bool down) {
        const unsigned bit = 1u << unsigned(which);
        const auto position = logical_point(lparam, scale);
        if (down) {
            if (!buttons) SetCapture(window);
            buttons |= bit;
            pointer({now(), kumihimo::PointerDown{mouse, position, which, modifiers(wparam)}});
        } else {
            pointer({now(), kumihimo::PointerUp{mouse, position, which, modifiers(wparam)}});
            buttons &= ~bit;
            if (!buttons && GetCapture() == window) {
                releasing_capture = true;
                ReleaseCapture();
                releasing_capture = false;
            }
        }
    }
    LRESULT message(UINT msg, WPARAM wparam, LPARAM lparam) {
        switch (msg) {
            case WM_MOUSEMOVE:
                if (!tracking_leave) {
                    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
                    tracking_leave = TrackMouseEvent(&track) != FALSE;
                }
                pointer({now(), kumihimo::PointerMove{mouse, logical_point(lparam, scale), modifiers(wparam)}});
                return 0;
            case WM_LBUTTONDOWN:
                button(lparam, wparam, kumihimo::PointerButton::primary, true);
                return 0;
            case WM_LBUTTONUP:
                button(lparam, wparam, kumihimo::PointerButton::primary, false);
                return 0;
            case WM_RBUTTONDOWN:
                button(lparam, wparam, kumihimo::PointerButton::secondary, true);
                return 0;
            case WM_RBUTTONUP:
                button(lparam, wparam, kumihimo::PointerButton::secondary, false);
                return 0;
            case WM_MBUTTONDOWN:
                button(lparam, wparam, kumihimo::PointerButton::middle, true);
                return 0;
            case WM_MBUTTONUP:
                button(lparam, wparam, kumihimo::PointerButton::middle, false);
                return 0;
            case WM_MOUSELEAVE:
                tracking_leave = false;
                if (!buttons) cancel("pointer left the window"); // Clears hover; no press can exist.
                return 0;
            case WM_CAPTURECHANGED:
                if (!releasing_capture && buttons && HWND(lparam) != window) cancel("capture lost");
                return 0;
            case WM_MOUSEWHEEL:
                wheel(wparam, lparam, false);
                return 0;
            case WM_MOUSEHWHEEL:
                wheel(wparam, lparam, true);
                return 0;
            case WM_KEYDOWN:
                if (keyboard(wparam, lparam)) return 0;
                break;
            case WM_CANCELMODE:
                cancel("cancel mode");
                break;
            case WM_KILLFOCUS:
                cancel("focus lost");
                break;
            case WM_SIZE:
                // Update point: swapchain, scale and layout change together before later input maps.
                minimized = wparam == SIZE_MINIMIZED;
                poll_visibility(true);
                swapchain_dirty = true;
                if (!minimized && device) recreate_swapchain();
                return 0;
            case WM_WTSSESSION_CHANGE:
                if (wparam == WTS_SESSION_LOCK || wparam == WTS_SESSION_UNLOCK) {
                    locked = wparam == WTS_SESSION_LOCK;
                    poll_visibility(true);
                }
                return 0;
            case WM_POWERBROADCAST:
                if (window_visibility::display_change(wparam, lparam, display_off)) {
                    poll_visibility(true);
                    return TRUE;
                }
                break;
            case WM_ENTERSIZEMOVE:
                resizing = true;
                return 0;
            case WM_EXITSIZEMOVE:
                resizing = false;
                return 0;
            case WM_PAINT:
                ValidateRect(window, nullptr);
                exposed = true;
                if (resizing) frame(); // The modal size loop blocks the main loop.
                return 0;
            case WM_DPICHANGED: {
                scale = LOWORD(wparam) / base_dpi;
                const auto* r = reinterpret_cast<const RECT*>(lparam);
                swapchain_dirty = true;
                SetWindowPos(window, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
                if (swapchain_dirty && !minimized && device) recreate_swapchain(); // Same size, new scale.
                return 0;
            }
            case WM_TIMER:
                if (wparam == restore_timer) {
                    restore();
                    return 0;
                }
                fail("Smoke sequence timed out at step " + std::to_string(step));
                return 0;
            case WM_CLOSE:
                quit = true;
                return 0; // Vulkan objects are destroyed before the window.
            case WM_ERASEBKGND:
                return 1;
        }
        return DefWindowProcW(window, msg, wparam, lparam);
    }

    // ---- Smoke sequence: OS mouse/cancel/DPI/key messages and scripted gamepad samples -------
    // Gamepad policy alone, with synthetic times: dead zone, hysteresis, axis and D-pad precedence,
    // repeat timing, press edges, and input held at (re)connection.
    void check_gamepad_mapping() {
        for (unsigned direction = 0; direction < 8; ++direction) {
            const auto sample = gamepad::dualsense_sample(true, true, direction * 4500, -32768, -32768);
            const std::uint16_t hats[]{gamepad::dpad_up,    gamepad::dpad_up | gamepad::dpad_right,
                                       gamepad::dpad_right, gamepad::dpad_down | gamepad::dpad_right,
                                       gamepad::dpad_down,  gamepad::dpad_down | gamepad::dpad_left,
                                       gamepad::dpad_left,  gamepad::dpad_up | gamepad::dpad_left};
            expect(sample.buttons == (hats[direction] | gamepad::accept | gamepad::back) && sample.stick_x == -32768 &&
                       sample.stick_y == 32767,
                   "DualSense normalization differs");
        }
        for (const auto neutral : {0xffffffffu, 0xffffu, 36000u})
            expect(gamepad::dualsense_sample(false, false, neutral, 0, 0).buttons == 0,
                   "Neutral DualSense POV must not navigate");
        const std::pair<std::int16_t, std::int16_t> joycon_sticks[]{{32767, 0},       {32767, -32768}, {0, -32768},
                                                                    {-32768, -32768}, {-32768, 0},     {-32768, 32767},
                                                                    {0, 32767},       {32767, 32767}};
        for (unsigned direction = 0; direction < 8; ++direction) {
            const auto mapped = gamepad::joycon_pair_sample(15, 5, direction * 4500);
            expect(mapped.buttons == 63 && mapped.stick_x == joycon_sticks[direction].first &&
                       mapped.stick_y == joycon_sticks[direction].second,
                   "Joy-Con vertical pair mapping differs");
        }
        const std::uint16_t joycon_directions[]{gamepad::dpad_left, gamepad::dpad_down, gamepad::dpad_up,
                                                gamepad::dpad_right};
        for (unsigned bit = 0; bit < 4; ++bit)
            expect(gamepad::joycon_pair_sample(std::uint16_t(1u << bit), 0, 0xffffffffu).buttons ==
                       joycon_directions[bit],
                   "Joy-Con D-pad mapping differs");
        for (const auto neutral : {0xffffffffu, 0xffffu, 36000u}) {
            const auto mapped = gamepad::joycon_pair_sample(0, 0, neutral);
            expect(mapped.buttons == 0 && mapped.stick_x == 0 && mapped.stick_y == 0,
                   "Neutral Joy-Con POV must not navigate");
        }
        expect(gamepad::joycon_pair_sample(0, 1, 0xffffffffu).buttons == gamepad::accept &&
                   gamepad::joycon_pair_sample(0, 4, 0xffffffffu).buttons == gamepad::back &&
                   gamepad::joycon_pair_sample(0xfff0, 0xfffa, 0xffffffffu).buttons == 0,
               "Joy-Con A/B or ignored buttons differ");
        using kumihimo::Direction;
        using Data = decltype(kumihimo::InputEvent::data);
        const auto nav = [](Direction direction, bool repeat) -> Data { return kumihimo::Navigate{direction, repeat}; };
        struct Case {
            std::optional<gamepad::Sample> sample;
            int ms;
            std::vector<Data> expected;
            const char* what;
        };
        const Case cases[]{
            {gamepad::Sample{gamepad::accept | gamepad::dpad_down}, 0, {}, "input held at connection"},
            {gamepad::Sample{}, 10, {}, "release after connection"},
            {gamepad::Sample{0, 0, 12000}, 20, {}, "stick inside the engage threshold"},
            {gamepad::Sample{0, 0, 20000}, 30, {nav(Direction::up, false)}, "stick engaging up"},
            {gamepad::Sample{0, 0, 9000}, 420, {}, "held stick before the repeat delay"},
            {gamepad::Sample{0, 0, 9000}, 430, {nav(Direction::up, true)}, "first repeat"},
            {gamepad::Sample{0, 0, 9000}, 540, {}, "held stick before the repeat interval"},
            {gamepad::Sample{0, 0, 9000}, 550, {nav(Direction::up, true)}, "second repeat"},
            {gamepad::Sample{0, 0, 7000}, 560, {}, "stick inside the release dead zone"},
            {gamepad::Sample{0, 23000, -22000}, 570, {nav(Direction::right, false)}, "dominant horizontal axis"},
            {gamepad::Sample{gamepad::dpad_left, 23000, -22000},
             580,
             {nav(Direction::left, false)},
             "D-pad over stick"},
            {gamepad::Sample{gamepad::dpad_left | gamepad::accept | gamepad::back},
             590,
             {kumihimo::Activate{}, kumihimo::Cancel{}},
             "press edges"},
            {gamepad::Sample{gamepad::dpad_left | gamepad::accept | gamepad::back}, 600, {}, "held buttons"},
            {std::nullopt, 610, {}, "disconnection"},
            {gamepad::Sample{gamepad::dpad_up}, 620, {}, "direction held at reconnection"},
            {gamepad::Sample{gamepad::dpad_up}, 1100, {}, "repeat of a direction held at reconnection"},
            {gamepad::Sample{gamepad::dpad_down},
             1110,
             {nav(Direction::down, false)},
             "direction change after reconnection"},
        };
        gamepad::Navigator policy;
        for (const auto& c : cases) {
            const std::chrono::microseconds time = std::chrono::milliseconds(c.ms);
            std::vector<kumihimo::InputEvent> expected;
            for (const auto& data : c.expected) expected.push_back({time, data});
            if (policy.update(c.sample, time) != expected)
                return fail(std::string("Gamepad mapping mismatch: ") + c.what);
        }
        std::cout << "Gamepad mapping checked with " << std::size(cases) << " scripted samples.\n";
    }
    POINT center(const char* id) const {
        const auto r = menu.box(id).border_box;
        return {LONG((r.origin.x + r.size.width / 2) * scale), LONG((r.origin.y + r.size.height / 2) * scale)};
    }
    void post(UINT msg, WPARAM wparam, POINT p) { PostMessageW(window, msg, wparam, MAKELPARAM(p.x, p.y)); }
    void click(POINT p) {
        post(WM_MOUSEMOVE, 0, p);
        post(WM_LBUTTONDOWN, MK_LBUTTON, p);
        post(WM_LBUTTONUP, 0, p);
    }
    void click(const char* id) { click(center(id)); }
    void post_key(WPARAM vk, bool repeat = false) { PostMessageW(window, WM_KEYDOWN, vk, 1 | (repeat ? 1 << 30 : 0)); }
    void post_wheel(POINT p, short delta) {
        ClientToScreen(window, &p);
        PostMessageW(window, WM_MOUSEWHEEL, MAKEWPARAM(0, WORD(delta)), MAKELPARAM(p.x, p.y));
    }
    const kumihimo::GeometryObservation& list() const { return menu.box("list"); }
    // Revealing a fractional list position can land within float rounding of its limit.
    static bool close_to(float a, float b) { return std::abs(a - b) <= 1e-4f; }
    // The Credits column's last pixel row inside the list clip, or the first row outside it, by the
    // pixel-center rule the renderer's scissor also uses.
    POINT clip_edge(bool inside) const {
        const auto& clip = *menu.box("credits").clip;
        const auto outside = LONG(std::ceil(double(clip.origin.y + clip.size.height) * scale - 0.5));
        return {center("credits").x, inside ? outside - 1 : outside};
    }
    void change_dpi(UINT dpi, int width, int height) {
        RECT r{0, 0, width, height}, current;
        AdjustWindowRectExForDpi(&r, DWORD(GetWindowLongPtrW(window, GWL_STYLE)), FALSE,
                                 DWORD(GetWindowLongPtrW(window, GWL_EXSTYLE)), dpi);
        GetWindowRect(window, &current);
        OffsetRect(&r, current.left - r.left, current.top - r.top);
        SendMessageW(window, WM_DPICHANGED, MAKEWPARAM(dpi, dpi), LPARAM(&r));
    }
    void expect(bool condition, const char* what) {
        if (!condition) fail(std::string("Smoke step ") + std::to_string(step) + ": " + what);
    }
    void expect_scale(float expected) {
        RECT client;
        GetClientRect(window, &client);
        expect(scale == expected, "device scale not applied");
        expect(extent.width == std::uint32_t(client.right) && extent.height == std::uint32_t(client.bottom),
               "swapchain extent differs from client area");
        expect(std::ceil(double(menu.viewport().width) * scale) == extent.width &&
                   std::ceil(double(menu.viewport().height) * scale) == extent.height,
               "logical viewport does not map to the extent");
    }
    void smoke_step() {
        if (!smoke || quit || presented < step_ready) return;
        if (hot_reload_smoke) return hot_reload_step();
        if (ui_reload_smoke) return ui_reload_step();
        if (performance_smoke) return performance_step();
        switch (step) {
            case 0:
                expect(captures == 1, "initial presentation was not captured");
                click("start");
                break;
            case 1:
                expect(actions == std::vector<std::string>{"start-game"}, "Start click did not request start-game");
                post(WM_LBUTTONDOWN, MK_LBUTTON, center("quit"));
                break;
            case 2:
                expect(pressed() && GetCapture() == window, "press did not capture");
                expect(menu.style("quit").background == Menu::pressed, "Pressed Quit was not styled as active");
                ReleaseCapture(); // Capture taken away while held: WM_CAPTURECHANGED.
                post(WM_LBUTTONUP, 0, center("quit"));
                break;
            case 3:
                expect(actions.size() == 1 && !pressed(), "release after capture loss activated");
                post(WM_LBUTTONDOWN, MK_LBUTTON, center("start"));
                break;
            case 4:
                expect(pressed(), "second press missing");
                SendMessageW(window, WM_CANCELMODE, 0, 0);
                post(WM_LBUTTONUP, 0, center("start"));
                break;
            case 5:
                expect(actions.size() == 1 && !pressed(), "release after WM_CANCELMODE activated");
                change_dpi(144, 720, 540);
                capture_next = true;
                break;
            case 6:
                expect_scale(1.5f);
                expect(captures == 2, "1.5x presentation was not captured");
                click("start");
                break;
            case 7:
                expect(actions.size() == 2 && actions.back() == "start-game", "1.5x Start click failed");
                click(clip_edge(false));
                break;
            case 8:
                expect(actions.size() == 2, "Click below the list clip activated Credits");
                click(clip_edge(true));
                break;
            case 9:
                expect(actions.size() == 3 && actions.back() == "show-credits",
                       "Click inside the list clip did not activate Credits");
                change_dpi(120, 601, 451);
                capture_next = true;
                break;
            case 10:
                expect_scale(1.25f);
                expect(captures == 3, "1.25x presentation was not captured");
                expect(focused_on("credits"), "Primary press did not focus Credits");
                expect(list().scroll->offset == kumihimo::Point{}, "Primary press focus scrolled the list");
                post_key(VK_UP);
                post_key(VK_UP, true);
                post_key(VK_RETURN);
                break;
            case 11:
                expect(focused_on("start"), "Up arrows did not focus Start");
                expect(actions.size() == 4 && actions.back() == "start-game", "Enter did not request start-game");
                post_key(VK_TAB);
                post_key(VK_RETURN, true);
                post_key(VK_ESCAPE);
                capture_next = true;
                break;
            case 12:
                expect(focused_on("quit"), "Tab did not focus Quit");
                expect(actions.size() == 4, "Repeated Enter or unbound Escape requested an action");
                expect(captures == 4 && menu.style("quit").border_color == Menu::focus_ring,
                       "Focus ring was not presented");
                scripted_pad = gamepad::Sample{gamepad::accept};
                break; // Connects with A held.
            case 13:
                expect(actions.size() == 4 && focused_on("quit"), "Gamepad button held at connection acted");
                scripted_pad = gamepad::Sample{0, 0, 12000};
                break;
            case 14:
                expect(focused_on("quit"), "Stick inside the engage threshold navigated");
                scripted_pad = gamepad::Sample{0, 0, 32767};
                break;
            case 15:
                expect(focused_on("start"), "Stick up did not focus Start");
                scripted_pad = gamepad::Sample{gamepad::dpad_down};
                break;
            case 16:
                expect(focused_on("quit"), "D-pad down did not focus Quit");
                scripted_pad = gamepad::Sample{};
                break;
            case 17:
                scripted_pad = gamepad::Sample{gamepad::dpad_down};
                break;
            case 18:
                expect(focused_on("credits"), "Second D-pad down did not focus Credits");
                expect(menu.scroll_limit("list").y > 0 &&
                           close_to(list().scroll->offset.y, menu.scroll_limit("list").y),
                       "Gamepad focus did not scroll Credits into view");
                scripted_pad = gamepad::Sample{gamepad::accept};
                break;
            case 19:
                expect(actions.size() == 5 && actions.back() == "show-credits", "A did not request show-credits");
                scripted_pad = gamepad::Sample{gamepad::back};
                break;
            case 20:
                expect(actions.size() == 5, "B with no cancel binding requested an action");
                scripted_pad = gamepad::Sample{gamepad::dpad_up};
                break;
            case 21:
                expect(focused_on("quit"), "D-pad up did not focus Quit");
                expect(close_to(list().scroll->offset.y, menu.scroll_limit("list").y),
                       "Focusing visible Quit scrolled the list");
                scripted_pad = gamepad::Sample{};
                wheeled_from = list().scroll->offset.y;
                post_wheel(center("list"), WHEEL_DELTA / 4);
                capture_next = true;
                break; // Forward: reveal above.
            case 22:
                expect(list().scroll->offset.y == wheeled_from - wheel_step / 4,
                       "Partial wheel did not scroll the list");
                expect(captures == 5, "Scrolled presentation was not captured");
                click("credits");
                break;
            case 23:
                expect(actions.size() == 6 && actions.back() == "show-credits",
                       "Click on scrolled Credits did not request show-credits");
                post_wheel(center("title"), -WHEEL_DELTA);
                break;
            case 24:
                expect(list().scroll->offset.y == wheeled_from - wheel_step / 4, "Wheel outside the list scrolled it");
                // Each hidden interval stops presentation and pauses the clock across a scripted 10 s.
                hide(Hiding::minimize);
                break;
            case 25:
                expect_resumed("Restored");
                hide(Hiding::cover);
                break;
            case 26:
                expect_resumed("Uncovered");
                hide(Hiding::cloak);
                break;
            case 27:
                expect_resumed("Uncloaked");
                hide(Hiding::session);
                break;
            case 28:
                expect_resumed("Unlocked");
                capture_next = true;
                break;
            case 29:
                expect(captures == 6, "Shown presentation was not captured");
                click("quit");
                break;
            default:
                return;
        }
        ++step;
        step_ready = presented + 2;
        smoke_clock += std::chrono::seconds(1); // Visible motion between scripted captures.
    }
    // ---- Hot reload smoke ----------------------------------------------------------------
    // Copies the menu's artifacts into the smoke's own directory and loads them from there.
    void prepare_hot_reload_smoke(const std::filesystem::path& directory) {
        std::filesystem::create_directories(directory);
        for (const auto& shader : shaders)
            for (const auto& file : shader_files(shader)) {
                const auto bytes = shader_reload::read(file);
                if (!bytes) throw std::runtime_error("Cannot read compiled shader file " + path_text(file));
                write_file(directory / file.filename(), *bytes);
            }
        shader_dir = directory;
        flat_digest = parse_manifest(built("procedural.aurora.parameters.json", true), "the flat variant manifest")
                          .artifact_sha256;
        smoke = hot_reload = hot_reload_smoke = true;
    }
    // Whether the backdrop's declaration is the flat variant's, whose artifact paints one color.
    bool flat_backdrop() const {
        return hot_reload_smoke &&
               menu.manifests.at("procedural.aurora.parameters.json").artifact_sha256 == flat_digest;
    }
    static void write_file(const std::filesystem::path& path, const std::string& bytes) {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(bytes.data(), std::streamsize(bytes.size()));
        if (!file) throw std::runtime_error("Cannot write " + path_text(path));
    }
    // Writes the aurora backdrop's artifact and manifest, as a build would; empty bytes keep a file.
    void write_aurora(const std::string& artifact, const std::string& manifest) {
        const auto files = shader_files(shaders[0]);
        if (!artifact.empty()) write_file(files[0], artifact);
        if (!manifest.empty()) write_file(files[1], manifest);
    }
    // A file of the flat variant (`variant`) or of the menu's own build output.
    static std::string built(const char* name, bool variant = false) {
        const std::filesystem::path directory = variant ? KUMIHIMO_HOT_RELOAD_VARIANT_DIR : KUMIHIMO_SHADER_DIR;
        auto bytes = shader_reload::read(directory / name);
        if (!bytes) throw std::runtime_error("Cannot read " + path_text(directory / name));
        return std::move(*bytes);
    }
    // The flat variant's manifest after `change`.
    template<class Change> static std::string variant_manifest(Change change) {
        auto declaration =
            parse_manifest(built("procedural.aurora.parameters.json", true), "the flat variant manifest");
        change(declaration);
        return take(kumihimo::save_shader_parameters(declaration), "Variant manifest rejected");
    }
    // Waits for the reload counters; false while they have not reached the expected values.
    bool reloaded(unsigned reloads, unsigned rejections) {
        if (shader_reloads > reloads || shader_rejections > rejections) {
            fail("Hot reload counted " + std::to_string(shader_reloads) + " reloads and " +
                 std::to_string(shader_rejections) + " rejections at step " + std::to_string(step));
            return false;
        }
        return shader_reloads == reloads && shader_rejections == rejections;
    }
    std::vector<std::string> aurora_parameters() const {
        std::vector<std::string> names;
        for (const auto& command : menu.paint().commands)
            if (const auto* rect = std::get_if<kumihimo::DrawRect>(&command);
                rect && rect->procedural && rect->procedural->shader == Menu::aurora && !rect->custom_shape)
                for (const auto& [name, value] : *rect->procedural->named_parameters) names.push_back(name);
        return names;
    }
    // Replaces the backdrop with a flat variant that declares the same parameters, offers four candidates the menu
    // must refuse while keeping the variant, then restores the original. The view gives the backdrop the same values
    // throughout; captures check the pixels each time.
    void hot_reload_step() {
        static const std::vector<std::string> original{"band", "bottom", "cycles", "glow", "top"};
        switch (step) {
            case 0:
                expect(captures == 1, "initial presentation was not captured");
                expect(aurora_parameters() == original && !flat_backdrop(),
                       "Initial backdrop request does not follow its manifest");
                write_aurora(built("procedural.aurora.spv", true), built("procedural.aurora.parameters.json", true));
                break;
            case 1:
                if (!reloaded(1, 0)) return;
                expect(flat_backdrop() && aurora_parameters() == original,
                       "Reloaded backdrop request does not follow the new manifest");
                capture_next = true;
                break;
            case 2:
                expect(captures == 2, "Reloaded backdrop was not captured");
                // The view refuses a shape shader as its background.
                write_aurora({}, variant_manifest([](auto& d) { d.profile = kumihimo::ShaderProfile::sdf_v1; }));
                break;
            case 3:
                if (!reloaded(1, 1)) return;
                capture_next = true;
                break;
            case 4:
                expect(captures == 3, "Backdrop after a refused artifact was not captured");
                // The view refuses a parameter that the backdrop gives no value for and that has no default.
                write_aurora({}, variant_manifest([](auto& d) {
                                 for (auto& parameter : d.parameters)
                                     if (parameter.name == "glow") parameter.editor.reset();
                             }));
                break;
            case 5:
                if (!reloaded(1, 2)) return;
                expect(flat_backdrop() && aurora_parameters() == original,
                       "A refused manifest changed the backdrop request");
                // The view refuses a manifest that no longer declares a parameter it gives.
                write_aurora({}, variant_manifest([](auto& d) {
                                 for (auto& parameter : d.parameters)
                                     if (parameter.name == "bottom") parameter.name = "base";
                             }));
                break;
            case 6:
                if (!reloaded(1, 3)) return;
                expect(flat_backdrop() && aurora_parameters() == original,
                       "A manifest without the view's parameter changed the backdrop request");
                // The renderer refuses the original manifest beside the variant artifact: it records another build.
                write_aurora({}, built("procedural.aurora.parameters.json"));
                break;
            case 7:
                if (!reloaded(1, 4)) return;
                expect(flat_backdrop() && aurora_parameters() == original,
                       "A manifest of another artifact changed the backdrop request");
                write_aurora(built("procedural.aurora.spv"), {});
                break;
            case 8:
                if (!reloaded(2, 4)) return;
                expect(!flat_backdrop() && aurora_parameters() == original,
                       "Restored backdrop request does not follow its manifest");
                capture_next = true;
                break;
            case 9:
                expect(captures == 4, "Restored backdrop was not captured");
                quit = true;
                break;
            default:
                return;
        }
        ++step;
        step_ready = presented + 2;
        smoke_clock += std::chrono::seconds(1);
    }
    // ---- UI reload ------------------------------------------------------------------------
    void watch_view() {
        view_watch.emplace(std::vector<std::filesystem::path>{menu.view_path}, shader_settle);
        view_offered = menu.source;
    }
    // Copies the menu's view into the smoke's own directory and loads it from there.
    void prepare_ui_reload_smoke(const std::filesystem::path& directory) {
        std::filesystem::create_directories(directory);
        const auto copy = (directory / "menu.kumihimo").make_preferred();
        write_file(copy, menu.source);
        menu.load_view(copy);
        ui_original = menu.source;
        ui_ids = menu.ids();
        smoke = hot_reload = ui_reload_smoke = true;
    }
    // The original view's text with `from`, which occurs once, replaced by `to`, as an editor would save the file.
    std::string edited_view(std::string_view from, std::string_view to) const {
        const auto at = ui_original.find(from);
        if (at == std::string::npos || ui_original.find(from, at + 1) != std::string::npos)
            throw std::logic_error("A smoke edit must occur exactly once in the menu view");
        return std::string(ui_original).replace(at, from.size(), to);
    }
    void write_view(const std::string& bytes) {
        written_view = bytes;
        tree_identity = menu.generation();
        write_file(menu.view_path, bytes);
    }
    // Waits for the UI reload counters and for the colors a reload eases, since a style is what is shown meanwhile;
    // false while they have not reached the expected values.
    bool ui_reloaded(unsigned reloads, unsigned rejections) {
        if (view_reloads > reloads || view_rejections > rejections) {
            fail("UI reload counted " + std::to_string(view_reloads) + " reloads and " +
                 std::to_string(view_rejections) + " rejections at step " + std::to_string(step));
            return false;
        }
        return view_reloads == reloads && view_rejections == rejections && !menu.runtime->transitioning();
    }
    // The last rejection names `code` at byte `offset` of the rejected file, which has a line and column.
    void expect_located(const char* code, std::size_t offset) {
        for (const auto& d : view_diagnostics)
            if (d.code == code && d.source && d.source->location.file == path_text(menu.view_path.filename()) &&
                d.source->location.span.begin == offset && kumihimo::text_position(written_view, offset))
                return;
        fail("Smoke step " + std::to_string(step) + ": rejection " + code + " was not located in the edited source");
    }
    const kumihimo::Property& label_text(const char* id) const { return menu.text_of(menu.label_of(id)); }
    // Start's press is held and the pointer is over it, so the press is active and Start presents it, or elsewhere.
    bool holds_start(bool active) const {
        return menu.runtime->pressed(mouse) == "start" && (menu.style("start").background == Menu::pressed) == active;
    }
    // Edits the view while Quit is focused, a press on Start is held and the list is scrolled: a label change keeps
    // all three, two broken files keep the current tree, a reorder keeps focus and the press and scrolls Quit back
    // into view, removing Quit recovers focus in its place, and the restored file brings back the original tree with
    // the list's requested scroll offset. Releasing the press then activates Start.
    void ui_reload_step() {
        // The view's buttons, one per line.
        static constexpr std::string_view start_line =
            "                Button { id: start  style: MenuButton  label: start_label  on activate: menu.start_game }\n";
        static constexpr std::string_view quit_line =
            "                Button { id: quit  style: MenuButton  label: quit_label  on activate: menu.quit_game }\n";
        const auto exit = kumihimo::Property(std::string("Exit"));
        switch (step) {
            case 0:
                expect(captures == 1, "initial presentation was not captured");
                post_wheel(center("list"), -WHEEL_DELTA / 4); // Backward: reveal below.
                break;
            case 1:
                expect(list().scroll->offset.y > 0, "Wheel did not scroll the list");
                scrolled = list().scroll->offset;
                post(WM_LBUTTONDOWN, MK_LBUTTON, center("start")); // Focuses Start; Tab then focuses Quit.
                post_key(VK_TAB);
                break;
            case 2:
                expect(holds_start(true) && menu.style("start").background == Menu::pressed, "Start press missing");
                expect(focused_on("quit"), "Tab did not focus Quit");
                write_view(edited_view("label: quit_label", "label: \"Exit\""));
                break;
            case 3:
                if (!ui_reloaded(1, 0)) return;
                expect(menu.generation() != tree_identity, "Accepted view did not replace the tree");
                expect(label_text("quit") == exit, "Label edit missing");
                expect(focused_on("quit"), "Reload did not keep focus on Quit");
                expect(list().scroll->offset == scrolled, "Reload did not keep the list's scroll offset");
                expect(holds_start(true) && menu.style("start").background == Menu::pressed,
                       "Reload did not keep the press on Start");
                expect(menu.style("quit").border_color == Menu::focus_ring, "Reloaded focus ring missing");
                capture_next = true;
                break;
            case 4:
                expect(captures == 2, "Reloaded label was not captured");
                write_view(edited_view("id: badge  style", "id: badge,  style"));
                break;
            case 5:
                if (!ui_reloaded(1, 1)) return;
                expect(menu.generation() == tree_identity, "A view that does not parse replaced the tree");
                expect(focused_on("quit") && list().scroll->offset == scrolled && holds_start(true),
                       "A view that does not parse changed focus, scrolling or the press");
                // The parser stops at the comma where the next property should start.
                expect_located("view_syntax", written_view.find("badge,") + 5);
                write_view(edited_view("on activate: menu.show_credits", "on activate: menu.open_options"));
                break;
            case 6:
                if (!ui_reloaded(1, 2)) return;
                expect(menu.generation() == tree_identity && label_text("quit") == exit,
                       "An undeclared command replaced the tree");
                expect_located("view_name", written_view.find("menu.open_options"));
                write_view(edited_view(std::string(start_line) + std::string(quit_line),
                                       std::string(quit_line) + std::string(start_line)));
                break;
            case 7:
                if (!ui_reloaded(2, 2)) return;
                expect(*menu.index("quit") < *menu.index("start"), "Quit did not move first");
                expect(focused_on("quit"), "Focus did not follow Quit to its new place");
                // A reload keeps focus that was in view in view: Quit, now first and partly above the scrolled
                // viewport, is revealed, and later reloads keep the offset that reveal requested.
                expect(list().scroll->offset.y < scrolled.y &&
                           menu.box("quit").border_box.origin.y >= menu.box("list").border_box.origin.y,
                       "Reorder did not keep focused Quit in view");
                scrolled = list().scroll->offset;
                // The stationary pointer is hit-tested again: it is over Quit now, so the press is held but inactive.
                expect(holds_start(false) && menu.style("start").background == Menu::idle,
                       "The press did not follow Start out from under the pointer");
                write_view(edited_view(quit_line, ""));
                break;
            case 8:
                if (!ui_reloaded(3, 2)) return;
                expect(!menu.index("quit"), "Removed Quit is still present");
                expect(focused_on("start"), "Focus did not recover in place of the removed Quit");
                expect(holds_start(true), "Start back under the pointer did not reactivate its press");
                write_view(ui_original);
                break;
            case 9:
                if (!ui_reloaded(4, 2)) return;
                expect(menu.ids() == ui_ids, "Restored view differs from the original");
                expect(focused_on("start"), "Restoring Quit moved focus");
                expect(list().scroll->offset == scrolled, "Restored list lost its requested scroll offset");
                capture_next = true;
                break;
            case 10:
                expect(captures == 3, "Restored view was not captured");
                expect(actions.empty(), "A reload requested a host action");
                post(WM_LBUTTONUP, 0, center("start"));
                break;
            case 11:
                expect(actions == std::vector<std::string>{"start-game"},
                       "Releasing the press held across reloads did not activate Start");
                quit = true;
                break;
            default:
                return;
        }
        ++step;
        step_ready = presented + 2;
        smoke_clock += std::chrono::seconds(1);
    }
    // Records the menu while its frames are in flight, then operates the view and the menu beside it.
    void performance_step() {
#ifdef KUMIHIMO_MENU_PERFORMANCE
        const auto box = [&](std::string_view id) {
            for (const auto& element : performance->runtime().inspection().elements)
                if (element.id == id && element.geometry) return element.geometry->border_box;
            throw std::logic_error("Performance view part missing: " + std::string(id));
        };
        const auto view_click = [&](std::string_view id) {
            const auto r = box(id);
            click(POINT{LONG((r.origin.x + r.size.width / 2) * scale), LONG((r.origin.y + r.size.height / 2) * scale)});
        };
        switch (step) {
            case 0: {
                if (presented < 40) return;
                // Every presented menu frame was recorded once, with one submission: the view's own submission, the
                // other half of the renderer's frames, is in none.
                const auto recorded = profiler->snapshot();
                std::size_t submitted = 0, measured = 0, pending = 0;
                for (const auto& frame : recorded.frames) {
                    if (!frame.submission) continue;
                    ++submitted;
                    expect(frame.counter(kumihimo::WorkCounter::submissions) == 1 && *frame.submission % 2 == 1,
                           "A recorded frame holds the view's submission");
                    // The pill's and the glass's layers, and the glass's blur.
                    expect(frame.counter(kumihimo::WorkCounter::render_passes) == 4 &&
                               frame.counter(kumihimo::WorkCounter::surfaces) >= 4 &&
                               frame.counter(kumihimo::WorkCounter::surface_bytes) > 0,
                           "A recorded frame lacks the menu's passes or surfaces");
                    measured += frame.gpu.status == kumihimo::SampleStatus::available;
                    pending += frame.gpu.status == kumihimo::SampleStatus::pending;
                }
                expect(submitted == presented && last_frame == presented * 2, "Recorded and presented frames differ");
                // The results of the frames in flight are pending and every earlier one arrived.
                expect(pending >= 1 && pending <= frames_in_flight && measured + pending == submitted,
                       "GPU intervals did not arrive as their frames retired");
                expect(recorded.gpu.max && *recorded.gpu.max > 0, "No GPU interval has a duration");
                expect(performance->snapshot().gpu.available > 0, "The view shows no GPU interval");
                (void)box("performance-gpu-summary");
                (void)box("performance-stage-plot");
                (void)box("performance-gpu-work");
                const auto ms = [](std::optional<std::uint64_t> ns) { return double(ns.value_or(0)) / 1e6; };
                std::cout << "Menu frames: " << submitted << ", CPU median " << ms(recorded.total.median)
                          << " ms, GPU median " << ms(recorded.gpu.median) << " ms\n";
                view_click("performance-pause");
                break;
            }
            case 1:
                expect(performance->paused() && actions.empty(), "Pause display did not reach the view alone");
                view_click("performance-capture");
                break;
            case 2:
                expect(!profiler->enabled() && !performance->capturing(), "Capture did not stop");
                view_recorded = profiler->snapshot().recorded;
                click("start");
                break;
            case 3:
                expect(actions == std::vector<std::string>{"start-game"}, "Start beside the view did not activate");
                expect(focused_on("start") && !keys_to_view, "The press did not give the menu the keyboard");
                expect(profiler->snapshot().recorded == view_recorded, "A stopped capture recorded frames");
                view_click("performance-capture");
                break;
            case 4:
                expect(profiler->enabled() && keys_to_view, "Capture did not resume from the view");
                post_key(VK_TAB);
                view_click("performance-pause");
                break;
            case 5:
                expect(!performance->paused() && focused_on("start"), "The view's keyboard moved the menu's focus");
                capture_next = true;
                break;
            case 6:
                if (capture_next) return;
                expect(captures == 1, "The view was not captured");
                quit = true;
                break;
            default:
                return;
        }
        ++step;
        step_ready = presented + 8;
#endif
    }
    static const char* hiding_name(Hiding kind) {
        switch (kind) {
            case Hiding::minimize:
                return "minimized";
            case Hiding::cover:
                return "covered";
            case Hiding::cloak:
                return "cloaked";
            case Hiding::session:
                return "locked with the display off";
        }
        return "hidden";
    }
    void session_message(UINT message, WPARAM type, DWORD display = 1) {
        if (message == WM_WTSSESSION_CHANGE) {
            SendMessageW(window, message, type, 0);
            return;
        }
        // POWERBROADCAST_SETTING ends in a one-byte array; the display state needs four.
        alignas(POWERBROADCAST_SETTING) unsigned char bytes[sizeof(POWERBROADCAST_SETTING) + sizeof(DWORD)]{};
        auto* setting = reinterpret_cast<POWERBROADCAST_SETTING*>(bytes);
        setting->PowerSetting = window_visibility::session_display_status;
        setting->DataLength = sizeof(DWORD);
        std::memcpy(setting->Data, &display, sizeof(display));
        SendMessageW(window, WM_POWERBROADCAST, PBT_POWERSETTINGCHANGE, reinterpret_cast<LPARAM>(setting));
    }
    // Smoke: hides the window one way, checks that motion stops at once, and schedules restore().
    void hide(Hiding kind) {
        hiding = kind;
        hidden_from = presented;
        hidden_clock = clock.elapsed(clock_source());
        switch (kind) {
            case Hiding::minimize:
                ShowWindow(window, SW_MINIMIZE);
                break;
            case Hiding::cover: {
                // A topmost opaque popup over the whole client area, above the smoke's own topmost window.
                WNDCLASSEXW type{sizeof(type)};
                type.lpfnWndProc = DefWindowProcW;
                type.hInstance = GetModuleHandleW(nullptr);
                type.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
                type.lpszClassName = L"KumihimoVulkanMenuCover";
                RegisterClassExW(&type); // Fails harmlessly if already registered.
                RECT client{};
                GetClientRect(window, &client);
                MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&client), 2);
                InflateRect(&client, 8, 8);
                cover = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, type.lpszClassName, L"",
                                        WS_POPUP, client.left, client.top, client.right - client.left,
                                        client.bottom - client.top, nullptr, nullptr, type.hInstance, nullptr);
                expect(cover != nullptr, "Cannot create the cover window");
                ShowWindow(cover, SW_SHOWNOACTIVATE);
                SetWindowPos(cover, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                break;
            }
            case Hiding::cloak: {
                const BOOL on = TRUE;
                expect(SUCCEEDED(DwmSetWindowAttribute(window, DWMWA_CLOAK, &on, sizeof(on))),
                       "Cannot cloak the menu window");
                break;
            }
            case Hiding::session:
                session_message(WM_WTSSESSION_CHANGE, WTS_SESSION_LOCK);
                session_message(WM_POWERBROADCAST, 0, 0);
                break;
        }
        poll_visibility(true);
        expect(hidden && !moving(), (std::string("A ") + hiding_name(kind) + " window still requested frames").c_str());
        smoke_clock += std::chrono::seconds(10);
        SetTimer(window, restore_timer, 250, nullptr);
    }
    // Smoke: after a hidden interval nothing was presented and the clock did not advance; then shows the window.
    void restore() {
        KillTimer(window, restore_timer);
        const std::string name = hiding_name(hiding);
        expect(hidden && presented == hidden_from, ("Frames were presented while " + name).c_str());
        expect(clock.elapsed(clock_source()) == hidden_clock, ("The animation clock advanced while " + name).c_str());
        switch (hiding) {
            case Hiding::minimize:
                ShowWindow(window, SW_RESTORE);
                break;
            case Hiding::cover:
                DestroyWindow(cover);
                cover = nullptr;
                break;
            case Hiding::cloak: {
                const BOOL off = FALSE;
                DwmSetWindowAttribute(window, DWMWA_CLOAK, &off, sizeof(off));
                break;
            }
            case Hiding::session:
                session_message(WM_WTSSESSION_CHANGE, WTS_SESSION_UNLOCK);
                expect(hidden, "Unlocking showed the menu while the display was off");
                session_message(WM_POWERBROADCAST, 0, 1);
                break;
        }
        poll_visibility(true);
        expect(!hidden, ("The menu stayed hidden after it was no longer " + name).c_str());
    }
    // Smoke: presentation resumed after a hidden interval and motion continued where it paused.
    void expect_resumed(const char* state) {
        expect(!hidden && presented > hidden_from, (std::string(state) + " menu did not resume presenting").c_str());
        expect(menu.animation_time > hidden_clock && menu.animation_time - hidden_clock < std::chrono::seconds(1),
               (std::string(state) + " motion did not resume where it paused").c_str());
    }
};

LRESULT CALLBACK window_proc(HWND window, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == WM_NCCREATE) {
        auto* app = static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
        app->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, LONG_PTR(app));
    }
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!app) return DefWindowProcW(window, msg, wparam, lparam);
    try {
        return app->message(msg, wparam, lparam);
    } catch (const std::exception& error) {
        app->fail(error.what());
        return 0;
    } // Never unwind through Win32.
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    std::cout << std::unitbuf;
    App app;
    try {
        std::vector<std::filesystem::path> fonts;
        std::optional<std::filesystem::path> clock_path, reload_smoke, ui_reload_smoke;
        bool watch_sources = false, show_performance = false;
        for (int i = 1; i < argc; ++i) {
            if (std::wcscmp(argv[i], L"--smoke") == 0)
                app.smoke = true;
            else if (std::wcscmp(argv[i], L"--joycons") == 0)
                app.joycon_pair = true;
            else if (std::wcscmp(argv[i], L"--record-clock") == 0 && !clock_path && i + 1 < argc)
                clock_path.emplace(argv[++i]);
            else if (std::wcscmp(argv[i], L"--hot-reload") == 0)
                watch_sources = true;
            else if (std::wcscmp(argv[i], L"--hot-reload-smoke") == 0 && !reload_smoke && i + 1 < argc)
                reload_smoke.emplace(argv[++i]);
            else if (std::wcscmp(argv[i], L"--ui-reload-smoke") == 0 && !ui_reload_smoke && i + 1 < argc)
                ui_reload_smoke.emplace(argv[++i]);
            else if (std::wcscmp(argv[i], L"--performance") == 0)
                show_performance = true;
            else if (std::wcscmp(argv[i], L"--performance-smoke") == 0)
                show_performance = app.performance_smoke = true;
            else if (std::wcscmp(argv[i], L"--fonts") == 0 && fonts.empty() && i + 2 < argc) {
                fonts.emplace_back(argv[++i]);
                fonts.emplace_back(argv[++i]);
            } else
                throw std::runtime_error(
                    "Usage: kumihimo_vulkan_menu [--smoke | --hot-reload-smoke <directory> | "
                    "--ui-reload-smoke <directory> | --performance-smoke] [--performance] [--joycons] [--record-clock <file>] "
                    "[--hot-reload] "
                    "[--fonts <Latin.ttf/otf> <Japanese.ttf/otf>]");
        }
        if (reload_smoke && (app.smoke || watch_sources || clock_path || !fonts.empty() || ui_reload_smoke))
            throw std::runtime_error("--hot-reload-smoke runs alone with placeholder text");
        if (ui_reload_smoke && (app.smoke || watch_sources || clock_path || !fonts.empty()))
            throw std::runtime_error("--ui-reload-smoke runs alone with placeholder text");
        if (app.performance_smoke &&
            (app.smoke || watch_sources || clock_path || !fonts.empty() || reload_smoke || ui_reload_smoke))
            throw std::runtime_error("--performance-smoke runs alone with placeholder menu text");
        if (show_performance && (app.smoke || clock_path || reload_smoke || ui_reload_smoke))
            throw std::runtime_error("--performance cannot join another smoke or --record-clock");
        if (show_performance) {
#ifdef KUMIHIMO_MENU_PERFORMANCE
            app.profiler.emplace(take(kumihimo::FrameProfiler::create({.enabled = true}), "Profiler rejected"));
            app.performance.emplace(*app.profiler);
            app.smoke = app.performance_smoke;
#else
            throw std::runtime_error("--performance requires a build with KUMIHIMO_BUILD_FONTS_BUILTIN=ON and "
                                     "KUMIHIMO_BUILD_DEFAULT_FONTS=ON");
#endif
        }
        // A recording replays one set of styles, which a reload would change.
        if (watch_sources && clock_path) throw std::runtime_error("--hot-reload cannot record the clock");
        if (clock_path) {
            if (!fonts.empty()) throw std::runtime_error("--record-clock requires the default placeholder text");
            if (clock_path->filename().empty()) throw std::runtime_error("--record-clock requires a file path");
            app.clock_recording.emplace(std::move(*clock_path), app.smoke);
        }
        app.menu.on_action = [&app](const char* action) { app.act(action); };
        app.menu.open(fonts, app.profiler ? &*app.profiler : nullptr);
        if (reload_smoke) app.prepare_hot_reload_smoke(*reload_smoke);
        if (ui_reload_smoke) app.prepare_ui_reload_smoke(*ui_reload_smoke);
        if (watch_sources) {
            app.hot_reload = true;
            app.sources.emplace(
                std::vector<std::filesystem::path>{KUMIHIMO_MENU_SOURCE_DIR "/shaders", KUMIHIMO_SHADER_SOURCE_DIR},
                std::vector<std::string>{".slang", ".editor.json"}, shader_settle);
            std::cout << "Hot reload: saving a shader source or editor metadata file in " KUMIHIMO_MENU_SOURCE_DIR
                         "/shaders or " KUMIHIMO_SHADER_SOURCE_DIR
                         " rebuilds kumihimo_vulkan_menu_shaders and reloads the "
                         "changed artifacts, checking the menu's view against their manifests; a rejected build or "
                         "artifact keeps the current shader.\n"
                      << "Saving " << path_text(app.menu.view_path)
                      << " reloads the menu's view; a rejected view keeps the current one and prints where it is "
                         "wrong.\n";
        }
        if (app.hot_reload) app.watch_view(); // Before the first frame, so no save is missed.
        if (app.joycon_pair)
            std::cout
                << "Joy-Con pair selected: left directions/stick, right A=activate, B=cancel; both sides required.\n";
        std::cout << (app.menu.glyph_cache
                          ? "Real text with explicit Latin/Japanese assets.\n"
                          : "Placeholder text; pass --fonts in a fonts-enabled build for real glyphs.\n");
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        WNDCLASSEXW type{sizeof(type)};
        type.lpfnWndProc = window_proc;
        type.hInstance = GetModuleHandleW(nullptr);
        type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        type.lpszClassName = L"KumihimoVulkanMenu";
        if (!RegisterClassExW(&type)) throw std::runtime_error("RegisterClassExW failed");
        constexpr DWORD style = WS_OVERLAPPEDWINDOW;
        if (!CreateWindowExW(0, type.lpszClassName, L"Kumihimo Vulkan menu", style, CW_USEDEFAULT, CW_USEDEFAULT,
                             CW_USEDEFAULT, CW_USEDEFAULT, nullptr, nullptr, type.hInstance, &app))
            throw std::runtime_error("CreateWindowExW failed");
        const UINT dpi = GetDpiForWindow(app.window);
        app.scale = dpi / base_dpi;
        kumihimo::Size client{480, 360};
#ifdef KUMIHIMO_MENU_PERFORMANCE
        if (app.performance) client = {480 + PerformanceView::width, 720};
#endif
        RECT r{0, 0, LONG(client.width * app.scale), LONG(client.height * app.scale)};
        AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
        SetWindowPos(app.window, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
        app.initialize_vulkan();
        ShowWindow(app.window, SW_SHOWNORMAL);
        // Other windows cannot hide the smoke's window; its own cover window still can.
        if (app.smoke) SetWindowPos(app.window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        app.session_notifications = WTSRegisterSessionNotification(app.window, NOTIFY_FOR_THIS_SESSION) != FALSE;
        app.display_notifications = RegisterPowerSettingNotification(
            app.window, &window_visibility::session_display_status, DEVICE_NOTIFY_WINDOW_HANDLE);
        app.shown = true;
        app.poll_visibility(true); // Host time 0 is the first shown frame.
        if (app.smoke) {
            app.check_gamepad_mapping();
            app.capture_next = !app.performance_smoke;
            SetTimer(app.window, 1, 30'000, nullptr);
        } else if (app.shaders[0].registered)
            std::cout << "Aurora backdrop follows the host clock; hiding the window pauses it and its frames.\n";
        while (!app.quit) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) app.quit = true;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (app.quit) break;
            app.poll_visibility();
            if (app.hidden) {
                // Minimizing, locking and the display report their end with a message; cloaking and covering
                // are polled.
                MsgWaitForMultipleObjectsEx(0, nullptr, app.polled_hidden() ? DWORD(visibility_poll.count()) : INFINITE,
                                            QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                continue;
            }
            if (app.smoke) app.smoke_clock += std::chrono::microseconds(16'667);
            app.poll_gamepad();
            app.poll_reload();
            const bool presented = app.frame();
            app.smoke_step();
            // Nothing changed: sleep until a message, waking at 60 Hz only to poll the gamepad.
            if (!presented && !app.quit) MsgWaitForMultipleObjectsEx(0, nullptr, 16, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
    } catch (const std::exception& error) {
        app.fail(error.what());
    }
    const auto frames = app.last_frame;
    app.shutdown_vulkan();
    if (app.cover) DestroyWindow(app.cover);
    if (app.display_notifications) UnregisterPowerSettingNotification(app.display_notifications);
    if (app.session_notifications && app.window) WTSUnRegisterSessionNotification(app.window);
    if (app.window) DestroyWindow(app.window);
    if (app.hot_reload_smoke) {
        if (app.failure.empty() && app.step != 10)
            app.fail("Hot reload smoke ended early at step " + std::to_string(app.step));
        if (app.shader_reloads != 2 || app.shader_rejections != 4) app.fail("Unexpected hot reload counts");
    } else if (app.ui_reload_smoke) {
        if (app.failure.empty() && app.step != 12)
            app.fail("UI reload smoke ended early at step " + std::to_string(app.step));
        if (app.view_reloads != 4 || app.view_rejections != 2) app.fail("Unexpected UI reload counts");
        if (app.actions != std::vector<std::string>{"start-game"}) app.fail("Unexpected host action sequence");
    } else if (app.performance_smoke) {
        if (app.failure.empty() && app.step != 7)
            app.fail("Performance smoke ended early at step " + std::to_string(app.step));
    } else if (app.smoke) {
        if (app.failure.empty() && app.step != 30)
            app.fail("Smoke sequence ended early at step " + std::to_string(app.step));
        if (app.actions != std::vector<std::string>{"start-game", "start-game", "show-credits", "start-game",
                                                    "show-credits", "show-credits", "quit-game"})
            app.fail("Unexpected host action sequence");
    }
    if (validation_errors) app.fail(std::to_string(validation_errors) + " Vulkan validation errors");
    if (app.submit_errors || app.input_errors) app.fail("Rejected renderer submissions or input events");
    if (app.failure.empty() && app.clock_recording) {
        try {
            app.clock_recording->save(*app.menu.text);
        } catch (const std::exception& error) {
            app.fail(error.what());
        }
    }
    if (!app.failure.empty()) {
        std::cerr << app.failure << '\n';
        return 1;
    }
    std::cout << "Presented " << app.presented << " swapchain frames (" << frames << " renderer frames retired)";
    if (app.hot_reload_smoke)
        std::cout << "; hot reload smoke passed with " << app.shader_reloads << " reloads, " << app.shader_rejections
                  << " refused candidates and " << app.captures << " verified captures";
    else if (app.ui_reload_smoke)
        std::cout << "; UI reload smoke passed with " << app.view_reloads << " reloaded views, " << app.view_rejections
                  << " refused views and " << app.captures << " verified captures";
    else if (app.performance_smoke)
        std::cout << "; performance smoke passed";
    else if (app.smoke)
        std::cout << "; native mouse/cancel/clip/keyboard/gamepad/scroll smoke passed at scales 1, 1.5 and 1.25 with "
                  << app.captures << " verified captures";
    std::cout << ".\n";
}
