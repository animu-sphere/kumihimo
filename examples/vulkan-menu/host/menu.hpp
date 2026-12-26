#pragma once

// The menu itself: its `.kumihimo` view in the runtime facade, with the shader declarations, tile image, text and
// commands the view needs. It draws nothing and owns no Vulkan object or window, so any host that registers the
// menu's shaders can present it.
#include "shader_reload.hpp"
#include <kumihimo/inspection/profiling.hpp>
#ifdef KUMIHIMO_MENU_FONTS
#include <kumihimo/fonts/font_shaper.hpp>
#endif
#include <kumihimo/style/style_sheet.hpp>
#include <kumihimo/text/glyph_cache.hpp>
#include <kumihimo/ui/document_reload.hpp>
#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/ui/serialization.hpp>
#include <kumihimo/ui/view_source.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vulkan_menu {

inline constexpr std::uint32_t frames_in_flight = 2;
inline constexpr std::uint32_t atlas_pages_per_slot = 16;
// The menu's view, read at startup and, with hot reload, again whenever it is saved, and the tile image it imports,
// which the host reads once.
inline constexpr const char* menu_view = KUMIHIMO_MENU_SOURCE_DIR "/menu.kumihimo";
inline constexpr const char* menu_tiles = KUMIHIMO_MENU_SOURCE_DIR "/images/tiles.ppm";

inline void print(const std::vector<kumihimo::Diagnostic>& diagnostics) {
    for (const auto& d : diagnostics) std::cerr << d.code << " at '" << d.path << "': " << d.message << '\n';
}
inline std::string path_text(const std::filesystem::path& path) {
    const auto utf8 = path.u8string();
    return {utf8.begin(), utf8.end()};
}
// Diagnostics of a rejected view, each led by the file, line and column its source location names, as compilers
// print them so that editors and terminals can link to the place. Locations name the file by its identity in
// `folder`, the view's own folder.
inline void print(const std::vector<kumihimo::Diagnostic>& diagnostics, std::string_view source,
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
// A parameter manifest the build reflected from an artifact's Parameters struct.
inline kumihimo::ShaderParameters parse_manifest(std::string_view json, const std::string& name) {
    auto loaded = kumihimo::load_shader_parameters(json);
    if (!loaded)
        throw std::runtime_error("Invalid shader parameter manifest " + name + ": " + loaded.diagnostics.front().code +
                                 " at '" + loaded.diagnostics.front().path +
                                 "': " + loaded.diagnostics.front().message);
    return std::move(*loaded.value);
}
inline kumihimo::ShaderParameters read_manifest(const std::filesystem::path& directory, const char* name) {
    const auto json = shader_reload::read(directory / name);
    if (!json) throw std::runtime_error(std::string("Cannot open shader parameter manifest ") + name);
    return parse_manifest(*json, name);
}

// The menu's parameter manifests by file name. Shader requests take their parameters from these declarations.
using Manifests = std::map<std::string, kumihimo::ShaderParameters, std::less<>>;
inline constexpr const char* menu_manifests[]{
    "procedural.aurora.parameters.json", "shape.blob.parameters.json", "shaped.blob-aurora.shape.parameters.json",
    "shaped.blob-aurora.fill.parameters.json", "procedural.mosaic.parameters.json"};
inline Manifests load_manifests(const std::filesystem::path& directory) {
    Manifests manifests;
    for (const char* name : menu_manifests) manifests.emplace(name, read_manifest(directory, name));
    return manifests;
}
// The texels of a plain (P3) PPM image of `cells` × `cells` 8-bit sRGB pixels, in rows from the top. Throws when
// the bytes are another image.
inline std::vector<std::array<std::uint8_t, 3>> read_tiles(std::string_view bytes, std::uint32_t cells) {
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

} // namespace vulkan_menu
