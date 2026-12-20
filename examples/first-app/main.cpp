#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/ui/document_reload.hpp>
#include <fstream>
#include <iostream>
#include <sstream>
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
ui::Element FirstApp(ui::Binding<bool> enabled, ui::Value<std::string> summary) {
    return ui::Column({
                          ui::Text("My first app"),
                          Field({"Feature"}, {ui::Checkbox("Enable feature", enabled)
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

// The view source beside this file, whose path CMake passes in.
std::string read_view() {
    std::ifstream file(FIRST_APP_VIEW, std::ios::binary);
    require(bool(file), "Cannot read " FIRST_APP_VIEW);
    std::ostringstream source;
    source << file.rdbuf();
    return source.str();
}
// The source with its one `from` replaced by `to`, as an author's edit would leave it.
std::string edit(std::string source, std::string_view from, std::string_view to) {
    const auto at = source.find(from);
    require(at != std::string::npos, "The edit's text is missing from the view");
    return source.replace(at, from.size(), to);
}

// Runs the scripted session on one runtime, mounting the C++ composition or the loaded view, and returns the
// captures it checked. Prints the presented summaries to `out` when given. A loaded view is then reloaded after
// edits to its source.
std::vector<CapturedImage> run(const ui::LoadedView* view, std::ostream* out) {
    constexpr Size viewport{480, 180};
    PlaceholderTextShaper text;
    // One runtime lifetime; these weak state/derived handles expire with it.
    ui::Runtime app({.viewport = viewport, .text = &text});
    const auto enabled = app.state("enabled", false);
    const auto summary = app.computed("summary", [enabled] {
        return enabled.read() ? std::string("Feature enabled") : std::string("Feature disabled");
    });
    // The bound Checkbox requests the generated command state.enabled, which toggles the state only
    // through a change the runtime accepts together with the replacement presentation. The view's
    // `bind(enabled)` and `summary` name the runtime's state and computed value.
    if (view)
        take(app.mount(*view));
    else
        take(app.mount(FirstApp(ui::bind(enabled), summary)));
    const auto summary_name = [&] { return take(app.semantic("summary")).name; };
    const auto print = [&] {
        if (out) *out << summary_name() << '\n';
    };

    SyntheticGlyphs raster;
    GlyphCache cache(raster);
    CpuFrameCapture frames(&cache);
    const auto extent = take(capture_extent(viewport, 1));
    auto capture = [&] { return take(frames.capture({0, viewport, 1, extent, &app.frame(), 0us})); };
    const auto initial = capture();
    require(summary_name() == "Feature disabled", "Initial summary differs");
    print();

    // A native host maps Tab/D-pad and Enter/A to logical input here.
    // This window-free example supplies those normalized events itself.
    std::size_t executed = 0;
    auto input = [&](InputEvent event, CommandSource source) {
        executed += take(app.dispatch(event, source)).executions.size();
    };
    input({1us, FocusNext{}}, CommandSource::keyboard);
    // The focused Checkbox shows the focus color on its marker edge.
    const auto focused = capture();
    require(focused != initial, "Focused CPU image differs");
    input({2us, Activate{}}, CommandSource::keyboard);
    require(enabled.read() && summary_name() == "Feature enabled", "Keyboard toggle differs");
    const auto changed = capture();
    require(changed != initial && capture() == changed, "CPU capture differs");
    print();
    // Focus is recovered by the Checkbox's author ID in each replacement.
    input({3us, Activate{}}, CommandSource::gamepad);
    require(!enabled.read() && executed == 2 && app.focused() == "toggle" && summary_name() == "Feature disabled",
            "Gamepad toggle or focus recovery differs");
    require(capture() == focused, "Restored CPU image differs");
    print();
    if (out)
        *out << "2 commands; " << extent.width << 'x' << extent.height
             << " RGBA8 capture in memory (placeholder text, synthetic glyphs; no window)\n";
    if (!view) return {initial, changed};

    // A host reloads the view when its source is edited, such as when the author saves it. The accepted edit keeps
    // the state and focus; the next one misspells the state, so it is rejected and the edited view stays.
    const auto source = edit(read_view(), "text: summary", "text: \"Summary: \" + summary");
    take(app.reload(take(ui::Runtime::load_view(source, "first-app.kumihimo"))));
    require(summary_name() == "Summary: Feature disabled" && !enabled.read() && app.focused() == "toggle",
            "The reloaded view did not keep the state and focus");
    const auto mistake = edit(source, "bind(enabled)", "bind(enable)");
    const auto rejected = app.reload(take(ui::Runtime::load_view(mistake, "first-app.kumihimo")));
    require(!rejected && rejected.diagnostics.front().code == "view_name" && rejected.diagnostics.front().source,
            "A misspelled state was not rejected");
    // The diagnostic locates the misspelled name, by line and column, in the source the author edited.
    const auto at = text_position(mistake, rejected.diagnostics.front().source->location.span.begin);
    const auto misspelled = text_position(mistake, mistake.find("bind(enable)"));
    require(at && misspelled && at->line == misspelled->line && at->column == misspelled->column,
            "The rejection did not locate the misspelled name");
    input({4us, Activate{}}, CommandSource::keyboard);
    require(enabled.read() && summary_name() == "Summary: Feature enabled" && app.focused() == "toggle",
            "The edited view stopped taking input after a rejected reload");
    return {initial, changed};
}
} // namespace

int main() {
    try {
        const auto composed = run(nullptr, &std::cout);
        // The same FirstApp written in first-app.kumihimo: loading parses it, and mounting binds its names.
        const auto view = take(ui::Runtime::load_view(read_view(), "first-app.kumihimo"));
        require(run(&view, nullptr) == composed, "The view's captures differ from the C++ composition's");
        std::cout << "first-app.kumihimo presents the same captures, then reloads an edit and rejects a mistake\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
