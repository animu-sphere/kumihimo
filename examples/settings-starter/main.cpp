#include <kumihimo/ui/runtime.hpp>
#include <kumihimo/render/cpu_renderer.hpp>
#include <kumihimo/replay/replay_serialization.hpp>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <functional>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <variant>
#include "view_watch.hpp"
#ifdef SETTINGS_STARTER_AGENT_RPC
#include <kumihimo/agent_rpc/local.hpp>
#include <kumihimo/agent_rpc/mcp.hpp>
#include <condition_variable>
#include <mutex>
#include <thread>
#endif
#ifdef _WIN32
#include "native_win32.hpp"
#endif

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

// Application styles are reusable declarations, separate from composition.
StyleSheet application_styles() {
    return {
        {{StyleSelector::of_class("form"),
          {.padding = Edges{12, 12, 12, 12}, .gap = 12.f, .background = Color{0.95f, 0.95f, 0.98f, 1}}},
         {StyleSelector::of_class("control"), {.padding = Edges{4, 8, 4, 8}, .background = Color{0.8f, 0.9f, 1, 1}}},
         {StyleSelector::of_class("status"), {.color = Color{0.25f, 0.3f, 0.4f, 1}}}}};
}
struct FieldProps {
    std::string label;
    float gap = 12;
};
ui::Element Field(FieldProps props, std::vector<ui::Element> children) {
    return ui::Row({ui::Text(std::move(props.label)), ui::Column(std::move(children))}).gap(props.gap);
}
// A caption above the controls, which stacked/field.kumihimo writes as its own Field.
ui::Element StackedField(std::string label, std::vector<ui::Element> children) {
    children.insert(children.begin(), ui::Text(std::move(label)).classes({"status"}));
    return ui::Column(std::move(children)).gap(4);
}
// The categories: an ID that names the section's Button and the argument it selects with, and the label it shows.
struct Section {
    std::string id, label;
};
const std::vector<Section> sections{{"account", "Account"}, {"feature", "Feature"}, {"about", "About"}};
// The ID of a category's Button, as its instance qualifies it.
std::string category_button(std::string_view section) { return "categories/" + std::string(section) + "/select"; }
// The categories as the records settings.kumihimo repeats over, with the same `id` and `label` fields.
std::vector<ui::ViewRecord> section_records() {
    std::vector<ui::ViewRecord> records;
    for (const auto& [id, label] : sections) records.push_back({{"id", id}, {"label", label}});
    return records;
}
constexpr ui::SliderRange volume_range{0, 100, 5};
constexpr ui::NumberRange scale_range{.75, 2, .25}; // The interface scale's decimal stops.
constexpr ui::SplitPaneLimits pane_limits{96, 240, 8};
const std::vector<ui::ComboBoxOption> densities{
    {"compact", "Compact"}, {"comfortable", "Comfortable"}, {"spacious", "Spacious"}};
constexpr std::size_t username_limit = 24; // Bytes of UTF-8.
// The form's scroll box as the runtime laid it out, and the thumb's hover and focus feedback.
struct ScrollbarView {
    ui::ScrollBox form;
    bool hovered = false, focused = false;
};
// The commands the form's Buttons and scrollbar request, as the runtime registered them.
struct SettingsCommands {
    ui::CommandHandle apply, cancel, scroll;
    ui::CommandHandle select; // Takes the chosen section's `id`.
};
// Constructor arguments say what each control means and does; modifiers give it an ID, classes and layout.
ui::Element Settings(const ui::Scope& scope, const std::string& selected, ui::Binding<TextEditState> username,
                     ui::Binding<bool> enabled, ui::Value<std::string> summary, ui::Value<std::string> saved,
                     ui::Binding<std::string> theme, ui::Binding<bool> theme_open, ui::Binding<int> volume,
                     ui::Binding<float> scale, ui::Binding<float> sidebar, ui::Binding<std::string> about,
                     ui::Binding<std::string> density, const ScrollbarView& scrollbar,
                     const SettingsCommands& commands) {
    // Each category is an instance of its section's key, so its Button is `categories/<section>/select`.
    auto choices = ui::ForEach(
        scope.child("categories"), sections, [](const Section& section) { return section.id; },
        [&](const ui::Scope& row, const Section& section) {
            return ui::Button((selected == section.id ? "* " : "") + section.label,
                              commands.select.with({{"id", section.id}}))
                .id(row.id("select"))
                .classes({"control"});
        });
    std::vector<ui::Element> rows{ui::Text("Section " + selected).id("selected-section").classes({"status"})};
    if (selected == "account")
        rows.push_back(Field({"Account"}, {ui::TextInput("Username", username).id("username").classes({"control"})}));
    else if (selected == "feature")
        rows.push_back(Field({"Feature"}, {ui::Checkbox("Enable feature", enabled).id("toggle").classes({"control"})}));
    else
        rows.push_back(Field({"About"}, {ui::Tabs("About", about, {{"help", "Help"}, {"version", "Version"}},
                                                  {about.state().read() == "help"
                                                       ? ui::Text("Apply saves the whole draft.").id("section-help")
                                                       : ui::Text("Settings starter 1.0").id("section-version")})
                                             .id("about")}));
    rows.push_back(
        ui::Dropdown("Theme", theme, {{"system", "System"}, {"light", "Light"}, {"dark", "Dark"}}, theme_open)
            .id("theme")
            .classes({"control"}));
    rows.push_back(ui::Text(summary).id("summary").classes({"status"}));
    rows.push_back(ui::Row({ui::Button("Apply", commands.apply)
                                .id("apply")
                                .classes({"control"})
                                .background(Color{0.6f, 0.75f, 0.95f, 1}),
                            ui::Button("Cancel", commands.cancel).id("cancel").classes({"control"})})
                       .gap(12));
    rows.push_back(ui::Text(saved).id("save-result").classes({"status"}));
    rows.push_back(StackedField("Levels", {ui::Slider("Volume", volume, volume_range).id("volume").classes({"control"}),
                                           ui::Slider("Scale", scale, scale_range).id("scale").classes({"control"})}));
    // The ComboBox's field sits in the form; its list is composed under the root after ordinary content.
    // Whether the list is open is state of the ComboBox's own instance, not of the application.
    const auto density_scope = scope.child("density");
    auto density_parts = ui::ComboBox("Density", density, densities, ui::bind(density_scope.state("open", false)),
                                      {.node = {.id = density_scope.path(), .classes = {"control"}}});
    rows.push_back(std::move(density_parts.field));
    return ui::Column(
               {ui::Text("Settings"),
                ui::HorizontalSplitPane(
                    ui::ScrollView(std::move(choices)).id("categories").height(64).gap(12),
                    ui::Row(
                        {ui::ScrollView(std::move(rows)).id("settings-form").width(0).height(144).gap(12).grow(1),
                         ui::VerticalScrollbar(
                             "Settings scroll", scrollbar.form.viewport.height, scrollbar.form.geometry,
                             commands.scroll,
                             {.target = "settings-form", .hovered = scrollbar.hovered, .focused = scrollbar.focused})
                             .id("settings-scrollbar")}),
                    sidebar, {.limits = pane_limits, .label = "Resize sidebar"})
                    .id("settings-panes")
                    .height(144),
                std::move(density_parts.list)})
        .id("settings")
        .classes({"form"});
}

// Saved settings are owned values, never UI references.
struct SettingsData {
    std::string username;
    bool feature = false;
    std::string theme = "system";
    int volume = 50;
    float scale = 1;                     // Saved and restored with the draft; the saved result does not name it.
    std::string density = "comfortable"; // Saved and restored like the scale.
    bool operator==(const SettingsData&) const = default;
};
std::string saved_caption(std::size_t count, const SettingsData& data) {
    return "Saved " + std::to_string(count) + ": " + data.username +
           (data.feature ? "; feature enabled" : "; feature disabled") + "; theme " + data.theme + "; volume " +
           std::to_string(data.volume);
}

constexpr Size viewport{640, 240};
// Whether a control lies wholly inside the clip of the scroll boxes around it.
bool revealed(const GeometryObservation& geometry) {
    if (!geometry.clip) return true;
    const auto& box = geometry.border_box;
    const auto& clip = *geometry.clip;
    constexpr float slack = .01f;
    return box.origin.x >= clip.origin.x - slack && box.origin.y >= clip.origin.y - slack &&
           box.origin.x + box.size.width <= clip.origin.x + clip.size.width + slack &&
           box.origin.y + box.size.height <= clip.origin.y + clip.size.height + slack;
}
Point center(Rect rect) { return {rect.origin.x + rect.size.width / 2, rect.origin.y + rect.size.height / 2}; }
// Placeholder glyph bit marks. Rasterizer -> cache -> capture borrowing order.
struct SyntheticGlyphs final : GlyphRasterizer {
    std::uint64_t face_revision(FontId font) const override { return font.value == 0 ? 1 : 0; }
    Result<GlyphBitmap> rasterize(const GlyphRasterRequest& request) override {
        GlyphBitmap bitmap{5, 7, 0, 7, std::vector<std::uint8_t>(35)};
        for (std::size_t i = 0; i < bitmap.coverage.size(); ++i)
            bitmap.coverage[i] = (request.glyph >> (i % 21)) & 1 ? 255 : 0;
        return {std::move(bitmap), {}};
    }
};
// How one run of the Settings session is driven.
struct RunOptions {
    const ui::LoadedView* view = nullptr; // Mounted instead of the C++ composition.
    ui::ViewSources sources;              // The view's files, which the reload check saves and watches.
    std::ostream* out = nullptr;          // Receives the observed names and the summary.
    std::string_view native;              // "--native" or one of its smokes opens a window instead of the script.
    const char* record = nullptr;         // Where the scripted sequence's Replay JSON recording is saved.
    std::function<void(std::string_view, Size, const UiDrawList&)> frame_observer = [](auto, auto, const auto&) {};
    std::string_view agent; // "--agent-stdio" or "--agent-mcp" serves the form to the parent process instead.
    // "--agent-local <name>" lets other processes of this user connect by that name, to the window or without one.
    std::string_view agent_name;
    settings_watch::ViewWatch* watch = nullptr; // With a window: reloads the view when one of its files is saved.
};
#ifdef SETTINGS_STARTER_AGENT_RPC
// The host decides what a caller may do: here everything but scrolling, which the runtime does as needed. `frames`
// renders the pictures a caller takes, and `text` is the runtime's own service, for playing recordings back.
agent::SessionOptions agent_options(FrameCapture& frames, TextShaper& text) {
    return {.exposure = {.access = agent::Access::operate, .commands = {{"settings.scroll", agent::Access::read}}},
            .frames = &frames,
            .recording = agent::RecordingOptions{.environment = {}, .text = &text}};
}
// Serves the form without a window until standard input closes: to the process that started this one, or by name.
// `settle` runs after each request, as it does after a person's input.
void serve_agent(ui::Runtime& app, TextShaper& text, bool mcp, std::string_view name,
                 const std::function<void()>& settle) {
    // Without a window its pictures show the placeholder glyph marks the scripted sequence captures too.
    SyntheticGlyphs raster;
    GlyphCache cache(raster);
    CpuFrameCapture frames(&cache);
    agent::Session session(app, agent_options(frames, text));
    std::mutex mutex;
    std::condition_variable changed;
    bool posted = false, ended = false;
    const auto signal = [&](bool& what) {
        {
            const std::lock_guard lock(mutex);
            what = true;
        }
        changed.notify_one();
    };
    agent::RequestQueue queue(8, [&] { signal(posted); });
    // Reading blocks, so it has a thread; the requests themselves run here, on the runtime's thread.
    std::unique_ptr<agent_rpc::LocalServer> server;
    if (!name.empty()) {
        server = take(agent_rpc::LocalServer::listen(queue, name));
        std::cout << server->address() << std::endl;
    }
    std::jthread reader([&] {
        if (server)
            while (std::cin.get() != std::char_traits<char>::eof()) {
            }
        else if (mcp)
            agent_rpc::mcp::serve_stdio(queue, {.name = "settings-starter",
                                                .version = "1.0.0",
                                                .instructions = "The application is a settings form. Edits are a draft "
                                                                "until settings.apply saves them."});
        else
            agent_rpc::serve_stdio(queue);
        signal(ended);
    });
    for (;;) {
        {
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] { return posted || ended; });
            if (!posted) return;
            posted = false;
        }
        // Settling can change the UI once more, which a client may be waiting for.
        while (queue.drain(session)) settle();
    }
}
#endif

// Runs the Settings session on one runtime, from the C++ composition or from a loaded view, and returns the native
// window's exit status, or 0 with the frames the scripted sequence left accepted.
int run(const RunOptions& options, std::vector<UiDrawList>& accepted) {
    const bool native = !options.native.empty();
    auto& out = *options.out;
    const auto sheet = application_styles();
    PlaceholderTextShaper text;
    // One runtime lifetime; these weak state and derived handles expire with it.
    // The clipboard of the scripted session and of the native smoke, kept in memory. The window uses the platform's.
    std::string clipboard;
    ui::RuntimeClipboard clipboard_service{[&]() -> Result<std::string> { return {clipboard, {}}; },
                                           [&](std::string_view copied) {
                                               clipboard = copied;
                                               return std::vector<Diagnostic>{};
                                           }};
    auto double_click_time = TextPointerDispatcher::default_double_click_time;
    // The window shows the caret and selection; the scripted session's frames are compared with its recording's.
    std::optional<ui::TextEditingLook> text_editing;
#ifdef _WIN32
    HWND clipboard_owner = nullptr; // The window, once it is open.
    if (options.native == "--clipboard-smoke") settings_native::require_private_clipboard();
    if (native && options.native != "--native-smoke")
        clipboard_service = {
            [&] { return settings_native::clipboard::read(clipboard_owner); },
            [&](std::string_view copied) { return settings_native::clipboard::write(clipboard_owner, copied); }};
    if (native) {
        double_click_time = settings_native::double_click_time();
        text_editing = {.blink = settings_native::caret_blink()};
    }
#endif
    ui::Runtime app({.viewport = viewport,
                     .text = &text,
                     .sheet = &sheet,
                     .clipboard = clipboard_service,
                     .double_click_time = double_click_time,
                     .text_editing = text_editing});
    // The draft and UI state the form is composed from. Commands stage changes to them, and the runtime
    // writes them back if the replacement presentation fails.
    const auto username = app.state("username", take(make_text_edit_state(1, "Ada")));
    const auto enabled = app.state("enabled", false);
    const auto theme = app.state("theme", std::string("system"));
    const auto volume = app.state("volume", 50);
    const auto scale = app.state("scale", 1.f);
    const auto density = app.state("density", std::string("comfortable"));
    const auto about_tab = app.state("about", std::string("help"));
    const auto saved = app.state("save-result", std::string("Not saved"));
    const auto selected = app.state("selected", std::string("account"));
    const auto theme_open = app.state("theme_open", false);
    const auto sidebar = app.state("sidebar", 140.f);
    const auto bar_hovered = app.state("scrollbar-hovered", false);
    const auto bar_focused = app.state("scrollbar-focused", false);
    const auto summary = app.computed("summary", [username, enabled] {
        return "User " + username.read().text + (enabled.read() ? "; feature enabled" : "; feature disabled");
    });
    const auto draft = [&] {
        return SettingsData{username.read().text, enabled.read(), theme.read(),
                            volume.read(),        scale.read(),   density.read()};
    };
    // The application's own data. Only a command's accepted work changes it.
    SettingsData applied = draft();
    std::vector<SettingsData> saves;
    // The host's audio output, which previews the volume as soon as a change to it is accepted, while Apply
    // saves the draft.
    int output_volume = volume.read();

    // Rules on the bound states, without a hand-written command: every change that stages a username is checked
    // against the limit, and every accepted volume, including Cancel's restore, reaches the output.
    require(app.validate(username,
                         [](TextEditState& value, ui::Change& change) {
                             if (value.text.size() > username_limit)
                                 change.fail("settings_username",
                                             "Use at most " + std::to_string(username_limit) + " bytes.");
                         })
                    .empty() &&
                app.on_accept(volume, [&](const int& value) { output_volume = value; }).empty(),
            "State rules rejected");

    // Each registration returns the handle the form's controls request, so no action name is spelled twice.
    const auto command = [&](std::string id, std::string label, std::function<void(ui::Change&)> run) {
        return take(app.command(ui::Command(std::move(id), std::move(label)).run(std::move(run))));
    };
    const auto apply = command("settings.apply", "Apply settings", [&](ui::Change& change) {
        const auto data = draft();
        change.set(saved, saved_caption(saves.size() + 1, data));
        // One owned copy, appended only once the presentation showing it is accepted.
        change.on_accept([&, data] {
            saves.push_back(data);
            applied = data;
        });
    });
    const auto cancel = command("settings.cancel", "Cancel pending settings", [&](ui::Change& change) {
        // Restore through the public edit API, keeping the owner and advancing the revision.
        const auto current = username.read();
        auto selection =
            edit_text(current, {current.owner, current.revision, TextEditSelection{0, current.text.size()}});
        auto restored = selection ? edit_text(*selection.value, {current.owner, selection.value->revision,
                                                                 TextEditInsert{applied.username}})
                                  : std::move(selection);
        if (!restored) return change.fail(restored.diagnostics.front().code, restored.diagnostics.front().message);
        change.set(username, *restored.value);
        change.set(enabled, applied.feature);
        change.set(theme, applied.theme);
        change.set(volume, applied.volume);
        change.set(scale, applied.scale);
        change.set(density, applied.density);
    });
    // The runtime requests the form's offset itself before this runs; accepting it needs nothing more.
    const auto scroll = command("settings.scroll", "Scroll settings", [](ui::Change&) {});
    // One command selects any section: each category Button requests it with its section's ID, which the
    // parameter's choices validate.
    CommandParameter section{.name = "id", .type = CommandParameterType::enumeration};
    for (const auto& [id, label] : sections) section.choices.push_back(id);
    const auto select = take(
        app.command(ui::Command("settings.select", "Select section").parameter(section).run([&](ui::Change& change) {
            change.set(selected, std::get<std::string>(change.arguments().at("id")));
        })));
    const SettingsCommands registered{apply, cancel, scroll, select};

    // The names a loaded view binds itself, the same for the view mounted and every view reloaded later. Its other
    // names resolve to the runtime's states, summary and commands of the same name.
    const auto bound = [&](ui::LoadedView view) {
        view.value("saved", saved)
            .list("sections", section_records())
            .bind("scrollbar_hovered", bar_hovered)
            .bind("scrollbar_focused", bar_focused);
        return view;
    };
    if (options.view)
        take(app.mount(bound(*options.view)));
    else
        take(app.mount([&](const ui::Scope& root) {
            // Bound controls request generated commands that stage each change without a hand-written command:
            // state.username edits, state.enabled toggles, state.volume, state.scale and state.sidebar take the
            // Sliders' stops and the handle's size, state.theme_open opens the theme choices, state.theme.<key>
            // chooses one, state.about.<key> shows an About tab, local.density.open opens the density list and
            // state.density.<key> chooses a density. The runtime routes the density list's keys and presses.
            return Settings(
                root, selected.read(), ui::bind(username), ui::bind(enabled), summary, saved, ui::bind(theme),
                ui::bind(theme_open), ui::bind(volume), ui::bind(scale), ui::bind(sidebar), ui::bind(about_tab),
                ui::bind(density),
                {app.scroll("settings-form").value_or(ui::ScrollBox{}), bar_hovered.read(), bar_focused.read()},
                registered);
        }));

    std::size_t commands = 0;     // Commands run, including failed ones.
    std::optional<Point> pointer; // The last pointer position, for the thumb's hover feedback.
    const auto at = [&](Point position) -> std::optional<std::string> {
        const auto target = resolve_target(app.inspection(), PointTarget{position});
        if (!target) return std::nullopt;
        return app.inspection().elements[target.value->index].id;
    };
    // Whether the density list is open, which only its own instance and the presentation know.
    const auto density_open = [&] { return take(app.semantic("density")).expanded == true; };
    // Brings what the form is composed from in line with the accepted presentation. Layout can clamp the
    // sidebar, for example in a narrower window; keeping the clamped width as the application's makes the
    // handle's label name the width shown, and a wider window keeps it. The thumb's colors follow hover and
    // focus, which change without a command.
    std::vector<UiDrawList> presented; // Each frame the scripted sequence leaves accepted, once recording starts.
    const auto settle = [&] {
        const auto split = app.split("settings-panes");
        const bool hovered = pointer && at(*pointer) == "settings-scrollbar-thumb";
        const bool focused = app.focused() == "settings-scrollbar-thumb";
        if ((split && *split != sidebar.read()) || hovered != bar_hovered.read() || focused != bar_focused.read())
            take(app.update([&](ui::Change& change) {
                if (split) change.set(sidebar, *split);
                change.set(bar_hovered, hovered);
                change.set(bar_focused, focused);
            }));
        if (!presented.empty() && presented.back() != app.frame()) presented.push_back(app.frame());
    };
    auto input = [&](InputEvent event, CommandSource source = CommandSource::keyboard) {
        require(validate(event).empty(), "Invalid normalized input");
        std::visit(
            [&](const auto& data) {
                using T = std::decay_t<decltype(data)>;
                if constexpr (std::is_same_v<T, PointerMove> || std::is_same_v<T, PointerDown> ||
                              std::is_same_v<T, PointerUp> || std::is_same_v<T, Scroll>)
                    pointer = data.position;
                else if constexpr (std::is_same_v<T, PointerCancel> || std::is_same_v<T, Cancel>)
                    pointer.reset();
            },
            event.data);
        // Cancel or a plain Escape closes the theme choices through the trigger's command, unless a drag
        // takes it first.
        const auto* key = std::get_if<KeyDown>(&event.data);
        const bool dismiss = std::holds_alternative<Cancel>(event.data) ||
                             (key && key->key == Key::escape && key->modifiers == Modifiers{} && !key->repeat);
        if (theme_open.read() && dismiss && !app.captured())
            commands += take(app.activate("theme-trigger", source)).executions.size();
        else {
            const auto update = take(app.dispatch(event, source));
            commands += update.executions.size();
            // Such as a clipboard without text, which changes nothing.
            for (const auto& diagnostic : update.diagnostics)
                std::cerr << diagnostic.code << ": " << diagnostic.message << '\n';
        }
        settle();
        require(output_volume == volume.read(), "The output volume did not follow the accepted volume");
    };
    settle();

    auto geometry = [&](std::string_view id) -> const GeometryObservation& {
        const auto target = take(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)}));
        const auto& found = app.inspection().elements[target.index].geometry;
        require(found.has_value(), "Missing geometry");
        return *found;
    };
    auto focused = [&](const char* id) {
        require(app.focused() == id, "Unexpected focus");
        require(revealed(geometry(id)), "Navigation did not reveal the focused control");
    };
    auto offset = [&](const char* pane) { return app.scroll(pane)->geometry.offset; };
    auto offsets = [&] { return std::pair{offset("categories"), offset("settings-form")}; };
    auto handle_label = [&] { return "Resize sidebar: " + std::to_string(sidebar.read()) + " logical units"; };

#ifdef SETTINGS_STARTER_AGENT_RPC
    if (!options.agent.empty() || (!options.agent_name.empty() && !native)) {
        serve_agent(app, text, options.agent == "--agent-mcp", options.agent_name, settle);
        return 0;
    }
#endif
#ifdef _WIN32
    if (native) {
        settings_native::Glyphs glyphs;
        GlyphCache native_cache(glyphs);
        CpuFrameCapture native_frames(&native_cache);
        settings_native::Window window;
        window.input = [&](InputEvent event, CommandSource source) {
            clipboard_owner = window.handle;
            input(std::move(event), source);
        };
        const auto origin = std::chrono::steady_clock::now();
        const auto clock = [origin] {
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - origin).count();
        };
        // The caret blinks on the time each frame is painted for, and one timer paints its next change.
        window.changes_in = [&]() -> std::optional<double> {
            const auto at = app.caret_changes_at();
            return at ? std::optional(*at - clock()) : std::nullopt;
        };
        window.settings_changed = [&] { app.caret_blink(settings_native::caret_blink()); };
        window.capture = [&] {
            take(app.advance(clock()));
            return take(native_frames.capture({static_cast<std::size_t>(app.inspection().generation), app.viewport(), 1,
                                               take(capture_extent(app.viewport(), 1)), &app.frame(), 0us}));
        };
        window.focused = [&]() -> std::optional<Rect> {
            const auto target = app.focused();
            if (!target || !revealed(geometry(*target))) return {};
            return geometry(*target).border_box;
        };
        // The runtime routes IME sessions to the focused text field and says where the IME's windows belong.
        window.editing = [&] { return app.editing(); };
        window.composition = [&](settings_native::Window::ImeEvent event) {
            using Kind = settings_native::Window::ImeKind;
            using Step = ui::ImeStep::Kind;
            const auto step = event.kind == Kind::start    ? Step::start
                              : event.kind == Kind::update ? Step::update
                              : event.kind == Kind::commit ? Step::commit
                                                           : Step::cancel;
            take(app.ime({step, std::move(event.text), event.caret, std::move(event.clauses)}));
            settle();
        };
        window.caret = [&] { return app.caret(); };
        window.candidate_anchor = [&] { return app.candidate_anchor(); };
        window.resized = [&](Size available) {
            take(app.resize(available));
            settle();
        };
        window.resize_cursor = [&](Point point) {
            const auto handle = app.semantic("settings-panes-handle");
            return handle && handle.value->enabled &&
                   (app.captured() == "settings-panes" || at(point) == "settings-panes-handle");
        };
        auto smoke = [&](settings_native::Window& native_window) {
            auto key = [&](WPARAM code) { native_window.message(WM_KEYDOWN, code, 1); };
            auto seek = [&](const char* id) {
                for (int i = 0; i < 24; ++i) {
                    if (app.focused() == id) {
                        focused(id);
                        return;
                    }
                    key(VK_TAB);
                }
                throw std::runtime_error(std::string("Native Tab cannot reach ") + id);
            };
            auto middle = [&](const char* id) { return native_window.physical(center(geometry(id).border_box)); };
            auto mouse = [&](UINT type, POINT point) {
                native_window.message(type, type == WM_LBUTTONDOWN ? MK_LBUTTON : 0, MAKELPARAM(point.x, point.y));
            };
            auto click = [&](const char* id) {
                const auto point = middle(id);
                mouse(WM_LBUTTONDOWN, point);
                mouse(WM_LBUTTONUP, point);
            };
            auto wheel = [&](const char* pane, short delta) {
                auto point = middle(pane);
                ClientToScreen(native_window.handle, &point);
                native_window.message(WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(delta)),
                                      MAKELPARAM(point.x, point.y));
            };
            require(native_window.presentations > 0, "Native window did not present");
            const auto glyph = take(native_cache.get({{}, 'A', 16 * 64}));
            require(std::any_of(glyph->coverage.begin(), glyph->coverage.end(), [](auto value) { return value != 0; }),
                    "Native glyph coverage is empty");
            seek("username");
            const auto before_click = username.read();
            click("username");
            key(VK_RETURN);
            require(username.read() == before_click && window.editing(),
                    "A TextInput click or Enter changed the username");
            require(app.caret_changes_at() || GetCaretBlinkTime() == INFINITE,
                    "A focused field's caret does not blink");
            for (const wchar_t unit : std::wstring_view(L" 本\U0001f600")) native_window.message(WM_CHAR, unit);
            require(username.read().text == "Ada 本😀", "Native UTF-16 text mapping differs");
            // Injected IME session: the window reads strings from these services instead of an IME.
            std::wstring preedit, result;
            LONG cursor = 0;
            std::vector<DWORD> notifications;
            native_window.ime_string = [&](DWORD kind) -> std::optional<std::wstring> {
                return kind == GCS_RESULTSTR ? result : preedit;
            };
            native_window.ime_cursor = [&] { return cursor; };
            native_window.ime_notify = [&](DWORD action) { notifications.push_back(action); };
            auto compose = [&](std::wstring text, LONG at) {
                preedit = std::move(text);
                cursor = at;
                native_window.message(WM_IME_COMPOSITION, 0, GCS_COMPSTR | GCS_CURSORPOS);
            };
            require(native_window.ime_attached(), "The focused username did not attach the IME");
            native_window.message(WM_IME_STARTCOMPOSITION);
            compose(L"にほん", 3);
            require(app.composing() == "username" && username.read().text == "Ada 本😀" &&
                        username.read().composition->preedit == "にほん" &&
                        take(app.semantic("username")).value == "Ada 本😀にほん",
                    "Native composition did not present its preedit through the runtime");
            const auto placed = native_window.physical(app.caret()->origin);
            require(native_window.ime_area && native_window.ime_area->left == placed.x &&
                        native_window.ime_area->top == placed.y,
                    "Native candidate placement did not follow the preedit caret");
            result = L"日本";
            native_window.message(WM_IME_COMPOSITION, 0, GCS_RESULTSTR);
            native_window.message(WM_IME_ENDCOMPOSITION);
            require(!app.composing() && username.read().text == "Ada 本😀日本" && !username.read().composition,
                    "Native result did not commit once");
            native_window.message(WM_IME_STARTCOMPOSITION);
            compose(L"か", 1);
            native_window.message(WM_IME_ENDCOMPOSITION);
            require(!app.composing() && username.read().text == "Ada 本😀日本",
                    "Ending without a result kept the preedit");
            // A press on a category moves focus, and the runtime cancels the preedit the IME did not complete.
            native_window.message(WM_IME_STARTCOMPOSITION);
            compose(L"か", 1);
            // The first category a press reaches in the scrolled sidebar.
            const auto category = std::find_if(sections.begin(), sections.end(), [&](const Section& section) {
                return app.press_target(center(geometry(category_button(section.id)).border_box)) ==
                       category_button(section.id);
            });
            require(category != sections.end(), "No category takes a press");
            click(category_button(category->id).c_str());
            require(notifications.back() == CPS_CANCEL && !app.composing() && !username.read().composition &&
                        username.read().text == "Ada 本😀日本" && !window.editing() && !native_window.ime_attached(),
                    "Moving focus did not cancel the composition and detach the IME");
            seek("categories/account/select");
            key(VK_RETURN);
            seek("username");
            require(native_window.ime_attached(), "Returning to the username did not reattach the IME");
            native_window.ime_string = {};
            native_window.ime_cursor = {};
            native_window.ime_notify = {};
            const auto edited = username.read();
            seek("categories/feature/select");
            key(VK_RETURN);
            seek("toggle");
            click("toggle");
            require(enabled.read() && username.read() == edited && saves.empty(),
                    "Native category/toggle lost the draft");
            seek("theme-trigger");
            key(VK_SPACE);
            native_window.message(WM_KEYDOWN, VK_ESCAPE, 1 | (LPARAM{1} << 30));
            require(theme_open.read(), "Repeated Escape dismissed native choices");
            key(VK_ESCAPE);
            require(!theme_open.read() && theme.read() == "system", "Native Escape edited the preference");
            key(VK_SPACE);
            seek("theme-option-dark");
            key(VK_RETURN);
            require(theme.read() == "dark" && !theme_open.read(), "Native Dropdown did not select Dark");
            seek("volume");
            key(VK_END);
            key(VK_LEFT);
            require(volume.read() == 95 && username.read() == edited, "Native slider keyboard mapping differs");
            auto track = [&](float fraction) {
                const auto& rect = geometry("volume-track").border_box;
                return native_window.physical(
                    {rect.origin.x + 4 + fraction * (rect.size.width - 8), rect.origin.y + rect.size.height / 2});
            };
            mouse(WM_LBUTTONDOWN, track(.25f));
            require(GetCapture() == native_window.handle && app.captured() == "volume",
                    "Native slider did not capture the mouse");
            mouse(WM_MOUSEMOVE, track(2));
            require(volume.read() == 100, "Native outside-track drag did not clamp");
            mouse(WM_LBUTTONUP, track(.75f));
            require(volume.read() == 75 && GetCapture() != native_window.handle && !app.captured(),
                    "Native release/capture mapping differs");
            mouse(WM_LBUTTONDOWN, track(.5f));
            ReleaseCapture();
            const auto cancelled_volume = volume.read();
            mouse(WM_LBUTTONUP, track(1));
            require(volume.read() == cancelled_volume, "Capture loss executed a deferred slider edit");
            mouse(WM_LBUTTONDOWN, track(.75f));
            mouse(WM_LBUTTONUP, track(.75f));
            seek("settings-panes-handle");
            const auto split_draft = std::tuple{username.read(), draft(), saves, selected.read(), offsets()};
            key(VK_HOME);
            key(VK_RIGHT);
            require(sidebar.read() == 104, "Native SplitPane keyboard adjustment differs");
            auto split_point = middle("settings-panes-handle");
            require(window.resize_cursor(geometry("settings-panes-handle").border_box.origin),
                    "Native SplitPane did not expose a resize cursor");
            mouse(WM_LBUTTONDOWN, split_point);
            require(GetCapture() == native_window.handle && app.captured() == "settings-panes",
                    "Native SplitPane did not capture");
            split_point.x += static_cast<LONG>(std::lround(40.f * GetDpiForWindow(native_window.handle) / 96));
            mouse(WM_MOUSEMOVE, split_point);
            require(std::abs(sidebar.read() - 144) < 1 && app.captured() == "settings-panes",
                    "Native SplitPane drag lost logical coordinates or capture on replacement");
            ReleaseCapture();
            const auto cancelled_split = sidebar.read();
            split_point.x += 80;
            mouse(WM_LBUTTONUP, split_point);
            require(sidebar.read() == cancelled_split && !app.captured() &&
                        split_draft == std::tuple{username.read(), draft(), saves, selected.read(), offsets()},
                    "Native SplitPane cancellation changed pending edits, scroll or saves");
            seek("apply");
            const auto apply_point = middle("apply");
            mouse(WM_LBUTTONDOWN, apply_point);
            native_window.message(WM_CANCELMODE);
            mouse(WM_LBUTTONUP, apply_point);
            require(saves.empty(), "Cancelled native press executed Apply");
            key(VK_RETURN);
            const auto saved_draft = draft();
            require(saves == std::vector<SettingsData>{saved_draft} && saved_draft.volume == 75,
                    "Native Apply did not save exactly once");
            // Repeated activation must not append another save.
            native_window.message(WM_KEYDOWN, VK_RETURN, 1 | (LPARAM{1} << 30));
            require(saves.size() == 1, "Native activation auto-repeat saved twice");
            seek("categories/account/select");
            key(VK_RETURN);
            seek("username");
            native_window.message(WM_CHAR, '!');
            seek("volume");
            key(VK_HOME);
            seek("cancel");
            key(VK_RETURN);
            require(draft() == saved_draft && selected.read() == "account" && saves.size() == 1,
                    "Native Cancel lost applied values, category or saves");
            wheel("categories", -WHEEL_DELTA * 10);
            click("categories/about/select");
            require(selected.read() == "about" && draft() == saved_draft, "Native wheel/pointer did not reach About");
            wheel("settings-form", -WHEEL_DELTA * 10);
            require(offset("settings-form").y > 0, "Native wheel did not scroll the form");
            // Client size and DPI define the logical viewport, not a scaled fixed canvas.
            SetWindowPos(native_window.handle, nullptr, 0, 0, 1000, 620, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            RECT dpi_rect{};
            GetWindowRect(native_window.handle, &dpi_rect);
            dpi_rect.right += 40;
            native_window.message(WM_DPICHANGED, MAKEWPARAM(144, 144), reinterpret_cast<LPARAM>(&dpi_rect));
            RECT actual_rect{};
            GetWindowRect(native_window.handle, &actual_rect);
            require(actual_rect.right == dpi_rect.right && draft() == saved_draft,
                    "Native DPI resize lost bounds or draft");
            wheel("categories", WHEEL_DELTA * 10);
            click("categories/account/select");
            require(selected.read() == "account" && draft() == saved_draft,
                    "Resized pointer coordinates differ from presentation");
            seek("username");
            wheel("settings-form", -WHEEL_DELTA * 10);
            const auto user_scroll = offset("settings-form");
            require(!revealed(geometry("username")), "Native scroll-away fixture did not hide focus");
            SetWindowPos(native_window.handle, nullptr, 0, 0, 1100, 620, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            require(offset("settings-form") == user_scroll,
                    "Native resize revealed focus the user deliberately scrolled away from");
            seek("settings-panes-handle");
            key(VK_END);
            const auto large_split = sidebar.read();
            mouse(WM_LBUTTONDOWN, middle("settings-panes-handle"));
            SetWindowPos(native_window.handle, nullptr, 0, 0, 440, 420, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            require(!app.captured() && sidebar.read() < large_split && app.split("settings-panes") == sidebar.read() &&
                        take(app.semantic("settings-panes-handle")).name == handle_label() && draft() == saved_draft,
                    "Native resize did not cancel and clamp the SplitPane");
            const auto clamped_split = sidebar.read();
            SetWindowPos(native_window.handle, nullptr, 0, 0, 1000, 620, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            require(sidebar.read() == clamped_split && app.split("settings-panes") == clamped_split &&
                        saves.size() == 1,
                    "Native viewport growth restored an obsolete split or saved state");
            seek("username");
            native_window.message(WM_CHAR, 0xd83d);
            native_window.message(WM_KILLFOCUS);
            native_window.message(WM_CHAR, 0xde00);
            require(draft() == saved_draft, "Focus loss retained an incomplete surrogate pair");
            require(native_window.presentations > 10, "Native updates were not presented");
            out << "Native Settings smoke passed: window, text, IME, focus, scroll, Dropdown, Slider, SplitPane, Apply/Cancel and capture loss; "
                << native_window.presentations << " presentations\n";
        };
        if (options.native == "--native-smoke") return window.run(smoke);
        // The username exchanges text with another process through the Windows clipboard.
        if (options.native == "--clipboard-smoke")
            return window.run([&](settings_native::Window& native_window) {
                for (int i = 0; i < 24 && app.focused() != "username"; ++i)
                    native_window.message(WM_KEYDOWN, VK_TAB, 1);
                focused("username");
                const auto before = username.read().text;
                native_window.message(WM_KEYDOWN, VK_END, 1);
                native_window.control('V');
                const auto pasted = username.read().text;
                require(pasted.size() > before.size() && pasted.starts_with(before),
                        "The username did not take the text another process copied");
                native_window.control('Z');
                require(username.read().text == before, "Undo did not remove the pasted text");
                native_window.control('Y');
                native_window.message(WM_CHAR, '!');
                native_window.control('A');
                native_window.control('C');
                require(username.read().text == pasted + "!" &&
                            take(settings_native::clipboard::read(native_window.handle)) == pasted + "!",
                        "Copy did not reach the Windows clipboard");
            });
        // With --watch, a save to settings.kumihimo or a file it imports reloads the view in the open window; a
        // rejected save prints where it went wrong and the window keeps the view it shows.
        std::size_t revision = 0;
        if (options.watch)
            window.poll = [&] {
                auto loaded = options.watch->poll(settings_watch::ViewWatch::Clock::now());
                if (!loaded) return false;
                // What rejected the view, or the warnings a loaded one comes with.
                out << options.watch->describe(loaded->diagnostics) << std::flush;
                if (!*loaded) return false;
                const auto reloaded = app.reload(bound(std::move(*loaded->value)));
                if (!reloaded) {
                    out << options.watch->describe(reloaded.diagnostics) << std::flush;
                    return false;
                }
                settle();
                out << "Reloaded settings.kumihimo: revision " << ++revision << std::endl;
                return true;
            };
#ifdef SETTINGS_STARTER_AGENT_RPC
        // Processes that connect by name operate the form in the open window, on this thread like a person's input.
        agent::Session session(app, agent_options(native_frames, text));
        agent::RequestQueue queue(8, [&] { window.wake(); });
        std::unique_ptr<agent_rpc::LocalServer> server; // Listens once the window it wakes is open.
        if (!options.agent_name.empty())
            window.poll = [&, watch = window.poll] {
                if (!server) {
                    server = take(agent_rpc::LocalServer::listen(queue, options.agent_name));
                    out << "Listening at " << server->address() << std::endl;
                }
                bool changed = watch && watch();
                // The last drain runs no request but shows a waiting client what changed, a person's input included.
                for (; queue.drain(session); changed = true) settle();
                return changed;
            };
#endif
        return window.run();
    }
#endif
    // The runtime records the scripted sequence as it runs; playback must reach every frame it accepts.
    require(app.record().empty(), "Recording did not start");
    presented = {app.frame()};
    SyntheticGlyphs raster;
    GlyphCache cache(raster);
    CpuFrameCapture frames(&cache);
    const auto extent = take(capture_extent(viewport, 1));
    auto capture = [&] { return take(frames.capture({0, viewport, 1, extent, &app.frame(), 0us})); };
    auto name = [&](std::string_view id) { return take(app.semantic(id)).name; };
    // The presented selection Text, the TextInput's third generated child.
    auto selection = [&](std::string_view id) {
        const auto& elements = app.inspection().elements;
        const auto& parts =
            elements[take(resolve_target(app.inspection(), AuthorIdTarget{std::string(id)})).index].children;
        require(parts.size() == 3, "TextInput parts differ");
        for (const auto& property : elements[parts[2]].properties)
            if (property.name == "text" && property.value) return std::get<std::string>(*property.value);
        throw std::runtime_error("TextInput selection has no text");
    };
    auto present = [&](std::string_view id) {
        return resolve_target(app.inspection(), AuthorIdTarget{std::string(id)}).value.has_value();
    };
    auto observe = [&] {
        require(name("volume") == "Volume: " + std::to_string(volume.read()) &&
                    name("scale") == "Scale: " + ui::format_number(scale.read()),
                "Slider value differs");
        require(name("selected-section") == "Section " + selected.read(), "Section name differs");
        for (const auto& [id, label] : sections)
            require(name(category_button(id)) == (selected.read() == id ? "* " : "") + label,
                    "Selected marker differs");
        require(present("username") == (selected.read() == "account") &&
                    present("toggle") == (selected.read() == "feature") &&
                    present("about") == (selected.read() == "about") &&
                    present("section-help") == (selected.read() == "about" && about_tab.read() == "help") &&
                    present("section-version") == (selected.read() == "about" && about_tab.read() == "version"),
                "Conditional branch differs");
        require(name("summary") ==
                    "User " + username.read().text + (enabled.read() ? "; feature enabled" : "; feature disabled"),
                "Summary differs");
        if (selected.read() == "account")
            require(name("username") == "Username" && take(app.semantic("username")).value == username.read().text &&
                        selection("username") == "Selection " + std::to_string(username.read().anchor) + ":" +
                                                     std::to_string(username.read().caret),
                    "Edit observation differs");
        if (selected.read() == "feature")
            require(name("toggle") == "Enable feature" && take(app.semantic("toggle")).selected == enabled.read(),
                    "Checkbox differs");
        if (selected.read() == "about")
            require(take(app.semantic("about-tab-" + about_tab.read())).selected == true &&
                        name(about_tab.read() == "help" ? "section-help" : "section-version") ==
                            (about_tab.read() == "help" ? "Apply saves the whole draft." : "Settings starter 1.0"),
                    "About tabs differ");
        require(name("save-result") == saved.read(), "Saved observation differs");
        require(name("theme-trigger") == "Theme: " + std::string(theme.read() == "system"  ? "System"
                                                                 : theme.read() == "light" ? "Light"
                                                                                           : "Dark") &&
                    take(app.semantic("theme-trigger")).expanded == theme_open.read(),
                "Dropdown observation differs");
        require(present("theme-option-system") == theme_open.read(), "Collapsed Dropdown retained options");
        const auto& chosen = *std::find_if(densities.begin(), densities.end(),
                                           [&](const auto& option) { return option.key == density.read(); });
        // A closed list keeps its options without geometry.
        const auto density_listed = [&] {
            const auto target = take(resolve_target(app.inspection(), AuthorIdTarget{"density-option-compact"}));
            return app.inspection().elements[target.index].geometry.has_value();
        };
        require(name("density") == "Density" && take(app.semantic("density")).value == chosen.label &&
                    density_listed() == density_open() &&
                    (!density_open() || take(app.semantic("density-option-" + density.read())).selected),
                "ComboBox observation differs");
        require(name("settings-panes-handle") == handle_label() && app.split("settings-panes") == sidebar.read(),
                "The handle does not name the presented sidebar width");
        // Offscreen content retains geometry; focus must be revealed in its pane.
        const auto& elements = app.inspection().elements;
        // A display-none part, such as a closed list, has no geometry, and neither does anything under it.
        const auto hidden = [&](const InspectionElement& element) {
            for (const auto* at = &element;; at = &elements[at->parent]) {
                if (at->style.display == Display::none) return true;
                if (at->parent == no_inspection_parent) return false;
            }
        };
        // The room before or after a Slider's thumb, in the unnamed row its track holds, is empty at either end of
        // the range.
        const auto beside_thumb = [&](const InspectionElement& element) {
            if (element.id || element.parent == no_inspection_parent) return false;
            const auto& row = elements[element.parent];
            return !row.id && row.parent != no_inspection_parent && elements[row.parent].id &&
                   elements[row.parent].id->ends_with("-track");
        };
        for (const auto& element : elements) {
            // Hidden labels name controls without geometry of their own.
            if (element.id == "settings-panes-handle-label" || element.id == "settings-scrollbar-label" ||
                element.id == "about-title" || hidden(element))
                continue;
            require(element.geometry.has_value() && element.geometry->visible, "Missing visible geometry");
            const auto& box = element.geometry->border_box;
            require((box.size.width > 0 || beside_thumb(element)) &&
                        (box.size.height > 0 || (element.id == "settings-scrollbar-before" && box.size.height == 0)),
                    "Empty element geometry");
        }
        if (const auto target = app.focused()) require(revealed(geometry(*target)), "Focused control is clipped");
        const auto image = capture();
        require(capture() == image, "Repeated CPU capture differs");
        out << name("selected-section") << '\n' << name("summary") << '\n' << name("save-result") << '\n';
        return image;
    };
    std::int64_t tick = 0;
    auto send = [&](auto event, CommandSource source = CommandSource::keyboard) {
        input({std::chrono::microseconds{++tick}, std::move(event)}, source);
    };
    auto observations = [&] {
        return std::tuple{selected.read(), username.read(), draft(),          applied,     saves,
                          saved.read(),    commands,        app.inspection(), app.frame(), app.focused()};
    };
    auto ignore_editing = [&] {
        const auto before = observations();
        send(kumihimo::TextInput{"ignored"});
        for (const auto key : {Key::left, Key::right, Key::home, Key::end, Key::backspace, Key::delete_key})
            send(KeyDown{key});
        send(KeyDown{Key::a, {.control = true}});
        require(observations() == before, "Absent username consumed editing input");
    };
    auto seek = [&](const char* id) {
        for (int i = 0; i < 16; ++i) {
            require(present(id), "Missing navigation target");
            if (app.focused() == id) {
                focused(id);
                return;
            }
            send(FocusNext{});
        }
        require(false, "Control unreachable by keyboard");
    };
    // Before the first Apply, Cancel restores initial values even with Account absent.
    const auto initial_edit = username.read();
    for (const auto* id : {"categories/account/select", "categories/feature/select", "categories/about/select",
                           "settings-panes-handle", "username"}) {
        send(FocusNext{});
        focused(id);
    }
    send(kumihimo::TextInput{"discard日😀"});
    send(FocusPrevious{});
    send(FocusPrevious{});
    send(FocusPrevious{});
    focused("categories/feature/select");
    send(Activate{});
    send(FocusNext{});
    send(FocusNext{});
    send(FocusNext{});
    focused("toggle");
    send(Activate{});
    require(draft() != applied && enabled.read(), "Initial pending edits missing");
    (void)observe();
    const auto before_initial_cancel = username.read();
    send(FocusNext{});
    focused("theme-trigger");
    send(FocusNext{});
    focused("apply");
    send(FocusNext{});
    focused("cancel");
    send(Activate{});
    focused("cancel");
    require(selected.read() == "feature" && draft() == SettingsData{"Ada", false} && applied == draft() &&
                saves.empty() && saved.read() == "Not saved" && username.read().owner == initial_edit.owner &&
                username.read().text == "Ada" && username.read().revision == before_initial_cancel.revision + 2 &&
                username.read().anchor == 3 && username.read().caret == 3 && commands == 4,
            "Initial Cancel changed selection, saved values or edit lifetime");
    (void)observe();
    seek("categories/account/select");
    send(Activate{});
    focused("categories/account/select");
    const auto command_start = commands;
    const auto edit_start = username.read().revision;
    const auto initial = observe();
    options.frame_observer("settings-initial", app.viewport(), app.frame());
    const auto unfocused = observations();
    send(KeyDown{Key::a, {.control = true}});
    require(observations() == unfocused, "Select All outside the username changed observations");
    for (const auto* id :
         {"categories/feature/select", "categories/about/select", "settings-panes-handle", "username"}) {
        send(FocusNext{});
        focused(id);
    }
    send(kumihimo::TextInput{"本"});
    focused("username");
    require(username.read().text == "Ada本" && username.read().anchor == 6 && username.read().caret == 6 &&
                username.read().revision == edit_start + 1 && saves.empty(),
            "First edit differs or saved prematurely");
    const auto retained_edit = username.read();
    const auto edited_account = observe();
    require(edited_account != initial, "Editing did not change pixels");
    send(FocusPrevious{});
    focused("settings-panes-handle");
    send(FocusPrevious{});
    focused("categories/about/select");
    send(FocusPrevious{});
    focused("categories/feature/select");
    send(Activate{});
    focused("categories/feature/select");
    require(selected.read() == "feature" && username.read() == retained_edit &&
                draft() == SettingsData{"Ada本", false} && saves.empty(),
            "Feature selection changed the draft or saved");
    require(observe() != edited_account, "Branch selection did not change pixels");
    ignore_editing(); // Absent username while a section choice holds focus.
    send(FocusNext{});
    focused("categories/about/select");
    send(FocusNext{});
    focused("settings-panes-handle");
    send(FocusNext{});
    focused("toggle");
    send(Activate{});
    focused("toggle");
    require(saves.empty(), "Toggle saved prematurely");
    (void)observe();
    send(FocusNext{});
    focused("theme-trigger");
    send(FocusNext{});
    focused("apply");
    send(Activate{}, CommandSource::gamepad);
    focused("apply");
    require(saves == std::vector<SettingsData>{{"Ada本", true}}, "First Apply differs");
    const auto first_saved = observe();
    send(FocusPrevious{});
    focused("theme-trigger");
    send(FocusPrevious{});
    focused("toggle");
    send(FocusPrevious{});
    focused("settings-panes-handle");
    send(FocusPrevious{});
    focused("categories/about/select");
    send(Activate{}, CommandSource::gamepad);
    focused("categories/about/select");
    require(selected.read() == "about", "About selection differs");
    const auto about = observe();
    require(about != first_saved, "About branch did not change pixels");
    ignore_editing(); // Absent username while About holds focus.
    send(FocusPrevious{});
    send(FocusPrevious{});
    focused("categories/account/select");
    send(Activate{});
    focused("categories/account/select");
    require(selected.read() == "account" && username.read() == retained_edit &&
                draft() == SettingsData{"Ada本", true} && saves == std::vector<SettingsData>{{"Ada本", true}} &&
                saved.read() == "Saved 1: Ada本; feature enabled; theme system; volume 50",
            "Branch return changed retained observations");
    const auto returned_account = observe();
    require(returned_account != about, "Account return did not change pixels");
    send(FocusNext{});
    focused("categories/feature/select");
    send(FocusNext{});
    focused("categories/about/select");
    send(FocusNext{});
    focused("settings-panes-handle");
    send(FocusNext{});
    focused("username");
    send(kumihimo::TextInput{"!"});
    focused("username");
    require(draft() == SettingsData{"Ada本!", true} && username.read().revision == edit_start + 2 &&
                saves == std::vector<SettingsData>{{"Ada本", true}} &&
                saved.read() == "Saved 1: Ada本; feature enabled; theme system; volume 50",
            "Later edit changed the owned save");
    require(observe() != returned_account, "Later draft edit did not change pixels");
    send(FocusNext{});
    focused("theme-trigger");
    send(FocusNext{});
    focused("apply");
    send(Activate{});
    focused("apply");
    require(saves == std::vector<SettingsData>{{"Ada本", true}, {"Ada本!", true}} && commands == command_start + 8,
            "Second Apply or once-only command count differs");
    (void)observe();
    const auto apply_focused = observations();
    send(KeyDown{Key::a, {.control = true}});
    require(observations() == apply_focused, "Apply focus consumed Select All");
    send(FocusPrevious{});
    focused("theme-trigger");
    send(FocusPrevious{});
    focused("username");
    send(KeyDown{Key::home, {.shift = true}});
    require(username.read().anchor == 7 && username.read().caret == 0, "Expected reversed selection");
    const auto before_select = username.read();
    const auto ignored_keys = observations();
    for (const auto key : {KeyDown{Key::a}, KeyDown{Key::a, {.shift = true, .control = true}},
                           KeyDown{Key::a, {.control = true, .alt = true}},
                           KeyDown{Key::a, {.control = true, .super = true}}, KeyDown{Key::a, {.control = true}, true}})
        send(key);
    require(observations() == ignored_keys, "Unsupported Select All chord changed observations");
    send(KeyDown{Key::a, {.control = true}});
    focused("username");
    require(username.read().owner == before_select.owner && username.read().revision == before_select.revision + 1 &&
                username.read().text == before_select.text && username.read().anchor == 0 &&
                username.read().caret == 7 && draft() == SettingsData{"Ada本!", true} && saves.size() == 2 &&
                commands == command_start + 10,
            "Select All did not publish one full UTF-8 selection command");
    const auto selected_all = observe();
    send(kumihimo::TextInput{"日😀"});
    focused("username");
    require(username.read().text == "日😀" && username.read().anchor == 7 && username.read().caret == 7 &&
                username.read().revision == before_select.revision + 2 && draft() == SettingsData{"日😀", true} &&
                saves == std::vector<SettingsData>{{"Ada本", true}, {"Ada本!", true}} &&
                saved.read() == "Saved 2: Ada本!; feature enabled; theme system; volume 50",
            "Replacement changed a saved copy or split UTF-8");
    require(observe() != selected_all, "Whole-field replacement did not change pixels");
    send(FocusNext{});
    focused("theme-trigger");
    send(FocusNext{});
    focused("apply");
    send(Activate{});
    focused("apply");
    require(saves == std::vector<SettingsData>{{"Ada本", true}, {"Ada本!", true}, {"日😀", true}} &&
                applied == draft() && commands == command_start + 12,
            "Replacement Apply or once-only command count differs");
    (void)observe();
    // Cancel both fields against the latest Apply, retaining all earlier save copies.
    const auto saved_copies = saves;
    const auto saved_result = saved.read();
    send(FocusPrevious{});
    focused("theme-trigger");
    send(FocusPrevious{});
    focused("username");
    send(kumihimo::TextInput{"!"});
    send(FocusPrevious{});
    send(FocusPrevious{});
    send(FocusPrevious{});
    focused("categories/feature/select");
    send(Activate{});
    send(FocusNext{});
    send(FocusNext{});
    send(FocusNext{});
    focused("toggle");
    send(Activate{});
    require(draft() == SettingsData{"日😀!", false}, "Later pending edits missing");
    (void)observe();
    const auto before_cancel = username.read();
    send(FocusNext{});
    focused("theme-trigger");
    send(FocusNext{});
    send(FocusNext{});
    focused("cancel");
    send(Activate{}, CommandSource::gamepad);
    focused("cancel");
    require(selected.read() == "feature" && draft() == SettingsData{"日😀", true} && applied == draft() &&
                saves == saved_copies && saved.read() == saved_result && username.read().owner == before_cancel.owner &&
                username.read().text == "日😀" && username.read().revision == before_cancel.revision + 2 &&
                username.read().anchor == 7 && username.read().caret == 7 && commands == command_start + 16,
            "Cancel did not restore the latest Apply or changed unrelated state");
    (void)observe();
    seek("categories/account/select");
    send(Activate{});
    focused("categories/account/select");
    require(draft() == applied && saves == saved_copies && saved.read() == saved_result,
            "Returning to Account lost cancelled values");
    (void)observe();
    // Wheel input preserves focus and application data; each pane owns its offset.
    auto limit = [&](const char* pane) {
        const auto box = *app.scroll(pane);
        return Point{box.geometry.extent.width - box.viewport.width, box.geometry.extent.height - box.viewport.height};
    };
    const auto before_wheel =
        std::tuple{selected.read(), username.read(), draft(), applied, saves, saved.read(), commands};
    for (const auto* pane : {"categories", "settings-form"}) {
        const auto* other = std::string_view(pane) == "categories" ? "settings-form" : "categories";
        const auto other_offset = offset(other);
        send(Scroll{center(geometry(pane).padding_box), {0, 4096}}, CommandSource::pointer);
        require(offset(pane) == limit(pane) && offset(pane).y > 0 && offset(other) == other_offset,
                "Wheel did not clamp the intended pane independently");
        require(app.focused() == "categories/account/select",
                "Wheel changed logical focus"); // Wheel does not reveal focus.
        send(Scroll{center(geometry(pane).padding_box), {0, -4096}}, CommandSource::pointer);
        require(offset(pane) == Point{} && offset(other) == other_offset, "Wheel did not return the pane to zero");
    }
    require(before_wheel ==
                std::tuple{selected.read(), username.read(), draft(), applied, saves, saved.read(), commands},
            "Wheel changed application data or executed a command");
    // Reveal About by wheel, then activate it through clipped hit testing.
    send(Scroll{center(geometry("categories").padding_box), {0, 4096}}, CommandSource::pointer);
    send(Scroll{center(geometry("settings-form").padding_box), {0, 4096}}, CommandSource::pointer);
    const auto account_bottom = offset("settings-form");
    auto click = [&](const char* id) {
        const auto& target = geometry(id);
        const auto visible = target.clip ? intersect(target.border_box, *target.clip) : target.border_box;
        require(visible.size.width > 0 && visible.size.height > 0, "Pointer control is clipped");
        const auto position = center(visible);
        const auto before = commands;
        send(PointerDown{{1}, position}, CommandSource::pointer);
        require(commands == before, "Pointer press executed a command");
        send(PointerUp{{1}, position}, CommandSource::pointer);
        require(commands == before + 1, "Pointer release must execute one command");
    };
    click("categories/about/select");
    require(selected.read() == "about" && username.read().text == "日😀" && saves == saved_copies,
            "Pointer category selection changed retained state");
    require(offset("settings-form").y < account_bottom.y && offset("settings-form") == limit("settings-form"),
            "Shorter branch did not clamp the retained form offset");
    focused("categories/about/select");
    send(Scroll{center(geometry("categories").padding_box), {0, -4096}}, CommandSource::pointer);
    click("categories/account/select");
    require(selected.read() == "account" && draft() == applied && saves == saved_copies && saved.read() == saved_result,
            "Pointer category return lost retained state");
    (void)observe();
    // Dropdown commands retain independent edits and save only through Apply.
    seek("username");
    send(kumihimo::TextInput{"?"});
    const auto pending_username = username.read();
    const auto before_theme = draft();
    seek("theme-trigger");
    send(Activate{});
    focused("theme-trigger");
    require(theme_open.read() && name("theme-option-system") == "System", "Dropdown did not open");
    options.frame_observer("settings-dropdown", app.viewport(), app.frame());
    (void)observe();
    send(FocusNext{});
    focused("theme-option-system");
    send(Cancel{});
    focused("theme-trigger");
    require(!theme_open.read() && draft() == before_theme, "Dismissal changed the draft");
    send(Activate{});
    const auto before_ignored_escape = observations();
    send(KeyDown{Key::escape, {.control = true}});
    send(KeyDown{Key::escape, {}, true});
    require(observations() == before_ignored_escape, "Unsupported Escape chord changed the Dropdown");
    send(KeyDown{Key::escape});
    focused("theme-trigger");
    require(!theme_open.read() && draft() == before_theme && saves == saved_copies,
            "Escape dismissal changed pending values or saves");
    send(Activate{}, CommandSource::gamepad);
    seek("theme-option-dark");
    send(Activate{}, CommandSource::gamepad);
    focused("theme-trigger");
    require(!theme_open.read() && theme.read() == "dark" && username.read() == pending_username &&
                draft().username == before_theme.username && draft().feature == before_theme.feature &&
                saves == saved_copies && saved.read() == saved_result,
            "Theme selection changed independent observations");
    (void)observe();
    seek("categories/about/select");
    send(Activate{});
    require(theme.read() == "dark" && username.read() == pending_username, "Category replacement lost the theme draft");
    seek("theme-trigger");
    send(Activate{});
    seek("theme-option-light");
    click("theme-option-light");
    focused("theme-trigger");
    require(theme.read() == "light" && !theme_open.read() && saves == saved_copies, "Pointer choice saved prematurely");
    seek("apply");
    send(Activate{});
    const auto theme_applied = draft();
    const auto theme_saves = saves;
    const auto theme_result = saved.read();
    require(theme_saves.size() == saved_copies.size() + 1 && theme_saves.back() == theme_applied &&
                theme_applied.theme == "light" &&
                std::equal(saved_copies.begin(), saved_copies.end(), theme_saves.begin()),
            "Apply did not copy the selected theme exactly once");
    seek("theme-trigger");
    send(Activate{});
    seek("theme-option-dark");
    send(Activate{});
    seek("cancel");
    send(Activate{});
    require(selected.read() == "about" && draft() == theme_applied && saves == theme_saves &&
                saved.read() == theme_result && theme.read() == "light",
            "Cancel did not restore the applied theme");
    (void)observe();
    // Numeric editing shares the same candidate/Apply/Cancel boundary.
    const auto before_volume = std::tuple{selected.read(), username.read(), draft(), saves, saved.read()};
    const auto unfocused_volume = observations();
    send(KeyDown{Key::end});
    require(observations() == unfocused_volume, "Unfocused Slider consumed a key");
    seek("volume");
    const auto initial_volume_image = observe();
    const auto ignored_volume = observations();
    send(KeyDown{Key::left, {.control = true}});
    send(KeyDown{Key::home, {.shift = true}});
    require(observations() == ignored_volume, "Modified Slider key changed state");
    const auto volume_start = commands;
    send(KeyDown{Key::home});
    focused("volume");
    require(volume.read() == 0, "Slider Home did not reach minimum");
    const auto minimum = observations();
    send(KeyDown{Key::left});
    send(KeyDown{Key::down, {}, true});
    require(observations() == minimum, "Slider underflow executed a command");
    require(observe() != initial_volume_image, "Slider change did not change visible pixels");
    options.frame_observer("settings-slider", app.viewport(), app.frame());
    send(KeyDown{Key::end});
    require(volume.read() == 100, "Slider End did not reach maximum");
    const auto maximum = observations();
    send(KeyDown{Key::right});
    send(KeyDown{Key::up, {}, true});
    require(observations() == maximum, "Slider overflow executed a command");
    send(KeyDown{Key::left, {}, true});
    require(volume.read() == 95, "Slider repeat did not move one step");
    send(KeyDown{Key::right});
    require(volume.read() == 100 && commands == volume_start + 4, "Slider step command count differs");
    auto track_point = [&](float fraction) {
        const auto& track = geometry("volume-track");
        const auto visible = track.clip ? intersect(track.border_box, *track.clip) : track.border_box;
        require(visible.size.height > 0, "Slider track is clipped");
        return Point{track.border_box.origin.x + 4 + fraction * (track.border_box.size.width - 8),
                     visible.origin.y + visible.size.height / 2};
    };
    const auto before_secondary = observations();
    send(PointerDown{{7}, track_point(.5f), PointerButton::secondary}, CommandSource::pointer);
    send(PointerUp{{7}, track_point(.5f), PointerButton::secondary}, CommandSource::pointer);
    require(observations() == before_secondary, "Secondary pointer changed Slider");
    send(PointerDown{{7}, track_point(.5f)}, CommandSource::pointer);
    require(volume.read() == 50 && app.captured() == "volume", "Track press did not set nearest value");
    const auto captured = observations();
    send(PointerMove{{8}, track_point(0)}, CommandSource::pointer);
    send(PointerUp{{7}, track_point(0), PointerButton::secondary}, CommandSource::pointer);
    require(observations() == captured, "Foreign pointer/secondary release changed capture");
    send(PointerMove{{7}, track_point(2)}, CommandSource::pointer);
    require(volume.read() == 100, "Captured drag did not clamp beyond the track");
    send(PointerMove{{7}, track_point(-1)}, CommandSource::pointer);
    require(volume.read() == 0, "Captured drag lost ownership after tree replacement");
    send(PointerCancel{{7}}, CommandSource::pointer);
    const auto cancelled_drag = observations();
    send(PointerMove{{7}, track_point(1)}, CommandSource::pointer);
    send(PointerUp{{7}, track_point(1)}, CommandSource::pointer);
    require(observations() == cancelled_drag && !app.captured(), "Cancelled drag executed a deferred edit");
    send(PointerDown{{7}, track_point(.5f)}, CommandSource::pointer);
    send(PointerUp{{7}, track_point(.75f)}, CommandSource::pointer);
    require(volume.read() == 75 && selected.read() == std::get<0>(before_volume) &&
                username.read() == std::get<1>(before_volume) &&
                draft().username == std::get<2>(before_volume).username &&
                draft().feature == std::get<2>(before_volume).feature &&
                draft().theme == std::get<2>(before_volume).theme && saves == std::get<3>(before_volume) &&
                saved.read() == std::get<4>(before_volume),
            "Slider changed independent settings or saved prematurely");
    (void)observe();
    const auto before_invalid_volume = observations();
    const auto invalid_volume = app.update([&](ui::Change& change) { change.set(volume, 101); });
    require(!invalid_volume && invalid_volume.diagnostics.front().code == "slider_value" &&
                observations() == before_invalid_volume,
            "Invalid numeric candidate changed accepted state");
    seek("apply");
    send(Activate{}, CommandSource::gamepad);
    const auto volume_applied = draft();
    const auto volume_saves = saves;
    const auto volume_result = saved.read();
    require(volume_saves.size() == theme_saves.size() + 1 && volume_saves.back().volume == 75 &&
                std::equal(theme_saves.begin(), theme_saves.end(), volume_saves.begin()),
            "Apply did not copy volume once");
    seek("volume");
    send(KeyDown{Key::left});
    seek("categories/account/select");
    send(Activate{});
    seek("username");
    send(kumihimo::TextInput{"^"});
    seek("categories/feature/select");
    send(Activate{});
    require(volume.read() == 70 && draft().username != volume_applied.username,
            "Category replacement lost pending numeric/text edits");
    seek("cancel");
    send(Activate{});
    require(selected.read() == "feature" && draft() == volume_applied && saves == volume_saves &&
                saved.read() == volume_result && username.read().text == volume_applied.username,
            "Cancel did not restore volume and text while retaining category and saves");
    (void)observe();
    seek("categories/account/select");
    send(Activate{});
    seek("username");
    send(kumihimo::TextInput{"split"});
    seek("settings-panes-handle");
    const auto split_retained =
        std::tuple{selected.read(), username.read(), draft(), applied, saves, saved.read(), offsets()};
    const auto before_split_image = capture();
    auto split_position = center(geometry("settings-panes-handle").border_box);
    send(PointerDown{{9}, split_position}, CommandSource::pointer);
    require(app.captured() == "settings-panes", "Settings splitter did not capture");
    split_position.x += 32;
    send(PointerMove{{9}, split_position}, CommandSource::pointer);
    require(sidebar.read() == 172 && app.captured() == "settings-panes" && capture() != before_split_image,
            "Settings split did not resize visible panes through replacement");
    options.frame_observer("settings-split-dragged", app.viewport(), app.frame());
    send(PointerCancel{{9}}, CommandSource::pointer);
    split_position.x += 32;
    send(PointerUp{{9}, split_position}, CommandSource::pointer);
    require(sidebar.read() == 172 && !app.captured(), "Settings cancelled drag applied a release");
    send(KeyDown{Key::left});
    require(sidebar.read() == 164, "Settings splitter keyboard step differs");
    send(Navigate{Direction::right}, CommandSource::gamepad);
    require(sidebar.read() == 172 && split_retained == std::tuple{selected.read(), username.read(), draft(), applied,
                                                                  saves, saved.read(), offsets()},
            "Settings splitter changed pending edits, category, scrolling or Apply/Cancel state");
    // A narrower window clamps the sidebar; the clamped width becomes the application's, so the handle names
    // it and growing the window again keeps it.
    take(app.resize({420, viewport.height}));
    settle();
    require(sidebar.read() == 148 && app.split("settings-panes") == 148 &&
                name("settings-panes-handle") == handle_label(),
            "Settings parent resize did not clamp its canonical split");
    options.frame_observer("settings-narrow", app.viewport(), app.frame());
    take(app.resize(viewport));
    settle();
    require(sidebar.read() == 148 && app.split("settings-panes") == 148 &&
                username.read() == std::get<1>(split_retained),
            "Settings growth restored an old split or lost text");
    const auto before_split_apply = draft();
    seek("apply");
    send(Activate{});
    require(saves.back() == before_split_apply && saves.size() == volume_saves.size() + 1 && sidebar.read() == 148,
            "Apply lost the split or failed to save the independent draft");
    seek("username");
    send(kumihimo::TextInput{"cancel"});
    seek("cancel");
    send(Activate{});
    require(draft() == before_split_apply && sidebar.read() == 148, "Cancel restored a stale split");
    options.frame_observer("settings-restored", app.viewport(), app.frame());
    (void)observe();
    seek("settings-scrollbar-thumb");
    require(bar_focused.read(), "The focused thumb did not show focus");
    send(KeyDown{Key::home});
    const auto scroll_retained = std::tuple{username.read(), draft(), applied, saves, saved.read(), selected.read()};
    const auto scroll_commands = commands;
    auto scroll_point = center(geometry("settings-scrollbar-thumb").border_box);
    send(PointerMove{{10}, scroll_point}, CommandSource::pointer);
    require(bar_hovered.read() && commands == scroll_commands, "Hovering the thumb did not show it");
    send(PointerDown{{10}, scroll_point}, CommandSource::pointer);
    scroll_point.y += 24;
    send(PointerMove{{10}, scroll_point}, CommandSource::pointer);
    require(app.captured() == "settings-scrollbar" && offset("settings-form").y > 0 && commands == scroll_commands + 1,
            "Settings scrollbar did not use the ordinary host command exactly once");
    send(PointerUp{{10}, scroll_point}, CommandSource::pointer);
    require(!app.captured() && commands == scroll_commands + 1,
            "Settings scrollbar release duplicated the accepted command");
    const auto dragged = offset("settings-form");
    send(KeyDown{Key::end});
    require(offset("settings-form") == limit("settings-form") && offset("settings-form").y > dragged.y &&
                scroll_retained == std::tuple{username.read(), draft(), applied, saves, saved.read(), selected.read()},
            "Settings scrollbar keyboard operation lost independent application state");
    (void)observe();
    // The username rule rejects an edit past the limit as a failed command, keeping the field and the draft.
    seek("username");
    const auto limited = std::tuple{username.read(), draft(), applied, saves};
    const auto limited_saves = saves;
    const auto limit_commands = commands;
    send(kumihimo::TextInput{std::string(username_limit, 'x')});
    require(commands == limit_commands + 1 && limited == std::tuple{username.read(), draft(), applied, saves},
            "The username rule did not reject a name past the limit");
    (void)observe();
    // The decimal Scale Slider moves between its stops through state.scale, from a key and from Activate, and
    // Cancel restores the applied scale with the rest of the draft.
    seek("scale");
    send(KeyDown{Key::right});
    send(Activate{}, CommandSource::gamepad);
    require(scale.read() == 1.5f && name("scale") == "Scale: 1.5" && draft().scale == 1.5f && saves == limited_saves,
            "Scale did not step between its decimal stops");
    (void)observe();
    seek("cancel");
    send(Activate{});
    require(scale.read() == 1.f && draft() == applied, "Cancel did not restore the scale");
    // The bound About tabs select through state.about.<key>: a focus move along the list, then a click.
    seek("categories/about/select");
    send(Activate{});
    seek("about-tab-help");
    send(Navigate{Direction::right, false}, CommandSource::gamepad);
    require(about_tab.read() == "version" && app.focused() == "about-tab-version" && draft() == applied,
            "A focus move along the About tabs did not select Version");
    (void)observe();
    click("about-tab-help");
    require(about_tab.read() == "help" && draft() == applied, "A click on the Help tab did not select it");
    (void)observe();
    // The bound Density ComboBox opens on its selected option, chooses through state.density.<key> and closes
    // to its trigger; the runtime routes Escape and an outside press through local.density.open.
    seek("density");
    send(Activate{});
    require(density_open() && app.focused() == "density-option-comfortable",
            "The density list did not open on the selected option");
    (void)observe();
    send(Navigate{Direction::down, false}, CommandSource::gamepad);
    send(Activate{}, CommandSource::gamepad);
    require(density.read() == "spacious" && !density_open() && app.focused() == "density" &&
                draft().density == "spacious" && saves == limited_saves,
            "A gamepad choice did not select Spacious");
    (void)observe();
    const auto density_commands = commands;
    send(KeyDown{Key::down, {.alt = true}});
    require(density_open() && app.focused() == "density-option-spacious", "Alt+Down did not open the list");
    send(KeyDown{Key::escape});
    require(!density_open() && density.read() == "spacious" && app.focused() == "density" &&
                commands == density_commands + 2,
            "Escape did not close the density list through its command");
    click("density");
    require(density_open(), "A click did not open the density list");
    (void)observe();
    click("density-option-compact");
    require(density.read() == "compact" && !density_open() && app.focused() == "density",
            "A click on Compact did not choose it");
    click("density");
    // The press itself closes the list, and its release reaches nothing.
    const auto outside = commands;
    const auto summary_point = center(geometry("summary").border_box);
    send(PointerDown{{1}, summary_point}, CommandSource::pointer);
    send(PointerUp{{1}, summary_point}, CommandSource::pointer);
    require(!density_open() && density.read() == "compact" && app.focused() == "density" && commands == outside + 1,
            "A press outside did not close the density list alone");
    (void)observe();
    seek("cancel");
    send(Activate{});
    require(density.read() == "comfortable" && draft() == applied, "Cancel did not restore the density");
    (void)observe();
    // A press in the username's value places the caret and moving the pressed pointer selects; Control+C copies
    // the selection to the clipboard and Control+V pastes it at the caret, through the field's command.
    seek("categories/account/select");
    send(Activate{});
    seek("username");
    send(KeyDown{Key::home});
    send(KeyDown{Key::right});
    const auto first_end = username.read().caret;   // The first character's bytes.
    const auto first_x = app.caret()->origin.x;     // Where the caret after it is presented.
    const auto& value = geometry("username-value"); // The presented text, inside the form's clip.
    const auto shown = value.clip ? intersect(value.border_box, *value.clip) : value.border_box;
    const Point start{shown.origin.x + 1, shown.origin.y + shown.size.height / 2};
    const auto before_copy = username.read();
    send(PointerDown{{11}, start}, CommandSource::pointer);
    require(username.read().anchor == 0 && username.read().caret == 0 && app.focused() == "username",
            "A press did not place the caret at the start of the username");
    send(PointerMove{{11}, {first_x, start.y}}, CommandSource::pointer);
    send(PointerUp{{11}, {first_x, start.y}}, CommandSource::pointer);
    require(username.read().anchor == 0 && username.read().caret == first_end &&
                username.read().text == before_copy.text,
            "A drag did not select the first character");
    (void)observe();
    send(KeyDown{Key::c, {.control = true}});
    require(clipboard == before_copy.text.substr(0, first_end) && username.read().text == before_copy.text,
            "Control+C did not copy the selection");
    send(KeyDown{Key::end});
    send(KeyDown{Key::v, {.control = true}});
    require(username.read().text == before_copy.text + clipboard && draft().username == username.read().text &&
                saves == limited_saves,
            "Control+V did not paste at the caret");
    (void)observe();
    seek("cancel");
    send(Activate{});
    require(draft() == applied && username.read().text == applied.username, "Cancel did not restore the username");
    (void)observe();
    const auto recording = take(app.recording());
    const auto replayed = take(play_replay(recording, text));
    std::size_t reached = 0;
    for (const auto& generation : replayed.generations)
        if (reached < presented.size() && generation.paint == presented[reached]) ++reached;
    require(reached == presented.size() && replayed.generations.back().paint == app.frame(),
            "Replay did not present every accepted frame in order");
    if (options.record) {
        std::ofstream file(options.record, std::ios::binary);
        file << take(save_replay(recording));
        require(static_cast<bool>(file), "The recording could not be written");
    }
    out << saves.size() << " owned saves; " << commands << " host commands; " << extent.width << 'x' << extent.height
        << " RGBA8 capture in memory (placeholder text, synthetic glyphs; no window); " << recording.steps.size()
        << " replay steps reach " << presented.size() << " accepted frames\n";
    accepted = std::move(presented);
    if (!options.view) return 0;

    // A host that watches the view's files reloads it when one is saved: the watch loads settings.kumihimo again
    // with everything it imports, so an edit to the imported Field reaches every field. This check saves the view's
    // files in a folder of its own and drives the watch with a clock of its own. The accepted edit keeps the draft,
    // focus and the form's scroll offset; the next save misspells a command and the one after breaks the syntax of
    // field.kumihimo, so both are rejected and the edited view stays until both are fixed.
    seek("volume");
    const auto form_offset = offset("settings-form");
    const auto kept = std::tuple{username.read(), draft(), applied, saves, app.focused()};
    require(form_offset.y > 0, "The focused Volume did not scroll the form");
    struct Folder {
        std::filesystem::path path =
            std::filesystem::temp_directory_path() /
            ("kumihimo-settings-watch-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        ~Folder() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } folder;
    std::filesystem::create_directories(folder.path);
    const auto write = [&](const std::string& file, const std::string& source) {
        std::filesystem::create_directories((folder.path / file).parent_path());
        std::ofstream stream(folder.path / file, std::ios::binary | std::ios::trunc);
        stream << source;
        require(static_cast<bool>(stream), "The watched view could not be written");
    };
    for (const auto& file : options.view->files()) write(file, *options.sources(file));
    settings_watch::ViewWatch watch(folder.path, "settings.kumihimo");
    (void)take(watch.load());
    require(watch.watched() ==
                std::set<std::string, std::less<>>{"field.kumihimo", "settings.kumihimo", "stacked/field.kumihimo"},
            "The watch does not follow the view's imports");
    auto now = settings_watch::ViewWatch::Clock::time_point{};
    const auto save = [&](const std::string& file, std::string_view from, std::string_view to) {
        auto source = *watch.read(file);
        const auto at = source.find(from);
        require(at != std::string::npos, "The edit's text is missing from the view");
        write(file, source.replace(at, from.size(), to));
    };
    // The saved view once the save has settled: a poll right after it and one before the interval offer nothing.
    const auto settled = [&] {
        require(!watch.poll(now) && !watch.poll(now += std::chrono::milliseconds(200)),
                "An unsettled save was offered");
        auto loaded = watch.poll(now += std::chrono::milliseconds(300));
        require(loaded.has_value() && !watch.poll(now += std::chrono::milliseconds(300)),
                "A settled save was not offered once");
        return std::move(*loaded);
    };
    const auto before = geometry("volume").border_box;
    const auto field = geometry("username").border_box.origin.x;
    save("field.kumihimo", "gap: 12", "gap: 20");
    take(app.reload(bound(take(settled()))));
    require(geometry("username").border_box.origin.x == field + 8, "The saved Field's gap was not reloaded");
    require(std::tuple{username.read(), draft(), applied, saves, app.focused()} == kept &&
                offset("settings-form") == form_offset && geometry("volume").border_box == before &&
                revealed(geometry("volume")),
            "The reloaded view did not keep the draft, focus and scroll offset");
    const auto frame = app.frame();
    const auto unchanged = [&] {
        return app.frame() == frame && std::tuple{username.read(), draft(), applied, saves, app.focused()} == kept &&
               offset("settings-form") == form_offset;
    };
    save("settings.kumihimo", "on apply: settings.apply", "on apply: settings.aply");
    const auto rejected = app.reload(bound(take(settled())));
    require(!rejected && rejected.diagnostics.front().code == "view_name" &&
                watch.describe(rejected.diagnostics).starts_with("settings.kumihimo(") && unchanged(),
            "A misspelled command did not leave the accepted view");
    save("field.kumihimo", "gap: 20", "gap 20");
    const auto broken = settled();
    require(!broken && broken.diagnostics.front().code == "view_syntax" &&
                watch.describe(broken.diagnostics).starts_with("field.kumihimo(") && unchanged(),
            "A syntax error in an imported file was not reported where it stands");
    save("field.kumihimo", "gap 20", "gap: 20");
    require(!app.reload(bound(take(settled()))) && unchanged(), "A view still misspelling a command was accepted");
    save("settings.kumihimo", "settings.aply", "settings.apply");
    take(app.reload(bound(take(settled()))));
    require(unchanged(), "Fixing both files did not reload the edited view as it was");
    // Importing stacked/field.kumihimo whole, without its import list, gives the form two components named Field:
    // the load is rejected at that import, and the accepted view stays until the alias is back.
    save("settings.kumihimo", "import { Field as StackedField } from ", "import ");
    const auto ambiguous = settled();
    require(!ambiguous && ambiguous.diagnostics.front().code == "view_import" &&
                watch.describe(ambiguous.diagnostics).starts_with("settings.kumihimo(") && unchanged(),
            "Two imported components of one name were not reported at the import");
    save("settings.kumihimo", "import \"stacked/", "import { Field as StackedField } from \"stacked/");
    take(app.reload(bound(take(settled()))));
    require(unchanged(), "Restoring the alias did not reload the view as it was");
    send(KeyDown{Key::right});
    require(volume.read() == applied.volume + 5 && output_volume == volume.read() && app.focused() == "volume",
            "The edited view stopped taking input after rejected reloads");
    return 0;
}

#ifndef KUMIHIMO_EXAMPLE_LIBRARY
// A view source in the folder of settings.kumihimo, whose path CMake passes in, by its path there.
std::optional<std::string> read_view(std::string_view name) {
    std::ifstream file(std::filesystem::path(SETTINGS_STARTER_VIEW).parent_path() / name, std::ios::binary);
    if (!file) return std::nullopt;
    std::ostringstream source;
    source << file.rdbuf();
    return source.str();
}
#endif
} // namespace

#ifdef KUMIHIMO_EXAMPLE_LIBRARY
#include "../../tests/render/latest_ui/fixtures.hpp"
int kumihimo::examples::run_settings_starter(const FrameObserver& observer) {
    try {
        std::vector<UiDrawList> frames;
        return run({.out = &std::cout,
                    .frame_observer =
                        [&](std::string_view name, Size size, const UiDrawList& paint) {
                            if (observer) observer(name, size, paint);
                        }},
                   frames);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
#else
int main(int argc, char** argv) {
    try {
        const bool native =
            argc == 2 && (std::string_view(argv[1]) == "--native" || std::string_view(argv[1]) == "--native-smoke" ||
                          std::string_view(argv[1]) == "--clipboard-smoke");
        // --watch opens the window on settings.kumihimo and reloads it whenever it or a file it imports is saved.
        const bool watching = argc == 2 && std::string_view(argv[1]) == "--watch";
        // --record <file> saves the scripted sequence as a Replay JSON recording.
        const bool record = argc == 3 && std::string_view(argv[1]) == "--record";
        // --agent-stdio serves the form as JSON-RPC to the process that started this one, and --agent-mcp as MCP tools.
        const bool agent =
            argc == 2 && (std::string_view(argv[1]) == "--agent-stdio" || std::string_view(argv[1]) == "--agent-mcp");
        // --agent-local <name> serves it to processes that connect by that name; after --native, in the open window.
        const bool window = argc == 4 && std::string_view(argv[1]) == "--native";
        const std::string_view agent_name =
            (argc == 3 || window) && std::string_view(argv[argc - 2]) == "--agent-local" ? argv[argc - 1] : "";
        require(
            argc == 1 || native || watching || record || agent || !agent_name.empty(),
            "Usage: settings_starter [--native | --native-smoke | --clipboard-smoke | --watch | --record <file> | --agent-stdio | "
            "--agent-mcp | [--native] --agent-local <name>]");
#ifndef SETTINGS_STARTER_AGENT_RPC
        require(!agent && agent_name.empty(), "This build has no kumihimo::agent_rpc");
#endif
#ifndef _WIN32
        require(!native && !watching && !window, "The Settings native host currently requires Windows");
#endif
        std::vector<UiDrawList> composed;
        if (native) return run({.out = &std::cout, .native = argv[1]}, composed);
        // Standard output belongs to the protocol.
        if (agent) return run({.out = &std::cerr, .agent = argv[1]}, composed);
        if (!agent_name.empty())
            return run({.out = &std::cout, .native = window ? "--native" : "", .agent_name = agent_name}, composed);
        if (watching) {
            settings_watch::ViewWatch watch(std::filesystem::path(SETTINGS_STARTER_VIEW).parent_path(),
                                            "settings.kumihimo");
            const auto view = take(watch.load());
            return run(
                {.view = &view, .sources = watch.sources(), .out = &std::cout, .native = "--native", .watch = &watch},
                composed);
        }
        std::ostringstream composed_out;
        if (const int status = run({.out = &composed_out, .record = record ? argv[2] : nullptr}, composed))
            return status;
        std::cout << composed_out.str();
        // The same form written in settings.kumihimo, run through the same script: every accepted frame and every
        // observed name must match the C++ composition's.
        // settings.kumihimo imports field.kumihimo and stacked/field.kumihimo from its folder.
        const auto source = read_view("settings.kumihimo");
        require(source.has_value(), "Cannot read " SETTINGS_STARTER_VIEW);
        const auto view = take(ui::Runtime::load_view(*source, "settings.kumihimo", read_view));
        std::vector<UiDrawList> written;
        std::ostringstream written_out;
        (void)run({.view = &view, .sources = read_view, .out = &written_out}, written);
        require(written == composed && written_out.str() == composed_out.str(),
                "The view's frames differ from the C++ composition's");
        std::cout << "settings.kumihimo presents the same " << written.size()
                  << " frames, then reloads an edit and rejects a mistake\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
#endif
