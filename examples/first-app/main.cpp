#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <iostream>
#include <stdexcept>

using namespace kumihimo;
namespace ui = kumihimo::authoring;
using namespace std::chrono_literals;

namespace {
template<class T> T take(Result<T> result) {
    if (!result) {
        std::string message;
        for (const auto& error : result.diagnostics)
            message += error.code + " at " + error.path + ": " + error.message + "\n";
        throw std::runtime_error(message);
    }
    return std::move(*result.value);
}
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// Application composition: ordinary typed props, defaults and ordered children.
struct FieldProps {
    std::string label;
    float gap = 12;
};
ui::Element Field(FieldProps props, std::vector<ui::Element> children) {
    return ui::Row({ui::Text(std::move(props.label)), ui::Column(std::move(children))}).gap(props.gap);
}
ui::Element FirstApp(ui::Value<bool> enabled, ui::Value<std::string> summary) {
    return ui::Column({
                          ui::Text("My first app"),
                          Field({"Feature"}, {ui::Checkbox("Enable feature", enabled, "app.toggle")
                                                  .id("toggle")
                                                  .padding(4, 8)
                                                  .background(Color{0.8f, 0.9f, 1, 1})}),
                          ui::Text(summary).id("summary"),
                      })
        .id("app")
        .padding(12)
        .gap(12)
        .background(Color{0.95f, 0.95f, 0.95f, 1});
}

// Deliberately synthetic marks for placeholder glyph IDs, not a real font.
// The rasterizer outlives the cache, which outlives the capture adapter.
struct SyntheticGlyphs final : GlyphRasterizer {
    std::uint64_t face_revision(FontId font) const override { return font.value == 0 ? 1 : 0; }
    Result<GlyphBitmap> rasterize(const GlyphRasterRequest& request) override {
        GlyphBitmap bitmap{5, 7, 0, 7, std::vector<std::uint8_t>(35)};
        for (std::size_t i = 0; i < bitmap.coverage.size(); ++i)
            bitmap.coverage[i] = (request.glyph >> (i % 21)) & 1 ? 255 : 0;
        return {std::move(bitmap), {}};
    }
};
} // namespace

int main() {
    try {
        constexpr Size viewport{480, 180};
        PlaceholderTextShaper text;
        // The application's own data. The runtime never writes it; the command's accepted work does.
        bool feature = false;

        // One runtime lifetime; these weak state/derived handles expire with it.
        ui::Runtime app({.viewport = viewport, .text = &text});
        const auto enabled = app.state("enabled", feature);
        const auto summary = app.computed("summary", [enabled] {
            return enabled.read() ? std::string("Feature enabled") : std::string("Feature disabled");
        });
        // The command proposes the new observation; the application value changes only once the
        // replacement presentation is accepted.
        app.command(ui::Command("app.toggle", "Toggle feature").run([&](ui::Change& change) {
            const bool next = !enabled.read();
            change.set(enabled, next);
            change.on_accept([&feature, next] { feature = next; });
        }));
        take(app.mount(FirstApp(enabled, summary)));
        const auto summary_name = [&] { return take(app.semantic("summary")).name; };

        SyntheticGlyphs raster;
        GlyphCache cache(raster);
        CpuFrameCapture frames(&cache);
        const auto extent = take(capture_extent(viewport, 1));
        auto capture = [&] { return take(frames.capture({0, viewport, 1, extent, &app.frame(), 0us})); };
        const auto initial = capture();
        require(summary_name() == "Feature disabled", "Initial summary differs");
        std::cout << summary_name() << '\n';

        // A native host maps Tab/D-pad and Enter/A to logical input here.
        // This window-free example supplies those normalized events itself.
        std::size_t executed = 0;
        auto input = [&](InputEvent event, CommandSource source) {
            executed += take(app.dispatch(event, source)).executions.size();
        };
        input({1us, FocusNext{}}, CommandSource::keyboard);
        input({2us, Activate{}}, CommandSource::keyboard);
        require(feature && summary_name() == "Feature enabled", "Keyboard toggle differs");
        const auto changed = capture();
        require(changed != initial && capture() == changed, "CPU capture differs");
        std::cout << summary_name() << '\n';
        // Focus is recovered by the Checkbox's author ID in each replacement.
        input({3us, Activate{}}, CommandSource::gamepad);
        require(!feature && executed == 2 && app.focused() == "toggle" && summary_name() == "Feature disabled",
                "Gamepad toggle or focus recovery differs");
        require(capture() == initial, "Restored CPU image differs");
        std::cout << summary_name() << '\n'
                  << "2 host commands; " << extent.width << 'x' << extent.height
                  << " RGBA8 capture in memory (placeholder text, synthetic glyphs; no window)\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
